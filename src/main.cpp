#include <winsock2.h>
#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <mmsystem.h>
#include <shellapi.h>

#include "adb.hpp"
#include "decoder.hpp"
#include "protocol.hpp"
#include "strutil.hpp"

#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "comctl32.lib")

namespace {

constexpr wchar_t MAIN_CLASS[]    = L"TigleScrcpyWindowClass";
constexpr wchar_t PICKER_CLASS[]  = L"TigleScrcpyPickerClass";
constexpr wchar_t TOOLBAR_CLASS[] = L"TigleScrcpyToolbarClass";

constexpr UINT WM_APP_VIDEO_META   = WM_APP + 1;
constexpr UINT WM_APP_DISCONNECTED = WM_APP + 2;
constexpr UINT WM_APP_STATUS       = WM_APP + 3;
constexpr UINT WM_APP_TRAYICON     = WM_APP + 4;

enum AppCmd {
    IDM_BACK = 1001,
    IDM_HOME,
    IDM_APPS,
    IDM_VOL_UP,
    IDM_VOL_DOWN,
    IDM_MUTE,
    IDM_ROTATE,
    IDM_NOTIF,
    IDM_POWER,
    IDM_SCREEN_OFF,
    IDM_SCREEN_ON,
    IDM_PIN,
    IDM_FULLSCREEN,
    IDM_HUD,
    IDM_TOOLBAR,
    IDM_EXIT,
};

struct AppConfig {
    wchar_t serial[128] = {};
    wchar_t tcpipTarget[128] = {};
    bool useTcpIp = false;
    int maxSize = 0;
    unsigned int bitRate = 8000000;
    int maxFps = 0;
    bool turnScreenOff = false;
    bool stayAwake = false;
    bool control = true;
    bool audio = true;
    bool bitRateSet = false;
    int codecMode = 0; // 0 = auto (prefer h265), 1 = h264, 2 = h265
    wchar_t recordPath[MAX_PATH] = {};
};

AppConfig g_cfg;
wchar_t g_adbPath[MAX_PATH] = {};
wchar_t g_serverPath[MAX_PATH] = {};
TigleScrcpy::ScrcpySession g_session;
TigleScrcpy::VideoDecoder* g_decoder = nullptr;
HANDLE g_serverProc = nullptr;
HANDLE g_recordFile = INVALID_HANDLE_VALUE;
HWND g_hwndMain = nullptr;
HWND g_hwndToolbar = nullptr;
HFONT g_hToolbarFont = nullptr;
HBRUSH g_hToolbarBg = nullptr;
NOTIFYICONDATAW g_nid = {};
bool g_trayAdded = false;
bool g_toolbarVisible = true;
bool g_leftDown = false;
bool g_pinchActive = false;
bool g_alwaysOnTop = false;
bool g_fullscreen = false;
volatile LONG g_audioMuted = 0;
volatile LONG g_hudEnabled = 0;
volatile LONG g_hudFrames = 0;
volatile LONG g_hudBytes = 0;
int g_lastFps = 0;
int g_lastKbps = 0;
DWORD g_prevStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
WINDOWPLACEMENT g_prevPlacement = { sizeof(WINDOWPLACEMENT) };
unsigned long long g_clipSeq = 1;

void ToggleFullscreen(HWND hwnd) {
    if (!g_fullscreen) {
        g_prevStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
        GetWindowPlacement(hwnd, &g_prevPlacement);
        MONITORINFO mi = { sizeof(mi) };
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
            g_fullscreen = true;
            SetWindowLongPtrW(hwnd, GWL_STYLE, static_cast<LONG_PTR>(WS_POPUP | WS_VISIBLE));
            SetWindowPos(hwnd, g_alwaysOnTop ? HWND_TOPMOST : HWND_TOP,
                         mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
    } else {
        g_fullscreen = false;
        SetWindowLongPtrW(hwnd, GWL_STYLE, static_cast<LONG_PTR>(g_prevStyle));
        SetWindowPlacement(hwnd, &g_prevPlacement);
        SetWindowPos(hwnd, g_alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
                     0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
}

void WriteStdout(const wchar_t* text) {
    AttachConsole(ATTACH_PARENT_PROCESS);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!hOut || hOut == INVALID_HANDLE_VALUE) return;
    char utf8[2048] = {};
    int bytes = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, sizeof(utf8) - 1, nullptr, nullptr);
    if (bytes > 1) {
        DWORD written = 0;
        WriteFile(hOut, utf8, static_cast<DWORD>(bytes - 1), &written, nullptr);
    }
}

void ShowError(const wchar_t* msg) {
    MessageBoxW(nullptr, msg, L"TigleScrcpy", MB_ICONERROR | MB_OK);
}

bool IsSystemDarkMode() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD val = 1, size = sizeof(val), type = 0;
    bool light = (RegQueryValueExW(hKey, L"AppsUseLightTheme", nullptr, &type,
                                   reinterpret_cast<BYTE*>(&val), &size) == ERROR_SUCCESS &&
                  type == REG_DWORD && val == 1);
    RegCloseKey(hKey);
    return !light;
}

unsigned int Read32BE(const unsigned char* p) {
    return (static_cast<unsigned int>(p[0]) << 24) |
           (static_cast<unsigned int>(p[1]) << 16) |
           (static_cast<unsigned int>(p[2]) << 8)  |
           static_cast<unsigned int>(p[3]);
}

unsigned long long Read64BE(const unsigned char* p) {
    return (static_cast<unsigned long long>(Read32BE(p)) << 32) | Read32BE(p + 4);
}

// --- Device Picker Modal ---
struct PickerState {
    const TigleScrcpy::AdbDevice* devices = nullptr;
    int count = 0;
    int selected = -1;
    HWND hList = nullptr;
    bool done = false;
};

LRESULT CALLBACK PickerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<PickerState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            st = static_cast<PickerState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
            HINSTANCE hInst = cs->hInstance;

            st->hList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", nullptr,
                                        WS_CHILD | WS_VISIBLE | LBS_NOTIFY | WS_VSCROLL,
                                        12, 12, 340, 150, hwnd, reinterpret_cast<HMENU>(101), hInst, nullptr);
            CreateWindowExW(0, L"BUTTON", L"Connect", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                            184, 172, 80, 28, hwnd, reinterpret_cast<HMENU>(IDOK), hInst, nullptr);
            CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE,
                            272, 172, 80, 28, hwnd, reinterpret_cast<HMENU>(IDCANCEL), hInst, nullptr);

            for (int i = 0; i < st->count; ++i) {
                wchar_t line[280] = {};
                wsprintfW(line, L"%s  [%s]%s", st->devices[i].model, st->devices[i].serial,
                          st->devices[i].isTcpIp ? L" (Wi-Fi)" : L" (USB)");
                SendMessageW(st->hList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line));
            }
            if (st->count > 0) SendMessageW(st->hList, LB_SETCURSEL, 0, 0);
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (id == IDOK || (id == 101 && code == LBN_DBLCLK)) {
                st->selected = static_cast<int>(SendMessageW(st->hList, LB_GETCURSEL, 0, 0));
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == IDCANCEL) {
                st->selected = -1;
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            if (st) { st->selected = -1; st->done = true; }
            DestroyWindow(hwnd);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int ShowDevicePicker(HINSTANCE hInst, const TigleScrcpy::AdbDevice* devices, int count) {
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = PickerWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = PICKER_CLASS;
    RegisterClassExW(&wc);

    PickerState st;
    st.devices = devices;
    st.count = count;

    RECT wr = { 0, 0, 364, 212 };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    HWND hwnd = CreateWindowExW(0, PICKER_CLASS, L"Select Android Device", style,
                                CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
                                nullptr, nullptr, hInst, &st);
    if (!hwnd) return -1;
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return st.selected;
}

// --- Background Threads ---
DWORD WINAPI VideoThreadProc(LPVOID) {
    constexpr int kMaxPacket = 4 * 1024 * 1024;
    auto* pktBuf = static_cast<unsigned char*>(HeapAlloc(GetProcessHeap(), 0, kMaxPacket));
    if (!pktBuf) {
        PostMessageW(g_hwndMain, WM_APP_DISCONNECTED, 0, 0);
        return 1;
    }

    unsigned char hdr[12] = {};
    while (InterlockedCompareExchange(&g_session.running, 0, 0) != 0) {
        if (!TigleScrcpy::RecvAll(g_session.videoSock, hdr, 12)) {
            break;
        }
        if (hdr[0] & 0x80) {
            int w = static_cast<int>(Read32BE(&hdr[4]));
            int h = static_cast<int>(Read32BE(&hdr[8]));
            if (w > 0 && h > 0) {
                g_session.width = w;
                g_session.height = h;
                if (g_decoder) {
                    TigleScrcpy::SetVideoDisplaySize(g_decoder, w, h);
                }
                PostMessageW(g_hwndMain, WM_APP_VIDEO_META, static_cast<WPARAM>(w), static_cast<LPARAM>(h));
            }
            continue;
        }

        unsigned long long ptsFlags = Read64BE(hdr);
        unsigned int pktSize = Read32BE(&hdr[8]);
        if (pktSize == 0 || pktSize > static_cast<unsigned int>(kMaxPacket)) {
            break;
        }
        if (!TigleScrcpy::RecvAll(g_session.videoSock, pktBuf, static_cast<int>(pktSize))) {
            break;
        }

        if (g_recordFile != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(g_recordFile, pktBuf, pktSize, &written, nullptr);
        }

        bool isConfig   = (ptsFlags & (1ULL << 62)) != 0;
        bool isKeyFrame = (ptsFlags & (1ULL << 61)) != 0;
        unsigned long long ptsUs = ptsFlags & ((1ULL << 61) - 1);

        if (!isConfig) {
            InterlockedIncrement(&g_hudFrames);
            InterlockedExchangeAdd(&g_hudBytes, static_cast<LONG>(pktSize));
        }

        if (g_decoder) {
            TigleScrcpy::DecodeAndPresentFrame(g_decoder, pktBuf, pktSize, ptsUs, isConfig, isKeyFrame);
        }
    }

    HeapFree(GetProcessHeap(), 0, pktBuf);
    PostMessageW(g_hwndMain, WM_APP_DISCONNECTED, 0, 0);
    return 0;
}

DWORD WINAPI AudioThreadProc(LPVOID) {
    if (g_session.audioSock == INVALID_SOCKET) return 0;

    WAVEFORMATEX wfx = {};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = 48000;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = 48000 * 4;

    HWAVEOUT hWave = nullptr;
    if (waveOutOpen(&hWave, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR || !hWave) {
        return 1;
    }

    constexpr int kAudioSlots = 16;
    constexpr int kSlotBytes = 4096;
    struct AudioSlot {
        WAVEHDR hdr = {};
        unsigned char* data = nullptr;
    } slots[kAudioSlots];

    for (int i = 0; i < kAudioSlots; ++i) {
        slots[i].data = static_cast<unsigned char*>(HeapAlloc(GetProcessHeap(), 0, kSlotBytes));
    }

    int slotIdx = 0;
    unsigned char hdr[12] = {};
    constexpr unsigned int kMaxAudioPkt = 65536u;
    auto* pktBuf = static_cast<unsigned char*>(HeapAlloc(GetProcessHeap(), 0, kMaxAudioPkt));

    while (InterlockedCompareExchange(&g_session.running, 0, 0) != 0) {
        if (!TigleScrcpy::RecvAll(g_session.audioSock, hdr, 12)) break;
        if (hdr[0] & 0x80) continue;

        unsigned long long ptsFlags = Read64BE(hdr);
        unsigned int pktSize = Read32BE(&hdr[8]);
        bool isConfig = (ptsFlags & (1ULL << 62)) != 0;
        if (pktSize == 0) continue;

        if (isConfig || pktSize > kMaxAudioPkt || !pktBuf) {
            unsigned int rem = pktSize;
            unsigned char drain[1024] = {};
            while (rem > 0) {
                unsigned int chunk = (rem > sizeof(drain)) ? sizeof(drain) : rem;
                if (!TigleScrcpy::RecvAll(g_session.audioSock, drain, static_cast<int>(chunk))) {
                    rem = 1;
                    break;
                }
                rem -= chunk;
            }
            if (rem > 0) break;
            continue;
        }

        if (!TigleScrcpy::RecvAll(g_session.audioSock, pktBuf, static_cast<int>(pktSize))) {
            break;
        }

        if (InterlockedCompareExchange(&g_audioMuted, 0, 0) != 0) {
            continue;
        }

        // Keep queued audio backlog under ~64 ms (3 x 4096-byte chunks) for tight A/V sync
        int inFlight = 0;
        for (int i = 0; i < kAudioSlots; ++i) {
            if ((slots[i].hdr.dwFlags & WHDR_PREPARED) && !(slots[i].hdr.dwFlags & WHDR_DONE)) {
                ++inFlight;
            }
        }
        if (inFlight > 3) {
            continue;
        }

        unsigned int offset = 0;
        while (offset < pktSize) {
            unsigned int chunk = pktSize - offset;
            if (chunk > static_cast<unsigned int>(kSlotBytes)) chunk = static_cast<unsigned int>(kSlotBytes);

            AudioSlot& s = slots[slotIdx];
            if (s.hdr.dwFlags & WHDR_PREPARED) {
                while (!(s.hdr.dwFlags & WHDR_DONE)) {
                    Sleep(1);
                }
                waveOutUnprepareHeader(hWave, &s.hdr, sizeof(WAVEHDR));
            }
            if (!s.data) break;

            memcpy(s.data, pktBuf + offset, chunk);
            memset(&s.hdr, 0, sizeof(WAVEHDR));
            s.hdr.lpData = reinterpret_cast<LPSTR>(s.data);
            s.hdr.dwBufferLength = chunk;
            if (waveOutPrepareHeader(hWave, &s.hdr, sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
                waveOutWrite(hWave, &s.hdr, sizeof(WAVEHDR));
            }
            slotIdx = (slotIdx + 1) % kAudioSlots;
            offset += chunk;
        }
    }

    waveOutReset(hWave);
    for (int i = 0; i < kAudioSlots; ++i) {
        if (slots[i].hdr.dwFlags & WHDR_PREPARED) {
            waveOutUnprepareHeader(hWave, &slots[i].hdr, sizeof(WAVEHDR));
        }
        if (slots[i].data) HeapFree(GetProcessHeap(), 0, slots[i].data);
    }
    if (pktBuf) HeapFree(GetProcessHeap(), 0, pktBuf);
    waveOutClose(hWave);
    return 0;
}

DWORD WINAPI ControlRecvThreadProc(LPVOID) {
    unsigned char hdr[5] = {};
    while (InterlockedCompareExchange(&g_session.running, 0, 0) != 0) {
        unsigned char type = 0;
        if (!TigleScrcpy::RecvAll(g_session.ctrlSock, &type, 1)) break;

        if (type == 0) { // DEVICE_MSG_TYPE_CLIPBOARD
            if (!TigleScrcpy::RecvAll(g_session.ctrlSock, hdr, 4)) break;
            unsigned int len = Read32BE(hdr);
            if (len > 262144) break;
            auto* utf8 = static_cast<char*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, len + 1));
            if (!utf8) break;
            bool ok = (len == 0) || TigleScrcpy::RecvAll(g_session.ctrlSock, reinterpret_cast<unsigned char*>(utf8), static_cast<int>(len));
            utf8[len] = '\0';
            if (ok && len > 0) {
                int wChars = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
                if (wChars > 0) {
                    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(wChars) * sizeof(wchar_t));
                    if (hMem) {
                        auto* wDst = static_cast<wchar_t*>(GlobalLock(hMem));
                        if (wDst) {
                            MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wDst, wChars);
                            GlobalUnlock(hMem);
                            if (OpenClipboard(g_hwndMain)) {
                                EmptyClipboard();
                                SetClipboardData(CF_UNICODETEXT, hMem);
                                CloseClipboard();
                            } else {
                                GlobalFree(hMem);
                            }
                        } else {
                            GlobalFree(hMem);
                        }
                    }
                }
            }
            HeapFree(GetProcessHeap(), 0, utf8);
            if (!ok) break;
        } else if (type == 1) { // DEVICE_MSG_TYPE_ACK_CLIPBOARD
            unsigned char ack[8] = {};
            if (!TigleScrcpy::RecvAll(g_session.ctrlSock, ack, 8)) break;
        } else {
            break;
        }
    }
    return 0;
}

struct DropTask {
    wchar_t path[MAX_PATH] = {};
};

DWORD WINAPI DropInstallThreadProc(LPVOID param) {
    auto* task = static_cast<DropTask*>(param);
    auto* msg = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 160 * sizeof(wchar_t)));
    TigleScrcpy::InstallApkOrPushFile(g_adbPath, g_cfg.serial, task->path, msg, 160);
    HeapFree(GetProcessHeap(), 0, task);
    PostMessageW(g_hwndMain, WM_APP_STATUS, 0, reinterpret_cast<LPARAM>(msg));
    return 0;
}

bool MapClientToAndroid(HWND hwnd, int cx, int cy, int* outX, int* outY, int* outW, int* outH) {
    int vw = 0, vh = 0;
    TigleScrcpy::GetVideoDimensions(g_decoder, &vw, &vh);
    if (vw <= 0 || vh <= 0) return false;

    RECT crc = {};
    GetClientRect(hwnd, &crc);
    int cw = crc.right - crc.left;
    int ch = crc.bottom - crc.top;

    RECT vrc = {};
    TigleScrcpy::GetVideoDestRect(g_decoder, cw, ch, &vrc);
    int rw = vrc.right - vrc.left;
    int rh = vrc.bottom - vrc.top;
    if (rw <= 0 || rh <= 0) return false;

    int ax = ((cx - vrc.left) * vw) / rw;
    int ay = ((cy - vrc.top) * vh) / rh;
    if (ax < 0) ax = 0;
    if (ay < 0) ay = 0;
    if (ax >= vw) ax = vw - 1;
    if (ay >= vh) ay = vh - 1;

    *outX = ax; *outY = ay; *outW = vw; *outH = vh;
    return true;
}

void SendClipboardPaste() {
    if (!OpenClipboard(g_hwndMain)) return;
    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (hData) {
        const auto* wStr = static_cast<const wchar_t*>(GlobalLock(hData));
        if (wStr) {
            int bytes = WideCharToMultiByte(CP_UTF8, 0, wStr, -1, nullptr, 0, nullptr, nullptr);
            if (bytes > 1) {
                auto* utf8 = static_cast<char*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes));
                if (utf8) {
                    WideCharToMultiByte(CP_UTF8, 0, wStr, -1, utf8, bytes, nullptr, nullptr);
                    TigleScrcpy::SendCtrlSetClipboard(&g_session, g_clipSeq++, utf8, true);
                    HeapFree(GetProcessHeap(), 0, utf8);
                }
            }
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();
}

int MapVkToAndroidKey(WPARAM vk) {
    switch (vk) {
        case VK_BACK:   return TigleScrcpy::kKeyDel;
        case VK_RETURN: return TigleScrcpy::kKeyEnter;
        case VK_TAB:    return TigleScrcpy::kKeyTab;
        case VK_ESCAPE: return TigleScrcpy::kKeyEscape;
        case VK_DELETE: return TigleScrcpy::kKeyForwardDel;
        case VK_UP:     return TigleScrcpy::kKeyDpadUp;
        case VK_DOWN:   return TigleScrcpy::kKeyDpadDown;
        case VK_LEFT:   return TigleScrcpy::kKeyDpadLeft;
        case VK_RIGHT:  return TigleScrcpy::kKeyDpadRight;
        default:        return 0;
    }
}

void UpdateWindowTitle(HWND hwnd, const wchar_t* extraStatus = nullptr) {
    wchar_t devW[64] = {};
    TigleScrcpy::Utf8ToWide(g_session.deviceName, devW, 64);
    wchar_t title[256] = {};
    const wchar_t* pin = g_alwaysOnTop ? L" [Pin]" : L"";
    const wchar_t* mute = (InterlockedCompareExchange(&g_audioMuted, 0, 0) != 0) ? L" [Muted]" : L"";
    if (extraStatus && extraStatus[0] != L'\0') {
        wsprintfW(title, L"TigleScrcpy%s%s — %s [%s]", pin, mute, devW[0] ? devW : L"Android", extraStatus);
    } else if (InterlockedCompareExchange(&g_hudEnabled, 0, 0) != 0 && g_session.width > 0 && g_session.height > 0) {
        const wchar_t* codecStr = (g_session.codecId == 0x68323635u) ? L"H.265" : L"H.264";
        const wchar_t* audioStr = (g_session.audioSock == INVALID_SOCKET) ? L"Off" :
                                  (InterlockedCompareExchange(&g_audioMuted, 0, 0) != 0 ? L"Muted" : L"On");
        int mbpsWhole = g_lastKbps / 1000;
        int mbpsTenths = (g_lastKbps % 1000) / 100;
        wsprintfW(title, L"TigleScrcpy%s — %s (%dx%d) | %d fps | %d.%d Mbps | %s | Audio: %s",
                  pin, devW[0] ? devW : L"Android", g_session.width, g_session.height,
                  g_lastFps, mbpsWhole, mbpsTenths, codecStr, audioStr);
    } else if (g_session.width > 0 && g_session.height > 0) {
        wsprintfW(title, L"TigleScrcpy%s%s — %s (%dx%d)", pin, mute, devW[0] ? devW : L"Android", g_session.width, g_session.height);
    } else {
        wsprintfW(title, L"TigleScrcpy%s%s — %s", pin, mute, devW[0] ? devW : L"Connecting...");
    }
    SetWindowTextW(hwnd, title);
}

void DockToolbar(HWND mainHwnd) {
    if (!g_hwndToolbar) return;
    if (!g_toolbarVisible || g_fullscreen || IsIconic(mainHwnd)) {
        ShowWindow(g_hwndToolbar, SW_HIDE);
        return;
    }
    RECT wrc = {};
    GetWindowRect(mainHwnd, &wrc);
    RECT trc = {};
    GetWindowRect(g_hwndToolbar, &trc);
    int tw = trc.right - trc.left;
    int x = wrc.right + 6;
    int y = wrc.top;

    MONITORINFO mi = { sizeof(mi) };
    if (GetMonitorInfoW(MonitorFromWindow(mainHwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
        if (x + tw > mi.rcWork.right) {
            x = wrc.left - tw - 6;
        }
        if (x < mi.rcWork.left) x = mi.rcWork.left;
    }
    SetWindowPos(g_hwndToolbar, g_alwaysOnTop ? HWND_TOPMOST : HWND_TOP,
                 x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void SendAndroidKeyTap(int keycode) {
    if (!g_cfg.control) return;
    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionDown, keycode, 0, 0);
    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionUp, keycode, 0, 0);
}

void HandleAppCommand(HWND hwnd, int cmdId) {
    switch (cmdId) {
        case IDM_BACK:       SendAndroidKeyTap(TigleScrcpy::kKeyBack); break;
        case IDM_HOME:       SendAndroidKeyTap(TigleScrcpy::kKeyHome); break;
        case IDM_APPS:       SendAndroidKeyTap(TigleScrcpy::kKeyAppSwitch); break;
        case IDM_VOL_UP:     SendAndroidKeyTap(TigleScrcpy::kKeyVolumeUp); break;
        case IDM_VOL_DOWN:   SendAndroidKeyTap(TigleScrcpy::kKeyVolumeDown); break;
        case IDM_POWER:      SendAndroidKeyTap(TigleScrcpy::kKeyPower); break;
        case IDM_ROTATE:     if (g_cfg.control) TigleScrcpy::SendCtrlSimple(&g_session, TigleScrcpy::kCtrlRotateDevice); break;
        case IDM_NOTIF:      if (g_cfg.control) TigleScrcpy::SendCtrlSimple(&g_session, TigleScrcpy::kCtrlExpandNotif); break;
        case IDM_SCREEN_OFF: if (g_cfg.control) TigleScrcpy::SendCtrlSetDisplayPower(&g_session, false); break;
        case IDM_SCREEN_ON:  if (g_cfg.control) TigleScrcpy::SendCtrlSetDisplayPower(&g_session, true); break;
        case IDM_MUTE: {
            LONG prev = InterlockedCompareExchange(&g_audioMuted, 0, 0);
            InterlockedExchange(&g_audioMuted, prev ? 0 : 1);
            UpdateWindowTitle(hwnd);
            if (g_hwndToolbar) InvalidateRect(g_hwndToolbar, nullptr, FALSE);
            break;
        }
        case IDM_PIN: {
            g_alwaysOnTop = !g_alwaysOnTop;
            SetWindowPos(hwnd, g_alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
                         0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            UpdateWindowTitle(hwnd);
            DockToolbar(hwnd);
            if (g_hwndToolbar) InvalidateRect(g_hwndToolbar, nullptr, FALSE);
            break;
        }
        case IDM_FULLSCREEN: {
            ToggleFullscreen(hwnd);
            DockToolbar(hwnd);
            break;
        }
        case IDM_HUD: {
            LONG prev = InterlockedCompareExchange(&g_hudEnabled, 0, 0);
            InterlockedExchange(&g_hudEnabled, prev ? 0 : 1);
            UpdateWindowTitle(hwnd);
            break;
        }
        case IDM_TOOLBAR: {
            g_toolbarVisible = !g_toolbarVisible;
            DockToolbar(hwnd);
            break;
        }
        case IDM_EXIT:
            DestroyWindow(hwnd);
            break;
    }
}

void ShowTrayMenu(HWND hwnd) {
    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) return;

    AppendMenuW(hMenu, MF_STRING | (g_toolbarVisible ? MF_CHECKED : 0), IDM_TOOLBAR, L"Floating Toolbar\tAlt+G");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, IDM_BACK, L"Back\tAlt+B");
    AppendMenuW(hMenu, MF_STRING, IDM_HOME, L"Home\tAlt+H");
    AppendMenuW(hMenu, MF_STRING, IDM_APPS, L"Recents\tAlt+S");
    AppendMenuW(hMenu, MF_STRING, IDM_ROTATE, L"Rotate\tAlt+R");
    AppendMenuW(hMenu, MF_STRING, IDM_NOTIF, L"Notifications\tAlt+N");
    AppendMenuW(hMenu, MF_STRING, IDM_POWER, L"Power\tAlt+P");
    AppendMenuW(hMenu, MF_STRING, IDM_SCREEN_OFF, L"Screen Off\tAlt+O");
    AppendMenuW(hMenu, MF_STRING, IDM_SCREEN_ON, L"Screen On\tAlt+Shift+O");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, IDM_VOL_UP, L"Volume +\tAlt+Up");
    AppendMenuW(hMenu, MF_STRING, IDM_VOL_DOWN, L"Volume -\tAlt+Down");
    AppendMenuW(hMenu, MF_STRING | (InterlockedCompareExchange(&g_audioMuted, 0, 0) ? MF_CHECKED : 0), IDM_MUTE, L"Mute PC Audio\tAlt+M");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING | (g_alwaysOnTop ? MF_CHECKED : 0), IDM_PIN, L"Always on Top\tAlt+T");
    AppendMenuW(hMenu, MF_STRING | (g_fullscreen ? MF_CHECKED : 0), IDM_FULLSCREEN, L"Fullscreen\tAlt+F");
    AppendMenuW(hMenu, MF_STRING | (InterlockedCompareExchange(&g_hudEnabled, 0, 0) ? MF_CHECKED : 0), IDM_HUD, L"FPS / Bitrate HUD\tAlt+I");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, IDM_EXIT, L"Exit");

    POINT pt = {};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(hMenu, TPM_RIGHTALIGN | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(hMenu);
}

struct ToolbarBtnDef {
    int cmdId;
    const wchar_t* label;
};

const ToolbarBtnDef kToolbarBtns[] = {
    { IDM_BACK,       L"Back" },
    { IDM_HOME,       L"Home" },
    { IDM_APPS,       L"Apps" },
    { IDM_VOL_UP,     L"Vol +" },
    { IDM_VOL_DOWN,   L"Vol -" },
    { IDM_MUTE,       L"Mute" },
    { IDM_ROTATE,     L"Rotate" },
    { IDM_SCREEN_OFF, L"Off" },
    { IDM_PIN,        L"Pin" },
};

LRESULT CALLBACK ToolbarWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            HINSTANCE hInst = reinterpret_cast<CREATESTRUCTW*>(lParam)->hInstance;
            g_hToolbarBg = CreateSolidBrush(RGB(28, 28, 28));
            g_hToolbarFont = CreateFontW(-12, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            int y = 6;
            for (const auto& b : kToolbarBtns) {
                HWND hBtn = CreateWindowExW(0, L"BUTTON", b.label,
                                            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                            6, y, 56, 26, hwnd,
                                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(b.cmdId)), hInst, nullptr);
                SendMessageW(hBtn, WM_SETFONT, reinterpret_cast<WPARAM>(g_hToolbarFont), TRUE);
                y += 30;
            }
            return 0;
        }
        case WM_ERASEBKGND: {
            RECT rc = {};
            GetClientRect(hwnd, &rc);
            FillRect(reinterpret_cast<HDC>(wParam), &rc, g_hToolbarBg);
            return 1;
        }
        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            if (!dis) break;
            bool active = (dis->itemState & ODS_SELECTED) != 0;
            bool toggled = (dis->CtlID == IDM_PIN && g_alwaysOnTop) ||
                           (dis->CtlID == IDM_MUTE && InterlockedCompareExchange(&g_audioMuted, 0, 0) != 0);
            COLORREF bgCol = active ? RGB(70, 70, 70) : (toggled ? RGB(0, 120, 212) : RGB(44, 44, 44));
            HBRUSH br = CreateSolidBrush(bgCol);
            FillRect(dis->hDC, &dis->rcItem, br);
            DeleteObject(br);

            HPEN pen = CreatePen(PS_SOLID, 1, RGB(64, 64, 64));
            HGDIOBJ oldPen = SelectObject(dis->hDC, pen);
            HGDIOBJ oldBr = SelectObject(dis->hDC, GetStockObject(NULL_BRUSH));
            Rectangle(dis->hDC, dis->rcItem.left, dis->rcItem.top, dis->rcItem.right, dis->rcItem.bottom);
            SelectObject(dis->hDC, oldBr);
            SelectObject(dis->hDC, oldPen);
            DeleteObject(pen);

            wchar_t text[32] = {};
            GetWindowTextW(dis->hwndItem, text, 32);
            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, RGB(240, 240, 240));
            DrawTextW(dis->hDC, text, -1, &dis->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            return TRUE;
        }
        case WM_COMMAND: {
            if (g_hwndMain) {
                SendMessageW(g_hwndMain, WM_COMMAND, wParam, lParam);
            }
            return 0;
        }
        case WM_DESTROY:
            if (g_hToolbarFont) { DeleteObject(g_hToolbarFont); g_hToolbarFont = nullptr; }
            if (g_hToolbarBg) { DeleteObject(g_hToolbarBg); g_hToolbarBg = nullptr; }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            if (IsSystemDarkMode()) {
                BOOL dark = TRUE;
                DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
            }
            DragAcceptFiles(hwnd, TRUE);
            SetTimer(hwnd, 1, 1000, nullptr);
            UpdateWindowTitle(hwnd);

            g_nid.cbSize = sizeof(g_nid);
            g_nid.hWnd = hwnd;
            g_nid.uID = 1;
            g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
            g_nid.uCallbackMessage = WM_APP_TRAYICON;
            g_nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
            TigleScrcpy::StrCopy(g_nid.szTip, _countof(g_nid.szTip), L"TigleScrcpy — Android Mirror");
            g_trayAdded = (Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE);

            HINSTANCE hInst = reinterpret_cast<CREATESTRUCTW*>(lParam)->hInstance;
            int tbH = 6 + static_cast<int>(_countof(kToolbarBtns)) * 30 + 2;
            g_hwndToolbar = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, TOOLBAR_CLASS, nullptr,
                                            WS_POPUP | WS_BORDER,
                                            0, 0, 70, tbH, hwnd, nullptr, hInst, nullptr);
            return 0;
        }
        case WM_MOVE: {
            DockToolbar(hwnd);
            return 0;
        }
        case WM_COMMAND: {
            HandleAppCommand(hwnd, LOWORD(wParam));
            return 0;
        }
        case WM_APP_TRAYICON: {
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                ShowTrayMenu(hwnd);
            } else if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
                ShowWindow(hwnd, SW_RESTORE);
                SetForegroundWindow(hwnd);
            }
            return 0;
        }
        case WM_TIMER: {
            if (wParam == 1) {
                g_lastFps = static_cast<int>(InterlockedExchange(&g_hudFrames, 0));
                LONG bytes = InterlockedExchange(&g_hudBytes, 0);
                g_lastKbps = static_cast<int>((static_cast<long long>(bytes) * 8) / 1000);
                if (InterlockedCompareExchange(&g_hudEnabled, 0, 0) != 0) {
                    UpdateWindowTitle(hwnd);
                }
            }
            return 0;
        }
        case WM_SIZING: {
            if (g_fullscreen) break;
            int dw = 0, dh = 0;
            TigleScrcpy::GetVideoDimensions(g_decoder, &dw, &dh);
            if (dw <= 0 || dh <= 0) break;

            auto* rc = reinterpret_cast<RECT*>(lParam);
            RECT border = { 0, 0, 0, 0 };
            DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
            DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
            AdjustWindowRectEx(&border, style, FALSE, exStyle);
            int padW = border.right - border.left;
            int padH = border.bottom - border.top;

            int clientW = (rc->right - rc->left) - padW;
            int clientH = (rc->bottom - rc->top) - padH;
            if (clientW < 180) clientW = 180;
            if (clientH < 180) clientH = 180;

            if (wParam == WMSZ_LEFT || wParam == WMSZ_RIGHT) {
                int targetH = static_cast<int>((static_cast<long long>(clientW) * dh) / dw);
                rc->bottom = rc->top + targetH + padH;
            } else {
                int targetW = static_cast<int>((static_cast<long long>(clientH) * dw) / dh);
                if (wParam == WMSZ_TOPLEFT || wParam == WMSZ_BOTTOMLEFT) {
                    rc->left = rc->right - (targetW + padW);
                } else {
                    rc->right = rc->left + targetW + padW;
                }
            }
            return TRUE;
        }
        case WM_SIZE: {
            if (g_decoder) {
                TigleScrcpy::ResizeVideoRenderer(g_decoder, LOWORD(lParam), HIWORD(lParam));
            }
            DockToolbar(hwnd);
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            if (g_decoder) {
                TigleScrcpy::PresentLastFrame(g_decoder);
            }
            return 0;
        }
        case WM_APP_VIDEO_META: {
            int vw = static_cast<int>(wParam);
            int vh = static_cast<int>(lParam);
            if (vw > 0 && vh > 0 && !IsZoomed(hwnd) && !g_fullscreen) {
                RECT crc = {};
                GetClientRect(hwnd, &crc);
                int curH = crc.bottom - crc.top;
                if (curH < 200) curH = 880;
                int newW = static_cast<int>((static_cast<long long>(curH) * vw) / vh);
                int newH = curH;

                HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi = { sizeof(mi) };
                if (GetMonitorInfoW(hMon, &mi)) {
                    int maxW = (mi.rcWork.right - mi.rcWork.left) - 40;
                    int maxH = (mi.rcWork.bottom - mi.rcWork.top) - 60;
                    if (newH > maxH) {
                        newH = maxH;
                        newW = static_cast<int>((static_cast<long long>(newH) * vw) / vh);
                    }
                    if (newW > maxW) {
                        newW = maxW;
                        newH = static_cast<int>((static_cast<long long>(newW) * vh) / vw);
                    }
                }

                RECT wr = { 0, 0, newW, newH };
                DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
                AdjustWindowRectEx(&wr, style, FALSE, 0);
                SetWindowPos(hwnd, nullptr, 0, 0, wr.right - wr.left, wr.bottom - wr.top,
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            UpdateWindowTitle(hwnd);
            DockToolbar(hwnd);
            return 0;
        }
        case WM_APP_STATUS: {
            auto* s = reinterpret_cast<wchar_t*>(lParam);
            if (s) {
                UpdateWindowTitle(hwnd, s);
                HeapFree(GetProcessHeap(), 0, s);
            }
            return 0;
        }
        case WM_APP_DISCONNECTED: {
            DestroyWindow(hwnd);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            if (!g_cfg.control) return 0;
            SetCapture(hwnd);
            g_leftDown = true;
            g_pinchActive = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            int ax, ay, aw, ah;
            if (MapClientToAndroid(hwnd, static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)), &ax, &ay, &aw, &ah)) {
                unsigned long long p0 = g_pinchActive ? TigleScrcpy::kPointerFinger : TigleScrcpy::kPointerMouse;
                TigleScrcpy::SendCtrlTouch(&g_session, TigleScrcpy::kActionDown, TigleScrcpy::kBtnPrimary, TigleScrcpy::kBtnPrimary, ax, ay, aw, ah, 1.0f, p0);
                if (g_pinchActive) {
                    TigleScrcpy::SendCtrlTouch(&g_session, TigleScrcpy::kActionDown, 0, TigleScrcpy::kBtnPrimary, aw - 1 - ax, ah - 1 - ay, aw, ah, 1.0f, TigleScrcpy::kPointerVirtualFinger);
                }
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!g_cfg.control || !g_leftDown) return 0;
            int ax, ay, aw, ah;
            if (MapClientToAndroid(hwnd, static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)), &ax, &ay, &aw, &ah)) {
                unsigned long long p0 = g_pinchActive ? TigleScrcpy::kPointerFinger : TigleScrcpy::kPointerMouse;
                TigleScrcpy::SendCtrlTouch(&g_session, TigleScrcpy::kActionMove, 0, TigleScrcpy::kBtnPrimary, ax, ay, aw, ah, 1.0f, p0);
                if (g_pinchActive) {
                    TigleScrcpy::SendCtrlTouch(&g_session, TigleScrcpy::kActionMove, 0, TigleScrcpy::kBtnPrimary, aw - 1 - ax, ah - 1 - ay, aw, ah, 1.0f, TigleScrcpy::kPointerVirtualFinger);
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (!g_cfg.control || !g_leftDown) return 0;
            bool wasPinch = g_pinchActive;
            g_leftDown = false;
            g_pinchActive = false;
            ReleaseCapture();
            int ax, ay, aw, ah;
            if (MapClientToAndroid(hwnd, static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)), &ax, &ay, &aw, &ah)) {
                unsigned long long p0 = wasPinch ? TigleScrcpy::kPointerFinger : TigleScrcpy::kPointerMouse;
                TigleScrcpy::SendCtrlTouch(&g_session, TigleScrcpy::kActionUp, TigleScrcpy::kBtnPrimary, 0, ax, ay, aw, ah, 0.0f, p0);
                if (wasPinch) {
                    TigleScrcpy::SendCtrlTouch(&g_session, TigleScrcpy::kActionUp, 0, 0, aw - 1 - ax, ah - 1 - ay, aw, ah, 0.0f, TigleScrcpy::kPointerVirtualFinger);
                }
            }
            return 0;
        }
        case WM_RBUTTONDOWN: {
            if (!g_cfg.control) return 0;
            TigleScrcpy::SendCtrlBackOrScreenOn(&g_session, TigleScrcpy::kActionDown);
            return 0;
        }
        case WM_RBUTTONUP: {
            if (!g_cfg.control) return 0;
            TigleScrcpy::SendCtrlBackOrScreenOn(&g_session, TigleScrcpy::kActionUp);
            return 0;
        }
        case WM_MBUTTONDOWN: {
            if (!g_cfg.control) return 0;
            TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionDown, TigleScrcpy::kKeyHome, 0, 0);
            TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionUp, TigleScrcpy::kKeyHome, 0, 0);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (!g_cfg.control) return 0;
            POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
            ScreenToClient(hwnd, &pt);
            int ax, ay, aw, ah;
            if (MapClientToAndroid(hwnd, pt.x, pt.y, &ax, &ay, &aw, &ah)) {
                float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / 120.0f;
                TigleScrcpy::SendCtrlScroll(&g_session, ax, ay, aw, ah, 0.0f, delta, 0);
            }
            return 0;
        }
        case WM_SYSKEYDOWN:
        case WM_KEYDOWN: {
            bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
            bool isRepeat = (lParam & (1 << 30)) != 0;
            if (alt && !isRepeat) {
                if (wParam == 'T') { HandleAppCommand(hwnd, IDM_PIN); return 0; }
                if (wParam == 'F' || wParam == VK_RETURN) { HandleAppCommand(hwnd, IDM_FULLSCREEN); return 0; }
                if (wParam == 'M') { HandleAppCommand(hwnd, IDM_MUTE); return 0; }
                if (wParam == 'I') { HandleAppCommand(hwnd, IDM_HUD); return 0; }
                if (wParam == 'G') { HandleAppCommand(hwnd, IDM_TOOLBAR); return 0; }
            }
            if (!g_cfg.control) return 0;
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (alt) {
                if (wParam == 'H') { HandleAppCommand(hwnd, IDM_HOME); return 0; }
                if (wParam == 'B') { HandleAppCommand(hwnd, IDM_BACK); return 0; }
                if (wParam == 'S') { HandleAppCommand(hwnd, IDM_APPS); return 0; }
                if (wParam == 'P') { HandleAppCommand(hwnd, IDM_POWER); return 0; }
                if (wParam == VK_UP) { HandleAppCommand(hwnd, IDM_VOL_UP); return 0; }
                if (wParam == VK_DOWN) { HandleAppCommand(hwnd, IDM_VOL_DOWN); return 0; }
                if (wParam == 'O') { HandleAppCommand(hwnd, shift ? IDM_SCREEN_ON : IDM_SCREEN_OFF); return 0; }
                if (wParam == 'N') { HandleAppCommand(hwnd, IDM_NOTIF); return 0; }
                if (wParam == 'R') { HandleAppCommand(hwnd, IDM_ROTATE); return 0; }
            }
            if (ctrl && wParam == 'V') {
                SendClipboardPaste();
                return 0;
            }
            int ak = MapVkToAndroidKey(wParam);
            if (ak != 0) {
                TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionDown, ak, 0, 0);
                return 0;
            }
            break;
        }
        case WM_SYSKEYUP:
        case WM_KEYUP: {
            if (!g_cfg.control) return 0;
            int ak = MapVkToAndroidKey(wParam);
            if (ak != 0) {
                TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionUp, ak, 0, 0);
                return 0;
            }
            break;
        }
        case WM_SYSCHAR: {
            if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
                return 0; // Suppress system beep on Alt+Key shortcuts
            }
            break;
        }
        case WM_CHAR: {
            if (!g_cfg.control) return 0;
            wchar_t ch = static_cast<wchar_t>(wParam);
            if (ch >= 32 && ch != 127) {
                wchar_t ws[2] = { ch, L'\0' };
                char u8[8] = {};
                if (TigleScrcpy::WideToUtf8(ws, u8, sizeof(u8)) > 0) {
                    TigleScrcpy::SendCtrlText(&g_session, u8);
                }
            }
            return 0;
        }
        case WM_DROPFILES: {
            HDROP hDrop = reinterpret_cast<HDROP>(wParam);
            UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                auto* task = static_cast<DropTask*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DropTask)));
                if (task && DragQueryFileW(hDrop, i, task->path, MAX_PATH)) {
                    UpdateWindowTitle(hwnd, L"Transferring file...");
                    HANDLE hTh = CreateThread(nullptr, 0, DropInstallThreadProc, task, 0, nullptr);
                    if (hTh) CloseHandle(hTh);
                    else HeapFree(GetProcessHeap(), 0, task);
                } else if (task) {
                    HeapFree(GetProcessHeap(), 0, task);
                }
            }
            DragFinish(hDrop);
            return 0;
        }
        case WM_DESTROY:
            KillTimer(hwnd, 1);
            if (g_trayAdded) {
                Shell_NotifyIconW(NIM_DELETE, &g_nid);
                g_trayAdded = false;
            }
            if (g_hwndToolbar) {
                DestroyWindow(g_hwndToolbar);
                g_hwndToolbar = nullptr;
            }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool ParseCli(int argc, wchar_t** argv) {
    for (int i = 1; i < argc; ++i) {
        if ((TigleScrcpy::StrEqI(argv[i], L"-s") || TigleScrcpy::StrEqI(argv[i], L"--serial")) && i + 1 < argc) {
            TigleScrcpy::StrCopy(g_cfg.serial, 128, argv[++i]);
        } else if ((TigleScrcpy::StrEqI(argv[i], L"-m") || TigleScrcpy::StrEqI(argv[i], L"--max-size")) && i + 1 < argc) {
            bool ok = false;
            int v = TigleScrcpy::ParseInt(argv[++i], &ok);
            if (ok && v > 0) g_cfg.maxSize = v;
        } else if ((TigleScrcpy::StrEqI(argv[i], L"-b") || TigleScrcpy::StrEqI(argv[i], L"--bit-rate")) && i + 1 < argc) {
            bool ok = false;
            unsigned int b = TigleScrcpy::ParseBitrate(argv[++i], &ok);
            if (ok) { g_cfg.bitRate = b; g_cfg.bitRateSet = true; }
        } else if (TigleScrcpy::StrEqI(argv[i], L"--codec") && i + 1 < argc) {
            const wchar_t* c = argv[++i];
            if (TigleScrcpy::StrEqI(c, L"h264")) g_cfg.codecMode = 1;
            else if (TigleScrcpy::StrEqI(c, L"h265") || TigleScrcpy::StrEqI(c, L"hevc")) g_cfg.codecMode = 2;
        } else if (TigleScrcpy::StrEqI(argv[i], L"--max-fps") && i + 1 < argc) {
            bool ok = false;
            int f = TigleScrcpy::ParseInt(argv[++i], &ok);
            if (ok && f > 0) g_cfg.maxFps = f;
        } else if (TigleScrcpy::StrEqI(argv[i], L"-S") || TigleScrcpy::StrEqI(argv[i], L"--turn-screen-off")) {
            g_cfg.turnScreenOff = true;
        } else if (TigleScrcpy::StrEqI(argv[i], L"-t") || TigleScrcpy::StrEqI(argv[i], L"--stay-awake")) {
            g_cfg.stayAwake = true;
        } else if (TigleScrcpy::StrEqI(argv[i], L"--no-control")) {
            g_cfg.control = false;
        } else if (TigleScrcpy::StrEqI(argv[i], L"--no-audio")) {
            g_cfg.audio = false;
        } else if ((TigleScrcpy::StrEqI(argv[i], L"-r") || TigleScrcpy::StrEqI(argv[i], L"--record")) && i + 1 < argc) {
            TigleScrcpy::StrCopy(g_cfg.recordPath, MAX_PATH, argv[++i]);
        } else if (TigleScrcpy::StrEqI(argv[i], L"--tcpip")) {
            g_cfg.useTcpIp = true;
            if (i + 1 < argc && argv[i + 1][0] != L'-') {
                TigleScrcpy::StrCopy(g_cfg.tcpipTarget, 128, argv[++i]);
            }
        } else if (TigleScrcpy::StrEqI(argv[i], L"-h") || TigleScrcpy::StrEqI(argv[i], L"--help") || TigleScrcpy::StrEqI(argv[i], L"/?")) {
            WriteStdout(L"TigleScrcpy — Lightweight Win32 Android Mirror\r\n"
                        L"Usage: TigleScrcpy.exe [-s serial] [-m max_size] [-b 4M] [--max-fps 60] [--codec h265|h264]\r\n"
                        L"                       [-S] [-t] [--tcpip [ip[:port]]] [-r out.h264] [--no-control] [--no-audio]\r\n"
                        L"Shortcuts: Alt+H Home | Alt+B/RightClick Back | Alt+S Apps | Alt+P Power | Alt+O Screen Off | Alt+T Pin | Alt+F Fullscreen | Alt+M Mute | Alt+I HUD | Alt+G Toolbar | Ctrl+Drag Pinch | Ctrl+V Paste\r\n");
            return false;
        }
    }
    return true;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        bool cont = ParseCli(argc, argv);
        LocalFree(argv);
        if (!cont) return 0;
    }

    if (!TigleScrcpy::FindAdbPath(g_adbPath, MAX_PATH)) {
        ShowError(L"adb.exe not found in PATH or beside TigleScrcpy.exe.");
        return 1;
    }
    if (!TigleScrcpy::FindServerPath(g_serverPath, MAX_PATH)) {
        ShowError(L"scrcpy-server not found beside TigleScrcpy.exe.");
        return 1;
    }

    if (g_cfg.useTcpIp && g_cfg.tcpipTarget[0] != L'\0') {
        if (!TigleScrcpy::ConnectTcpIp(g_adbPath, nullptr, g_cfg.tcpipTarget, g_cfg.serial, 128)) {
            ShowError(L"Failed to connect via ADB TCP/IP.");
            return 1;
        }
    }

    if (g_cfg.serial[0] == L'\0') {
        TigleScrcpy::AdbDevice devs[TigleScrcpy::kMaxAdbDevices];
        int n = TigleScrcpy::ListAdbDevices(g_adbPath, devs, TigleScrcpy::kMaxAdbDevices);
        if (n <= 0) {
            ShowError(L"No Android devices found via ADB.\nEnable USB debugging or pass --tcpip <ip>.");
            return 1;
        }
        int pick = 0;
        if (n > 1) {
            pick = ShowDevicePicker(hInstance, devs, n);
            if (pick < 0 || pick >= n) return 0;
        }
        TigleScrcpy::StrCopy(g_cfg.serial, 128, devs[pick].serial);
    }

    if (g_cfg.useTcpIp && g_cfg.tcpipTarget[0] == L'\0') {
        wchar_t wifiSerial[128] = {};
        if (TigleScrcpy::ConnectTcpIp(g_adbPath, g_cfg.serial, nullptr, wifiSerial, 128)) {
            TigleScrcpy::StrCopy(g_cfg.serial, 128, wifiSerial);
        }
    }

    if (!TigleScrcpy::InitWinsock()) {
        ShowError(L"Winsock initialization failed.");
        return 1;
    }

    bool wantHevc = (g_cfg.codecMode != 1) && TigleScrcpy::IsHevcDecoderAvailable();
    if (wantHevc && !g_cfg.bitRateSet) {
        g_cfg.bitRate = 4000000; // H.265 default: 4 Mbps
    }

    TigleScrcpy::LaunchServerOpts srvOpts;
    srvOpts.scid = GetTickCount() & 0x7FFFFFFFu;
    srvOpts.localPort = 27183;
    srvOpts.maxSize = g_cfg.maxSize;
    srvOpts.bitRate = g_cfg.bitRate;
    srvOpts.maxFps = g_cfg.maxFps;
    srvOpts.turnScreenOff = g_cfg.turnScreenOff;
    srvOpts.stayAwake = g_cfg.stayAwake;
    srvOpts.control = g_cfg.control;
    srvOpts.audio = g_cfg.audio;
    srvOpts.useHevc = wantHevc;

    if (!TigleScrcpy::StartListenSocket(&g_session, srvOpts.localPort)) {
        TigleScrcpy::CleanupWinsock();
        ShowError(L"Failed to open local listen socket on port 27183.");
        return 1;
    }

    if (!TigleScrcpy::StartScrcpyServer(g_adbPath, g_cfg.serial, g_serverPath, srvOpts, &g_serverProc)) {
        TigleScrcpy::CloseSessionSockets(&g_session);
        TigleScrcpy::CleanupWinsock();
        ShowError(L"Failed to push/start scrcpy-server on device.");
        return 1;
    }

    if (!TigleScrcpy::AcceptClientSockets(&g_session, g_cfg.audio, g_cfg.control, 8000)) {
        TigleScrcpy::StopScrcpyServer(g_adbPath, g_cfg.serial, srvOpts.scid, g_serverProc);
        TigleScrcpy::CloseSessionSockets(&g_session);
        TigleScrcpy::CleanupWinsock();
        ShowError(L"Timed out waiting for scrcpy-server video stream.");
        return 1;
    }

    if (g_cfg.recordPath[0] != L'\0') {
        g_recordFile = CreateFileW(g_cfg.recordPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }

    WNDCLASSEXW twc = { sizeof(twc) };
    twc.lpfnWndProc = ToolbarWndProc;
    twc.hInstance = hInstance;
    twc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    twc.lpszClassName = TOOLBAR_CLASS;
    RegisterClassExW(&twc);

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = MAIN_CLASS;
    RegisterClassExW(&wc);

    RECT wr = { 0, 0, 440, 880 };
    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    g_hwndMain = CreateWindowExW(0, MAIN_CLASS, L"TigleScrcpy", style,
                                 CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
                                 nullptr, nullptr, hInstance, nullptr);
    if (!g_hwndMain) {
        TigleScrcpy::StopScrcpyServer(g_adbPath, g_cfg.serial, srvOpts.scid, g_serverProc);
        TigleScrcpy::CloseSessionSockets(&g_session);
        TigleScrcpy::CleanupWinsock();
        return 1;
    }

    g_decoder = TigleScrcpy::CreateVideoDecoder(g_hwndMain, 1080, 1920, (g_session.codecId == 0x68323635u));
    InterlockedExchange(&g_session.running, 1);

    HANDLE hVidThread = CreateThread(nullptr, 0, VideoThreadProc, nullptr, 0, nullptr);
    HANDLE hAudioThread = (g_session.audioSock != INVALID_SOCKET) ? CreateThread(nullptr, 0, AudioThreadProc, nullptr, 0, nullptr) : nullptr;
    HANDLE hCtrlThread = g_cfg.control ? CreateThread(nullptr, 0, ControlRecvThreadProc, nullptr, 0, nullptr) : nullptr;

    ShowWindow(g_hwndMain, nCmdShow);
    UpdateWindow(g_hwndMain);
    DockToolbar(g_hwndMain);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    InterlockedExchange(&g_session.running, 0);
    TigleScrcpy::CloseSessionSockets(&g_session);
    if (hVidThread) { WaitForSingleObject(hVidThread, 2000); CloseHandle(hVidThread); }
    if (hAudioThread) { WaitForSingleObject(hAudioThread, 1000); CloseHandle(hAudioThread); }
    if (hCtrlThread) { WaitForSingleObject(hCtrlThread, 1000); CloseHandle(hCtrlThread); }
    if (g_recordFile != INVALID_HANDLE_VALUE) { CloseHandle(g_recordFile); g_recordFile = INVALID_HANDLE_VALUE; }
    TigleScrcpy::StopScrcpyServer(g_adbPath, g_cfg.serial, srvOpts.scid, g_serverProc);
    TigleScrcpy::DestroyVideoDecoder(g_decoder);
    TigleScrcpy::CleanupWinsock();
    return 0;
}

extern "C" void WINAPI wWinMainCRTStartup() {
    int exitCode = wWinMain(GetModuleHandleW(nullptr), nullptr, nullptr, SW_SHOWDEFAULT);
    ExitProcess(static_cast<UINT>(exitCode));
}
