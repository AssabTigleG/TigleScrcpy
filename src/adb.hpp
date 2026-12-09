#pragma once

#include <windows.h>

namespace TigleScrcpy {

constexpr int kMaxAdbDevices = 16;

struct AdbDevice {
    wchar_t serial[128] = {};
    wchar_t model[128] = {};
    bool isTcpIp = false;
};

struct LaunchServerOpts {
    unsigned int scid = 0x12345678;
    unsigned short localPort = 27183;
    int maxSize = 0;
    unsigned int bitRate = 8000000;
    int maxFps = 0;
    bool turnScreenOff = false;
    bool stayAwake = false;
    bool control = true;
    bool audio = true;
    bool useHevc = false;
    wchar_t newDisplay[64] = {};
};

bool FindAdbPath(wchar_t* outPath, size_t outCount);
bool FindServerPath(wchar_t* outPath, size_t outCount);

bool RunAdbSync(const wchar_t* adbPath, const wchar_t* serial, const wchar_t* args,
                char* outBuf, DWORD outCap, DWORD* outExitCode = nullptr);

int ListAdbDevices(const wchar_t* adbPath, AdbDevice* outDevices, int maxDevices);

bool ConnectTcpIp(const wchar_t* adbPath, const wchar_t* usbSerial, const wchar_t* ipPort,
                  wchar_t* outSerial, size_t outSerialCount);

bool StartScrcpyServer(const wchar_t* adbPath, const wchar_t* serial, const wchar_t* serverPath,
                       const LaunchServerOpts& opts, HANDLE* outServerProc);

void StopScrcpyServer(const wchar_t* adbPath, const wchar_t* serial, unsigned int scid, HANDLE serverProc);

bool InstallApkOrPushFile(const wchar_t* adbPath, const wchar_t* serial, const wchar_t* localPath,
                          wchar_t* outMsg, size_t outMsgCount);

} // namespace TigleScrcpy
