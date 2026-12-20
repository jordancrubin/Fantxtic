<p align="center">
  <img src="assets/logo.webp" alt="Fantxtic logo" height="180" />
</p>

# Fantxtic

Created by **Jordan Rubin** ([Rubintech](https://www.youtube.com/@rubin-tech)).

ESP32 + CC1101 universal sub-GHz RF recorder/replayer — originally built for
ceiling fan & light remotes (304.25 MHz default for Fanimation KUJCE10408),
**usable to capture and control any fixed-code RF device within the CC1101's
frequency range** (300–348.5 MHz and 387–464 MHz in firmware — e.g. ceiling
fans, 315/433 MHz outlets & switches, motorized blinds, RF LED controllers,
fireplaces, and similar OOK/ASK, 2-FSK, or GFSK remotes).

Replays captured packets on demand via a web dashboard, MQTT (Home Assistant
auto-discovery), or direct local Alexa voice control. Includes an open Wi-Fi
provisioning portal, Web OTA updates, runtime-configurable CC1101 GPIO pins,
and optional LILYGO TTGO T-Display v1.1 status screen support (**no display is
required** — every feature runs headless from the web dashboard's **Device
Capture** and **Config** tabs on any standard ESP32 board).

## Hardware

<p align="center">
  <img src="assets/hardware-photo.png" alt="LILYGO TTGO T-Display and CC1101 hardware build showing live RF sweep spectrum" width="600" />
</p>

- **Any ESP32 board** (e.g. generic ESP32 DevKit, or a **LILYGO TTGO T-Display v1.1**
  with ST7789V 135×240 TFT). The status screen is **completely optional** —
  Fantxtic runs fully headless without a display, with all setup, RF tuning,
  auto-detect, smart-home settings, and OTA handled from the web **Config** tab.
- CC1101 module (315/433 MHz class), 3.3 V supply
- Any fixed-code sub-GHz RF remote within the CC1101's tuning range (300–348.5 MHz / 387–464 MHz)

### Wiring (default pins — T-Display right-side header or any ESP32)

| CC1101 pin | ESP32 GPIO |
|------------|------------|
| VCC        | 3V3        |
| GND        | GND        |
| CSN        | 32         |
| MOSI       | 27         |
| MISO       | 26         |
| SCK        | 25         |
| GDO0       | (optional, 33) |

When used on a T-Display, the TFT uses SPI2_HOST (18/19/5/16/23/4/14)
internally while the CC1101 is on VSPI (25/26/27/32) — no conflict. On any
other or headless ESP32 board, you can remap `SCK`, `MISO`, `MOSI`, `CSN`,
`GDO0`, and toggle the TFT right from **Config → Hardware Pins** (includes a
1-click **ESP32 Std VSPI 18/19/23/5/4** headless preset — no recompile needed).
GDO0 is optional (`-1` if unwired).

Buttons: GPIO0 (onboard BOOT) and GPIO35 (input-only, needs the board's
external pull-up). Either works.

## Build & flash

Download pre-built binaries from **GitHub Releases** (`fantxtic-*-merged.bin`
for first-time USB flashing at `0x0` via `esptool.py`, or `fantxtic-*-ota.bin`
for **Config → Firmware Update (OTA)**), or build from source with PlatformIO:

```bash
pio run -e esp32dev -t upload
```

## First-time Wi-Fi setup

1. Power the device. It starts an open access point **Fantxtic-Setup**
   (no password).
2. Join that AP and open <http://192.168.4.1> (automatically redirects to `/cfg`).
3. Scan, pick your network, enter the password, Save.
4. The device keeps the AP alive and connects as a station. Dashboard:
   **http://fantxtic.local** (or the IP shown on the TFT status page).

Re-run provisioning any time at `http://<device-ip>/cfg`.

## Dashboard

`http://fantxtic.local` — dark UI split into two tabs (no TFT screen needed):

### Device Capture tab (main view)

<p align="center">
  <img src="assets/screenshot-dashboard.png" alt="Fantxtic Device Capture dashboard" width="680" />
</p>

- **Capture**: choose a **Room** (add or delete rooms down to zero) and click
  **+ Add Appliance** to open the guided **Appliance Setup Modal** (name with
  same-room duplicate check, **RF Sweep** with 0.01 MHz centroid fine-zoom,
  **Auto-detect Modulation + Baud Rate**, manual RF overrides, and **TX Power**
  from `-30` to `+10 dBm`). **Start Capture** stays locked until a Room and
  ready Appliance (valid frequency, baud rate, and modulation) are selected;
  selecting or editing (`⚙`) an appliance auto-tunes the CC1101 to its profile,
  then press *Start*, press a button on your remote, verify 3× exact repeating
  frames, and click *Save button* (≤16 chars, `A-Za-z0-9 _-`).

<p align="center">
  <img src="assets/screenshot-capture.png" alt="Live RF capture with RSSI gate and CC1101 diagnostics" width="680" />
</p>

- **Signals**: grouped/filterable by **Room** and **Appliance** (clickable
  headers showing each appliance's stored RF settings — clicking tunes the
  radio to capture more buttons, and replaying any button auto-tunes the CC1101
  to its appliance's frequency, baud rate, and modulation), with inline
  renaming (`✎`), inline editable repeat count, **Send**, **Inspect** (modal
  with room/appliance/name editing, auto-decoded PWM frames, full raw hex, and
  Copy Hex; signals with fewer than 3 identical frames are flagged in red),
  **Delete**, and **Import** (paste raw hex to store a button in any
  room/appliance).

<p align="center">
  <img src="assets/screenshot-inspect.png" alt="Signal Inspect modal with 3x decoded frame verification, raw hex, and rename/room controls" width="680" />
</p>

### Config tab (universal device & smart-home settings)

Per-appliance RF tools (**RF Sweep**, **RF Settings / TX Power**, and
**Modulation + Rate Auto-detect**) live inside the **Add / Edit Appliance**
modal on the **Device Capture** tab. The **Config** tab holds system-wide
settings:

- **Alexa (Direct Local Discovery)**: emulates a local Philips Hue bridge over
  SSDP + port 80 so any Echo on the same Wi-Fi discovers `<Room> Fan` (On/Off +
  Low/Med/High via brightness) and `<Room> Light` with no cloud or skill.
- **MQTT (Home Assistant & Alexa)**: connects to an MQTT broker and publishes
  Home Assistant auto-discovery entities (`fan`, `light`, and per-signal `button`).

<p align="center">
  <img src="assets/screenshot-smarthome.png" alt="Direct Local Alexa Discovery and Home Assistant MQTT configuration" width="680" />
</p>

<p align="center">
  <img src="assets/screenshot-homeassistant.png" alt="Home Assistant Fantxtic dashboard with 3-speed Fan and Light controls" width="680" />
</p>

- **Hardware Pins (CC1101 & Display)**: remap `SCK`, `MISO`, `MOSI`, `CSN`,
  `GDO0`, and toggle the optional T-Display TFT at runtime with 1-click presets
  (`T-Display Default` and `ESP32 Std VSPI (Headless)`).
- **Web Password (Basic Auth)**: optional browser-native password protection
  for the dashboard, REST API, and OTA endpoint (local Alexa and MQTT stay
  unaffected). If you ever forget the password, hold the ESP32 **BOOT** button
  (`GPIO0`) for **10 seconds** or send `resetpass` over USB Serial (`115200`
  baud) to clear only the password without wiping Wi-Fi or saved signals.
- **Firmware Update (OTA)**: checks the latest GitHub Release automatically
  (or on demand via **Check for Updates**), supports **1-click direct HTTPS
  pull & flash from GitHub** right on the ESP32 with live progress bar, or
  manual browser upload of `firmware.bin` (and
  `curl -F firmware=@.pio/build/esp32dev/firmware.bin http://fantxtic.local/api/v1/ota`).
- **Factory Reset**: wipe all NVS namespaces (Wi-Fi, signals, rooms, RF/MQTT/Alexa
  settings, custom GPIO pins, and web password) and reboot into `Fantxtic-Setup`
  from **Config → Factory Reset**, by holding **BOOT (`GPIO0`) for 20 seconds**
  (10 s clears only the password; keep holding to 20 s for full wipe), or by
  sending `factoryreset` over USB Serial (`115200` baud).

<p align="center">
  <img src="assets/screenshot-system.jpg" alt="Hardware GPIO pin mapping, Web Password Basic Auth, and Web OTA" width="680" />
</p>

## REST API (JSON)

| Method | Endpoint | Description |
| --- | --- | --- |
| `GET` | `/api/v1/status` | Live snapshot of Wi-Fi, RF tuning, RSSI, capture state, MQTT, OTA slot, and signal count |
| `GET` | `/api/v1/rooms` | List all configured rooms |
| `POST` | `/api/v1/rooms` | Add a room (`{"room"}`) |
| `DELETE` | `/api/v1/rooms?room=` | Delete a room (add `&confirm=1` if the room contains appliances or buttons) |
| `GET` | `/api/v1/appliances` | List all appliances with their saved frequency, baud rate, modulation, and deviation |
| `POST` | `/api/v1/appliances` | Create an appliance in a room, snapshotting current RF settings (rejects same-room duplicates) |
| `POST` | `/api/v1/appliances/select` | Tune the CC1101 immediately to an appliance's stored RF profile & TX power (`{"room","name"}`) |
| `POST` | `/api/v1/appliances/update` | Update an appliance's name, frequency, baud rate, modulation, deviation, and TX power in place |
| `POST` | `/api/v1/appliances/rename` | Rename an appliance in place and update all of its saved buttons (`{"room","name","newName"}`) |
| `DELETE` | `/api/v1/appliances?room=&name=` | Delete an appliance (add `&confirm=1` if it has saved buttons) |
| `GET` | `/api/v1/signals` | List all rooms, appliances, and saved button signals with raw hex payloads |
| `POST` | `/api/v1/signals` | Import a raw hex signal (`{"name","room","appliance"?,"data","repeats"}`) |
| `POST` | `/api/v1/signals/repeats` | Update transmit repeat count for a saved button (`{"name","room","repeats"}`) |
| `POST` | `/api/v1/signals/rename` | Rename or move a button between rooms/appliances (`{"name","room","newName","newRoom"?,"newAppliance"?}`) |
| `DELETE` | `/api/v1/signals?room=&name=` | Delete a saved button signal |
| `POST` | `/api/v1/send` | Transmit a saved signal (auto-tunes CC1101 to its appliance profile first) |
| `POST` | `/api/v1/capture/start` | Start capturing raw RF bursts from the CC1101 RX FIFO |
| `POST` | `/api/v1/capture/cancel` | Cancel an active capture or discard the staged buffer |
| `POST` | `/api/v1/capture/save` | Save the captured signal to NVS (`{"name","room","appliance"}`) |
| `GET` | `/api/v1/capture/status` | Poll capture state and captured byte count |
| `POST` | `/api/v1/ratescan/start` | Start Modulation × Baud Rate auto-detect scan (`{"mode":"all\|current","autoApply":true}`) |
| `POST` | `/api/v1/ratescan/cancel` | Cancel an active auto-detect scan |
| `GET` | `/api/v1/ratescan/status` | Poll auto-detect progress, live RSSI, and scored candidate table |
| `GET` / `POST` | `/api/v1/settings` | Read or save/apply RF frequency (MHz) and data rate (kBaud) |
| `POST` | `/api/v1/modulation` | Set demodulation/modulation mode (`ook`, `2fsk`, `gfsk`) and FSK deviation (kHz) |
| `POST` | `/api/v1/sweep` | Run a single-shot RSSI spectrum sweep with automatic 0.01 MHz centroid fine-zoom (`{"start","end","step"}`) |
| `POST` | `/api/v1/sweepcont/start` | Start Continuous Sweep with per-bin baseline subtraction and multi-pass lock averaging |
| `POST` | `/api/v1/sweepcont/stop` | Stop Continuous Sweep and hold the locked peak frequency |
| `POST` | `/api/v1/radiotest` | Verify CC1101 SPI identity (`partnum`/`version`) and read live RSSI |
| `GET` / `POST` | `/api/v1/mqtt` | Read or update Home Assistant MQTT broker settings and reconnect |
| `POST` | `/api/v1/mqtt/republish` | Re-publish Home Assistant MQTT auto-discovery configs for all rooms and signals |
| `GET` / `POST` | `/api/v1/alexa` | Read local Hue-emulated voice devices or toggle direct Alexa discovery |
| `GET` / `POST` | `/api/v1/pins` | Read or remap CC1101 SPI GPIO pins (`SCK/MISO/MOSI/CSN/GDO0`) and TFT toggle (reboots on save) |
| `GET` / `POST` | `/api/v1/auth` | Read Basic Auth status or set/clear the web dashboard password |
| `POST` | `/api/v1/ota` | Upload a compiled `firmware.bin` (multipart) to flash over Wi-Fi and reboot |
| `POST` | `/api/v1/ota/github` | Pull & flash an official Fantxtic `-ota.bin` release directly from GitHub over HTTPS (`{"url"}`) |
| `POST` | `/api/v1/factory-reset` | Erase all NVS namespaces and reboot into open `Fantxtic-Setup` AP (`{"confirm":true}`) |

## RF sweep (finding the real frequency)

<p align="center">
  <img src="assets/screenshot-sweep.png" alt="Fantxtic RF Sweep controls" width="680" />
</p>

If capture receives nothing at the configured frequency, the remote may be on
a different channel (FCC ID KUJCE10408 is certified at 304.25 MHz, but some
retailers list 314.92 MHz). The dashboard's **RF Sweep** card steps the CC1101
across a frequency range, samples RSSI at each step, and draws a bar graph on
the TFT (peak bin in yellow). The radio then auto-tunes to the peak.

1. Press a preset (304 band 300–320, 433 band 425–445, wide scans, or
   **Fine Zoom ±1 MHz @ 0.01 MHz**) or set a custom start/end/step (down to
   `0.01 MHz`).
2. **Press buttons on your remote repeatedly** during the sweep.
3. Whenever a peak rises above the noise floor, Fantxtic automatically runs a
   **2-tier `0.01 MHz` (10 kHz) fine-zoom** with RSSI-weighted lobe centroid
   centering, ESP32/CC1101 clock-spur notching, per-bin baseline subtraction,
   and multi-pass lock averaging in Continuous mode to settle dead-center
   (e.g. `433.92`, `304.25`, `303.82`, `314.92 MHz`) without bouncing.
4. The graph holds on the TFT for 15 s; the yellow bar is the strongest bin and
   the radio stays tuned to the exact zoomed peak.

Limits: 300–348.5 MHz and 387–464 MHz (the CC1101 cannot tune 348.5–387 MHz),
step down to `0.01 MHz` (10 kHz), max 240 bins per sweep. RSSI-only — it shows
energy, not decoding.

## TFT buttons

- **Short press** — cycle pages (status / capture)
- **Long press (>700 ms)** — toggle capture mode

## Capture notes / caveats

- Capture is raw FIFO ("marquee") mode: no preamble/sync/CRC stripping, so
  the **first captured byte may be corrupted** by the receiver's AGC settling.
  Most remotes repeat the packet several times per press, so replay usually
  works anyway; if a signal misbehaves, re-capture or import a known-good hex.
- Max packet size: **180 bytes** (captures 3–4+ consecutive remote frames in a
  single burst).
- Replay sends the captured burst a configurable number of times (default `1`,
  editable per signal) with ~8 ms gaps.
- Storage: NVS namespaces `signals` (up to 36 buttons across up to 12 rooms),
  `appliances` (up to 24 appliances with saved freq/rate/mod/dev profiles),
  RF settings in `rf`, Wi-Fi credentials in `wifi`, MQTT in `mqtt`, local
  Alexa toggle in `alexa`, Basic Auth in `auth`, and GPIO pin mapping in `pins`.

## License

Licensed under the [GNU General Public License v3.0](LICENSE).
