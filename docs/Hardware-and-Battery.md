# Hardware, Pinout & Battery Guide (Cardputer-Adv)

NullKey targets the **M5Stack Cardputer-Adv** (`ESP32-S3FN8`, `8 MB` embedded flash, `0 MB` PSRAM, `Stamp-S3A` module).

---

## Verified Hardware Pinout (`firmware/main/board.c`)

| Subsystem | Bus / Chip | Pins / Address | Notes |
|---|---|---|---|
| **Display** | `SPI3_HOST` · ST7789V2 (`240×135`, 27 px stripes) | `MOSI 35`, `SCLK 36`, `CS 37`, `DC 34`, `RST 33`, `BL 38` | Gap `(40, 53)`, color invert ON, BGR order |
| **Keyboard** | `I2C_NUM_1` · `TCA8418` (56-key matrix) | `SDA 8`, `SCL 9`, addr **`0x34`** (`400 kHz`) | Internal pull-ups enabled |
| **MicroSD** | `SPI2_HOST` · FatFS (LFN UTF-8) | `MOSI 14`, `MISO 39`, `SCLK 40`, `CS 12` | Mounted at `/sd`, max 6 files |
| **IMU** *(optional)* | `I2C_NUM_1` · Bosch `BMI270` | addr **`0x69`** (`chip_id 0x24`) | Loads optional 8192 B `/sd/bmi270.bin` |
| **External RTC** *(optional)* | `I2C_NUM_1` · `DS3231` / `BM8563` | `0x68` / `0x51` | Auto-probed at boot & in Clock Sync |
| **Audio** | `I2S` · `ES8311` codec | Shared codec init in `sound_fx.c` | Mute anytime with `Fn+M` |
| **Status RGB LED** | `RMT` · WS2812 | **`GPIO 21`** | Amber blink = portal, cyan blink = pairing, red blink = backoff, dim = idle |
| **Battery ADC** | `ADC1` · 2:1 LiPo voltage divider | **`GPIO 10`** (`12-bit`, `ADC_ATTEN_DB_12`) | Curve-fitting cal + 4 warm-up + 16-sample IQR trimmed mean + EMA |
| **USB-C** | Native USB-OTG / USB-Serial/JTAG | **`GPIO 19` (`D-`), `GPIO 20` (`D+`)** | SOF check detects laptop C-to-C power in BLE mode |

---

## Battery & Charging Reality (Important!)

The Cardputer-Adv has **no dedicated fuel-gauge IC** and **no `CHRG`/`STDBY`/`VBUS` GPIO** wired to the ESP32-S3. Understanding two physical facts prevents confusion:

1. **Always keep the side power switch `ON` to charge cleanly.**  
   When the side slide switch is **`OFF`**, the battery is physically disconnected from the main rail — plugging in USB-C while `OFF` shows the open-circuit charger rail (`~4.15–4.20 V` / `~98%`) even if the cell is not actually topped up.
2. **How NullKey detects charging (`Build #17.1+`):**
   - **Laptop / PC C-to-C (instant):** In BLE mode, `usb_serial_jtag_is_connected()` monitors USB SOF packets directly — plugging/unplugging triggers an immediate refresh with the **`4×7` lightning bolt** in the top bar and **`CHG ON`** (or **`CHG FUL`** ≥ `4.175 V`) in **`Fn+H`**.
   - **Dumb wall chargers (no USB data):** Voltage-slope detector (`+16 mV` rise over 10 s sets `charging`; `-14 mV` drop clears it).
   - **Low-battery write protection:** Unplugged saves below **`3.25 V`** are refused (`BATT CRITICAL: PLUG USB`) to protect `/sd/NULLKEY.VLT` from brownout corruption.

### Calibrated 1S LiPo OCV Lookup Table (`board_battery_pct`)

```text
3280 mV ->   0%    3640 mV ->  30%    3900 mV ->  70%
3400 mV ->   5%    3700 mV ->  40%    3980 mV ->  80%
3500 mV ->  10%    3760 mV ->  50%    4060 mV ->  90%
3580 mV ->  20%    3820 mV ->  60%    4180 mV -> 100%
```

*(Piecewise linear interpolation between points; far more accurate than naive linear mapping across the flat `3.7–3.9 V` LiPo plateau.)*

---

## Screen Timeout (`SCRN OFF`)

Configure in **`Fn+H → SCRN OFF`**: cycles **`15S` → `30S` → `60S` → `120S` → `OFF`**.  
It cleanly drops backlight `GPIO 38` while idle (never during boot, BLE pairing, typing, or an active BLE Sync Portal). Pressing any key wakes the screen instantaneously without leaking that wake keypress into inputs.

---

## Why All-BLE Is Default (iPhone USB-C Power Note)

The Stamp-S3A pulls LiPo charging current directly from USB-C `VBUS` regardless of the USB descriptor's `bMaxPower` field. On a low battery, an iPhone 15 Pro can reject wired accessories with *"Cannot Use Accessory: This accessory uses too much power."*

- **Default boot mode:** **BLE-first** (`prefer_ble_boot=1`) — works on every phone & laptop with zero cable and zero power popup.
- **Wired USB HID:** Still fully supported and verified on iPhone 15 Pro (especially when battery draw is lower) and PC/BIOS via **`Fn+H → BT/USB → 1`**. Note that `Fn+B` toggles **`BLE ↔ AIR-GAP`** so switching Bluetooth off/on never hijacks `GPIO 19/20` away from USB-Serial/JTAG charging detection.
