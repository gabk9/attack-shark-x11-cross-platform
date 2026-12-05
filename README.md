# Attack Shark X11 — Cross-Platform Configuration Tool

![UI Demo](./assets/ui_demo.png)

<div align="center">
    <p><em>Note: Images may be outdated as the project is under continuous development.</em></p>
</div>

---

A cross-platform configuration utility for the **Attack Shark X11 wireless gaming mouse**. This project aims to provide an open-source alternative to the official Windows configuration software, allowing users to configure their mouse across multiple operating systems.

Originally developed as a Linux-focused project, this fork expands the scope to support additional platforms while preserving the original functionality and building upon the existing reverse-engineered HID communication protocol.

## Supported Platforms

| Platform | Status                                 |
|----------|----------------------------------------|
| Linux    | <badge>Original implementation</badge> |
| Windows  | Native HID backend hardware-tested for wired and 2.4 GHz; final regression and release validation pending |
| macOS    | Planned                                |
| FreeBSD  | Planned                                |

Platform support will be introduced progressively. Compatibility and feature availability may vary between operating systems.

### Configuration connection modes

The implemented configuration protocol uses wired USB or the 2.4 GHz USB receiver. Bluetooth LE configuration is not implemented on Linux or Windows; using the mouse over Bluetooth for pointer input does not mean the app can apply settings over BLE.

## Disclaimer

This is an independent, community-driven project. It is not affiliated with, endorsed by, or supported by Attack Shark, Guangzhou Shijunxingcheng Electronics Technology Co., Ltd., or PixArt Imaging Inc.

No original driver source code is used. The communication protocols were independently reverse engineered. All trademarks and product names belong to their respective owners and are used solely for identification purposes.

## Installation

Installation instructions will be provided for each supported operating system as platform support becomes available.


### Linux

**Build from source (Recommended):**

```sh
git clone https://github.com/gabk9/attack-shark-x11-cross-platform.git
cd attack-shark-x11-cross-platform
cmake -S . -B build
cmake --build build
./build/attack-shark-x11
```

Prebuilt packages can be obtained from the project's [Releases](releases) page, when available.

### Windows

**Building from source:**


```powershell
git clone https://github.com/gabk9/attack-shark-x11-cross-platform.git
cd attack-shark-x11-cross-platform
cmake -S . -B build
cmake --build build --parallel
.\build\attack-shark-x11.exe
```

## Documentation

Technical documentation and reverse-engineering reports are available in the [`docs/`](docs/) directory.

- [Reverse Engineering Report](docs/REVERSE_ENGINEERING.md): Analysis of the official Windows driver (`AttackShark.exe` / `hiddriver_3.dll`), assembly disassembly snippets, hardware ACK packets, battery ADC steps, and physical button synchronization.
- [HID Protocol Reference](docs/PROTOCOL.md): Low-level 64-byte Feature Report layouts, 16-bit Big-Endian checksum calculations, PAW3311 step tables, and asynchronous Input Reports.

Additional platform-specific documentation will be added as implementations become available.

## Features

The following features are implemented in the original Linux version:

- [x] Polling Rate Configuration
- [x] DPI Configuration
- [x] LED Color Control
- [x] Apply User-Selected Settings
- [x] Battery Percentage Monitoring
- [x] Display Current Applied Settings on Startup
- [x] Battery Charging Indicator
- [x] Power Management & Standby Control
- [x] Key Response Time
- [x] Ripple Control
- [x] Angle Snapping
- [x] Automatic Device Selection
- [x] Custom Settings Window
- [x] Minimize to System Tray
- [x] Profiles
  - [x] Apply
  - [x] Save
  - [x] Create
- [x] Device Selection
- [x] Automatic Startup
- [x] Low Battery Notification
- [ ] Macro Support

Feature availability on other operating systems will depend on their respective implementations.

## Development Goals

- [x] Original Linux implementation
- [ ] Bluetooth support
- [ ] Shared cross-platform architecture
- [ ] Windows support
- [ ] macOS support
- [ ] FreeBSD support
- [ ] Unified HID communication layer
- [ ] Cross-platform build and packaging
- [ ] Feature parity across supported platforms

## Acknowledgements

This project builds upon the work and research of the open-source community.

- **[iago-fragnan/attack-shark-x11-linux](https://github.com/iago-fragnan/attack-shark-x11-linux)** — Original Linux configuration utility and project foundation.
- **[HarukaYamamoto0/attack-shark-x11-driver](https://github.com/HarukaYamamoto0/attack-shark-x11-driver/)** — Additional reverse-engineering research and protocol references.
- Flaticon — Lightning and Settings icons.
- All contributors and users who help improve the project.

Special thanks to Iago for allowing this project to evolve into a separate cross-platform initiative.

## License

This project is licensed under the Apache License 2.0. See the [LICENSE](LICENSE) file for details.

