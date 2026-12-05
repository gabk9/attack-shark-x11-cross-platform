# Attack Shark X11 Technical Documentation

This directory contains protocol notes and findings from reverse engineering the Attack Shark X11 mouse and its vendor configuration software.

## Documents

- [Reverse Engineering Report](REVERSE_ENGINEERING.md): Historical findings about the vendor software, device behavior, and the original Linux implementation. Linux-specific implementation details are identified as such.
- [HID Protocol Reference](hid-protocol.md): Observed report layouts, checksums, DPI encoding, and battery/charging telemetry for wired USB and the 2.4 GHz receiver.

These documents describe observed behavior and may not cover every firmware revision. Bluetooth LE configuration is outside their scope.
