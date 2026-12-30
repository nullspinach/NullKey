# Flashing, Building & Testing Guide

## Option 1 — Flash Pre-Built `v1.0.0` Binary (No Compiler Needed)

Download from **[Releases](https://github.com/nullspinach/NullKey/releases)** and verify checksums first:

```powershell
Get-FileHash .\nullkey.bin -Algorithm SHA256
# Compare against SHA256SUMS!
```

### A) Safe Dual-Boot Install (Preserves `ota_0`!)
If your Cardputer-Adv already has the NullKey 8 MB dual-OTA partition table (`ota_0` + `ota_1 @ 0x400000` + `otadata @ 0x11000`):

```bash
python -m esptool --chip esp32s3 -p COM11 -b 460800 \
  --before default_reset --after watchdog_reset \
  write_flash --flash_mode dio --flash_size 8MB --flash_freq 80m \
  0x400000 nullkey.bin 0x11000 otadata_slot1.bin
```

> **Note:** A trailing `OSError(22)` right after `Hard resetting with a watchdog...` is normal USB-Serial/JTAG re-enumeration once `Hash of data verified.` has printed.

### B) Full Clean Single-File Install (`nullkey-v1.0.0-merged-0x0.bin`)

> **WARNING — Back up your existing flash first!** Writing at `0x0` **overwrites** your bootloader, partition table, NVS, and any existing firmware (such as M5Launcher or GhostESP). Always dump a full backup first:
> ```bash
> python -m esptool --chip esp32s3 -p COM11 -b 460800 read_flash 0x0 0x800000 backup_8mb.bin
> ```

Once backed up:
```bash
python -m esptool --chip esp32s3 -p COM11 -b 460800 \
  --before default_reset --after hard_reset \
  write_flash --flash_mode dio --flash_size 8MB --flash_freq 80m \
  0x0 nullkey-v1.0.0-merged-0x0.bin
```

*(Never burn eFuses on testing/dual-boot boards.)*

---

## Option 2 — Build From Source (ESP-IDF v5.5)

### Windows (PowerShell)
```powershell
git clone https://github.com/nullspinach/NullKey.git
cd NullKey
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\idf.ps1 build
```
Output binary: `firmware\build\nullkey.bin` (~`852 KB`, `73%` free inside the `3 MB` app partition).

### Linux / macOS
```bash
. $IDF_PATH/export.sh
cd NullKey/firmware
idf.py set-target esp32s3
idf.py build
```

*(Zero-log check before flashing your own fork: verify `ESP_LOG*`, `printf`, `fprintf`, `puts`, `putchar`, `stdout`, `stderr`, and `uart_` do not appear in active `firmware/main/*.{c,h,inc}`.)*

---

## Option 3 — Run Host Unit Tests (`-Wall -Wextra -Werror`)

Fast C tests run natively on PC without ESP32 hardware (also enforced in `.github/workflows/ci.yml`):

```bash
gcc -DHOST -O2 -Wall -Wextra -Werror -Itests -Ifirmware/main \
  tests/test_keymap.c firmware/main/ns_keymap.c -o tests/test_keymap && ./tests/test_keymap

gcc -DHOST -O2 -Wall -Wextra -Werror -Ifirmware/main \
  tests/test_layouts.c firmware/main/hid_layouts.c -o tests/test_layouts && ./tests/test_layouts
```

Additional mbedTLS-backed suites (passing `-DMBEDTLS_CONFIG_FILE=<mbedtls_host_cfg.h>` and `-lbcrypt` on Windows):
- `tests/test_totp.c` — Official RFC 6238 SHA-1/256/512 vectors + Base32 edge cases
- `tests/test_vault.c` — `NSK2` streaming pack/unpack, dual-slot recovery, tamper/AAD, atomic `.BAK`, Diceware
- `tests/test_ui_proof.c` — 6 lock skins + 18 distinct screens + QR V1–V5
- `tests/test_migration.py` — C ↔ Python `NSK2` interop + Google Authenticator protobuf import

---

## Post-Flash Reminder (Upgrading to Build #18)

Because Build #18 adds **Report ID `2` (`0x01AE` Consumer Control)** to the BLE HID Report Map, do a one-time **Forget This Device → re-pair** on iPhone/iPad/PC so the OS reloads the updated descriptor and enables **`Fn+K`**.
