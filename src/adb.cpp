#include "adb.hpp"
#include "strutil.hpp"

namespace TigleScrcpy {

namespace {

bool FileExistsW(const wchar_t* path) {
    DWORD attr = GetFileAttributesW(path);
    return (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY));
}

bool GetExeDirFile(const wchar_t* fileName, wchar_t* outPath, size_t outCount) {
    DWORD len = GetModuleFileNameW(nullptr, outPath, static_cast<DWORD>(outCount));
    if (len == 0 || len >= outCount) return false;
    wchar_t* lastSlash = nullptr;
    for (wchar_t* p = outPath; *p; ++p) {
        if (*p == L'\\' || *p == L'/') lastSlash = p;
    }
    if (!lastSlash) return false;
    size_t idx = static_cast<size_t>((lastSlash + 1) - outPath);
    StrCopy(outPath + idx, outCount - idx, fileName);
    return true;
}

bool ParseDeviceIpFromRoute(const char* text, char* outIp, size_t outCap) {
    if (!text || !outIp || outCap < 16) return false;
    const char* p = text;
    while (*p) {
        if (p[0] == 's' && p[1] == 'r' && p[2] == 'c' && p[3] == ' ') {
            p += 4;
            while (*p == ' ') ++p;
            size_t i = 0;
            while (*p && *p != ' ' && *p != '\r' && *p != '\n' && i + 1 < outCap) {
                outIp[i++] = *p++;
            }
            outIp[i] = '\0';
            return (i >= 7);
        }
        ++p;
    }
    return false;
}

} // namespace

bool FindAdbPath(wchar_t* outPath, size_t outCount) {
    if (GetExeDirFile(L"adb.exe", outPath, outCount) && FileExistsW(outPath)) {
        return true;
    }
    DWORD n = SearchPathW(nullptr, L"adb.exe", nullptr, static_cast<DWORD>(outCount), outPath, nullptr);
    return (n > 0 && n < outCount);
}

bool FindServerPath(wchar_t* outPath, size_t outCount) {
    if (GetExeDirFile(L"scrcpy-server", outPath, outCount) && FileExistsW(outPath)) {
        return true;
    }
    if (GetExeDirFile(L"scrcpy-server.jar", outPath, outCount) && FileExistsW(outPath)) {
        return true;
    }
    return false;
}

bool RunAdbSync(const wchar_t* adbPath, const wchar_t* serial, const wchar_t* args,
                char* outBuf, DWORD outCap, DWORD* outExitCode) {
    if (outBuf && outCap > 0) outBuf[0] = '\0';
    if (outExitCode) *outExitCode = 1;
    if (!adbPath || !args) return false;

    wchar_t cmd[2048] = {};
    if (serial && serial[0] != L'\0') {
        wsprintfW(cmd, L"\"%s\" -s \"%s\" %s", adbPath, serial, args);
    } else {
        wsprintfW(cmd, L"\"%s\" %s", adbPath, args);
    }

    SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return false;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;

    PROCESS_INFORMATION pi = {};
    BOOL ok = CreateProcessW(nullptr, cmd, nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hWrite);
    if (!ok) {
        CloseHandle(hRead);
        return false;
    }

    DWORD total = 0;
    if (outBuf && outCap > 1) {
        char tmp[512] = {};
        DWORD got = 0;
        while (ReadFile(hRead, tmp, sizeof(tmp), &got, nullptr) && got > 0) {
            DWORD avail = (outCap - 1) - total;
            DWORD copy = (got < avail) ? got : avail;
            if (copy > 0) {
                memcpy(outBuf + total, tmp, copy);
                total += copy;
            }
        }
        outBuf[total] = '\0';
    } else {
        char drain[256] = {};
        DWORD got = 0;
        while (ReadFile(hRead, drain, sizeof(drain), &got, nullptr) && got > 0) {}
    }

    CloseHandle(hRead);
    WaitForSingleObject(pi.hProcess, 30000);
    DWORD ec = 1;
    GetExitCodeProcess(pi.hProcess, &ec);
    if (outExitCode) *outExitCode = ec;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (ec == 0);
}

int ListAdbDevices(const wchar_t* adbPath, AdbDevice* outDevices, int maxDevices) {
    char buf[4096] = {};
    if (!RunAdbSync(adbPath, nullptr, L"devices -l", buf, sizeof(buf))) {
        return 0;
    }

    int count = 0;
    const char* p = buf;
    while (*p && count < maxDevices) {
        const char* lineStart = p;
        while (*p && *p != '\r' && *p != '\n') ++p;
        size_t lineLen = static_cast<size_t>(p - lineStart);
        while (*p == '\r' || *p == '\n') ++p;

        if (lineLen == 0) continue;
        if (lineLen >= 4 && memcmp(lineStart, "List", 4) == 0) continue;
        if (lineStart[0] == '*') continue;

        char serialA[128] = {};
        size_t si = 0;
        size_t idx = 0;
        while (idx < lineLen && lineStart[idx] != ' ' && lineStart[idx] != '\t' && si + 1 < sizeof(serialA)) {
            serialA[si++] = lineStart[idx++];
        }
        serialA[si] = '\0';
        while (idx < lineLen && (lineStart[idx] == ' ' || lineStart[idx] == '\t')) ++idx;

        if (idx + 6 <= lineLen && memcmp(lineStart + idx, "device", 6) == 0 &&
            (idx + 6 == lineLen || lineStart[idx + 6] == ' ' || lineStart[idx + 6] == '\t')) {
            Utf8ToWide(serialA, outDevices[count].serial, 128);
            outDevices[count].isTcpIp = false;
            for (size_t k = 0; serialA[k]; ++k) {
                if (serialA[k] == ':') { outDevices[count].isTcpIp = true; break; }
            }

            outDevices[count].model[0] = L'\0';
            for (size_t k = idx; k + 6 < lineLen; ++k) {
                if (memcmp(lineStart + k, "model:", 6) == 0) {
                    char modelA[128] = {};
                    size_t mi = 0;
                    k += 6;
                    while (k < lineLen && lineStart[k] != ' ' && lineStart[k] != '\t' && mi + 1 < sizeof(modelA)) {
                        modelA[mi++] = (lineStart[k] == '_') ? ' ' : lineStart[k];
                        ++k;
                    }
                    modelA[mi] = '\0';
                    Utf8ToWide(modelA, outDevices[count].model, 128);
                    break;
                }
            }
            if (outDevices[count].model[0] == L'\0') {
                StrCopy(outDevices[count].model, 128, outDevices[count].serial);
            }
            ++count;
        }
    }
    return count;
}

bool ConnectTcpIp(const wchar_t* adbPath, const wchar_t* usbSerial, const wchar_t* ipPort,
                  wchar_t* outSerial, size_t outSerialCount) {
    wchar_t target[128] = {};
    if (ipPort && ipPort[0] != L'\0') {
        bool hasColon = false;
        for (const wchar_t* p = ipPort; *p; ++p) {
            if (*p == L':') { hasColon = true; break; }
        }
        if (hasColon) {
            StrCopy(target, 128, ipPort);
        } else {
            wsprintfW(target, L"%s:5555", ipPort);
        }
    } else {
        char routeOut[1024] = {};
        if (!RunAdbSync(adbPath, usbSerial, L"shell ip route", routeOut, sizeof(routeOut))) {
            return false;
        }
        char ipA[64] = {};
        if (!ParseDeviceIpFromRoute(routeOut, ipA, sizeof(ipA))) {
            return false;
        }
        if (!RunAdbSync(adbPath, usbSerial, L"tcpip 5555", nullptr, 0)) {
            return false;
        }
        Sleep(1200);
        wchar_t ipW[64] = {};
        Utf8ToWide(ipA, ipW, 64);
        wsprintfW(target, L"%s:5555", ipW);
    }

    wchar_t args[160] = {};
    wsprintfW(args, L"connect %s", target);
    char out[512] = {};
    if (!RunAdbSync(adbPath, nullptr, args, out, sizeof(out))) {
        return false;
    }
    // Verify "connected" appears in adb connect output
    for (size_t i = 0; out[i]; ++i) {
        if (out[i] == 'c' && memcmp(out + i, "connected", 9) == 0) {
            StrCopy(outSerial, outSerialCount, target);
            return true;
        }
    }
    return false;
}

bool StartScrcpyServer(const wchar_t* adbPath, const wchar_t* serial, const wchar_t* serverPath,
                       const LaunchServerOpts& opts, HANDLE* outServerProc) {
    if (outServerProc) *outServerProc = nullptr;

    wchar_t pushArgs[MAX_PATH + 64] = {};
    wsprintfW(pushArgs, L"push \"%s\" /data/local/tmp/scrcpy-server.jar", serverPath);
    if (!RunAdbSync(adbPath, serial, pushArgs, nullptr, 0)) {
        return false;
    }

    wchar_t revArgs[128] = {};
    wsprintfW(revArgs, L"reverse localabstract:scrcpy_%08x tcp:%u", opts.scid, static_cast<unsigned int>(opts.localPort));
    if (!RunAdbSync(adbPath, serial, revArgs, nullptr, 0)) {
        return false;
    }

    wchar_t cmd[2048] = {};
    if (serial && serial[0] != L'\0') {
        wsprintfW(cmd, L"\"%s\" -s \"%s\" shell CLASSPATH=/data/local/tmp/scrcpy-server.jar app_process / com.genymobile.scrcpy.Server 5.0.1 scid=%08x log_level=info %s video_bit_rate=%u",
                  adbPath, serial, opts.scid, opts.audio ? L"audio=true audio_codec=raw" : L"audio=false", opts.bitRate);
    } else {
        wsprintfW(cmd, L"\"%s\" shell CLASSPATH=/data/local/tmp/scrcpy-server.jar app_process / com.genymobile.scrcpy.Server 5.0.1 scid=%08x log_level=info %s video_bit_rate=%u",
                  adbPath, opts.scid, opts.audio ? L"audio=true audio_codec=raw" : L"audio=false", opts.bitRate);
    }

    if (opts.maxSize > 0) {
        wchar_t extra[48] = {};
        wsprintfW(extra, L" max_size=%d", opts.maxSize);
        StrCopy(cmd + StrLen(cmd), _countof(cmd) - StrLen(cmd), extra);
    }
    if (opts.maxFps > 0) {
        wchar_t extra[48] = {};
        wsprintfW(extra, L" max_fps=%d", opts.maxFps);
        StrCopy(cmd + StrLen(cmd), _countof(cmd) - StrLen(cmd), extra);
    }
    if (opts.turnScreenOff) {
        StrCopy(cmd + StrLen(cmd), _countof(cmd) - StrLen(cmd), L" turn_screen_off=true");
    }
    if (opts.stayAwake) {
        StrCopy(cmd + StrLen(cmd), _countof(cmd) - StrLen(cmd), L" stay_awake=true");
    }
    if (!opts.control) {
        StrCopy(cmd + StrLen(cmd), _countof(cmd) - StrLen(cmd), L" control=false");
    }
    if (opts.useHevc) {
        StrCopy(cmd + StrLen(cmd), _countof(cmd) - StrLen(cmd), L" video_codec=h265");
    }
    if (opts.newDisplay[0] != L'\0') {
        wchar_t extra[96] = {};
        wsprintfW(extra, L" new_display=%s", opts.newDisplay);
        StrCopy(cmd + StrLen(cmd), _countof(cmd) - StrLen(cmd), extra);
    }

    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    if (outServerProc) {
        *outServerProc = pi.hProcess;
    } else {
        CloseHandle(pi.hProcess);
    }
    return true;
}

void StopScrcpyServer(const wchar_t* adbPath, const wchar_t* serial, unsigned int scid, HANDLE serverProc) {
    if (serverProc) {
        TerminateProcess(serverProc, 0);
        CloseHandle(serverProc);
    }
    wchar_t revArgs[128] = {};
    wsprintfW(revArgs, L"reverse --remove localabstract:scrcpy_%08x", scid);
    RunAdbSync(adbPath, serial, revArgs, nullptr, 0);
}

bool InstallApkOrPushFile(const wchar_t* adbPath, const wchar_t* serial, const wchar_t* localPath,
                          wchar_t* outMsg, size_t outMsgCount) {
    if (!localPath || localPath[0] == L'\0') return false;
    wchar_t args[MAX_PATH + 64] = {};
    bool isApk = EndsWithI(localPath, L".apk");
    if (isApk) {
        wsprintfW(args, L"install -r \"%s\"", localPath);
    } else {
        wsprintfW(args, L"push \"%s\" /sdcard/Download/", localPath);
    }
    char out[512] = {};
    bool ok = RunAdbSync(adbPath, serial, args, out, sizeof(out));
    if (outMsg && outMsgCount > 0) {
        if (ok) {
            StrCopy(outMsg, outMsgCount, isApk ? L"APK installed successfully" : L"Pushed to /sdcard/Download/");
        } else {
            StrCopy(outMsg, outMsgCount, isApk ? L"APK install failed" : L"File push failed");
        }
    }
    return ok;
}

} // namespace TigleScrcpy
