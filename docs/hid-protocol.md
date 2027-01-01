# Attack Shark X11 HID Protocol Reference

This document records observed USB HID reports for the **Attack Shark X11** (Beken BK2535 chipset / PixArt PAW3311). It focuses on report contents, not operating-system APIs; transport and device-discovery details are platform-specific.

---

## 1. Device Identifiers

* **Vendor ID (VID)**: `0x1D57`
* **Product ID Wireless (PID)**: `0xFA60`
* **Product ID Wired/Charging (PID)**: `0xFA61`
* **Legacy Wired PID**: `0xFA55`
* **Target Interface**: `bInterfaceNumber == 2` (Vendor Configuration Interface)
* **Report channels**:
  * Configuration: USB Feature Reports sent to the vendor configuration interface.
  * Notifications: Interrupt Input Reports received from that interface.

The report formats documented here apply to wired USB and the 2.4 GHz USB receiver. Bluetooth LE uses a separate GATT transport; its configuration command format is not established here. Linux accesses the interface through hidraw, Windows uses its native HID backend, and macOS uses IOKit. When macOS does not expose the USB interface number, the backend identifies the X11 configuration collection by its Feature Report capacity and required input-report size. The macOS backend has been tested on Sequoia with the 2.4 GHz receiver and wired mode; Ventura has not been validated.

---

## 2. Feature Reports (Host $\rightarrow$ Mouse)

### 2.1 Report `0x04`: Sensor and DPI Profile Configuration (56-byte payload)

The application builds a 56-byte payload to configure the DPI stages, active stage, and sensor options. On Windows and macOS, the payload is zero-padded to the Feature Report length advertised by the HID collection before it is sent; on Linux, the 56-byte payload is sent directly. Acknowledged, padded writes have been verified on macOS Sequoia with the 2.4 GHz receiver.

```
Byte 00: 0x04              (Report ID)
Byte 01: 0x38              (Vendor header byte)
Byte 02: 0x01              (Sensor mode)
Byte 03: Angle Snap        (0x00=off, 0x01=on)
Byte 04: Ripple Control    (0x00=off, 0x01=on)
Byte 05: 0x1F              (Enable mask for the five configurable stages)
Byte 06..07: Stage mask    (Duplicate mask; bits 0..4 flag configured DPI > 12,000; bit 5 is set for stage 6)
Byte 08..12: DPI values    (Five step bytes computed via the kDpiStepTable)
Byte 13: 0x81              (Fixed stage 6 DPI encoding: 22,000 DPI)
Byte 14..15: 0x00, 0x00    (Reserved)
Byte 16..20: Range flags   (One flag per configurable stage for 10,100..12,000 or 20,100..22,000 DPI)
Byte 21: 0x01              (Fixed high-stage flag for stage 6)
Byte 22..23: 0x00, 0x00    (Reserved)
Byte 24:     Active Stage  (1-based index of the active stage: 0x01..0x05)
Byte 25..48: Stage Colors  (8 RGB triplets for the colors associated with DPI stages 1..8)
             - Stage 1: 0xFF, 0x00, 0x00 (Red)
             - Stage 2: 0x00, 0xFF, 0x00 (Green)
             - Stage 3: 0x00, 0x00, 0xFF (Blue)
             - Stage 4: 0xFF, 0xFF, 0x00 (Yellow)
             - Stage 5: 0x00, 0xFF, 0xFF (Cyan)
             - Stage 6: 0xFF, 0x00, 0xFF (Purple, default)
             - Stage 7: 0xFF, 0x80, 0x00 (Orange, default)
             - Stage 8: 0xFF, 0xFF, 0xFF (White, default)
Byte 49:     LOD           (Lift-Off Distance: 0x02 = 2mm, 0x01 = 1mm)
Byte 50..51: Checksum 16   (Big-Endian 16-bit sum of bytes 3..49 inclusive)
Byte 52..55: 0x00 ...      (Zero padding in the generated payload)
```

The payload layout above is implemented in [`buildDpiAndSensorReport`](../src/device/attackshark_device.cpp). Windows and macOS may add further zero padding to match the collection's advertised report length; padded macOS writes were acknowledged during Sequoia receiver testing.

#### 16-bit Big-Endian Checksum Calculation:
```c
uint16_t sum = 0;
for (int i = 3; i <= 49; ++i) {
    sum += packet[i];
}
packet[50] = (sum >> 8) & 0xFF; // MSB
packet[51] = sum & 0xFF;        // LSB
```

#### PAW3311 Sensor DPI Encoding Table (`kDpiStepTable`):
The values are not linear. Examples of common values:
* `400 DPI` $\rightarrow$ `0x09`
* `800 DPI` $\rightarrow$ `0x12`
* `1200 DPI` $\rightarrow$ `0x1B`
* `1600 DPI` $\rightarrow$ `0x25`
* `2400 DPI` $\rightarrow$ `0x38`
* `3200 DPI` $\rightarrow$ `0x4B`
* `6400 DPI` $\rightarrow$ `0x97`
* `10000 DPI` $\rightarrow$ `0xEB`

---

### 2.2 Report `0x05`: RGB Lighting, Sleep Timer, and Debounce (15 Bytes)

Sent to set the RGB LED mode, the static/breathing color, the power-saving parameters, and the key response time.

```
Byte 00: 0x05              (Report ID)
Byte 01: 0x0F              (LED Vendor command)
Byte 02: 0x01              (Zone ID)
Byte 03: LED Mode          (0x00=Off, 0x10=Static, 0x20=Breathing, 0x30=Neon, 0x40=Color Breathing, 0x50=Static DPI, 0x60=Breathing DPI)
Byte 04: Speed and Bucket  ((bucket << 4) | (speed & 0x0F), speed = 1..8)
Byte 05: Brightness/Sleep  (((0x08 + deepSleep * 0x10) & 0xF0) | (brightness & 0x0F), brightness = 1..8)
Byte 06: R Color           (0x00..0xFF)
Byte 07: G Color           (0x00..0xFF)
Byte 08: B Color           (0x00..0xFF)
Byte 09: Sleep Timer       (sleepTimeMin * 2, from 1 to 30 minutes)
Byte 10: Debounce Time     (((keyResponseTimeMs - 4) / 2) + 2, from 4 to 50 ms)
Byte 11: Checksum High     ((sum >> 8) & 0xFF, 16-bit Big-Endian sum of bytes 3..10)
Byte 12: Checksum Low      (sum & 0xFF)
Byte 13..14: 0x00, 0x00    (Padding)
```

#### Supported LED Modes:
1. `0x00` - **Disabled / Off**: LED completely off.
2. `0x10` - **Static**: Solid fixed custom RGB color (Bytes 6..8).
3. `0x20` - **Breathing**: Single custom RGB color breathing effect (Bytes 6..8).
4. `0x30` - **Neon**: Continuous color spectrum cycle / automatic rainbow.
5. `0x40` - **Color Breathing**: Cyclic multicolor breathing with gradual color transitions.
6. `0x50` - **Static DPI**: Steady light with the color associated with the active DPI level (S1=Red, S2=Green, S3=Blue, S4=Yellow, S5=Cyan).
7. `0x60` - **Breathing DPI**: Breathing effect with the color associated with the active DPI level.

#### 16-bit Big-Endian Checksum Calculation:
```c
uint16_t sum = 0;
for (int i = 3; i <= 10; ++i) {
    sum += packet[i];
}
packet[11] = (sum >> 8) & 0xFF; // MSB
packet[12] = sum & 0xFF;        // LSB
```

---

### 2.3 Report `0x06`: Polling Rate (9-byte payload)

Sent to set the USB sampling frequency. As with report `0x04`, Windows and macOS pad the payload to the HID collection's advertised Feature Report length; Linux sends these nine bytes. The macOS receiver test succeeded after the report's missing acknowledgment was recovered by the existing retry logic.

```
Byte 00..02: 0x06, 0x09, 0x01
Byte 03..04: Frequency payload
  - 125 Hz:  0x08, 0xF7
  - 250 Hz:  0x04, 0xFB
  - 500 Hz:  0x02, 0xFD
  - 1000 Hz: 0x01, 0xFE
Byte 05..08: 0x00, 0x00, 0x00, 0x00
```

### 2.4 Report `0x08`: Default Button Mapping (59-byte payload)

The explicit Apply action also sends a fixed default button mapping. The application does not currently expose button remapping controls.

```
Byte 00..02: 0x08, 0x3B, 0x01
Byte 03..54: 18 three-byte button slots; each slot's first byte is its action code
Byte 55..57: 0x00, 0x00, 0x00
Byte 58:     Checksum ((sum of bytes 2..57 - 1) & 0xFF)
```

Default actions are left click (`0x02`), right click (`0x03`), middle click (`0x04`), DPI cycle (`0x0D`), forward (`0x06`), backward (`0x05`), scroll up (`0x09`), and scroll down (`0x0A`). Other slots are disabled (`0x01`).

---

## 3. Asynchronous Input Reports (Mouse $\rightarrow$ Host)

Received asynchronously from the device's vendor configuration interface. Linux reads these reports from the corresponding `/dev/hidrawX` descriptor; macOS registers an IOKit input-report callback on the matched HID interface.

### 3.1 ACK Response to Host Commands
```
[0x03, 0x10 or 0x55, 0x50, <status>, <report_id>]
```
* `<status>`:
  * `0x00`: Success (command accepted and configuration applied).
  * `0x01`: Error / Invalid checksum / Value out of range.
* `<report_id>`: ID of the report to which the response refers (e.g., `0x04` for DPI).

An OS reporting that a Feature Report write succeeded only confirms that the HID transport accepted
the write. The application waits for a successful ACK matching the report ID before reporting a
configuration write as applied. A missing ACK or non-zero status means the setting was not confirmed.

Configuration changes are sent only when the user explicitly clicks **Apply Settings**. This sends
the complete configuration, including the default button mapping in report `0x08`; selecting or
editing options and loading a profile do not write to the mouse. Feature Report transmissions are
paced by at least 150 ms.

---

### 3.2 Physical DPI Button Press Notification
Observed on some firmware variants when the hardware DPI button is pressed:
```
[0x03, 0x10, 0x10, <stage_1_based>, 0x00]
```
* `<stage_1_based>`: Index of the selected stage (from `1` to `5`).
The current Qt application parses this notification only with the `0x10` vendor prefix. Other firmware variants may differ, so the app does not guarantee that its active-stage display will follow physical button presses.

---

### 3.3 Battery Telemetry and Charging State
Sent periodically by the mouse or when the electrical state changes:
```
[0x03, 0x10 or 0x55, 0x40, <state>, <level>]
```
* `<state>`:
  * `0x01`: **Discharging** (normal battery operation).
  * `0x02`: **Charging** (connected to the charging cable or dock).
  * `0x03`: **Fully Charged**. The application keeps the charging indicator active for this state.
* `<level>` depends on the vendor prefix:
  * With `0x10`, values `0x00`..`0x0A` represent 0..10 in 10% intervals; the application multiplies by 10.
  * With `0x55`, values `0x00`..`0x64` are used directly as percentages.

The application also keeps the charging indicator active while a wired device is selected, regardless of battery state.
