# TigleScrcpy

Ultra-lightweight (~51 KB) native Win32 / C++20 zero-CRT Android screen mirror & control client for Windows 10/11.

Instead of bundling FFmpeg, SDL2, and `adb.exe` (~25 MB+), **TigleScrcpy** uses built-in Windows **Media Foundation** (H.265/H.264), **Direct3D 11 VideoProcessor**, **`waveOut`** PCM audio, **Winsock2**, and your existing `adb.exe` alongside `scrcpy-server` (`v5.0.1`).

---

## Features

- **Zero-CRT Native Binary**: `~51.5 KB` standalone x64 executable (`0` CRT runtime DLL dependencies).
- **Hardware Video & Low-Latency Audio**:
  - Media Foundation H.265 (HEVC) default (`4 Mbps`) with automatic H.264 fallback (`8 Mbps`) + Direct3D 11 `NV12` rendering.
  - `48 kHz` stereo PCM audio via `waveOut` tuned with `4096`-byte chunks and backlog capping.
- **Auto-Connect Tray Watch Mode** *(Default on double-click)*:
  - Event-driven ADB `host:track-devices` listener (`0%` idle CPU) that auto-mirrors whenever an Android device connects.
  - Remembers dismissed sessions until unplugged, supports **Start with Windows**, and auto-increments ports (`27183–27198`) for multi-device mirroring.
- **Docked Side Toolbar & Window Controls**:
  - Collapsible `36 px` Dark Mode icon toolbar (`Alt+G`) with hover tooltips.
  - Zero-gap live resizing (`WM_SIZE`/`WM_PAINT`) with exact aspect-ratio lock (`WM_SIZING`).
  - Always-on-Top (`Alt+T`), Borderless Fullscreen (`Alt+F` / `Alt+Enter`), Live FPS/Bitrate HUD (`Alt+I`), and Instant D3D11 Clipboard Screenshot (`Alt+C`).
- **Full Input & File Transfer**:
  - Mouse touch/drag, wheel scroll, Right-click Back, Middle-click Home, and `Ctrl+Drag` pinch-to-zoom.
  - Direct keyboard text injection (`WM_CHAR`), navigation keys, and two-way clipboard sync (`Ctrl+V`).
  - Drag & drop `.apk` files to install (`adb install -r`) or any file to push to `/sdcard/Download/`.

---

## Requirements

- Windows 10 / 11 (x64)
- `adb.exe` on `PATH` or beside `TigleScrcpy.exe`
- `scrcpy-server` (`v5.0.1`) in the same folder as `TigleScrcpy.exe`
- Android device with **USB Debugging** enabled

---

## Quick Start

1. Download `TigleScrcpy.exe` and `scrcpy-server` from [Releases](https://github.com/AssabTigleG/TigleScrcpy/releases) into the same folder.
2. Double-click `TigleScrcpy.exe` to start **Tray Watch Mode** (auto-mirrors on connect; right-click the tray icon to toggle **Turn Screen Off (-S)** or **Start with Windows**).
3. For one-shot CLI usage, pass `--once` or any CLI flag:
   ```powershell
   .\TigleScrcpy.exe --once -m 1280 -b 4M --max-fps 60
   .\TigleScrcpy.exe --tcpip
   ```

---

## Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Left Click / Drag` | Touch & Swipe |
| `Ctrl + Drag` | Pinch-to-Zoom |
| `Right Click` | Android Back |
| `Middle Click` | Android Home |
| `Alt + H` / `B` / `S` | Home / Back / Recents |
| `Alt + P` / `O` / `Shift+O` | Power / Screen Off / Screen On |
| `Alt + Up` / `Down` / `M` | Volume Up / Down / Mute PC Audio |
| `Alt + R` / `N` | Rotate / Expand Notifications |
| `Alt + C` | Copy Screenshot to Clipboard |
| `Alt + T` | Always on Top (`[Pin]`) |
| `Alt + F` / `Alt + Enter` | Borderless Fullscreen |
| `Alt + G` | Toggle Side Toolbar |
| `Alt + I` | Toggle FPS / Bitrate / Codec HUD |
| `Ctrl + V` | Paste PC Clipboard to Android |

---

## CLI Flags

```text
TigleScrcpy.exe [-s serial] [-m max_size] [-b 4M] [--max-fps 60] [--codec h265|h264]
                [-S] [-t] [--tcpip [ip[:port]]] [-r out.h264] [--no-control] [--no-audio]
                [--watch | --once] [-h]
```

| Flag | Description |
| :--- | :--- |
| `-s`, `--serial <id>` | Target specific ADB device serial |
| `-m`, `--max-size <px>` | Limit max width/height (e.g. `1280`, `1920`) |
| `-b`, `--bit-rate <rate>` | Video bitrate (e.g. `4M`, `8M`, `4000000`) |
| `--max-fps <fps>` | Cap capture frame rate |
| `--codec <h265\|h264>` | Prefer H.265 (default if MFT available) or force H.264 |
| `-S`, `--turn-screen-off` | Turn phone screen off while mirroring |
| `-t`, `--stay-awake` | Keep device awake while plugged in |
| `--tcpip [ip[:port]]` | Switch USB device to Wi-Fi ADB or connect to `ip:port` |
| `--new-display [WxH[/DPI]]` | Launch a secondary virtual Android desktop (default `1920x1080/240`) |
| `-r`, `--record <file>` | Record raw H.264/H.265 stream to file |
| `--no-control` / `--no-audio` | Disable input forwarding or PC audio |
| `--watch` / `--once` | Run Tray Watch Mode (default) or single mirror session |

---

## Build from Source

Requires Visual Studio 2022 (MSVC x64) and Windows SDK:

```powershell
.\build.bat
```

Or with CMake:

```powershell
cmake -B build && cmake --build build --config Release
```
