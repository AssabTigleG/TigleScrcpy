# AGENTS.md — TigleScrcpy

Ultra-lightweight native Win32/C++20 zero-CRT Android screen mirror & control client (`bin/TigleScrcpy.exe`, ~37 KB + `bin/scrcpy-server` `v5.0.1`, zero CRT DLL dependencies).

---

## Mandatory Engineering Invariants

1. **Zero-CRT & Minimal Footprint**: Never introduce C++ STL (`<string>`, `<vector>`, `<filesystem>`), `/EHsc`, `/GR`, `FFmpeg`, `SDL2`, or CRT runtime DLLs; use `strutil.hpp`, `crt_stubs.cpp`, Media Foundation (`mfplat.dll`), D3D11 (`d3d11.dll`), `winmm.dll`, and Winsock2 (`ws2_32.dll`).
2. **Verify Every Change**: Every code edit must compile cleanly with zero warnings via `.\build.bat` (stopping any running `TigleScrcpy.exe` first), pass `dumpbin /imports` verification (OS DLLs only), and pass `.\bin\TigleScrcpy.exe --help`.
3. **Preserve User Governance**: Read `.agent/learning.md` and `.agent/rules/` before modifying ADB, Media Foundation/D3D11 rendering, `scrcpy` wire protocol, input, or build files.

---

## Critical Commands

| Task | Command |
| :--- | :--- |
| **Build Release (`TigleScrcpy.exe`)** | `Stop-Process -Name TigleScrcpy -ErrorAction SilentlyContinue; .\build.bat` |
| **CMake Build** | `cmake -B build && cmake --build build --config Release` |
| **Check Binary Size** | `(Get-Item bin\TigleScrcpy.exe).Length` |
| **Verify Zero-CRT Imports** | `dumpbin /imports bin\TigleScrcpy.exe \| findstr /i .dll` |
| **Test CLI Help** | `.\bin\TigleScrcpy.exe --help \| Out-String` |

---

## Architectural Rules Index

| Rule File | Scope |
| :--- | :--- |
| [`.agent/rules/code_intelligence.md`](file:///c:/Users/AssabTigle/Documents/GitHub/C++%20Projects/TigleScrcpy/.agent/rules/code_intelligence.md) | File editing tools, AST-first refactors, non-redundant reading |
| [`.agent/rules/concise_communication.md`](file:///c:/Users/AssabTigle/Documents/GitHub/C++%20Projects/TigleScrcpy/.agent/rules/concise_communication.md) | Ultra-concise responses, clickable `file:///` links, zero fluff |
| [`.agent/rules/win32_invariants.md`](file:///c:/Users/AssabTigle/Documents/GitHub/C++%20Projects/TigleScrcpy/.agent/rules/win32_invariants.md) | Zero-CRT `/NODEFAULTLIB`, Media Foundation NV12 crop, D3D11 VideoProcessor, `scrcpy v5.0.1` wire contract |
| [`.agent/learning.md`](file:///c:/Users/AssabTigle/Documents/GitHub/C++%20Projects/TigleScrcpy/.agent/learning.md) | Chronological engineering lessons |
| [`AI_SLOP.md`](file:///c:/Users/AssabTigle/Documents/GitHub/C++%20Projects/TigleScrcpy/AI_SLOP.md) | Prohibited code and build anti-patterns |

---

## Module Architecture

- `src/main.cpp` — `wWinMainCRTStartup`, CLI parser, device picker modal, Dark Mode window, `WM_SIZING` aspect lock, `Alt+T` pin, `Alt+F`/`Alt+Enter` fullscreen, mouse/keyboard/clipboard/drag-drop handlers, and video/audio/control threads.
- `src/decoder.cpp` & `src/decoder.hpp` — Media Foundation `CMSH264DecoderMFT` + D3D11 `ID3D11VideoProcessor` `NV12` renderer with active display aperture cropping and zero-gap `PresentLastFrame`.
- `src/protocol.cpp` & `src/protocol.hpp` — `scrcpy v5.0.1` Winsock2 socket handshake (`video`, `audio`, `control`) and big-endian control serializer.
- `src/adb.cpp` & `src/adb.hpp` — `adb.exe` auto-discovery, device enumeration, `--tcpip` wireless pairing, `adb reverse`, server launch, and `.apk`/file transfer.
- `src/strutil.hpp` & `src/crt_stubs.cpp` — Inline Win32 string/UTF-8/bitrate helpers and non-`/GL` `memset`/`memcpy`/`memcmp`/`_fltused` stubs.
