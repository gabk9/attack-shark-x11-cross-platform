# Attack Shark X11 Reverse Engineering and Implementation Notes

**Target Hardware**: Attack Shark X11 Gaming Mouse (PixArt PAW3311 Sensor / Beken BK2535/BK52832 Controller)  
**Original Target Software**: `ATTACK SHARK X11 SOFT.exe` (Official Windows Version)  
**Historical Analysis Environment**: Linux (Distrobox Ubuntu 26.04 LTS on Bazzite / Fedora Atomic host)
**Project Origin**: `attack-shark-x11-linux`

> [!NOTE]
> This report preserves findings from the project's original Linux-focused investigation and distinguishes them from current behavior. Historical references to hidraw and Linux system paths describe the Linux backend. Current Qt UI behavior is shared; Windows uses the native HID API, Linux uses hidraw, and macOS uses IOKit. If macOS does not expose the USB interface number, the macOS backend identifies the configuration collection from its Feature Report capacity and input-report size. The macOS backend has been hardware-tested on Sequoia with the 2.4 GHz receiver and wired mode; Ventura has not been validated. Packet formats are based on observed hardware and may vary with firmware revisions.

---

## 1. Objective of the Analysis

The vendor configuration software analyzed for this report was a Win32 application. The original Linux-focused implementation initially used a preliminary driver (`hook.cpp`) that had several problems:
1. **Profiles and DPI not applied**: The mouse systematically rejected the commands, leaving the sensitivity unchanged even after pressing "Apply".
2. **Incorrect battery reading**: The interface reported inconsistent values (e.g., a fixed 10%, or 100% with no noticeable variation) and did not recognize the charging/discharging state.
3. **No synchronization of the physical DPI button in the original Linux driver**: Pressing the hardware button did not update the selected stage in that implementation.
4. **No handling of mixed Wired / Wireless 2.4G mode**: When the mouse is connected via USB cable for charging, it changes its USB Product ID and disables the 2.4G radio, blocking communication with the dongle.

Static and dynamic analysis of the vendor package was used to investigate these issues and document the device protocol. The cross-platform project now has separate platform-specific HID transport code.

---

## 2. Methodology and Tools Used

### 2.1 Extraction of the Installation Package
The official executable `ATTACK SHARK X11 SOFT.exe` is a compressed archive generated with **Inno Setup**. It was extracted using the `innoextract` utility:
```bash
innoextract -d /tmp/attack_shark_official "ATTACK SHARK X11 SOFT.exe"
```
The extraction revealed the complete application tree:
* `AttackShark.exe`: Main Win32 binary (developed in C++ with the DirectUI / DuiLib graphical framework).
* `hiddriver_*.dll`: Suite of low-level HID interface drivers (`hiddriver_1.dll` ... `hiddriver_18.dll`).
* `res/MS/`: Graphical definitions and XML functional constraints divided by model (`MS_1` .. `MS_18`).
* `res/MS/MS_3/`: Directory specifically associated with the Attack Shark X11.

### 2.2 Binary Analysis Tools
* `objdump -M intel -D`: 32-bit x86 disassembly of code sections (`.text`) and import/export tables (`.rdata`, `.edata`, `.idata`).
* `readelf` / `hexdump`: PE header analysis, RVA (Relative Virtual Address) computation, and mapping of file offsets.
* Python binary introspection script to locate hardware constants, HID packet signatures, and Windows API calls (`HidD_SetFeature`, `HidD_GetFeature`, `ReadFile`, `WriteFile`, `SetTimer`, `CProgressUI::SetValue`).
* Live tracing of USB HID reports through Linux hidraw (`ioctl(HIDIOCSFEATURE)` and reads from `/dev/hidraw*` nodes).

---

## 3. Device Identification and USB HID Architecture

### 3.1 USB Identifiers (VID / PID)
From the analysis of `AttackShark.exe` and the USB bus feedback via `sysfs`:
* **Vendor ID**: `0x1D57` (Beken Corporation).
* **Product ID Wireless Mode (2.4G Dongle)**: `0xFA60` (`Beken 2.4G Wireless Device`).
* **Product ID Wired Mode (USB Cable / Charging)**: `0xFA61` (`Beken USB Gaming Mouse`).

> [!NOTE]
> The old code incorrectly looked for `0xfa55` for wired mode. In reality, the Attack Shark X11 exposes the ID **`0xfa61`** when the USB cable is plugged in.

### 3.2 USB Interface Mapping
The USB receiver and the wired mouse expose 4 HID interfaces:
* `Interface 0` (`input0`): Standard mouse cursor (X/Y report, left/right/middle/side button clicks, wheel).
* `Interface 1` (`input1`): Consumer/multimedia keys and keyboard shortcuts.
* **`Interface 2` (`input2`, config)**: **Proprietary vendor interface**. It is the only endpoint enabled to receive configuration Feature Reports and to transmit asynchronous telemetry and hardware notification reports.
* `Interface 3` (`input3`): Diagnostic/firmware update interface.

The Linux backend must therefore open the `/dev/hidraw*` node associated with **`bInterfaceNumber == 2`**. Other operating systems use their own HID APIs to access the corresponding interface.

---

## 4. Reverse Engineering of the DPI Protocol (Report `0x04`)

### 4.1 The Cause of Packet Rejection (`03 10 50 01 04`)
In the legacy `hook.cpp` code, any DPI change was ignored by the cursor.
By monitoring the hardware responses, the mouse replied with:
```
03 10 50 01 04
```
In the Beken protocol:
* `buf[0] == 0x03`: Report ID 3 (ACK/Response).
* `buf[1] == 0x10`: Vendor Command.
* `buf[2] == 0x50`: Packet type = Acknowledgement.
* `buf[3] == 0x01`: **STATUS = ERROR / REJECTED**.
* `buf[4] == 0x04`: Report ID to which the ACK refers (DPI Report `0x04`).

The vendor disassembly and hardware tests exposed structural errors in the initial Linux driver's DPI packet. The current application-generated layout is:

### 4.2 Current Project-Generated DPI Packet (`Report 0x04`, 56-byte payload)

The current application constructs a 56-byte payload. Linux sends those 56 bytes; Windows and macOS zero-pad the payload to the Feature Report length advertised by the HID collection. The padded macOS write was acknowledged during Sequoia testing with the 2.4 GHz receiver.

| Byte Offset | Value / Function | Description |
|---|---|---|
| `0..2` | `0x04, 0x38, 0x01` | Report ID, vendor header byte, sensor mode |
| `3` | `0x00` or `0x01` | Angle Snap |
| `4` | `0x00` or `0x01` | Ripple Control |
| `5` | `0x1F` | Enable mask for five configurable stages |
| `6..7` | Stage mask | Duplicate mask; bits 0..4 indicate configured DPI above 12,000; bit 5 is set for stage 6 |
| `8..12` | Encoded DPI values | Five configurable DPI stages, encoded using `kDpiStepTable` |
| `13` | `0x81` | Fixed encoding for stage 6 at 22,000 DPI |
| `14..15` | `0x00, 0x00` | Reserved |
| `16..20` | High-stage flags | One flag per configurable stage for 10,100–12,000 and 20,100–22,000 DPI ranges |
| `21` | `0x01` | Fixed high-stage flag for stage 6 |
| `22..23` | `0x00, 0x00` | Reserved |
| `24` | Active Stage (`1..5`) | 1-based index of the currently selected configurable stage |
| `25..48` | Stage Colors | Eight RGB triplets for DPI stages 1..8 |
| `49` | `0x02` | Lift-Off Distance (LOD = 2 mm) |
| `50..51` | Big-Endian Checksum | 16-bit sum of bytes `3..49` inclusive |
| `52..55` | `0x00` ... | Zero padding in the generated payload |

This layout is implemented by [`buildDpiAndSensorReport`](../src/device/attackshark_device.cpp). Windows and macOS reports may be longer because they are padded to the collection's advertised report length; padded macOS writes were acknowledged during Sequoia receiver testing.

The initial Linux driver was corrected after hardware rejected its first DPI packet:
1. **Wrong position of the DPI bytes**: The old code placed the active stage at byte `8` and the DPI values at bytes `9..13`. The firmware requires the configurable DPI values starting at **offset `8`** and the active stage at **offset `24`**.
2. **Non-existent linear formula**: The PixArt PAW3311 sensor does not use a mathematical formula `(DPI / 50) + 1`. It uses a non-linear hardware calibration table (`kDpiStepTable`), where for example:
   * 400 DPI = `0x09`
   * 800 DPI = `0x12`
   * 1600 DPI = `0x25`
   * 10000 DPI = `0xEB`
3. **16-bit Big-Endian checksum**: The firmware validates packet integrity by computing the 16-bit arithmetic sum of bytes `3` through `49`. If the sum in bytes `50` and `51` does not exactly match `(sum >> 8) & 0xFF` and `sum & 0xFF`, the command is discarded with status `0x01`.

With the corrected report and checksum, the mouse responds with:
```
03 10 50 00 04
```
where `0x00` indicates **SUCCESS / COMMAND ACCEPTED**. The sensor sensitivity changes instantly.

---

## 5. Reverse Engineering of Asynchronous Hardware Notifications (Interrupt In)

In the original Linux implementation, opening the `/dev/hidraw*` descriptor in non-blocking mode and monitoring it with `QSocketNotifier` or `poll()` allowed the application to receive asynchronous packets without actively polling the device.

### 5.1 Physical DPI Button Press Notification (`0x1010`)
On firmware variants observed during reverse engineering, pressing the physical DPI button transmits a packet on the interrupt channel with the following signature:
```
[0x03, 0x10, 0x10, <stage_1_based>, 0x00]
```
In the `AttackShark.exe` binary, the main dispatcher routine at VMA `0x00496710` handles this event:
```x86asm
496719: cmp    al, 0x10                ; buf[1] == 0x10 (Vendor Prefix)
496721: and    eax, 0xff00             ; Mask the second command byte
496727: cmp    eax, 0x1000             ; buf[2] == 0x10 (DPI switch event)
49672c: jne    0x496782
49672e: mov    esi, DWORD PTR [ebp+0xc] ; esi = received stage (1-based: 1..8)
496731: lea    eax, [esi-1]
496734: cmp    eax, 7                  ; Maximum limit of 8 stages
496737: ja     0x496859
496743: dec    esi                     ; esi = stage - 1 (conversion to 0-based)
496744: push   0
496746: push   1                       ; SetSelected(true)
49674e: mov    ecx, [edi+esi*4+0x2e4]  ; Pointer to the CControlUI of the stage radio button
496755: mov    eax, [ecx]
496757: call   [eax+0x1c0]             ; Invokes OptionUI::Selected(true)
496763: push   [eax+esi*4+0x8c4]       ; Numeric DPI value corresponding to the stage
49676a: push   2
49676c: push   0x50b                   ; Internal WM_APP message: DPI toast notification
496771: push   [edi+0x168]
496777: call   PostMessageW            ; Updates the user interface
```

The current Qt parser recognizes this exact `0x10`-prefix signature, but physical DPI-button presses do not update the UI on the tested mouse. Firmware variants may use different reports; do not assume the app synchronizes the displayed stage.

---

### 5.2 Battery Telemetry and Charging Logic (`0x1040`)

The following captures and behavior notes are from the original Linux-focused investigation.
The battery status report transmitted by the Beken chip has the following structure:
```
[0x03, 0x10, 0x40, <state>, <level>]
```
Analyzing the `AttackShark.exe` disassembly at functions `0x00496800` (report handler) and `0x00486210` (percentage interface update):

```x86asm
; State analysis (state = buf[3])
49681b: cmp    ebx, 0x2                ; ebx == 0x02 ? (State: Charging)
49681e: jne    0x49685f
496820: call   KillTimer(0x223)        ; Restart animation timer
496832: push   0xa                     ; Force display to 100% during animation
496836: call   0x486210
49687c: call   SetTimer(0x223, 30ms)   ; Start a 30 ms timer to make the green bar scroll

; Normal level analysis while discharging (level = buf[4])
49690d: cmp    esi, 0xa                ; esi = level (0x00..0x0a)
496910: ja     0x496920                ; If > 10 discard erroneous packet
496912: push   esi                     ; Pass the level to the rendering function
49691b: call   0x00486210

; Level -> percentage conversion routine (0x00486210):
48623f: mov    eax, [ebp+0x8]          ; eax = level (1..10)
486242: mov    ecx, [edi+0x39c]        ; ecx = Pointer to CProgressUI
486248: lea    esi, [eax+eax*4]        ; esi = level * 5
48624b: add    esi, esi                ; esi = (level * 5) * 2 = level * 10
48624d: push   esi                     ; push percentage (e.g., 10 * 10 = 100)
48624e: call   CProgressUI::SetValue   ; Sets the progress bar value
48627b: push   0x4f3090                ; L"%d%%" format string
486281: call   CDuiString::Format      ; Generates the text "%d%"
```

#### Resolution of the "Shows 100% and does not drop" behavior:
1. **10% hardware granularity**: The internal ADC converter of the Beken wireless controller does not send continuous 1% readings. It divides the discharge range of the Li-Po battery (4.2V $\rightarrow$ 3.5V) into **10 discrete intervals of 10% each** (`0x01` = 10%, `0x02` = 20%, ..., `0x0a` = 100%).
2. **Live confirmation**: By querying the real hardware connected to the machine:
   ```
   Data received from /dev/hidraw7: 03 10 40 01 0a
   ```
   * `buf[3] == 0x01`: Discharging (the mouse is not connected to the cable or the dock).
   * `buf[4] == 0x0a`: Level 10 $\rightarrow$ $10 \times 10\% = 100\%$.
   The battery was indeed fully charged at 100%. It stays at that value until prolonged use reduces the cell voltage below the 90% threshold, at which point the packet will contain `0x09` (90%).

The current parser supports both the 10-step `0x10` format above and a standard percentage format, `[0x03, 0x55, 0x40, <state>, <percentage 0..100>]`. It also keeps the charging indicator active whenever a wired device is selected.

---

## 6. Dual-Mode Management and Cable/Wireless Hot-Swap

Analysis of the USB behavior reveals a peculiar characteristic of the Attack Shark X11:
* When the mouse is connected via USB Type-C cable for use or charging, the mouse firmware **turns off the 2.4G radio transceiver module**.
* The wireless dongle remains connected to the PC (`1d57:fa60`), but the mouse stops communicating with it and activates the wired controller with the identifier **`1d57:fa61`**.

### Hotplugging Architecture in the Original Linux Driver:
In [`AttackSharkDevice::checkHotplugTransition`](../src/device/attackshark_device.cpp):
1. A periodic timer (`kHotplugCheckIntervalMs = 2000`) scans `/sys/class/hidraw`.
2. If the wired device `1d57:fa61` is detected, priority is immediately given to the cable, closing the dongle descriptor and attaching to the wired one.
3. In that implementation, detecting the wired device was treated as a charging state and the Qt interface updated the charging indicator.
4. When the USB cable is unplugged, the driver instantly reopens the 2.4G receiver interface (`1d57:fa60`) with complete transparency.

---

## 7. Applying Configuration

The current Qt UI does not write settings to the mouse automatically. Editing values or loading a profile updates the app's saved configuration only; the user must click **Apply Settings** to send the full configuration, including the default button mapping. Every click sends all four configuration Feature Reports, even when their values have not changed. Writes are paced by at least 150 ms and are considered successful only after a matching firmware acknowledgement. If an acknowledgement times out, the same report is retried up to two times before the operation fails. This behavior is shared by Linux, Windows, and macOS; their HID transport implementations differ. The macOS receiver test confirmed successful acknowledgements, with one polling-rate report recovered by retries.

---

---

## 8. RGB Lighting and LED Protocol (Report 0x05)

### 8.1 Diagnosis of the "LED stuck on breathing that changes colors" Bug
The anomalous behavior reported by the user (LED remaining permanently on rainbow *breathing*, ignoring disabling or mode changes) was traced to three distinct causes:
1. **Wrong off opcode**: In the old `kBaseColorModes` table, index 0 (*Disabled*) sent opcode `0x10` (Static) with RGB `0, 0, 0`, instead of the official value `0x00` (*Off*). The hardware interpreted `0x10` as a steady light.
2. **Static mode completely missing**: In the original Windows software (`res/lan/EN.xml` and `ms_3_lightpage.xml`), the 5 base modes for the `MS_3` profile (Attack Shark X11) are:
   * Mode 0 (`0x00`): **LED Off / Disabled**
   * Mode 1 (`0x10`): **Static / Steady Light** (custom RGB color)
   * Mode 2 (`0x20`): **Breathing** (custom RGB color)
   * Mode 3 (`0x30`): **Neon** (continuous spectrum cycle / rainbow)
   * Mode 4 (`0x40`): **Color Breathing** (continuous multicolor breathing)
   In the previous code, mode 1 was mapped to *Breathing*, skipping the *Static* mode, and the default option saved in the configuration files was *Neon* (`0x30`), which produces exactly a continuous cycle of pulsing colors.
3. **8-bit checksum truncation**: The Report `0x05` checksum in the original firmware (`0x496e93..0x496f8d` in `AttackShark.exe`) is a 16-bit Big-Endian sum distributed over bytes 11 and 12 (`sum >> 8` and `sum & 0xFF`). The old driver wrote only the low byte to `out[12]`, leaving `out[11]` unchanged. Consequently, for any configuration with a sum $\ge 256$, the packet was rejected by the mouse.

### 8.2 Disassembled Structure of the Report Builder Routine
```asm
; AttackShark.exe @ 0x496eeb - 0x496f8d (Report 0x05 LED & Sleep construction)
496eeb: mov WORD PTR [ebp-0x68], 0x0f05  ; [0] = 0x05, [1] = 0x0F
496ef1: mov BYTE PTR [ebp-0x66], 0x01    ; [2] = 0x01
496ef8: mov BYTE PTR [ebp-0x65], dl      ; [3] = mode << 4 (0x00, 0x10, 0x20, 0x30, 0x40)
496efb: mov BYTE PTR [ebp-0x64], dh      ; [4] = (bucket << 4) | (speed & 0x0F)
496f19: mov BYTE PTR [ebp-0x63], cl      ; [5] = (base & 0xF0) | (brightness & 0x0F)
496f25: mov BYTE PTR [ebp-0x62], ch      ; [6] = Red
496f28: mov BYTE PTR [ebp-0x61], bl      ; [7] = Green
496f3a: mov BYTE PTR [ebp-0x60], dl      ; [8] = Blue
496f37: mov BYTE PTR [ebp-0x5f], al      ; [9] = sleepTimeMin * 2
496f4c: mov BYTE PTR [ebp-0x5e], cl      ; [10] = ((keyResponseTime - 4) / 2) + 2
; 16-bit checksum calculation over bytes 3..10
496f7c: mov BYTE PTR [ebp-0x5c], cl      ; [12] = LSB checksum
496f7f: shr eax, 0x8
496f84: mov BYTE PTR [ebp-0x5d], al      ; [11] = MSB checksum
496f8a: push 0x0f                        ; Total length = 15 bytes
496f8c: push eax
496f8d: call 0x4969f0                    ; Sends Feature Report via ioctl
```

### 8.3 Historical Linux Validation

The device node `/dev/hidraw7` was used during the original Linux hardware tests; the node number is assigned dynamically and will differ between systems.

By querying the Attack Shark X11 with the 15-byte packets generated by the driver:
* **Off Mode (`0x00`)**: Immediate LED turn-off and ACK reception `03 10 50 00 05`.
* **Static Mode (`0x10`)**: Solid fixed color (tested with Red, Green, Blue, White and confirmed by the user).
* **Breathing Mode (`0x20`)**: Smooth breathing in the fixed color set by the user.
* **Neon Mode (`0x30`) & Color Breathing (`0x40`)**: Cyclic full-spectrum transitions with ACK `00`.
* **Static DPI Mode (`0x50`) & Breathing DPI (`0x60`)**: The lighting directly reflects the color of the active DPI stage (Red for S1, Green for S2, Blue for S3, Yellow for S4, Cyan for S5), both as a steady light and in pulsing breathing.

### 8.4 Stage Color Mapping in Report 0x04 (Bytes 25..48)
From the analysis of the routine at `0x00497350` in `AttackShark.exe`:
The application-generated Report `0x04` payload is 56 bytes (Windows pads it to the HID collection's advertised report length). Bytes 25..48 contain eight RGB triplets that define the hardware colors associated with each DPI level:
* **Bytes 25..27**: Stage 1 = Red (`0xFF, 0x00, 0x00`)
* **Bytes 28..30**: Stage 2 = Green (`0x00, 0xFF, 0x00`)
* **Bytes 31..33**: Stage 3 = Blue (`0x00, 0x00, 0xFF`)
* **Bytes 34..36**: Stage 4 = Yellow (`0xFF, 0xFF, 0x00`)
* **Bytes 37..39**: Stage 5 = Cyan (`0x00, 0xFF, 0xFF`)
* **Bytes 40..42**: Stage 6 = Purple (`0xFF, 0x00, 0xFF`, default).
* **Bytes 43..45**: Stage 7 = Orange (`0xFF, 0x80, 0x00`, default).
* **Bytes 46..48**: Stage 8 = White (`0xFF, 0xFF, 0xFF`, default).
* **Byte 49**: Lift-Off Distance (LOD = `0x02` for 2 mm)

### 8.5 Firmware LED Behavior on Hardware DPI Change
When the user presses the physical button to change the DPI level during use, the mouse firmware sends the notification report `0x03 0x10 0x10 <stage> 0x00` and autonomously activates the LED in the fixed color of the new level to provide visual feedback.
However, if the user had set a different custom mode (e.g., *Breathing*, *Neon* or *Disabled*), the mouse would remain stuck on that fixed color.
The notification format is a protocol finding, not a guarantee that the current Qt application will synchronize its displayed stage on every firmware variant. The app does not automatically resend the LED report; the user can click **Apply Settings** to send the saved lighting configuration.

---

## 9. Results in the Original Linux Implementation

This table summarizes the original Linux implementation, not feature parity across the current Linux, Windows, and macOS backends. The macOS backend has been hardware-tested on Sequoia with the 2.4 GHz receiver and wired mode; Ventura has not been validated.

| Feature | Original State (`hook.cpp`) | Post-Reverse Engineering State |
|---|---|---|
| **DPI Application** | Failed (`03 10 50 01 04`, hardware error) | Working (`03 10 50 00 04`, positive ACK, PAW3311 configured) |
| **Physical DPI Button** | Not detected | Notification format documented; UI stage update not observed on the tested mouse |
| **Battery Reading** | Incorrect (false 10% / unknown format) | Correct (10-step `0x10` and percentage `0x55` formats, charge/discharge detection) |
| **USB Wired Mode** | Not recognized (looked for PID `fa55`) | Recognized with priority (`fa61`) and automatic charging state |
| **RGB LED Control** | Stuck on continuous breathing / broken off | 7 complete modes (Off, Static, Breathing, Neon, Color Breathing, Static DPI, Breathing DPI), RGB color picker and dedicated stage colors |
| **Parameter Application** | Required clicking the Apply button | Explicit Apply Settings action only, with 150 ms report pacing |
| **Software Architecture** | Monolithic procedural file | Modular C++17 / Qt6 with strong types, testable and documented |
