# Learnings

Engineering conventions distilled from TigleScrcpy development and verification. Points are strictly chronological, single-sentence imperatives without categorical subheadings.

## 2026-12-07

1. Define `extern "C" int _fltused = 1;` in `src/crt_stubs.cpp` when using `float` values for touch pressure or scroll delta under `/NODEFAULTLIB`.
2. Separate `CMSH264DecoderMFT` macroblock-padded surface dimensions (`MF_MT_FRAME_SIZE`, e.g. `720x1552`) from active display dimensions (`SetVideoDisplaySize`, `720x1544`) and crop `VideoProcessorSetStreamSourceRect` to active bounds to eliminate bottom green NV12 padding bars.
3. Return `displayW`/`displayH` from `GetVideoDimensions` so `INJECT_TOUCH_EVENT` and `INJECT_SCROLL_EVENT` send the exact video size expected by `scrcpy-server`.
4. Split `ReleaseVpOutputView` from `ReleaseVpTextures` so `ResizeVideoRenderer` preserves `nv12Tex` across `SwapChain->ResizeBuffers` and repaints the last decoded frame in `WM_SIZE` and `WM_PAINT`.
5. Handle `WM_SIZING` using `AdjustWindowRectEx` border padding to lock dragged window bounds to `displayW:displayH` whenever `g_fullscreen` is false.
6. Accept `scrcpy-server` `v5.0.1` reverse sockets in `videoSock` -> `audioSock` -> `ctrlSock` order, reading the 64-byte `deviceName` only on `videoSock` and playing `"raw"` (`0x00726177`) 48 kHz stereo PCM via `waveOutOpen`.
7. Suppress `WM_SYSCHAR` when `VK_MENU` is pressed so `Alt+H/B/S/P/O/T/F/Enter` shortcuts never trigger Windows system beeps.
8. Stop any running `TigleScrcpy.exe` instance before running `build.bat` so `link.exe` can overwrite `bin\TigleScrcpy.exe` without `LNK1104`.

## 2026-12-08

9. Call `MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER)` on the DXGI swap chain before handling `Alt+Enter` borderless fullscreen and ignore auto-repeat (`(lParam & (1 << 30)) != 0`) on `Alt` shortcuts.
10. Discover HEVC decoders dynamically via `MFTEnumEx` (`MFVideoFormat_HEVC`, `4M` default) and fall back to H.264 before launching `scrcpy-server` when no HEVC MFT is installed.
11. Split `waveOut` PCM audio into `4096`-byte `WAVEHDR` chunks and skip writing when `>3` slots (`~64 ms`) are in flight to prevent audio lag buildup.
12. Include `<winsock2.h>` before `<windows.h>` in every translation unit that uses Winsock2 APIs to avoid `winsock.h` vs `ws2def.h` redefinition errors.
13. Auto-increment local reverse listen ports (`27183..27198`) in `StartListenSocket` and track `127.0.0.1:5037` `host:track-devices` with a per-serial `dismissed` flag so closing a mirror window never re-launches until unplugged.
14. Default no-argument launches (`argc <= 1`) to Tray Watch Mode and spawn child mirror windows with `--once` so double-clicking `TigleScrcpy.exe` never recurses.
15. Host the D3D11 swap chain in a child `g_hwndVideo` window beside the `36 px` `BS_OWNERDRAW` toolbar (`WM_SIZING` min height `480 px`), and use a non-blocking Dark Mode popup (`ShortcutsWndProc`) clamped to `MONITORINFO::rcWork` for `F1` shortcuts.
16. Implement pinch-to-zoom around the cursor (`Ctrl+Wheel` 5-step `SendPinchPair` across `24..144 px`) and click-anchor `(g_pinchAnchorX, g_pinchAnchorY)` rather than mirroring across screen center.

## 2026-12-09

17. Re-blit `nv12Tex` via `VideoProcessorBlt` before `CopyResource` under `DXGI_SWAP_EFFECT_DISCARD`, force `0xFF` alpha, and convert to a DDB (`CreateCompatibleBitmap` + `SetDIBits`) for `SetClipboardData(CF_BITMAP, ...)` so all Windows apps can paste screenshots.
18. Compile multi-size (`16`/`32`/`48`) `.ico` resources via `rc.exe` into `bin\resource.res` and bind `IDI_TIGLESCRCPY` to `WNDCLASSEXW` and `NOTIFYICONDATAW`.
