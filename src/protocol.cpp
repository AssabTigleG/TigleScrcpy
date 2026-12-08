#include "protocol.hpp"
#include "strutil.hpp"

namespace TigleScrcpy {

namespace {

void Write16BE(unsigned char* p, unsigned short v) {
    p[0] = static_cast<unsigned char>((v >> 8) & 0xFF);
    p[1] = static_cast<unsigned char>(v & 0xFF);
}

void Write32BE(unsigned char* p, unsigned int v) {
    p[0] = static_cast<unsigned char>((v >> 24) & 0xFF);
    p[1] = static_cast<unsigned char>((v >> 16) & 0xFF);
    p[2] = static_cast<unsigned char>((v >> 8) & 0xFF);
    p[3] = static_cast<unsigned char>(v & 0xFF);
}

void Write64BE(unsigned char* p, unsigned long long v) {
    Write32BE(p, static_cast<unsigned int>(v >> 32));
    Write32BE(p + 4, static_cast<unsigned int>(v & 0xFFFFFFFFu));
}

bool SendAll(SOCKET sock, const unsigned char* data, int len) {
    int sent = 0;
    while (sent < len) {
        int n = send(sock, reinterpret_cast<const char*>(data + sent), len - sent, 0);
        if (n <= 0) return false;
        sent += n;
    }
    return true;
}

bool SendCtrlBuffer(ScrcpySession* s, const unsigned char* buf, int len) {
    if (!s || s->ctrlSock == INVALID_SOCKET || len <= 0) return false;
    EnterCriticalSection(&s->ctrlLock);
    bool ok = SendAll(s->ctrlSock, buf, len);
    LeaveCriticalSection(&s->ctrlLock);
    return ok;
}

void SetNoDelay(SOCKET sock) {
    BOOL flag = TRUE;
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&flag), sizeof(flag));
}

} // namespace

bool InitWinsock() {
    WSADATA wsa = {};
    return (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
}

void CleanupWinsock() {
    WSACleanup();
}

bool StartListenSocket(ScrcpySession* s, unsigned short* inOutPort) {
    if (!s || !inOutPort) return false;
    InitializeCriticalSection(&s->ctrlLock);

    unsigned short basePort = *inOutPort;
    for (unsigned short offset = 0; offset < 16; ++offset) {
        unsigned short tryPort = static_cast<unsigned short>(basePort + offset);
        SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sock == INVALID_SOCKET) return false;

        BOOL reuse = TRUE;
        setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

        sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(tryPort);

        if (bind(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0 &&
            listen(sock, 4) == 0) {
            s->listenSock = sock;
            *inOutPort = tryPort;
            return true;
        }
        closesocket(sock);
    }
    return false;
}

static SOCKET AcceptWithTimeout(SOCKET listenSock, int timeoutMs) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(listenSock, &fds);
    timeval tv = { timeoutMs / 1000, (timeoutMs % 1000) * 1000 };
    if (select(0, &fds, nullptr, nullptr, &tv) <= 0) {
        return INVALID_SOCKET;
    }
    return accept(listenSock, nullptr, nullptr);
}

bool AcceptClientSockets(ScrcpySession* s, bool withAudio, bool withControl, int timeoutMs) {
    if (!s || s->listenSock == INVALID_SOCKET) return false;

    s->videoSock = AcceptWithTimeout(s->listenSock, timeoutMs);
    if (s->videoSock == INVALID_SOCKET) return false;
    SetNoDelay(s->videoSock);

    if (withAudio) {
        s->audioSock = AcceptWithTimeout(s->listenSock, timeoutMs);
        if (s->audioSock == INVALID_SOCKET) return false;
        SetNoDelay(s->audioSock);
    }

    if (withControl) {
        s->ctrlSock = AcceptWithTimeout(s->listenSock, timeoutMs);
        if (s->ctrlSock == INVALID_SOCKET) return false;
        SetNoDelay(s->ctrlSock);
    }

    closesocket(s->listenSock);
    s->listenSock = INVALID_SOCKET;

    // Receive 64-byte device name on first socket
    if (!RecvAll(s->videoSock, reinterpret_cast<unsigned char*>(s->deviceName), 64)) {
        return false;
    }
    s->deviceName[63] = '\0';

    // Receive 4-byte video codec_id ("h264" = 0x68323634)
    unsigned char codecBuf[4] = {};
    if (!RecvAll(s->videoSock, codecBuf, 4)) {
        return false;
    }
    unsigned int codecId = (static_cast<unsigned int>(codecBuf[0]) << 24) |
                           (static_cast<unsigned int>(codecBuf[1]) << 16) |
                           (static_cast<unsigned int>(codecBuf[2]) << 8) |
                           static_cast<unsigned int>(codecBuf[3]);
    if (codecId != 0x68323634u && codecId != 0x68323635u) { // "h264" or "h265"
        return false;
    }
    s->codecId = codecId;

    if (s->audioSock != INVALID_SOCKET) {
        unsigned char acBuf[4] = {};
        if (RecvAll(s->audioSock, acBuf, 4)) {
            unsigned int acId = (static_cast<unsigned int>(acBuf[0]) << 24) |
                                (static_cast<unsigned int>(acBuf[1]) << 16) |
                                (static_cast<unsigned int>(acBuf[2]) << 8) |
                                static_cast<unsigned int>(acBuf[3]);
            if (acId != 0x00726177u) { // "raw"
                closesocket(s->audioSock);
                s->audioSock = INVALID_SOCKET;
            }
        } else {
            closesocket(s->audioSock);
            s->audioSock = INVALID_SOCKET;
        }
    }
    return true;
}

void CloseSessionSockets(ScrcpySession* s) {
    if (!s) return;
    InterlockedExchange(&s->running, 0);
    if (s->listenSock != INVALID_SOCKET) { closesocket(s->listenSock); s->listenSock = INVALID_SOCKET; }
    if (s->videoSock  != INVALID_SOCKET) { closesocket(s->videoSock);  s->videoSock  = INVALID_SOCKET; }
    if (s->audioSock  != INVALID_SOCKET) { closesocket(s->audioSock);  s->audioSock  = INVALID_SOCKET; }
    if (s->ctrlSock   != INVALID_SOCKET) { closesocket(s->ctrlSock);   s->ctrlSock   = INVALID_SOCKET; }
    DeleteCriticalSection(&s->ctrlLock);
}

bool RecvAll(SOCKET sock, unsigned char* dst, int len) {
    int got = 0;
    while (got < len) {
        int n = recv(sock, reinterpret_cast<char*>(dst + got), len - got, 0);
        if (n <= 0) return false;
        got += n;
    }
    return true;
}

bool SendCtrlTouch(ScrcpySession* s, unsigned char action, unsigned int actionBtn, unsigned int buttons,
                   int x, int y, int screenW, int screenH, float pressure,
                   unsigned long long pointerId) {
    unsigned char buf[32] = {};
    buf[0] = kCtrlInjectTouch;
    buf[1] = action;
    Write64BE(&buf[2], pointerId);
    Write32BE(&buf[10], static_cast<unsigned int>(x));
    Write32BE(&buf[14], static_cast<unsigned int>(y));
    Write16BE(&buf[18], static_cast<unsigned short>(screenW));
    Write16BE(&buf[20], static_cast<unsigned short>(screenH));
    unsigned short p16 = (pressure >= 1.0f) ? 0xFFFFu : (pressure <= 0.0f ? 0u : static_cast<unsigned short>(pressure * 65535.0f));
    Write16BE(&buf[22], p16);
    Write32BE(&buf[24], actionBtn);
    Write32BE(&buf[28], buttons);
    return SendCtrlBuffer(s, buf, 32);
}

bool SendCtrlScroll(ScrcpySession* s, int x, int y, int screenW, int screenH, float hscroll, float vscroll, unsigned int buttons) {
    unsigned char buf[21] = {};
    buf[0] = kCtrlInjectScroll;
    Write32BE(&buf[1], static_cast<unsigned int>(x));
    Write32BE(&buf[5], static_cast<unsigned int>(y));
    Write16BE(&buf[9], static_cast<unsigned short>(screenW));
    Write16BE(&buf[11], static_cast<unsigned short>(screenH));

    auto norm16 = [](float val) -> unsigned short {
        float n = val / 16.0f;
        if (n < -1.0f) n = -1.0f;
        if (n > 1.0f) n = 1.0f;
        int iv = static_cast<int>(n * 32767.0f);
        return static_cast<unsigned short>(static_cast<short>(iv));
    };
    Write16BE(&buf[13], norm16(hscroll));
    Write16BE(&buf[15], norm16(vscroll));
    Write32BE(&buf[17], buttons);
    return SendCtrlBuffer(s, buf, 21);
}

bool SendCtrlKeycode(ScrcpySession* s, unsigned char action, int keycode, unsigned int repeat, unsigned int metastate) {
    unsigned char buf[14] = {};
    buf[0] = kCtrlInjectKeycode;
    buf[1] = action;
    Write32BE(&buf[2], static_cast<unsigned int>(keycode));
    Write32BE(&buf[6], repeat);
    Write32BE(&buf[10], metastate);
    return SendCtrlBuffer(s, buf, 14);
}

bool SendCtrlText(ScrcpySession* s, const char* utf8) {
    if (!utf8 || utf8[0] == '\0') return false;
    size_t len = StrLenA(utf8);
    if (len > 300) len = 300;
    unsigned char buf[310] = {};
    buf[0] = kCtrlInjectText;
    Write32BE(&buf[1], static_cast<unsigned int>(len));
    memcpy(&buf[5], utf8, len);
    return SendCtrlBuffer(s, buf, static_cast<int>(5 + len));
}

bool SendCtrlSimple(ScrcpySession* s, unsigned char type) {
    unsigned char buf[1] = { type };
    return SendCtrlBuffer(s, buf, 1);
}

bool SendCtrlBackOrScreenOn(ScrcpySession* s, unsigned char action) {
    unsigned char buf[2] = { kCtrlBackOrScreenOn, action };
    return SendCtrlBuffer(s, buf, 2);
}

bool SendCtrlSetDisplayPower(ScrcpySession* s, bool on) {
    unsigned char buf[2] = { kCtrlSetDisplayPower, static_cast<unsigned char>(on ? 1 : 0) };
    return SendCtrlBuffer(s, buf, 2);
}

bool SendCtrlSetClipboard(ScrcpySession* s, unsigned long long seq, const char* utf8, bool paste) {
    if (!utf8) return false;
    size_t len = StrLenA(utf8);
    if (len > 65500) len = 65500;
    auto* buf = static_cast<unsigned char*>(HeapAlloc(GetProcessHeap(), 0, 14 + len));
    if (!buf) return false;
    buf[0] = kCtrlSetClipboard;
    Write64BE(&buf[1], seq);
    buf[9] = static_cast<unsigned char>(paste ? 1 : 0);
    Write32BE(&buf[10], static_cast<unsigned int>(len));
    if (len > 0) memcpy(&buf[14], utf8, len);
    bool ok = SendCtrlBuffer(s, buf, static_cast<int>(14 + len));
    HeapFree(GetProcessHeap(), 0, buf);
    return ok;
}

} // namespace TigleScrcpy
