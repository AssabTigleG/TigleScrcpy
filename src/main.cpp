#include <winsock2.h>
#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <mmsystem.h>
#include <shellapi.h>

#include "adb.hpp"
#include "decoder.hpp"
#include "protocol.hpp"
#include "resource.h"
#include "strutil.hpp"
#include "watch.hpp"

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

constexpr wchar_t MAIN_CLASS[]      = L"TigleScrcpyWindowClass";
constexpr wchar_t VIDEO_CLASS[]     = L"TigleScrcpyVideoClass";
constexpr wchar_t PICKER_CLASS[]    = L"TigleScrcpyPickerClass";
constexpr wchar_t SHORTCUTS_CLASS[] = L"TigleScrcpyShortcutsClass";

constexpr UINT WM_APP_VIDEO_META   = WM_APP + 1;
constexpr UINT WM_APP_DISCONNECTED = WM_APP + 2;
constexpr UINT WM_APP_STATUS       = WM_APP + 3;

constexpr int kToolbarW = 36;

enum ToolbarBtnId {
    IDC_BTN_POWER     = 301,
    IDC_BTN_SCREENOFF = 302,
    IDC_BTN_VOLUP     = 303,
    IDC_BTN_VOLDOWN   = 304,
    IDC_BTN_MUTE      = 305,
    IDC_BTN_ROTATE    = 306,
    IDC_BTN_NOTIF     = 307,
    IDC_BTN_SHOT      = 308,
    IDC_BTN_PIN       = 309,
    IDC_BTN_HUD       = 310,
    IDC_BTN_FULL      = 311,
    IDC_BTN_HELP      = 312,
    IDC_BTN_BACK      = 313,
    IDC_BTN_HOME      = 314,
    IDC_BTN_APPS      = 315,
};

struct ToolbarBtnDef {
    int id;
    const wchar_t* glyph;
    const wchar_t* tip;
    bool bottom;
};

constexpr ToolbarBtnDef kToolbarBtns[] = {
    { IDC_BTN_POWER,     L"\uE7E8", L"Power (Alt+P)",                false },
    { IDC_BTN_SCREENOFF, L"\uE708", L"Screen Off/On (Alt+O)",        false },
    { IDC_BTN_VOLUP,     L"\uE767", L"Volume Up (Alt+Up)",           false },
    { IDC_BTN_VOLDOWN,   L"\uE992", L"Volume Down (Alt+Down)",       false },
    { IDC_BTN_MUTE,      L"\uE74F", L"Mute PC Audio (Alt+M)",        false },
    { IDC_BTN_ROTATE,    L"\uE7AD", L"Rotate Device (Alt+R)",        false },
    { IDC_BTN_NOTIF,     L"\uEA8F", L"Notifications (Alt+N)",        false },
    { IDC_BTN_SHOT,      L"\uE722", L"Screenshot to Clipboard (Alt+C)", false },
    { IDC_BTN_PIN,       L"\uE718", L"Always on Top (Alt+T)",        false },
    { IDC_BTN_HUD,       L"\uE946", L"FPS / Bitrate HUD (Alt+I)",       false },
    { IDC_BTN_FULL,      L"\uE740", L"Fullscreen (Alt+F)",              false },
    { IDC_BTN_HELP,      L"\uE897", L"Shortcuts (F1)",                  false },
    { IDC_BTN_BACK,      L"\uE72B", L"Back (Alt+B)",                    true  },
    { IDC_BTN_HOME,      L"\uE80F", L"Home (Alt+H)",                 true  },
    { IDC_BTN_APPS,      L"\uE71D", L"Recents (Alt+S)",              true  },
};
constexpr int kNumToolbarBtns = static_cast<int>(sizeof(kToolbarBtns) / sizeof(kToolbarBtns[0]));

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
    bool watchMode = false;
    bool useNewDisplay = false;
    int codecMode = 0; // 0 = auto (prefer h265), 1 = h264, 2 = h265
    wchar_t newDisplay[64] = {};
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
HWND g_hwndVideo = nullptr;
HWND g_hwndTips = nullptr;
HWND g_hwndShortcuts = nullptr;
HWND g_tbBtns[kNumToolbarBtns] = {};
HFONT g_hIconFont = nullptr;
HBRUSH g_hToolbarBrush = nullptr;
bool g_leftDown = false;
bool g_pinchActive = false;
int g_pinchAnchorX = 0;
int g_pinchAnchorY = 0;
bool g_alwaysOnTop = false;
bool g_fullscreen = false;
bool g_showToolbar = true;
bool g_screenOff = false;
volatile LONG g_audioMuted = 0;
volatile LONG g_hudEnabled = 0;
volatile LONG g_hudFrames = 0;
volatile LONG g_hudBytes = 0;
int g_lastFps = 0;
int g_lastKbps = 0;
DWORD g_prevStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
WINDOWPLACEMENT g_prevPlacement = { sizeof(WINDOWPLACEMENT) };
unsigned long long g_clipSeq = 1;

int GetToolbarWidth() {
    return (g_showToolbar && !g_fullscreen) ? kToolbarW : 0;
}

void LayoutMainChildren(HWND hwnd) {
    RECT crc = {};
    GetClientRect(hwnd, &crc);
    int cw = crc.right - crc.left;
    int ch = crc.bottom - crc.top;
    int barW = GetToolbarWidth();
    int vidW = (cw > barW) ? (cw - barW) : cw;

    if (g_hwndVideo) {
        SetWindowPos(g_hwndVideo, nullptr, 0, 0, vidW, ch, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (g_decoder && vidW > 0 && ch > 0) {
        TigleScrcpy::ResizeVideoRenderer(g_decoder, vidW, ch);
    }

    int bx = vidW + 3;
    int bw = kToolbarW - 6;
    int bh = 28;
    int topY = 6;
    int bottomCount = 0;
    for (int i = 0; i < kNumToolbarBtns; ++i) {
        if (kToolbarBtns[i].bottom) ++bottomCount;
    }
    int botY = ch - 6 - (bottomCount * 30);

    for (int i = 0; i < kNumToolbarBtns; ++i) {
        if (!g_tbBtns[i]) continue;
        if (barW == 0) {
            ShowWindow(g_tbBtns[i], SW_HIDE);
            continue;
        }
        int y = kToolbarBtns[i].bottom ? botY : topY;
        if (kToolbarBtns[i].bottom) botY += 30;
        else topY += 30;
        SetWindowPos(g_tbBtns[i], nullptr, bx, y, bw, bh, SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(g_tbBtns[i], SW_SHOW);
    }
}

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
    LayoutMainChildren(hwnd);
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
        const wchar_t* codecStr = (g_session.codecId == 0x68323635u) ? L"H265" : L"H264";
        const wchar_t* audioStr = (g_session.audioSock == INVALID_SOCKET) ? L"NoAud" :
                                  (InterlockedCompareExchange(&g_audioMuted, 0, 0) != 0 ? L"Muted" : L"Aud");
        int mbpsWhole = g_lastKbps / 1000;
        int mbpsTenths = (g_lastKbps % 1000) / 100;
        wsprintfW(title, L"TigleScrcpy%s — %dfps %d.%dM %s %s",
                  pin, g_lastFps, mbpsWhole, mbpsTenths, codecStr, audioStr);
    } else if (g_session.width > 0 && g_session.height > 0) {
        wsprintfW(title, L"TigleScrcpy%s%s — %s (%dx%d)", pin, mute, devW[0] ? devW : L"Android", g_session.width, g_session.height);
    } else {
        wsprintfW(title, L"TigleScrcpy%s%s — %s", pin, mute, devW[0] ? devW : L"Connecting...");
    }
    SetWindowTextW(hwnd, title);
}

void InvalidateToolbar() {
    for (int i = 0; i < kNumToolbarBtns; ++i) {
        if (g_tbBtns[i]) InvalidateRect(g_tbBtns[i], nullptr, FALSE);
    }
}

void ToggleToolbar(HWND hwnd) {
    if (g_fullscreen) return;
    int oldBar = GetToolbarWidth();
    g_showToolbar = !g_showToolbar;
    int newBar = GetToolbarWidth();
    RECT wr = {};
    if (GetWindowRect(hwnd, &wr)) {
        SetWindowPos(hwnd, nullptr, 0, 0, (wr.right - wr.left) + (newBar - oldBar), wr.bottom - wr.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    LayoutMainChildren(hwnd);
}

bool IsToolbarBtnActive(int id) {
    switch (id) {
        case IDC_BTN_SCREENOFF: return g_screenOff;
        case IDC_BTN_MUTE:      return (InterlockedCompareExchange(&g_audioMuted, 0, 0) != 0);
        case IDC_BTN_PIN:       return g_alwaysOnTop;
        case IDC_BTN_HUD:       return (InterlockedCompareExchange(&g_hudEnabled, 0, 0) != 0);
        case IDC_BTN_FULL:      return g_fullscreen;
        case IDC_BTN_HELP:      return (g_hwndShortcuts != nullptr);
        default:                return false;
    }
}

struct ShortcutRow {
    const wchar_t* keys;
    const wchar_t* desc;
};

constexpr ShortcutRow kShortcutRows[] = {
    { L"Left Click / Drag",     L"Touch & Swipe" },
    { L"Ctrl + Wheel / Drag",   L"Pinch-to-Zoom (at Cursor)" },
    { L"Right / Middle Click",  L"Back / Home" },
    { L"Mouse Wheel",           L"Scroll" },
    { L"Alt + H / B / S",       L"Home / Back / Recents" },
    { L"Alt + P / O / Shift+O", L"Power / Screen Off / On" },
    { L"Alt + Up / Down / M",   L"Volume +/- / Mute PC Audio" },
    { L"Alt + R / N",           L"Rotate / Notifications" },
    { L"Alt + C",               L"Screenshot to Clipboard" },
    { L"Alt + T",               L"Always on Top (Pin)" },
    { L"Alt + F / Alt + Enter", L"Borderless Fullscreen" },
    { L"Alt + G",               L"Show / Hide Toolbar" },
    { L"Alt + I",               L"FPS / Bitrate / Codec HUD" },
    { L"Ctrl + V",              L"Paste PC Clipboard" },
    { L"Drag & Drop File",      L"Install .apk / Push to Download" },
    { L"F1",                    L"Toggle This Cheat Sheet" },
};
constexpr int kNumShortcutRows = static_cast<int>(sizeof(kShortcutRows) / sizeof(kShortcutRows[0]));

LRESULT CALLBACK ShortcutsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT crc = {};
            GetClientRect(hwnd, &crc);
            HBRUSH bg = CreateSolidBrush(RGB(28, 28, 28));
            FillRect(hdc, &crc, bg);
            DeleteObject(bg);

            HFONT hFont = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            HFONT hBold = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            SetBkMode(hdc, TRANSPARENT);

            int y = 12;
            for (int i = 0; i < kNumShortcutRows; ++i) {
                if (i % 2 == 1) {
                    RECT stripe = { 8, y - 1, crc.right - 8, y + 21 };
                    HBRUSH sb = CreateSolidBrush(RGB(36, 36, 36));
                    FillRect(hdc, &stripe, sb);
                    DeleteObject(sb);
                }
                RECT rKey = { 16, y, 184, y + 20 };
                RECT rDesc = { 188, y, crc.right - 12, y + 20 };
                HFONT oldF = hBold ? static_cast<HFONT>(SelectObject(hdc, hBold)) : nullptr;
                SetTextColor(hdc, RGB(125, 195, 255));
                DrawTextW(hdc, kShortcutRows[i].keys, -1, &rKey, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                if (hFont) SelectObject(hdc, hFont);
                SetTextColor(hdc, RGB(232, 232, 232));
                DrawTextW(hdc, kShortcutRows[i].desc, -1, &rDesc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                if (oldF) SelectObject(hdc, oldF);
                y += 22;
            }

            if (hFont) DeleteObject(hFont);
            if (hBold) DeleteObject(hBold);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE || wParam == VK_RETURN || wParam == VK_F1) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            g_hwndShortcuts = nullptr;
            InvalidateToolbar();
            if (g_hwndMain) SetFocus(g_hwndMain);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void ToggleShortcutsPopup(HWND owner) {
    if (g_hwndShortcuts) {
        DestroyWindow(g_hwndShortcuts);
        return;
    }

    static bool reg = false;
    if (!reg) {
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = ShortcutsWndProc;
        wc.hInstance = hInst;
        wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_TIGLESCRCPY));
        wc.hIconSm = wc.hIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        wc.lpszClassName = SHORTCUTS_CLASS;
        RegisterClassExW(&wc);
        reg = true;
    }

    int cw = 390;
    int ch = 24 + kNumShortcutRows * 22;
    RECT wr = { 0, 0, cw, ch };
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD exStyle = g_alwaysOnTop ? WS_EX_TOPMOST : 0;
    AdjustWindowRectEx(&wr, style, FALSE, exStyle);

    int ww = wr.right - wr.left;
    int wh = wr.bottom - wr.top;
    RECT orc = {};
    GetWindowRect(owner, &orc);
    int px = orc.left + ((orc.right - orc.left) - ww) / 2;
    int py = orc.top + ((orc.bottom - orc.top) - wh) / 2;
    MONITORINFO mi = { sizeof(mi) };
    if (GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi)) {
        if (px < mi.rcWork.left) px = mi.rcWork.left;
        if (py < mi.rcWork.top) py = mi.rcWork.top;
        if (px + ww > mi.rcWork.right) px = mi.rcWork.right - ww;
        if (py + wh > mi.rcWork.bottom) py = mi.rcWork.bottom - wh;
    }

    g_hwndShortcuts = CreateWindowExW(exStyle, SHORTCUTS_CLASS, L"TigleScrcpy — Shortcuts",
                                      style, px, py, ww, wh, owner, nullptr,
                                      GetModuleHandleW(nullptr), nullptr);
    if (g_hwndShortcuts) {
        ShowWindow(g_hwndShortcuts, SW_SHOW);
        UpdateWindow(g_hwndShortcuts);
        InvalidateToolbar();
    }
}

static int ClampCoord(int v, int lo, int hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static void SendPinchPair(unsigned char action, unsigned int actionBtn, unsigned int buttons,
                          int cx, int cy, int halfSpan, int aw, int ah, float pressure) {
    int x1 = ClampCoord(cx - halfSpan, 0, aw - 1);
    int y1 = ClampCoord(cy - halfSpan / 2, 0, ah - 1);
    int x2 = ClampCoord(cx + halfSpan, 0, aw - 1);
    int y2 = ClampCoord(cy + halfSpan / 2, 0, ah - 1);
    TigleScrcpy::SendCtrlTouch(&g_session, action, actionBtn, buttons, x1, y1, aw, ah, pressure, TigleScrcpy::kPointerFinger);
    TigleScrcpy::SendCtrlTouch(&g_session, action, 0, buttons, x2, y2, aw, ah, pressure, TigleScrcpy::kPointerVirtualFinger);
}

LRESULT CALLBACK VideoWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            if (g_decoder) {
                TigleScrcpy::PresentLastFrame(g_decoder);
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            if (g_hwndMain) SetFocus(g_hwndMain);
            if (!g_cfg.control) return 0;
            SetCapture(hwnd);
            g_leftDown = true;
            g_pinchActive = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            int ax, ay, aw, ah;
            if (MapClientToAndroid(hwnd, static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)), &ax, &ay, &aw, &ah)) {
                if (g_pinchActive) {
                    g_pinchAnchorX = ax;
                    g_pinchAnchorY = ay;
                    SendPinchPair(TigleScrcpy::kActionDown, TigleScrcpy::kBtnPrimary, TigleScrcpy::kBtnPrimary,
                                  g_pinchAnchorX, g_pinchAnchorY, 60, aw, ah, 1.0f);
                } else {
                    TigleScrcpy::SendCtrlTouch(&g_session, TigleScrcpy::kActionDown, TigleScrcpy::kBtnPrimary,
                                               TigleScrcpy::kBtnPrimary, ax, ay, aw, ah, 1.0f, TigleScrcpy::kPointerMouse);
                }
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!g_cfg.control || !g_leftDown) return 0;
            int ax, ay, aw, ah;
            if (MapClientToAndroid(hwnd, static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)), &ax, &ay, &aw, &ah)) {
                if (g_pinchActive) {
                    int delta = (g_pinchAnchorY - ay) + (ax - g_pinchAnchorX);
                    int halfSpan = ClampCoord(60 + delta, 12, (aw > 40 ? aw / 2 : 120));
                    SendPinchPair(TigleScrcpy::kActionMove, 0, TigleScrcpy::kBtnPrimary,
                                  g_pinchAnchorX, g_pinchAnchorY, halfSpan, aw, ah, 1.0f);
                } else {
                    TigleScrcpy::SendCtrlTouch(&g_session, TigleScrcpy::kActionMove, 0,
                                               TigleScrcpy::kBtnPrimary, ax, ay, aw, ah, 1.0f, TigleScrcpy::kPointerMouse);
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
                if (wasPinch) {
                    int delta = (g_pinchAnchorY - ay) + (ax - g_pinchAnchorX);
                    int halfSpan = ClampCoord(60 + delta, 12, (aw > 40 ? aw / 2 : 120));
                    SendPinchPair(TigleScrcpy::kActionUp, TigleScrcpy::kBtnPrimary, 0,
                                  g_pinchAnchorX, g_pinchAnchorY, halfSpan, aw, ah, 0.0f);
                } else {
                    TigleScrcpy::SendCtrlTouch(&g_session, TigleScrcpy::kActionUp, TigleScrcpy::kBtnPrimary,
                                               0, ax, ay, aw, ah, 0.0f, TigleScrcpy::kPointerMouse);
                }
            }
            return 0;
        }
        case WM_RBUTTONDOWN: {
            if (g_hwndMain) SetFocus(g_hwndMain);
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
            if (g_hwndMain) SetFocus(g_hwndMain);
            if (!g_cfg.control) return 0;
            TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionDown, TigleScrcpy::kKeyHome, 0, 0);
            TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionUp, TigleScrcpy::kKeyHome, 0, 0);
            return 0;
        }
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
            HINSTANCE hInst = reinterpret_cast<CREATESTRUCTW*>(lParam)->hInstance;
            g_hToolbarBrush = CreateSolidBrush(RGB(30, 30, 30));
            g_hIconFont = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe MDL2 Assets");

            g_hwndVideo = CreateWindowExW(0, VIDEO_CLASS, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                                          0, 0, 100, 100, hwnd, nullptr, hInst, nullptr);

            g_hwndTips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                                         WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                         CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                         hwnd, nullptr, hInst, nullptr);

            for (int i = 0; i < kNumToolbarBtns; ++i) {
                g_tbBtns[i] = CreateWindowExW(0, L"BUTTON", kToolbarBtns[i].glyph,
                                              WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                              0, 0, 28, 28, hwnd,
                                              reinterpret_cast<HMENU>(static_cast<INT_PTR>(kToolbarBtns[i].id)),
                                              hInst, nullptr);
                if (g_hwndTips && g_tbBtns[i]) {
                    TOOLINFOW ti = { sizeof(ti) };
                    ti.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
                    ti.hwnd = hwnd;
                    ti.uId = reinterpret_cast<UINT_PTR>(g_tbBtns[i]);
                    ti.lpszText = const_cast<LPWSTR>(kToolbarBtns[i].tip);
                    SendMessageW(g_hwndTips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
                }
            }

            DragAcceptFiles(hwnd, TRUE);
            SetTimer(hwnd, 1, 1000, nullptr);
            LayoutMainChildren(hwnd);
            UpdateWindowTitle(hwnd);
            return 0;
        }
        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            if (!dis || dis->CtlType != ODT_BUTTON) break;
            int id = static_cast<int>(dis->CtlID);
            bool active = IsToolbarBtnActive(id);
            bool pressed = (dis->itemState & ODS_SELECTED) != 0;
            COLORREF bg = pressed ? RGB(68, 68, 68) : (active ? RGB(42, 74, 114) : RGB(30, 30, 30));
            HBRUSH hBr = CreateSolidBrush(bg);
            FillRect(dis->hDC, &dis->rcItem, hBr);
            DeleteObject(hBr);

            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, active ? RGB(255, 255, 255) : RGB(220, 220, 220));
            HFONT oldF = g_hIconFont ? static_cast<HFONT>(SelectObject(dis->hDC, g_hIconFont)) : nullptr;
            wchar_t glyph[4] = {};
            GetWindowTextW(dis->hwndItem, glyph, 4);
            DrawTextW(dis->hDC, glyph, -1, &dis->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            if (oldF) SelectObject(dis->hDC, oldF);
            return TRUE;
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            switch (id) {
                case IDC_BTN_POWER:
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionDown, TigleScrcpy::kKeyPower, 0, 0);
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionUp, TigleScrcpy::kKeyPower, 0, 0);
                    break;
                case IDC_BTN_SCREENOFF:
                    g_screenOff = !g_screenOff;
                    TigleScrcpy::SendCtrlSetDisplayPower(&g_session, !g_screenOff);
                    InvalidateToolbar();
                    break;
                case IDC_BTN_VOLUP:
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionDown, TigleScrcpy::kKeyVolumeUp, 0, 0);
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionUp, TigleScrcpy::kKeyVolumeUp, 0, 0);
                    break;
                case IDC_BTN_VOLDOWN:
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionDown, TigleScrcpy::kKeyVolumeDown, 0, 0);
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionUp, TigleScrcpy::kKeyVolumeDown, 0, 0);
                    break;
                case IDC_BTN_MUTE: {
                    LONG prev = InterlockedCompareExchange(&g_audioMuted, 0, 0);
                    InterlockedExchange(&g_audioMuted, prev ? 0 : 1);
                    UpdateWindowTitle(hwnd);
                    InvalidateToolbar();
                    break;
                }
                case IDC_BTN_ROTATE:
                    TigleScrcpy::SendCtrlSimple(&g_session, TigleScrcpy::kCtrlRotateDevice);
                    break;
                case IDC_BTN_NOTIF:
                    TigleScrcpy::SendCtrlSimple(&g_session, TigleScrcpy::kCtrlExpandNotif);
                    break;
                case IDC_BTN_SHOT:
                    if (TigleScrcpy::CopyFrameToClipboard(g_decoder, hwnd)) {
                        UpdateWindowTitle(hwnd, L"Screenshot Copied");
                    }
                    break;
                case IDC_BTN_PIN:
                    g_alwaysOnTop = !g_alwaysOnTop;
                    SetWindowPos(hwnd, g_alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
                                 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    UpdateWindowTitle(hwnd);
                    InvalidateToolbar();
                    break;
                case IDC_BTN_HUD: {
                    LONG prev = InterlockedCompareExchange(&g_hudEnabled, 0, 0);
                    InterlockedExchange(&g_hudEnabled, prev ? 0 : 1);
                    UpdateWindowTitle(hwnd);
                    InvalidateToolbar();
                    break;
                }
                case IDC_BTN_FULL:
                    ToggleFullscreen(hwnd);
                    InvalidateToolbar();
                    break;
                case IDC_BTN_HELP:
                    ToggleShortcutsPopup(hwnd);
                    return 0;
                case IDC_BTN_BACK:
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionDown, TigleScrcpy::kKeyBack, 0, 0);
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionUp, TigleScrcpy::kKeyBack, 0, 0);
                    break;
                case IDC_BTN_HOME:
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionDown, TigleScrcpy::kKeyHome, 0, 0);
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionUp, TigleScrcpy::kKeyHome, 0, 0);
                    break;
                case IDC_BTN_APPS:
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionDown, TigleScrcpy::kKeyAppSwitch, 0, 0);
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionUp, TigleScrcpy::kKeyAppSwitch, 0, 0);
                    break;
            }
            SetFocus(hwnd);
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

            int barW = GetToolbarWidth();
            int clientW = (rc->right - rc->left) - padW - barW;
            int clientH = (rc->bottom - rc->top) - padH;
            if (clientW < 180) clientW = 180;
            if (clientH < 480) clientH = 480;

            if (wParam == WMSZ_LEFT || wParam == WMSZ_RIGHT) {
                int targetH = static_cast<int>((static_cast<long long>(clientW) * dh) / dw);
                if (targetH < 480) targetH = 480;
                rc->bottom = rc->top + targetH + padH;
            } else {
                int targetW = static_cast<int>((static_cast<long long>(clientH) * dw) / dh);
                if (wParam == WMSZ_TOPLEFT || wParam == WMSZ_BOTTOMLEFT) {
                    rc->left = rc->right - (targetW + barW + padW);
                } else {
                    rc->right = rc->left + targetW + barW + padW;
                }
            }
            return TRUE;
        }
        case WM_SIZE: {
            LayoutMainChildren(hwnd);
            return 0;
        }
        case WM_ERASEBKGND: {
            if (g_hToolbarBrush && GetToolbarWidth() > 0) {
                RECT crc = {};
                GetClientRect(hwnd, &crc);
                crc.left = crc.right - GetToolbarWidth();
                FillRect(reinterpret_cast<HDC>(wParam), &crc, g_hToolbarBrush);
                return 1;
            }
            break;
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

                RECT wr = { 0, 0, newW + GetToolbarWidth(), newH };
                DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
                AdjustWindowRectEx(&wr, style, FALSE, 0);
                SetWindowPos(hwnd, nullptr, 0, 0, wr.right - wr.left, wr.bottom - wr.top,
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                LayoutMainChildren(hwnd);
            }
            UpdateWindowTitle(hwnd);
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
        case WM_MOUSEWHEEL: {
            if (!g_cfg.control || !g_hwndVideo) return 0;
            POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
            ScreenToClient(g_hwndVideo, &pt);
            int ax, ay, aw, ah;
            if (MapClientToAndroid(g_hwndVideo, pt.x, pt.y, &ax, &ay, &aw, &ah)) {
                short wheelRaw = GET_WHEEL_DELTA_WPARAM(wParam);
                if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) {
                    bool zoomIn = (wheelRaw > 0);
                    int startSpan = zoomIn ? 24 : 144;
                    int endSpan   = zoomIn ? 144 : 24;
                    SendPinchPair(TigleScrcpy::kActionDown, TigleScrcpy::kBtnPrimary, TigleScrcpy::kBtnPrimary,
                                  ax, ay, startSpan, aw, ah, 1.0f);
                    for (int step = 1; step <= 5; ++step) {
                        Sleep(4);
                        int span = startSpan + ((endSpan - startSpan) * step) / 5;
                        SendPinchPair(TigleScrcpy::kActionMove, 0, TigleScrcpy::kBtnPrimary,
                                      ax, ay, span, aw, ah, 1.0f);
                    }
                    SendPinchPair(TigleScrcpy::kActionUp, TigleScrcpy::kBtnPrimary, 0,
                                  ax, ay, endSpan, aw, ah, 0.0f);
                } else {
                    float delta = static_cast<float>(wheelRaw) / 120.0f;
                    TigleScrcpy::SendCtrlScroll(&g_session, ax, ay, aw, ah, 0.0f, delta, 0);
                }
            }
            return 0;
        }
        case WM_SYSKEYDOWN:
        case WM_KEYDOWN: {
            bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
            bool isRepeat = (lParam & (1 << 30)) != 0;
            if (alt && !isRepeat && wParam == 'T') {
                SendMessageW(hwnd, WM_COMMAND, IDC_BTN_PIN, 0);
                return 0;
            }
            if (alt && !isRepeat && (wParam == 'F' || wParam == VK_RETURN)) {
                SendMessageW(hwnd, WM_COMMAND, IDC_BTN_FULL, 0);
                return 0;
            }
            if (alt && !isRepeat && wParam == 'M') {
                SendMessageW(hwnd, WM_COMMAND, IDC_BTN_MUTE, 0);
                return 0;
            }
            if (alt && !isRepeat && wParam == 'I') {
                SendMessageW(hwnd, WM_COMMAND, IDC_BTN_HUD, 0);
                return 0;
            }
            if (alt && !isRepeat && wParam == 'G') {
                ToggleToolbar(hwnd);
                return 0;
            }
            if (alt && !isRepeat && wParam == 'C') {
                SendMessageW(hwnd, WM_COMMAND, IDC_BTN_SHOT, 0);
                return 0;
            }
            if (!alt && !isRepeat && wParam == VK_F1) {
                ToggleShortcutsPopup(hwnd);
                return 0;
            }
            if (!g_cfg.control) return 0;
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (alt) {
                int kc = 0;
                if (wParam == 'H') kc = TigleScrcpy::kKeyHome;
                else if (wParam == 'B') kc = TigleScrcpy::kKeyBack;
                else if (wParam == 'S') kc = TigleScrcpy::kKeyAppSwitch;
                else if (wParam == 'P') kc = TigleScrcpy::kKeyPower;
                else if (wParam == VK_UP) kc = TigleScrcpy::kKeyVolumeUp;
                else if (wParam == VK_DOWN) kc = TigleScrcpy::kKeyVolumeDown;
                else if (wParam == 'O') { TigleScrcpy::SendCtrlSetDisplayPower(&g_session, shift); return 0; }
                else if (wParam == 'N') { TigleScrcpy::SendCtrlSimple(&g_session, TigleScrcpy::kCtrlExpandNotif); return 0; }
                else if (wParam == 'R') { TigleScrcpy::SendCtrlSimple(&g_session, TigleScrcpy::kCtrlRotateDevice); return 0; }
                if (kc != 0) {
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionDown, kc, 0, 0);
                    TigleScrcpy::SendCtrlKeycode(&g_session, TigleScrcpy::kActionUp, kc, 0, 0);
                    return 0;
                }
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
            if (g_hIconFont) { DeleteObject(g_hIconFont); g_hIconFont = nullptr; }
            if (g_hToolbarBrush) { DeleteObject(g_hToolbarBrush); g_hToolbarBrush = nullptr; }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool ParseCli(int argc, wchar_t** argv) {
    if (argc <= 1) {
        g_cfg.watchMode = true;
        return true;
    }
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
        } else if (TigleScrcpy::StrEqI(argv[i], L"--watch")) {
            g_cfg.watchMode = true;
        } else if (TigleScrcpy::StrEqI(argv[i], L"--once")) {
            g_cfg.watchMode = false;
        } else if (TigleScrcpy::StrEqI(argv[i], L"--new-display")) {
            g_cfg.useNewDisplay = true;
            if (i + 1 < argc && argv[i + 1][0] != L'-') {
                TigleScrcpy::StrCopy(g_cfg.newDisplay, 64, argv[++i]);
            } else {
                TigleScrcpy::StrCopy(g_cfg.newDisplay, 64, L"1920x1080/240");
            }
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
                        L"                       [-S] [-t] [--tcpip [ip[:port]]] [--new-display [WxH[/DPI]]] [-r out.h264] [--no-control] [--no-audio] [--watch|--once]\r\n"
                        L"Shortcuts: Alt+H Home | Alt+B/RightClick Back | Alt+S Apps | Alt+P Power | Alt+O Screen Off | Alt+T Pin | Alt+F Fullscreen | Alt+M Mute | Alt+I HUD | Ctrl+Drag Pinch | Ctrl+V Paste\r\n");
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
    if (g_cfg.watchMode) {
        return TigleScrcpy::RunWatchDaemon(hInstance, g_adbPath);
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
    if (g_cfg.useNewDisplay) {
        TigleScrcpy::StrCopy(srvOpts.newDisplay, 64, g_cfg.newDisplay);
    }

    if (!TigleScrcpy::StartListenSocket(&g_session, &srvOpts.localPort)) {
        TigleScrcpy::CleanupWinsock();
        ShowError(L"Failed to open local listen socket (ports 27183-27198).");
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

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSEXW vwc = { sizeof(vwc) };
    vwc.lpfnWndProc = VideoWndProc;
    vwc.hInstance = hInstance;
    vwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    vwc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    vwc.lpszClassName = VIDEO_CLASS;
    RegisterClassExW(&vwc);

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_TIGLESCRCPY));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = MAIN_CLASS;
    RegisterClassExW(&wc);

    int initW = g_cfg.useNewDisplay ? 1120 : 440;
    int initH = g_cfg.useNewDisplay ? 630  : 880;
    RECT wr = { 0, 0, initW + kToolbarW, initH };
    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    g_hwndMain = CreateWindowExW(0, MAIN_CLASS, L"TigleScrcpy", style,
                                 CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
                                 nullptr, nullptr, hInstance, nullptr);
    if (!g_hwndMain || !g_hwndVideo) {
        TigleScrcpy::StopScrcpyServer(g_adbPath, g_cfg.serial, srvOpts.scid, g_serverProc);
        TigleScrcpy::CloseSessionSockets(&g_session);
        TigleScrcpy::CleanupWinsock();
        return 1;
    }

    g_decoder = TigleScrcpy::CreateVideoDecoder(g_hwndVideo,
                                                g_cfg.useNewDisplay ? 1920 : 1080,
                                                g_cfg.useNewDisplay ? 1080 : 1920,
                                                (g_session.codecId == 0x68323635u));
    InterlockedExchange(&g_session.running, 1);

    HANDLE hVidThread = CreateThread(nullptr, 0, VideoThreadProc, nullptr, 0, nullptr);
    HANDLE hAudioThread = (g_session.audioSock != INVALID_SOCKET) ? CreateThread(nullptr, 0, AudioThreadProc, nullptr, 0, nullptr) : nullptr;
    HANDLE hCtrlThread = g_cfg.control ? CreateThread(nullptr, 0, ControlRecvThreadProc, nullptr, 0, nullptr) : nullptr;

    ShowWindow(g_hwndMain, nCmdShow);
    UpdateWindow(g_hwndMain);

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
