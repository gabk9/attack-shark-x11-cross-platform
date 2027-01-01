# Changelog

Notable changes to Attack Shark X11 Cross-Platform are recorded here.

## 1.1.0 - 2027-01-01

### Added

- Native macOS IOKit HID backend, hardware-tested on Sequoia with the 2.4 GHz receiver and wired mode. Intermittent report acknowledgements were recovered by the existing retry logic.
- macOS app-bundle and DMG release packaging, using the bundled macOS application icon.
- OS-qualified, version-free release artifact names for Linux, Windows, and macOS.

### Changed

- macOS normal builds now produce the extensionless executable in `build/`; packaging outputs are generated separately under `dist/macos/`.
- macOS menu-bar behavior now restores the window only through the **Show** action.
- macOS auto-start now uses a per-user LaunchAgent instead of the Linux `.desktop` autostart format.

### Removed

- FreeBSD support is no longer planned.

## 1.0.2 - 2026-12-08

### Changed

- Apply Settings sends the full current configuration on every click, even when no settings have changed in the app.
- Each feature report gets up to three attempts (the initial attempt plus up to two retries) before the apply operation fails.

## 1.0.1 - 2026-12-07

### Changed

- Removed automatic writes to the mouse. Settings edits and loaded profiles now require an explicit click on **Apply Settings**.
- Loading a profile updates the app's configuration without applying it to the device.

### Fixed

- Clicking a slider track now jumps directly to the clicked value instead of moving by one page step.

## 1.0.0 - 2026-12-06

### Added

- Native Windows HID support for the mouse over wired USB and the 2.4 GHz receiver.
- Windows portable ZIP and per-user installer packaging, including the application icon and required runtime dependencies.
- Windows battery and charging status, and automatic switching between wired and wireless connections.
- Linux Debian, Arch Linux, and AppImage packaging.

### Changed

- Standardized the application executable name to `attack-shark-x11` on Linux and Windows.
- Debounced slider, DPI, polling-rate, and LED-mode changes so rapid edits are applied after 350 ms without further interaction.
- Prevented configuration input while settings are being written to the mouse.
- Added pacing between HID feature reports to reduce failures when settings are applied in quick succession.

### Fixed

- Prevented the Windows packaging dependency scan from spending excessive time converting paths for system DLLs; added scan progress output.
- Embedded the Windows application icon and built the Windows executable without a console window.
- Kept combo-box label text from shifting when opening a selection popup.

### Limitations

- Configuration over Bluetooth LE is not implemented.
- Macro support is not implemented.
- macOS and FreeBSD backends are not implemented.
