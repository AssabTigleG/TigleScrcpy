# AI_SLOP.md — Prohibited Engineering Anti-Patterns

1. Never include C++ STL headers (`<string>`, `<vector>`, `<filesystem>`) or enable `/EHsc` or `/GR` in TigleScrcpy source files.
2. Never bundle `FFmpeg`, `SDL2`, or `adb.exe` binaries when Windows Media Foundation, D3D11, `winmm.dll`, and PATH `adb.exe` cover the pipeline.
3. Never pass macroblock-padded `MF_MT_FRAME_SIZE` dimensions (`720x1552`) as `INJECT_TOUCH_EVENT` `screenSize`; `scrcpy-server` silently drops touch events unless `screenSize` matches the active display dimensions (`720x1544`).
4. Never render uncropped padded `NV12` decoder surfaces without setting `VideoProcessorSetStreamSourceRect` to active display bounds, which produces a green bottom bar.
5. Never release `nv12Tex` inside `ResizeVideoRenderer`; release only `vpOutView` so `WM_SIZE` and `WM_PAINT` repaint the frozen frame without flashing black.
6. Never let `WM_SYSCHAR` fall through to `DefWindowProcW` when `Alt+Key` shortcuts are handled, causing Windows system beeps.
7. Never leave `TigleScrcpy.exe` running when invoking `build.bat`, causing `LNK1104` link failures.
8. Never use ad-hoc shell scripts (`sed`, `python -c`, PowerShell `-replace`) to edit source files; use `edit_file` or `write_file`.
9. Never handle `Alt+Enter` borderless fullscreen without calling `MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER)` on the DXGI swap chain, or DXGI exclusive fullscreen will lock the window.
10. Never include `<windows.h>` before `<winsock2.h>` in Winsock2 source files.
11. Never auto-launch mirror windows from a device watcher without tracking per-serial `dismissed` state until disconnect or passing `--once` to the child process.
12. Never read a `DXGI_SWAP_EFFECT_DISCARD` backbuffer after `Present()` without re-rendering first, or pass a `32-bpp` `DIBSection` directly to `SetClipboardData(CF_BITMAP, ...)` instead of a `CreateCompatibleBitmap` DDB with `0xFF` alpha.
13. Never use modal `MessageBoxW` for Dark Mode help/shortcut overlays; render a non-blocking Dark Mode popup clamped to `MONITORINFO::rcWork`.
