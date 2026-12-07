# Win32 & Zero-CRT Invariants

1. Link only standard Windows OS DLLs (`kernel32`, `user32`, `gdi32`, `shell32`, `ws2_32`, `d3d11`, `dxgi`, `mfplat`, `ole32`, `advapi32`, `dwmapi`, `comctl32`, `winmm`) under `/NODEFAULTLIB /ENTRY:wWinMainCRTStartup`.
2. Define GUID constants inline (`kClsidH264Decoder`, `kMfVideoFormatNV12`, `kMfMtDefaultStride`) instead of pulling in external GUID/CRT dependencies.
3. Always cache SPS/PPS config packets (`ptsFlags & (1ULL << 62)`) in `DecodeAndPresentFrame` and prepend them to keyframes for `CMSH264DecoderMFT`.
4. Always disable `TCP_NODELAY` Nagle buffering on `videoSock`, `audioSock`, and `ctrlSock` for minimal input and frame latency.
