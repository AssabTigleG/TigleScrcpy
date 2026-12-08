#pragma once

#include <winsock2.h>
#include <windows.h>

namespace TigleScrcpy {

// Android MotionEvent actions & buttons
constexpr unsigned char kActionDown = 0;
constexpr unsigned char kActionUp   = 1;
constexpr unsigned char kActionMove = 2;

constexpr unsigned int kBtnPrimary   = 1 << 0;
constexpr unsigned int kBtnSecondary = 1 << 1;
constexpr unsigned int kBtnTertiary  = 1 << 2;

constexpr unsigned long long kPointerMouse         = 0xFFFFFFFFFFFFFFFFULL;
constexpr unsigned long long kPointerFinger        = 0xFFFFFFFFFFFFFFFEULL;
constexpr unsigned long long kPointerVirtualFinger = 0xFFFFFFFFFFFFFFFDULL;

// Control message types (scrcpy v5.0.1)
constexpr unsigned char kCtrlInjectKeycode   = 0;
constexpr unsigned char kCtrlInjectText      = 1;
constexpr unsigned char kCtrlInjectTouch     = 2;
constexpr unsigned char kCtrlInjectScroll    = 3;
constexpr unsigned char kCtrlBackOrScreenOn  = 4;
constexpr unsigned char kCtrlExpandNotif     = 5;
constexpr unsigned char kCtrlCollapsePanels  = 7;
constexpr unsigned char kCtrlGetClipboard    = 8;
constexpr unsigned char kCtrlSetClipboard    = 9;
constexpr unsigned char kCtrlSetDisplayPower = 10;
constexpr unsigned char kCtrlRotateDevice    = 11;

// Common Android keycodes
constexpr int kKeyHome      = 3;
constexpr int kKeyBack      = 4;
constexpr int kKeyVolumeUp  = 24;
constexpr int kKeyVolumeDown= 25;
constexpr int kKeyPower     = 26;
constexpr int kKeyDel       = 67;
constexpr int kKeyEnter     = 66;
constexpr int kKeyTab       = 61;
constexpr int kKeyEscape    = 111;
constexpr int kKeyDpadUp    = 19;
constexpr int kKeyDpadDown  = 20;
constexpr int kKeyDpadLeft  = 21;
constexpr int kKeyDpadRight = 22;
constexpr int kKeyForwardDel= 112;
constexpr int kKeyAppSwitch = 187;

struct ScrcpySession {
    SOCKET listenSock = INVALID_SOCKET;
    SOCKET videoSock  = INVALID_SOCKET;
    SOCKET audioSock  = INVALID_SOCKET;
    SOCKET ctrlSock   = INVALID_SOCKET;
    char deviceName[64] = {};
    unsigned int codecId = 0;
    int width  = 0;
    int height = 0;
    CRITICAL_SECTION ctrlLock = {};
    volatile LONG running = 0;
};

bool InitWinsock();
void CleanupWinsock();

bool StartListenSocket(ScrcpySession* s, unsigned short* inOutPort);
bool AcceptClientSockets(ScrcpySession* s, bool withAudio, bool withControl, int timeoutMs);
void CloseSessionSockets(ScrcpySession* s);

bool RecvAll(SOCKET sock, unsigned char* dst, int len);
bool SendCtrlTouch(ScrcpySession* s, unsigned char action, unsigned int actionBtn, unsigned int buttons,
                   int x, int y, int screenW, int screenH, float pressure,
                   unsigned long long pointerId = kPointerMouse);
bool SendCtrlScroll(ScrcpySession* s, int x, int y, int screenW, int screenH, float hscroll, float vscroll, unsigned int buttons);
bool SendCtrlKeycode(ScrcpySession* s, unsigned char action, int keycode, unsigned int repeat, unsigned int metastate);
bool SendCtrlText(ScrcpySession* s, const char* utf8);
bool SendCtrlSimple(ScrcpySession* s, unsigned char type);
bool SendCtrlBackOrScreenOn(ScrcpySession* s, unsigned char action);
bool SendCtrlSetDisplayPower(ScrcpySession* s, bool on);
bool SendCtrlSetClipboard(ScrcpySession* s, unsigned long long seq, const char* utf8, bool paste);

} // namespace TigleScrcpy
