#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>

#include "watch.hpp"
#include "adb.hpp"
#include "protocol.hpp"
#include "resource.h"
#include "strutil.hpp"

namespace TigleScrcpy {

namespace {

constexpr wchar_t WATCH_CLASS[] = L"TigleScrcpyWatchClass";
constexpr wchar_t WATCH_MUTEX[] = L"TigleScrcpyWatchSingleInstanceMutex";
constexpr wchar_t RUN_REG_KEY[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t RUN_VAL_NAME[] = L"TigleScrcpyWatch";

constexpr UINT WM_TRAYICON           = WM_APP + 20;
constexpr UINT WM_APP_DEVICES_UPDATE = WM_APP + 21;

constexpr UINT IDM_TOGGLE_AUTO    = 2001;
constexpr UINT IDM_TOGGLE_SCREEN  = 2002;
constexpr UINT IDM_TOGGLE_STARTUP = 2003;
constexpr UINT IDM_MIRROR_NOW      = 2004;
constexpr UINT IDM_VIRTUAL_DESKTOP = 2005;
constexpr UINT IDM_EXIT            = 2006;

struct DeviceListMsg {
    int count = 0;
    wchar_t serials[kMaxAdbDevices][128] = {};
};

struct WatchEntry {
    wchar_t serial[128] = {};
    bool connected = false;
    bool dismissed = false;
    HANDLE hProc = nullptr;
};

wchar_t g_watchAdb[MAX_PATH] = {};
wchar_t g_selfExe[MAX_PATH] = {};
HWND g_hWatchWnd = nullptr;
NOTIFYICONDATAW g_nid = {};
volatile LONG g_watchRunning = 0;
SOCKET g_trackSock = INVALID_SOCKET;

bool g_autoMirror = true;
bool g_screenOff = false;
WatchEntry g_entries[kMaxAdbDevices] = {};
int g_entryCount = 0;

bool GetWatchIniPath(wchar_t* outPath, size_t outCount) {
    DWORD len = GetModuleFileNameW(nullptr, outPath, static_cast<DWORD>(outCount));
    if (len == 0 || len >= outCount) return false;
    wchar_t* slash = nullptr;
    for (wchar_t* p = outPath; *p; ++p) {
        if (*p == L'\\' || *p == L'/') slash = p;
    }
    if (!slash) return false;
    size_t idx = static_cast<size_t>((slash + 1) - outPath);
    StrCopy(outPath + idx, outCount - idx, L"TigleScrcpy.ini");
    return true;
}

void LoadWatchSettings() {
    wchar_t ini[MAX_PATH] = {};
    if (!GetWatchIniPath(ini, MAX_PATH) || GetFileAttributesW(ini) == INVALID_FILE_ATTRIBUTES) return;
    g_autoMirror = (GetPrivateProfileIntW(L"Watch", L"AutoMirror", 1, ini) != 0);
    g_screenOff  = (GetPrivateProfileIntW(L"Watch", L"ScreenOff",  0, ini) != 0);
}

void SaveWatchSettings() {
    wchar_t ini[MAX_PATH] = {};
    if (!GetWatchIniPath(ini, MAX_PATH)) return;
    WritePrivateProfileStringW(L"Watch", L"AutoMirror", g_autoMirror ? L"1" : L"0", ini);
    WritePrivateProfileStringW(L"Watch", L"ScreenOff",  g_screenOff  ? L"1" : L"0", ini);
}

bool IsStartupEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_REG_KEY, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0, size = 0;
    bool exists = (RegQueryValueExW(hKey, RUN_VAL_NAME, nullptr, &type, nullptr, &size) == ERROR_SUCCESS);
    RegCloseKey(hKey);
    return exists;
}

void SetStartupEnabled(bool enable) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_REG_KEY, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return;
    }
    if (enable) {
        wchar_t cmd[MAX_PATH + 16] = {};
        wsprintfW(cmd, L"\"%s\"", g_selfExe);
        RegSetValueExW(hKey, RUN_VAL_NAME, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd),
                       static_cast<DWORD>((StrLen(cmd) + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(hKey, RUN_VAL_NAME);
    }
    RegCloseKey(hKey);
}

void UpdateTrayTooltip() {
    if (!g_hWatchWnd) return;
    StrCopy(g_nid.szTip, _countof(g_nid.szTip),
            g_autoMirror ? L"TigleScrcpy Watch — Auto-Mirror Active" : L"TigleScrcpy Watch — Paused");
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

int ParseHex4(const char* s) {
    int v = 0;
    for (int i = 0; i < 4; ++i) {
        char c = s[i];
        int d = 0;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = 10 + (c - 'a');
        else if (c >= 'A' && c <= 'F') d = 10 + (c - 'A');
        else return -1;
        v = (v << 4) | d;
    }
    return v;
}

void PostDeviceSnapshot(const char* payload, int len) {
    auto* msg = static_cast<DeviceListMsg*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DeviceListMsg)));
    if (!msg) return;

    int pos = 0;
    while (pos < len && msg->count < kMaxAdbDevices) {
        int lineStart = pos;
        while (pos < len && payload[pos] != '\n' && payload[pos] != '\r') ++pos;
        int lineLen = pos - lineStart;
        while (pos < len && (payload[pos] == '\n' || payload[pos] == '\r')) ++pos;

        if (lineLen <= 0) continue;
        int tab = -1;
        for (int i = 0; i < lineLen; ++i) {
            if (payload[lineStart + i] == '\t') { tab = i; break; }
        }
        if (tab <= 0) continue;

        int stateStart = tab + 1;
        int stateLen = lineLen - stateStart;
        if (stateLen == 6 && memcmp(payload + lineStart + stateStart, "device", 6) == 0) {
            char serA[128] = {};
            int copyLen = (tab < 127) ? tab : 127;
            memcpy(serA, payload + lineStart, copyLen);
            serA[copyLen] = '\0';
            Utf8ToWide(serA, msg->serials[msg->count], 128);
            ++msg->count;
        }
    }

    if (!g_hWatchWnd || !PostMessageW(g_hWatchWnd, WM_APP_DEVICES_UPDATE, 0, reinterpret_cast<LPARAM>(msg))) {
        HeapFree(GetProcessHeap(), 0, msg);
    }
}

DWORD WINAPI TrackDevicesThreadProc(LPVOID) {
    while (InterlockedCompareExchange(&g_watchRunning, 0, 0) != 0) {
        SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sock == INVALID_SOCKET) {
            Sleep(2000);
            continue;
        }

        sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(5037);

        if (connect(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
            closesocket(sock);
            RunAdbSync(g_watchAdb, nullptr, L"start-server", nullptr, 0);
            Sleep(1500);
            continue;
        }

        g_trackSock = sock;
        const char* req = "0012host:track-devices";
        int sent = 0;
        while (sent < 22) {
            int n = send(sock, req + sent, 22 - sent, 0);
            if (n <= 0) break;
            sent += n;
        }

        char status[4] = {};
        if (sent == 22 && RecvAll(sock, reinterpret_cast<unsigned char*>(status), 4) &&
            memcmp(status, "OKAY", 4) == 0) {
            while (InterlockedCompareExchange(&g_watchRunning, 0, 0) != 0) {
                char lenHex[4] = {};
                if (!RecvAll(sock, reinterpret_cast<unsigned char*>(lenHex), 4)) break;
                int payLen = ParseHex4(lenHex);
                if (payLen < 0 || payLen > 65536) break;

                if (payLen == 0) {
                    PostDeviceSnapshot("", 0);
                    continue;
                }
                auto* buf = static_cast<char*>(HeapAlloc(GetProcessHeap(), 0, payLen + 1));
                if (!buf) break;
                bool ok = RecvAll(sock, reinterpret_cast<unsigned char*>(buf), payLen);
                if (ok) {
                    buf[payLen] = '\0';
                    PostDeviceSnapshot(buf, payLen);
                }
                HeapFree(GetProcessHeap(), 0, buf);
                if (!ok) break;
            }
        }

        g_trackSock = INVALID_SOCKET;
        closesocket(sock);
        if (InterlockedCompareExchange(&g_watchRunning, 0, 0) != 0) {
            Sleep(2000);
        }
    }
    return 0;
}

void ReapExitedProcesses() {
    for (int i = 0; i < g_entryCount; ++i) {
        if (g_entries[i].hProc) {
            if (WaitForSingleObject(g_entries[i].hProc, 0) == WAIT_OBJECT_0) {
                CloseHandle(g_entries[i].hProc);
                g_entries[i].hProc = nullptr;
                if (g_entries[i].connected) {
                    // User closed the mirror window manually; stay dismissed until unplugged
                    g_entries[i].dismissed = true;
                }
            }
        }
    }
}

void LaunchMirrorForEntry(WatchEntry& e) {
    if (e.hProc) return;
    wchar_t cmd[MAX_PATH + 208] = {};
    wsprintfW(cmd, L"\"%s\" --once -s \"%s\"%s", g_selfExe, e.serial, g_screenOff ? L" -S -t" : L"");

    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        e.hProc = pi.hProcess;
        e.dismissed = false;
    }
}

WatchEntry* FindOrAddEntry(const wchar_t* serial) {
    for (int i = 0; i < g_entryCount; ++i) {
        if (StrEq(g_entries[i].serial, serial)) return &g_entries[i];
    }
    if (g_entryCount < kMaxAdbDevices) {
        WatchEntry& e = g_entries[g_entryCount++];
        StrCopy(e.serial, 128, serial);
        e.connected = false;
        e.dismissed = false;
        e.hProc = nullptr;
        return &e;
    }
    return nullptr;
}

void HandleDevicesUpdate(const DeviceListMsg* msg) {
    ReapExitedProcesses();

    for (int i = 0; i < g_entryCount; ++i) {
        bool stillPresent = false;
        for (int j = 0; j < msg->count; ++j) {
            if (StrEq(g_entries[i].serial, msg->serials[j])) {
                stillPresent = true;
                break;
            }
        }
        if (!stillPresent) {
            g_entries[i].connected = false;
            g_entries[i].dismissed = false;
        }
    }

    for (int j = 0; j < msg->count; ++j) {
        WatchEntry* e = FindOrAddEntry(msg->serials[j]);
        if (!e) continue;
        e->connected = true;
        if (g_autoMirror && !e->dismissed && !e->hProc) {
            LaunchMirrorForEntry(*e);
        }
    }
}

void ShowWatchTrayMenu(HWND hwnd) {
    ReapExitedProcesses();
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING | (g_autoMirror ? MF_CHECKED : 0), IDM_TOGGLE_AUTO, L"Auto-Mirror on Connect");
    AppendMenuW(menu, MF_STRING | (g_screenOff ? MF_CHECKED : 0), IDM_TOGGLE_SCREEN, L"Turn Screen Off (-S)");
    AppendMenuW(menu, MF_STRING | (IsStartupEnabled() ? MF_CHECKED : 0), IDM_TOGGLE_STARTUP, L"Start with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    bool anyConnected = false;
    for (int i = 0; i < g_entryCount; ++i) {
        if (g_entries[i].connected) { anyConnected = true; break; }
    }
    AppendMenuW(menu, MF_STRING | (anyConnected ? 0 : MF_GRAYED), IDM_MIRROR_NOW, L"Mirror Connected Device Now");
    AppendMenuW(menu, MF_STRING | (anyConnected ? 0 : MF_GRAYED), IDM_VIRTUAL_DESKTOP, L"Launch Virtual Desktop (1920x1080)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"Exit Watch");

    POINT pt = {};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

LRESULT CALLBACK WatchWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            SetTimer(hwnd, 1, 1000, nullptr);
            return 0;
        case WM_TIMER:
            if (wParam == 1) ReapExitedProcesses();
            return 0;
        case WM_APP_DEVICES_UPDATE: {
            auto* dmsg = reinterpret_cast<DeviceListMsg*>(lParam);
            if (dmsg) {
                HandleDevicesUpdate(dmsg);
                HeapFree(GetProcessHeap(), 0, dmsg);
            }
            return 0;
        }
        case WM_TRAYICON:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                ShowWatchTrayMenu(hwnd);
            } else if (lParam == WM_LBUTTONDBLCLK) {
                SendMessageW(hwnd, WM_COMMAND, IDM_MIRROR_NOW, 0);
            }
            return 0;
        case WM_COMMAND: {
            switch (LOWORD(wParam)) {
                case IDM_TOGGLE_AUTO:
                    g_autoMirror = !g_autoMirror;
                    SaveWatchSettings();
                    UpdateTrayTooltip();
                    if (g_autoMirror) {
                        ReapExitedProcesses();
                        for (int i = 0; i < g_entryCount; ++i) {
                            if (g_entries[i].connected && !g_entries[i].dismissed && !g_entries[i].hProc) {
                                LaunchMirrorForEntry(g_entries[i]);
                            }
                        }
                    }
                    break;
                case IDM_TOGGLE_SCREEN:
                    g_screenOff = !g_screenOff;
                    SaveWatchSettings();
                    break;
                case IDM_TOGGLE_STARTUP:
                    SetStartupEnabled(!IsStartupEnabled());
                    break;
                case IDM_MIRROR_NOW:
                    ReapExitedProcesses();
                    for (int i = 0; i < g_entryCount; ++i) {
                        if (g_entries[i].connected && !g_entries[i].hProc) {
                            g_entries[i].dismissed = false;
                            LaunchMirrorForEntry(g_entries[i]);
                        }
                    }
                    break;
                case IDM_VIRTUAL_DESKTOP:
                    for (int i = 0; i < g_entryCount; ++i) {
                        if (g_entries[i].connected) {
                            wchar_t cmd[MAX_PATH + 256] = {};
                            wsprintfW(cmd, L"\"%s\" --once -s \"%s\" --new-display 1920x1080/240",
                                      g_selfExe, g_entries[i].serial);
                            STARTUPINFOW si = { sizeof(si) };
                            PROCESS_INFORMATION pi = {};
                            if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
                                CloseHandle(pi.hThread);
                                CloseHandle(pi.hProcess);
                            }
                            break;
                        }
                    }
                    break;
                case IDM_EXIT:
                    DestroyWindow(hwnd);
                    break;
            }
            return 0;
        }
        case WM_DESTROY:
            KillTimer(hwnd, 1);
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int RunWatchDaemon(HINSTANCE hInstance, const wchar_t* adbPath) {
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, WATCH_MUTEX);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND hExisting = FindWindowW(WATCH_CLASS, nullptr);
        if (hExisting) {
            PostMessageW(hExisting, WM_COMMAND, IDM_MIRROR_NOW, 0);
        }
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    StrCopy(g_watchAdb, MAX_PATH, adbPath);
    GetModuleFileNameW(nullptr, g_selfExe, MAX_PATH);
    LoadWatchSettings();

    if (!InitWinsock()) {
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = WatchWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = WATCH_CLASS;
    RegisterClassExW(&wc);

    g_hWatchWnd = CreateWindowExW(0, WATCH_CLASS, L"TigleScrcpy Watch", WS_POPUP,
                                  0, 0, 0, 0, nullptr, nullptr, hInstance, nullptr);
    if (!g_hWatchWnd) {
        CleanupWinsock();
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hWatchWnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_TIGLESCRCPY));
    if (!g_nid.hIcon) g_nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    StrCopy(g_nid.szTip, _countof(g_nid.szTip),
            g_autoMirror ? L"TigleScrcpy Watch — Auto-Mirror Active" : L"TigleScrcpy Watch — Paused");
    Shell_NotifyIconW(NIM_ADD, &g_nid);

    InterlockedExchange(&g_watchRunning, 1);
    HANDLE hTrack = CreateThread(nullptr, 0, TrackDevicesThreadProc, nullptr, 0, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    InterlockedExchange(&g_watchRunning, 0);
    if (g_trackSock != INVALID_SOCKET) {
        closesocket(g_trackSock);
        g_trackSock = INVALID_SOCKET;
    }
    if (hTrack) {
        WaitForSingleObject(hTrack, 2000);
        CloseHandle(hTrack);
    }
    for (int i = 0; i < g_entryCount; ++i) {
        if (g_entries[i].hProc) CloseHandle(g_entries[i].hProc);
    }

    CleanupWinsock();
    if (hMutex) CloseHandle(hMutex);
    return 0;
}

} // namespace TigleScrcpy
