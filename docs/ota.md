# OTA Firmware Update via STM32 ROM Bootloader (USART3)

Authoritative wiring, flashing procedure, and release-verification contract for the Raspberry Pi OTA agent.

## 1. Wiring Overview

**Count:** `4` signal wires plus ground, `2` Pi GPIOs for boot control, `0` new STM32 pins configured by the firmware, `0` CubeMX changes.

### Single Serial Link (`USART3` Only)

`USART3` is used for **both** ROM bootloader flashing and normal runtime commands. `UART5` stays configured in firmware but is **not** used or wired for OTA.

| STM32 Signal | STM32 Pin | Nucleo Header | Pi / Adapter Connection | Logic Level |
|---|---|---|---|---|
| `USART3_TX` | `PC10` | `CN7-1` | Pi `RX` (header `GPIO15`, phys `10`, or adapter `RX`) | `3.3 V` CMOS |
| `USART3_RX` | `PC11` | `CN7-2` | Pi `TX` (header `GPIO14`, phys `8`, or adapter `TX`) | `3.3 V` CMOS |
| `GND` | `GND` | `CN7-8` (or `CN7-20` / `CN6`) | Common `GND` (Pi phys `6` or adapter `GND`) | Ground Ref |

- **3.3 V logic only.** Never drive STM32 UART pins with 5 V signals.
- If a USB-UART adapter is used, its **`DTR` and `RTS` MUST stay unconnected** so serial open/close cannot toggle control lines or trigger accidental resets.

### Boot Control Wires

| Function | STM32 Pin | Nucleo Header | Pi Connection | Notes |
|---|---|---|---|---|
| Boot mode select | `BOOT0` | `CN7-7` | Pi GPIO (output) | `HIGH` = ROM bootloader, `LOW` = user Flash; `CN7-7` has an on-board `10 kΩ` pull-down |
| Hardware reset | `NRST` | `CN7-14` | Pi GPIO (open-drain / input release) | Pull `LOW` to reset, then release as input |

- **`BOOT1` (`PB2`)** must read `LOW` at reset so `BOOT0 = 1` enters the System Memory ROM bootloader; `PB2` is unconfigured in this firmware.
- All `CN7` pin numbers above (`CN7-1` `PC10`, `CN7-2` `PC11`, `CN7-7` `BOOT0`, `CN7-14` `NRST`) were verified against ST User Manual **UM1724** (Nucleo-64 boards).

## 2. Raspberry Pi UART Note (Even Parity Requirement)

The STM32F446 ROM UART bootloader requires **`8E1`** (8 data bits, **even parity**, 1 stop bit).

- **Pi mini-UART limitation:** The Raspberry Pi mini-UART does **not** support parity. On **Pi 3 and Pi 4**, the GPIO header UART (`GPIO14`/`GPIO15`) defaults to the mini-UART when Bluetooth is enabled.
- **Supported options:**
  1. Add `dtoverlay=disable-bt` (in `/boot/firmware/config.txt` or `/boot/config.txt`) to restore the full PL011 UART (which supports `8E1`) to `GPIO14`/`GPIO15`, **or**
  2. Use a `3.3 V` USB-UART adapter wired to the same `USART3` pins (`PC10`/`PC11`, `DTR`/`RTS` unconnected).
- **Raspberry Pi 5:** Header UART behaviour and parity support under the RP1 UART controller must be **verified on hardware** before relying on direct header wiring.

## 3. Flashing Procedure

One process owns the serial port for the entire update sequence.

- **Normal runtime serial mode:** `115200` baud, `8N1`.
- **Step-by-step update sequence:**
  1. Send `STOP\n` over `8N1` `115200` to halt all axes and disable drivers.
  2. Close the `8N1` serial session.
  3. Enter the ROM bootloader:
     - Drive `BOOT0` (`CN7-7`) **`HIGH`**.
     - Pull `NRST` (`CN7-14`) **`LOW`**, hold briefly, then **RELEASE it as an input** (`IN`, no pull or high-Z). **Never drive `NRST` `HIGH`** because the Nucleo on-board ST-Link also drives `NRST`.
  4. Reopen the serial port at **`8E1`** and send the STM32 auto-baud synchronization byte **`0x7F`** (`stm32flash` or equivalent protocol).
  5. Erase, flash `firmware.bin` at `0x08000000`, and verify flash contents.
  6. Exit to application firmware:
     - Drive `BOOT0` (`CN7-7`) **`LOW`**.
     - Pulse `NRST` (`CN7-14`) (`LOW`, then **release as an input**).
  7. Reopen the serial port at **`8N1` `115200`** and read the boot banner (`READY`, `STAGE ...`, `AA_BUILD: <tag>`), or send `BUILD\n` to query the banner line.

### Bootloader Rules

- **Do not enter the ROM bootloader from application code:** the `Release` firmware enables the Independent Watchdog (`IWDG`, ~2 s timeout), which cannot be stopped in software once started and would reset the MCU mid-flash.
- **`BOOT0` cleanup on exit:** `BOOT0` **must be returned `LOW`** on every agent exit path (success, exception, timeout, or signal cleanup).

## 4. Laptop Debugging Note

Because `USART3` (`PC10`/`PC11`) is dedicated to the Raspberry Pi link, a laptop USB-UART adapter must **not** be connected to `PC10`/`PC11` at the same time. Use **`USART2` (ST-Link USB virtual COM port)** for laptop debugging.

## 5. Release and Verification Contract

- Only **annotated** tags `vX.Y.Z` on `main` are official releases.
- Before flashing, verify `manifest.json` against [`release/minisign.pub`](../release/minisign.pub) with `manifest.json.minisig`, and verify `firmware.bin` matches `size_bytes` and `sha256` in `manifest.json`.
- After flashing and rebooting into application firmware, the `AA_BUILD` line (from the boot banner or `BUILD` command) **must equal `AA_BUILD: <tag>` exactly** (for example, `AA_BUILD: v1.2.3`).
- `git describe` is restricted to `v[0-9]*.[0-9]*.[0-9]*` tags: if no release tag exists yet, the banner contains a bare commit hash (for example, `AA_BUILD: 130d4da8`); any banner with a bare hash, `-dirty`, or a `-N-gHASH` suffix is **not** a release build and **must be rejected**.
- **After updating, the OTA agent must NOT issue motion commands (`NEXT`, `ZERO`, `OPEN`, `CLOSE`).**

## 6. Safety: ROM Bootloader Pin Overlap

While the STM32 ROM bootloader is active, it initializes and may drive pins belonging to all bootloader peripheral interfaces it polls—not only `USART3`.

The following pins in this design overlap ROM bootloader interfaces and connect to motion or power hardware:

| STM32 Pin | Firmware Net | Overlapping ROM Bootloader Interface |
|---|---|---|
| `PA9` | `A2_STEP` | `USART1 TX` |
| `PB13` | `GRIP_IN2` | `CAN2 TX` |
| `PB5` | `A3_DIR` | `CAN2 RX` |
| `PB6` | `A2_EN` | `I2C1` (`SCL`) |
| `PB7` | `RELAY_LIGHT` | `I2C1` (`SDA`) |
| `PB4` | `A3_EN` | `I2C3` (`SDA`) |

> **Hardware warning:** Bootloader pin behaviour on these lines **has NOT been verified on hardware**. Do not run an unattended OTA flash on a powered stage before completing the bench checks below.

### Bench Checklist (Before First Connected OTA Flash)

1. **Motor supply off:** Keep stepper motor and hatch actuator supply power turned OFF for initial bootloader tests.
2. **Measure pins in bootloader mode:** Hold `BOOT0` high, pulse `NRST`, and measure all stepper driver inputs (`A1..A4` `STEP`, `DIR`, `EN`), hatch H-bridge inputs (`GRIP_IN1..4`), and `RELAY_LIGHT` with a multimeter or oscilloscope across reset and during flashing (`8E1` transfers).
3. **External pull resistors:** Install external pull resistors (`10 kΩ` class) so active-low enables (`A1_EN..A4_EN`, `RELAY_LIGHT`) pull **HIGH** (disabled) and H-bridge inputs (`GRIP_IN1..4`) pull **LOW** (off) whenever the MCU is held in reset or leaves GPIO high-Z.
4. **Optional third Pi GPIO (motor-power interlock):** Route an optional third Raspberry Pi GPIO to cut stepper/actuator supply power (relay/enable interlock) before asserting `BOOT0`/`NRST`, and keep power disabled until after `BUILD` verification succeeds and `BOOT0` has returned `LOW`.


_Release pipeline verified end to end with the update agent (v0.1.1)._
