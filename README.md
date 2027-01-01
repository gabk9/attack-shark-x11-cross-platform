# Attack Shark X11 Cross-Platform Configuration Tool

![UI Demo](./assets/ui_demo.png)

<div align="center">
    <p><em>Note: Images may be outdated as the project is under continuous development.</em></p>
</div>

---

A cross-platform configuration utility for the **Attack Shark X11 wireless gaming mouse**. This project aims to provide an open-source alternative to the official Windows configuration software, allowing users to configure their mouse across multiple operating systems.

Originally developed from the open-source [Attack Shark X11 Linux](https://github.com/iago-fragnan/attack-shark-x11-linux) project, Attack Shark X11 Cross-Platform has evolved into an independent cross-platform configuration utility.

The project preserves the original Linux implementation while introducing native Windows and macOS backends, expanded packaging support, and platform-specific improvements. It maintains compatibility with the independently reverse-engineered HID communication protocol.

## Supported Platforms

| Platform | Status |
|----------|--------|
| Linux | Original implementation |
| Windows | Native HID backend and portable/installer packages tested with wired USB and the 2.4 GHz receiver |
| macOS | IOKit HID backend tested on Sequoia with the 2.4 GHz receiver and wired mode |
| FreeBSD | Not planned |

Feature availability and device behavior may vary by operating system. Bluetooth LE configuration is not implemented.
Changing options or loading a profile only updates the app's saved configuration; nothing is sent to the mouse until you click **Apply Settings**.

### Configuration connection modes

The configuration protocol described in this repository uses wired USB or the 2.4 GHz USB receiver. Bluetooth LE configuration is not implemented; using the mouse over Bluetooth for pointer input does not mean the app can apply settings over BLE.

## Disclaimer

This is an independent, community-driven project. It is not affiliated with, endorsed by, or supported by Attack Shark, Guangzhou Shijunxingcheng Electronics Technology Co., Ltd., or PixArt Imaging Inc.

No original driver source code is used. The communication protocols were independently reverse engineered. All trademarks and product names belong to their respective owners and are used solely for identification purposes.

## Installation

### Linux

**Build from source:**

```sh
git clone https://github.com/gabk9/attack-shark-x11-cross-platform.git
cd attack-shark-x11-cross-platform
cmake -S . -B build
cmake --build build
./build/attack-shark-x11
```

**Create a Debian package:**

Install CMake, a C++ compiler, the Qt 5 or Qt 6 development packages (Widgets
and DBus), and `dpkg-deb`. Then run:

Use a Linux-specific build directory rather than the Windows `build/` directory:
CMake caches absolute paths and the build generator, so a cache cannot be reused
between Windows and WSL.

```sh
cmake -S . -B build/linux-deb
cmake --build build/linux-deb --parallel
cpack --config build/linux-deb/CPackConfig.cmake -G DEB
```

The package is written to `dist/linux/`. Debian/Ubuntu users can install the
`.deb` with `sudo apt install ./dist/linux/attack-shark-x11-x86_64.deb`.
The package installs the desktop launcher, application icon, and udev rules.

**Create an Arch package:**

With `makepkg` and the base development tools installed, run these commands
from the repository root:

```sh
repo_root="$(pwd)"
build_dir="$HOME/attack-shark-x11-arch-build"
mkdir -p "$repo_root/dist/linux" "$build_dir"
cp "$repo_root/packaging/linux/arch/PKGBUILD" "$build_dir/PKGBUILD"
cd "$build_dir"
PKGDEST="$repo_root/dist/linux" makepkg --syncdeps --cleanbuild --force
arch_pkg="$(find "$repo_root/dist/linux" -maxdepth 1 -type f -name 'attack-shark-x11-git-*-x86_64.pkg.tar.zst' -print -quit)"
[[ -n "$arch_pkg" ]] || { printf 'Built Arch package not found\n' >&2; exit 1; }
mv -f "$arch_pkg" "$repo_root/dist/linux/attack-shark-x11-x86_64.pkg.tar.zst"
```

This places the built package as
`attack-shark-x11-x86_64.pkg.tar.zst` in `dist/linux/`.
`--force` allows rebuilding over an existing package with the same version.
The package is built from the latest `main` branch. In WSL, the build directory
is kept on the Linux filesystem to avoid cleanup issues when the repository is
under `/mnt/c`.

**Create an AppImage:**

On Arch Linux or Arch WSL, install the build dependencies and build the package:

```sh
sudo pacman -S --needed base-devel cmake qt6-base
bash packaging/linux/build-appimage.sh
```

The AppImage and a separate `70-attackshark.rules` file are written to
`dist/linux/`. AppImages cannot install udev rules: install the rule manually
and reconnect the mouse to grant device access:

```sg
sudo install -Dm644 dist/linux/70-attackshark.rules /etc/udev/rules.d/70-attackshark.rules
sudo udevadm control --reload-rules
sudo udevadm trigger
```

Build on the oldest Linux distribution you intend to support, since the system
glibc is not bundled.

Prebuilt packages will be linked from the project's [GitHub Releases](https://github.com/gabk9/attack-shark-x11-cross-platform/releases) page when published.

### Windows

**Build from source** in a configured Qt 6 and CMake environment:

```powershell
git clone https://github.com/gabk9/attack-shark-x11-cross-platform.git
cd attack-shark-x11-cross-platform
cmake -S . -B build
cmake --build build --parallel
.\build\attack-shark-x11.exe
```

To create the portable ZIP and per-user installer, install Inno Setup 6, make sure Qt's `windeployqt` is available on `PATH`, and run:

```powershell
.\packaging\windows\build-release.ps1
```

The script writes the portable folder,
`attack-shark-x11-x86_64-portable.zip`, and
`attack-shark-x11-x86_64-installer.exe` under `dist\windows\`. These
local build artifacts are not published automatically.

### macOS

Install Xcode Command Line Tools, CMake 3.21.1 or later, and Qt 6 with the
Widgets module. For example, with MacPorts and Qt 6.10:

```sh
xcode-select --install
sudo port install cmake qt610-qtbase
```

Configure and build from the repository root with Qt's CMake wrapper. It
selects the installed Qt automatically; the project's CMake configuration
defaults the deployment target to macOS 13:

```sh
/opt/local/libexec/qt6/bin/qt-cmake -S . -B build
cmake --build build --parallel
./build/attack-shark-x11
```

If Qt is installed somewhere other than MacPorts, use that installation's
`qt-cmake` wrapper or pass its prefix with `-DCMAKE_PREFIX_PATH`. This project
uses CMake; `qmake` is not the project build command. The deployment target is
macOS 13 (Ventura), but the macOS backend has only been hardware-tested on
Sequoia, so Ventura compatibility has not been validated.

**Create a macOS DMG:**

With MacPorts Qt 6.10 installed, run:

```sh
./packaging/macos/build-release.sh
```

The script builds the extensionless executable in `build/`, then creates an
architecture-qualified app bundle such as
`dist/macos/attack-shark-x11-x86_64.app` with
`packaging/macos/icons/attack-shark-x11.icns`, runs `macdeployqt`, and writes
the corresponding architecture-qualified DMG. Set `QT_ROOT` to another Qt
prefix when Qt is not installed through MacPorts.

## Documentation

Technical documentation and reverse-engineering reports are available in the [`docs/`](docs/README.md) directory.

- [Changelog](changelog.md): Project changes and release notes.
- [Reverse Engineering Report](docs/REVERSE_ENGINEERING.md): Historical analysis of the vendor software, device reports, and the original Linux implementation.
- [HID Protocol Reference](docs/hid-protocol.md): Observed Feature and Input Report layouts, checksums, DPI encoding, and battery/charging telemetry.

The reverse-engineering report distinguishes historical Linux-specific details from current shared UI and HID behavior. Windows uses the native HID API; Linux uses hidraw; macOS uses IOKit. The macOS backend has been tested on Sequoia with the 2.4 GHz receiver and wired mode; Ventura has not been validated.

## Feature coverage

The original Linux implementation includes:

- [x] Polling Rate Configuration
- [x] DPI Configuration
- [x] LED Color Control
- [x] Manually apply user-selected settings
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
  - [x] Load
  - [x] Save
  - [x] Create
- [x] Device Selection
- [x] Automatic Startup
- [x] Low Battery Notification
- [ ] Macro Support

Windows has been hardware-tested over wired USB and 2.4 GHz, and the portable ZIP and installer have been built and smoke-tested. Feature parity is not complete. Bluetooth LE configuration and macro support are not implemented.

## Development Goals

- [x] Original Linux implementation
- [x] Native Windows HID backend tested over wired and 2.4 GHz connections
- [x] Windows portable ZIP and installer packaging
- [x] Native macOS IOKit HID backend tested on Sequoia with the 2.4 GHz receiver and wired mode
- [ ] Bluetooth LE configuration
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

