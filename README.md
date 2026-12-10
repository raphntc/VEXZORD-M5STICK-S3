<div align="center">

<img src="logo.jpg" alt="VEXZORD logo" width="640">

# VEXZORD — M5StickS3 Edition

### Multi-tool Wi-Fi + BLE offensive-security firmware for the **M5StickS3** (ESP32-S3)

**Evil Portal** · **Evil Twin** · **WPA Capture** · **WiFi Duck** · **BLE Spam** · **BLE GATT Clone** · **Network Scanner** · **Recon Suite** · **IR Lab** · **MAC Randomizer** · **OTA Updates**

_Built for Wi-Fi security awareness, live demos, and research._

<p>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-1877f2?style=for-the-badge" alt="License: MIT"></a>
  <img src="https://img.shields.io/badge/Platform-ESP32--S3-informational?style=for-the-badge&logo=espressif&logoColor=white" alt="Platform: ESP32-S3">
  <img src="https://img.shields.io/badge/Board-M5StickS3-E60012?style=for-the-badge" alt="Board: M5StickS3">
  <img src="https://img.shields.io/badge/Built%20with-Arduino-00979D?style=for-the-badge&logo=arduino&logoColor=white" alt="Built with Arduino">
  <img src="https://img.shields.io/badge/Purpose-Educational-2ea44f?style=for-the-badge" alt="Purpose: Educational">
  <img src="https://img.shields.io/badge/Firmware-VEXZORD-8b0000?style=for-the-badge" alt="Firmware: VEXZORD">
</p>

</div>

---

> [!CAUTION]
> **For educational and authorized security-testing use only.** Do not use it against networks, devices, or people without **explicit permission**. Capturing credentials from users who have not consented is illegal in most jurisdictions. You are solely responsible for how you use this software and assume all associated risks.

> [!NOTE]
> This project is **not affiliated with, endorsed by, or supported by Facebook/Meta** or any other brand referenced in the demo pages. Those names and layouts are used only to illustrate how phishing portals impersonate well-known services.

<details>
<summary>🇧🇷 <b>Aviso em Português</b></summary>

<br>

Este código é fornecido **apenas para fins educacionais e testes de segurança autorizados**. Não o utilize contra redes, dispositivos ou pessoas sem **permissão explícita**. Capturar credenciais de usuários que não consentiram é ilegal na maioria dos países. Você é o único responsável pelo uso deste software e assume todos os riscos envolvidos.

Este projeto **não é afiliado, endossado ou suportado pelo Facebook/Meta** nem por qualquer outra marca citada na página de demonstração.

</details>

---

## 📸 Screenshots

> Screen images below are **rendered by replaying the firmware's own LCD drawing calls** (`scripts/gen_media.py` transcribes `bootScreen()` / `drawMenu()` / the skull geometry from `vexzord.ino` at native 240×135), not photos of the device. Font glyphs and random boot details (glitch chars, drip lengths) are approximations; geometry, colors and layout are the firmware's.

<img src="media/layout_anim.gif" alt="VEXZORD boot sequence and main menu, rendered from the firmware drawing code" width="480">

▶️ **Watch with sound** — boot organ, evil laugh, ambient soundtrack and menu bone-clicks, synthesized from the firmware's own notes.

https://github.com/user-attachments/assets/b7b46092-199e-4546-b019-b2c719363725

<table>
<tr>
<td align="center"><b>Boot Sequence</b></td>
<td align="center"><b>Main Menu</b></td>
</tr>
<tr>
<td><img src="media/boot_anim.svg" alt="VEXZORD boot skull (drawSkullJaw geometry) with blood tears" width="360"></td>
<td><img src="media/menu.svg" alt="Main menu — Evil Portal, WiFi Duck, Recon, Configuration, Exit" width="360"></td>
</tr>
<tr>
<td align="center"><b>Evil Portal</b></td>
<td align="center"><b>WiFi Duck</b></td>
</tr>
<tr>
<td><img src="media/portal.svg" alt="Evil Portal submenu — Start Portal, Evil Twin, Capture WPA, Device Info, Reset" width="360"></td>
<td><img src="media/duck.svg" alt="WiFi Duck submenu — Start Duck, BLE Duck, Device Info" width="360"></td>
</tr>
<tr>
<td align="center"><b>Live Dashboard</b></td>
<td align="center"><b>Recon Suite (24 tools)</b></td>
</tr>
<tr>
<td><img src="media/dashboard.svg" alt="Evil Portal dashboard — SSID, victim count, skull mascot" width="360"></td>
<td><img src="media/recon.svg" alt="Recon submenu — Probe Sniffer, Beacon Flood, Karma, BLE Scan, BLE Spam + 19 more" width="360"></td>
</tr>
</table>

<details>
<summary><b>System Architecture</b></summary>
<br>
<img src="media/architecture.svg" alt="VEXZORD system architecture diagram" width="720">
</details>

<details>
<summary><b>Menu Map</b></summary>
<br>
<img src="media/menu_map.svg" alt="VEXZORD menu map — Evil Portal, WiFi Duck, Recon Suite, Configuration, Exit, plus the web dashboard" width="720">
</details>

> 🗺️ Improvement plan (animations/UI, offensive features, code organization, dashboard, README): [docs/PLANO.md](docs/PLANO.md)

---

## 📑 Table of Contents

- [About](#about)
- [Screenshots](#-screenshots)
- [Features](#features)
  - [Evil Portal](#-evil-portal)
  - [Operator Dashboard](#️-operator-dashboard-admin)
  - [WiFi Duck](#-wifi-duck-badusb)
  - [Recon Suite (24 tools)](#️-recon-suite-24-tools)
  - [Webhook Exfil](#-webhook-exfil-sta-uplink)
  - [Horror Theme](#-horror-theme)
  - [OTA & Misc](#️-ota-updates--misc)
- [Menu structure](#menu-structure)
- [Hardware](#hardware)
- [Requirements](#requirements)
- [Installation / Flashing](#install)
- [Usage](#usage)
- [WiFi Duck (BadUSB)](#wifiduck)
- [Configuration](#config)
- [Pages / endpoints](#endpoints)
- [Roadmap](#roadmap)

---

## <a id="about"></a>📖 About

**VEXZORD** is a multi-tool offensive-security firmware for the **M5StickS3** (ESP32-S3). Everything — captive-portal phishing, USB/BLE keystroke injection, BLE advertisement flooding, GATT device cloning, WPA handshake capture, and a 24-tool recon suite — runs on a single pocket-sized device with a horror-themed UI.

Built on the **M5Unified** driver stack with **LittleFS** persistence (captures, payloads, and settings survive reboots). The MAC randomizer in the config menu rotates your AP address on every portal start.

---

## <a id="features"></a>✨ Features

> [!CAUTION]
> Every feature below is for **authorized security testing and classroom demonstration only**, against networks and devices you own or have **explicit written permission** to test.

### 🎣 Evil Portal
- **Captive-portal honeypot** — open Wi-Fi AP with DNS spoofing; any URL redirects to the fake login page.
- **Selectable templates** — Facebook, Google, Microsoft, Starlink, Amazon, Instagram (Instagram's "Log in with Facebook" reuses the Facebook page), plus fake-update pages (Windows Update, Chrome Update). Choose from `/settings`.
- **Evil Twin (auto-clone)** — scan 2.4 GHz APs on the device, pick a target, clone its SSID/channel on an open AP, and deauth the real AP so clients roam to the clone. The victim sees a "router security update" page asking for the Wi-Fi password.
- **WPA handshake / PMKID capture** — lock onto a target's channel, deauth its clients, sniff EAPOL key frames + a beacon to a `.pcap` on flash. Download at `/capture.pcap` and crack offline with `hcxpcapngtool` + `hashcat -m 22000`.
- **Captures persisted to flash** — every submission is appended to LittleFS (8 MB flash); the RAM ring buffer (newest 50) feeds the live LCD/dashboard; CSV/JSON exports stream the full history. Auto-rotation keeps the log bounded.
- **On-screen QR loot retrieval** — tap **BtnA** on the live dashboard to show a QR code for `/admin` or `/export.csv`. Join the AP, scan, pull loot to a phone.
- **Reactive mascot** — the boot skull lives on the dashboard: bored with no one connected, hunting when devices join, cackling on each capture, eyes flare when a WPA handshake lands.
- **Skull Life** — the mascot remembers its life across reboots (NVS, written at most once a minute): life sessions, completed 5-minute vigil epochs, best hunger (activity) ever, hunting vs. bored time and souls this session vs. lifetime. Shown in the **Skull Session** card on `/admin`, exposed in `/api/status` and exportable as JSON at `/api/skull-life.json`. Its pt-BR phrases rotate per mood without repeating in sequence, on the LCD and on the web.
- **Post-Connection options** (toggles in `/settings`, persisted to NVS, status card in the dashboard's Recon tab):
  - **Smart Portal** — picks the template automatically from the requested Host (Google/Gmail/YouTube, Microsoft/Outlook, Starlink, Amazon, Instagram, Facebook/Meta, update/download → Windows Update), falling back to the selected default.
  - **JS Form Inject** — appends a form-capture script to portal pages (including the Evil Twin page), so any form submit is also POSTed to `/post`.
  - **Evil Redirect** — 302-redirects victim HTTP requests to a custom URL (operator paths `/post`, `/admin`, `/settings`, `/api/*` excluded; not active during Evil Twin).
  - **HTTP Logger** — ring buffer of the last 60 client requests (method, host, URI, user-agent, age), viewable in the dashboard and at `/api/httplog`.

### 🖥️ Operator Dashboard (`/admin`)

<img src="media/web_dashboard.svg" alt="Operator dashboard — tabbed web panel with status cards, capture table, Duck editor, and recon overview" width="720">

The web dashboard at `http://172.0.0.1/admin` is the central control panel for the operator. It features four tabs:

| Tab | What it shows |
| --- | --- |
| **Overview** | Live status cards — Evil Portal (SSID, channel, souls, AP MAC), WiFi Duck (payload status, BLE mode), BLE Arsenal (spam mode, GATT clone target), Network (STA uplink, devices found), System (flash usage, webhook, auth, template, sound, ambient soundtrack toggle, heap/PSRAM health) and an **Event Timeline** card (this boot's observed moments — boot, client joins, captures, handshakes, IR learn/replay — with a 15-minute activity graph and JSON/CSV export). Quick links to Config, Files, and OTA. |
| **Souls** | Captured credentials table with real-time filter (match count, empty state, term kept for the browser session) and pagination (10/25/50/all per page, page kept in sync with the filter, size saved for the session), export (CSV / JSON / PCAP), and purge. Newest 50 in RAM; full history on flash. |
| **Duck** | DuckyScript editor with Run / Stop, saved payloads manager, built-in payload library (44 payloads), import/export, and auto-exec toggle. |
| **Recon** | Live status grid of all 24 recon tools (Ops Center), plus actionable cards: Post-Connection (Smart Portal / JS Form Inject / Evil Redirect state + HTTP log viewer), Wi-Fi Survey (per-channel 1–13 congestion chart from the last on-device scan, quietest channel highlighted, AP table), Internal recon (ARP sweep + export, headed by the connected network's context — SSID, own IP, gateway, mask, DNS), IR Crypt (replay/delete/export) and BLE Crypt (advertiser timeline, kind filter, CSV/JSON export). |

The dashboard auto-refreshes via AJAX, is protected by HTTP Basic Auth (configurable), and includes horror-themed CSS with blood drip animations, glitch effects, and a reactive skull mascot that changes mood based on portal activity.

### 🐤 WiFi Duck (BadUSB)
- **USB keyboard injection** — the ESP32-S3's native USB-OTG enumerates as a real HID keyboard; DuckyScript payloads are typed into the host, triggered over Wi-Fi.
- **BLE Duck** — advertise as a Bluetooth keyboard instead; once a target pairs, payloads are injected wirelessly — no USB cable needed.
- **Built-in payload library** — 44 payloads across 11 categories (Recon, Exfil, Access, Network, Windows, macOS, Linux, Text, Awareness, Funny, Examples). Includes Discord webhook exfil (sysinfo, WiFi passwords, clipboard, Chrome credentials, network info, installed apps, port scan) and multi-OS reverse shells.
- **DuckyScript 3.0-lite** — `DEFINE`, `VAR`, randomized `DELAY`, `STRING`, `STRINGLN`, `DEFAULTDELAY`, `REPEAT`, modifiers and combos.
- **Import / Export** — download every saved payload as a `.duck` bundle and restore later.
- **On-device arming** — **BtnB** cycles the armed payload (shown on LCD), **BtnA** fires it, **hold BtnB** to exit.
- **Auto-exec on start** — the saved default payload fires the instant the Duck starts (plug-and-go drop).

### 🛰️ Recon Suite (24 tools)
- **Probe Sniffer** — passively captures probe requests from nearby phones; lists the SSIDs they seek with a hit count.
- **Karma** — same probe scan, but tap **BtnA** to instantly clone the most-requested SSID into an open captive portal.
- **Beacon Flood** — sprays junk SSIDs across channels, flooding nearby device lists.
- **BLE Scanner / BLE Crypt** — advertiser timeline on the LCD and in the dashboard's Recon tab: first/last seen, advert count, RSSI current/min/max/average, company id, service UUIDs, appearance and TX power, with heuristic kind labels (Apple/Google Find My, Samsung SmartTag, Tile, Chipolo, DULT, iBeacon, Eddystone, Fast Pair, Flipper, skimmer suspect — guesses, never proof). Filter by kind and export CSV/JSON from the **BLE Crypt** card.
- **BLE Spam** — floods nearby phones with fake BLE advertisement popups: Apple (AirPods/Beats), Samsung (Easy Setup), Google (Fast Pair), Microsoft (Swift Pair), or All at once. Cycle modes with BtnA.
- **Network Scanner** — ARP-based subnet scan discovering all devices on the connected network with OUI vendor identification (20+ manufacturers). Press **BtnA** on a result to jump to Port Scan.
- **Evil BLE GATT Clone** — connect to a BLE target, dump all GATT services/characteristics/values, then replay as a perfect clone server.
- **Packet Monitor** — real-time packet rate visualization across all 2.4 GHz channels. A rolling bar graph shows traffic density with channel hopping; useful for identifying busy channels, hidden APs, and rogue traffic.
- **Deauth Detector** — blue-team mode that passively sniffs for deauthentication/disassociation frames. Shows a rolling graph of deauth rate, an RSSI bar for direction finding, and plays an audible alert when an attack is detected.
- **Station Sniffer** — identifies which client devices (STAs) are associated with which access points by parsing ToDS/FromDS data frames. Resolves AP BSSIDs to SSIDs from a quick scan. Channel-hops to build a cross-spectrum map.
- **Port Scanner** — TCP connect scan on hosts discovered by the Network Scanner. Probes 22 common ports (SSH, HTTP, SMB, RDP, VNC, MySQL, MQTT, etc.) with service name identification. Accessible from Network Scanner via BtnA or directly from the Recon menu.
- **SSDP Discovery** — sends a UPnP M-SEARCH multicast and collects responses, discovering smart TVs, routers, IoT devices, media servers, and other UPnP-enabled devices on the network. Shows IP, server string, and USN.
- **DNS Logger** — when the portal is running, logs all domain names that connected clients attempt to visit (captured from HTTP Host headers). Shows browsing intent in real time — what sites victims were trying to reach.
- **IR Lab** — learn a remote control's infrared signal with the onboard RX (GPIO42, RMT), save up to 8 raw captures to flash (NEC frames are auto-named), and replay them through the IR LED (GPIO46, 38 kHz). Speaker amp is muted while learning, per M5Stack guidance; keep the remote 30 cm+ away. Replay/delete/export also from the dashboard's Recon tab (IR Crypt card).
- **Pwnagotchi Detector** — passively scans for Pwnagotchi devices by identifying their characteristic beacon frames (ESSIDs containing "pwn"/"agotchi" or vendor-specific IEs with the "pwnd" identity tag). Alerts with an audible tone when one is detected, with RSSI for proximity.
- **Auth Flood** — floods a selected AP with open-system authentication frames from random MACs (raw 802.11 injection); sent counter on the LCD and in `/api/status`.
- **Deauth Storm** — channel-hopping deauthentication sweep across nearby APs, with a sent counter.
- **CSA Attack** — beacons carrying a Channel Switch Announcement element aimed at a selected AP, pushing CSA-honoring clients toward another channel.
- **SSID Fuzzer** — beacons with deliberately malformed SSIDs (oversized, embedded nulls, format-string, high bytes, empty, control chars — 10 patterns) to test client/AP edge-case handling.
- **ESPNOW Flood** — broadcast ESP-NOW vendor action frames.
- **BLE Flood** — BLE advertisement saturation with rapidly rotating random addresses/names.
- **Sour Apple** — Apple Nearby notification storm with 4 sub-modes (ProximityPair, AirPods, AppleTV, NewDevice; cycle with BtnA).
- **BLE Detect** — tracker/skimmer hunter: flags suspicious advertisers (trackers, skimmers, Flipper) with an alert counter, complementing the BLE Crypt timeline.
- **BLE Fuzzer** — malformed BLE advertisements (8 patterns: over-long name, invalid flags, all-zeros/ones, null/huge company id, format string, control chars) for stack-robustness testing.

### 📡 Webhook Exfil (STA Uplink)
- **Simultaneous AP+STA** — the portal AP stays up for victims while the ESP32 connects to an upstream Wi-Fi as a station.
- **Remote loot delivery** — every captured credential is POSTed as JSON to a webhook URL (Discord / Telegram / custom) in real time.

### 🩸 Horror Theme
- **Cinematic boot sequence** (~6 s) — red eyes open in the dark, letter-by-letter glitch text reveal with scan lines, blood drips, opacity pulse, then a rising skull with a synthesized evil cackle, jaw moving in sync with the laugh.
- **Macabre boot organ** — an original D-minor melody on the ES8311 speaker, synced to the animation: grave drone under the opening eyes, one organ note per title letter, a descending line while blood drips, then the skull's evil laugh. Same boot duration; respects the sound toggle and volume.
- **Blood-red palette** on all device screens — blood drips from headers, blood splatter on each capture, skull weeping blood during boot.
- **Animated menus** — gradient header, raised cards with drop shadows, glowing selected row, slide-in entrance animations.
- **Bone-click navigation sounds** — moving the highlight clicks like dry bone, confirming drops two grave organ steps, going back groans downward. Queued on dedicated speaker channels with no blocking delay, anti-spam rate limiting, and silence while the laugh plays; toggle and volume respected.
- **Macabre ambient soundtrack** — an original sparse D-minor loop (grave organ drones and a distant bell, long silences) playing quietly in the background on its own speaker channel, scheduled without blocking the UI. On by default; turn it off in **Configuration → Ambient** on the LCD, in `/settings`, or from the dashboard's System card ("Silence the crypt"). It respects the master sound toggle/volume and pauses for the evil laugh, IR learning and running Duck payloads.
- **Evil laugh** on every credential capture (synthesized PCM, toggleable).
- The victim web pages are left untouched (they must look legit).

### ⬆️ OTA Updates & Misc
- **OTA firmware update** at `/ota` — upload a `.bin` to flash new firmware over Wi-Fi; auto-reboots after flash.
- **Web file manager** at `/files` — browse, download, delete any file on LittleFS.
- **MAC Randomizer** — toggle in config; random locally-administered MAC on every portal start.
- **Login-protected dashboard** (HTTP Basic Auth; configurable, can be turned off).
- **Persistent settings** saved to flash (NVS) and restored on boot.
- **GitHub Actions CI** compiles the firmware on every push.

---

## <a id="menu-structure"></a>🎛️ Menu Structure

```
MAIN MENU
├── Evil Portal
│   ├── Start Portal
│   ├── Evil Twin
│   ├── Capture WPA
│   ├── Device Info
│   ├── Reset Captures
│   └── Back
├── WiFi Duck
│   ├── Start Duck
│   ├── BLE Duck
│   ├── Device Info
│   └── Back
├── Recon
│   ├── Probe Sniffer
│   ├── Beacon Flood
│   ├── Karma
│   ├── BLE Scan
│   ├── BLE Spam
│   ├── Net Scanner          (A: port scan selected host)
│   ├── BLE Clone
│   ├── Pkt Monitor          (real-time packet rate graph)
│   ├── Deauth Detect        (blue-team deauth alert)
│   ├── Station Sniff        (client ↔ AP associations)
│   ├── Port Scan            (TCP scan on network hosts)
│   ├── SSDP Discover        (UPnP device discovery)
│   ├── DNS Logger           (log victim browsing domains)
│   ├── Pwna Detect          (find Pwnagotchis nearby)
│   ├── IR Lab               (learn / replay / delete IR signals)
│   ├── Auth Flood           (open-auth frame flood)
│   ├── Deauth Storm         (multi-target deauth sweep)
│   ├── CSA Attack           (channel-switch beacons)
│   ├── SSID Fuzzer          (malformed SSID beacons)
│   ├── ESPNOW Flood         (ESP-NOW broadcast flood)
│   ├── BLE Flood            (advertisement saturation)
│   ├── Sour Apple           (Apple Nearby storm, 4 modes)
│   ├── BLE Detect           (tracker/skimmer hunter)
│   ├── BLE Fuzzer           (malformed BLE adverts)
│   └── Back
├── Configuration
│   ├── Beep: ON/OFF
│   ├── Ambient: ON/OFF      (macabre soundtrack)
│   ├── LED blink: ON/OFF
│   ├── Brightness: 1/2/3
│   ├── Flip Screen
│   ├── MAC Rand: ON/OFF
│   └── Back
└── Exit (power off)
```

Navigate with **BtnB** (move) and **BtnA** (select). **Hold BtnB ~1 s** to go back from any running tool. Menus scroll when they don't fit the 135 px screen.

---

## <a id="hardware"></a>🛠️ Hardware

| Spec | Value |
| --- | --- |
| **Board** | M5StickS3 |
| **SoC** | ESP32-S3-PICO-1-N8R8 |
| **Flash / PSRAM** | 8 MB / 8 MB |
| **Display** | 1.14″ 135×240 LCD (ST7789P3) |
| **Speaker** | ES8311 codec |
| **IMU** | BMI270 |
| **PMU** | M5PM1 |
| **Battery** | 250 mAh |
| **Buttons** | BtnA (G11) · BtnB (G12) |
| **USB** | USB-C (flashing, power, HID) |

> [!NOTE]
> The M5StickS3 has **no user-addressable LED** (only a hardware power/charge indicator). The "LED blink on capture" option is a safe **no-op** unless you wire an external LED and set `LED_PIN` at the top of the sketch.

<details>
<summary><b>What changed vs. the M5StickC Plus</b></summary>

| Area | M5StickC Plus | M5StickS3 (this repo) |
| --- | --- | --- |
| SoC | ESP32-PICO | **ESP32-S3-PICO-1** |
| Arduino library | `M5StickCPlus` | **`M5Unified`** (+ `M5GFX`) |
| Power / battery | AXP192 (`M5.Axp`) | **M5PM1** → `M5.Power` |
| Sound | passive buzzer (`M5.Beep`) | **ES8311 speaker** → `M5.Speaker.tone()` |
| Brightness | `M5.Axp.ScreenBreath()` (0–15) | `M5.Display.setBrightness()` (0–255) |
| Capture storage | RAM only (lost on reboot) | **RAM + flash (LittleFS)** — survives power loss |
| Capture LED | GPIO 10 (red) | none (see note above) |

</details>

---

## <a id="requirements"></a>📦 Requirements

- [Arduino IDE](https://www.arduino.cc/en/software) (or Arduino CLI / PlatformIO).
- **ESP32 board support** (arduino-esp32 core) installed via Boards Manager.
- Libraries: **`M5Unified`** and **`M5GFX`** (install via Library Manager — `M5GFX` is pulled in as a dependency). `WiFi`, `DNSServer`, `WebServer`, `Preferences` ship with the ESP32 core.

---

## <a id="install"></a>🚀 Installation / Flashing

### Option A — Arduino IDE (build from source)

1. Install the **Arduino IDE** and add ESP32 board support
   (Boards Manager URL: `https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json`).
2. **Tools → Manage Libraries** → install **`M5Unified`** (accept the `M5GFX` dependency).
3. Open [`vexzord/vexzord.ino`](vexzord/vexzord.ino).
4. Select the board **M5StickS3** (install M5Stack's board package if prompted). If your core does not list it yet, select **ESP32S3 Dev Module** and set: *Flash Size* 8 MB, *PSRAM* OPI, *USB CDC On Boot* Enabled, *USB Mode* Hardware CDC and JTAG, *Partition Scheme* 8M.
5. Click **Upload**.

### Option B — Build the `.bin` with a script (for M5Burner)

The only prerequisite is **[arduino-cli](https://arduino.github.io/arduino-cli/latest/installation/)** on your `PATH`; the scripts install the ESP32 core and libraries automatically.

| Platform | Command |
| --- | --- |
| 🪟 **Windows (double-click)** | Double-click **`build.bat`** |
| 🪟 Windows (PowerShell) | `powershell -ExecutionPolicy Bypass -File scripts\build.ps1` |
| 🐧🍎 Linux / macOS / Git Bash | `./scripts/build.sh` |

The build writes to the **`firmware/`** folder:

| File | Flash offset | Use |
| --- | --- | --- |
| `vexzord-merged.bin` | **`0x0`** | Upload this to M5Burner (full image) |
| `vexzord-app.bin` | `0x10000` | App only |

---

## <a id="usage"></a>▶️ Usage

1. On power-on, the device plays the laughing-skull boot sequence (~6 s) and opens the **main menu**.
2. Navigate with **BtnB** (move) and **BtnA** (select).
3. **Evil Portal → Start Portal** brings up the AP, DNS redirect, and web server, and switches to the live LCD dashboard.
4. When a device connects, the captive portal opens the fake sign-in page.
5. On submission, the device beeps (+ evil laugh), bumps the LCD count, and the client sees an animated "validating access" page.
6. Review captures (while connected to the AP) at `http://172.0.0.1/admin` — filter, export CSV/JSON, open `/settings`, or clear the list.
7. While any tool is running, **hold BtnB ~1 s** to stop it and return to the menu.

> [!IMPORTANT]
> The operator dashboard (`/admin`) and all operator endpoints are protected by HTTP Basic Auth. **Default credentials:**
>
> | | |
> |:--|:--|
> | **User** | `admin` |
> | **Password** | `huebr` |
>
> **Change them before any real use** — on the `/settings` page, or by editing `ADMIN_USER_DEF` / `ADMIN_PASS_DEF` at the top of the sketch. The login can be disabled from `/settings`. Victim-facing routes (`/`, `/post`) are never gated.

---

## <a id="wifiduck"></a>🐤 WiFi Duck (BadUSB)

The WiFi Duck turns the Stick into a **Wi-Fi-triggered USB keyboard**. Plug the device into the target computer's USB port, then drive it remotely from your phone/laptop.

1. From the main menu choose **WiFi Duck → Start Duck**. The device brings up a **WPA2 access point** (default SSID `VexDuck`, password `quack1234`).
2. Join that network and open **`http://172.0.0.1/`**. Log in with the operator credentials (`admin` / `huebr`).
3. In the control panel you can:
   - Write **DuckyScript** in the editor and hit **Run** (or **Stop** to abort).
   - **Save / Load / Delete** named payloads (stored on flash), and **Run** a saved one directly.
   - Load from the **built-in payload library** (categorized catalog).
   - **Import / Export** all saved payloads as a `.duck` bundle.
   - Toggle **Auto-exec on start**.
   - Read the built-in **command reference** and watch the live run status.
4. On the device, **BtnA** fires the saved default payload as a physical trigger.

> [!IMPORTANT]
> HID keyboard support requires the firmware built in **USB-OTG (TinyUSB)** mode (`USBMode=default`) — the included build scripts already do this. If you build with `USBMode=hwcdc`, the Duck panel still works, but typing is a safe no-op (the panel shows a warning).

### Supported DuckyScript

| Command | Meaning |
| --- | --- |
| `REM text` | Comment (ignored) |
| `DELAY ms` | Pause for `ms` milliseconds (supports range: `DELAY 200-800`) |
| `DEFAULTDELAY ms` / `DEFAULT_DELAY ms` | Delay inserted between every command |
| `STRING text` | Type `text` literally |
| `STRINGLN text` | Type `text` then press Enter |
| `REPEAT n` / `REPLAY n` | Repeat the previous line `n` times |
| `DEFINE #NAME value` | Define a constant (substituted in subsequent commands) |
| `VAR $x = value` | Define a variable (substituted inside `STRING`/`STRINGLN`) |
| `GUI`/`WINDOWS` · `CTRL` · `ALT` · `SHIFT` | Modifiers — combine on one line, e.g. `GUI r`, `CTRL ALT DELETE` |
| `ENTER` `TAB` `ESC` `SPACE` `BACKSPACE` `DELETE` `INSERT` | Named keys |
| `UP` `DOWN` `LEFT` `RIGHT` `HOME` `END` `PAGEUP` `PAGEDOWN` `CAPSLOCK` | Navigation / lock keys |
| `F1` … `F12` | Function keys |

Everything on a single line is pressed together and released at once. The keyboard layout is **US (QWERTY)**.

---

## <a id="config"></a>⚙️ Configuration

Portal text/branding are `#define` values near the top of
[`vexzord.ino`](vexzord/vexzord.ino): `SSID_NAME`, `SUBTITLE`, `POST_TITLE`, `POST_BODY`, `ADMIN_USER_DEF`, `ADMIN_PASS_DEF`, `MAX_CAPTURES`, `LED_PIN`, and the WiFi Duck AP defaults `DUCK_SSID_DEF` / `DUCK_PASS_DEF`.

Runtime settings (beep, ambient soundtrack, speaker volume, brightness, screen flip, portal SSID, login, auto-refresh, WiFi Duck SSID/password/auto-exec, webhook, portal template, and the Post-Connection toggles + Evil Redirect target URL) are changed live from the on-device menu or the `/settings` page, and persisted to flash (NVS).

---

## <a id="endpoints"></a>🔗 Pages / Endpoints

### Evil Portal mode

| Path | Audience | Description |
| --- | --- | --- |
| `/` | 🎣 Victim | Selected login page (any unknown URL redirects here) |
| `/facebook` | 🎣 Victim | Facebook login page (used by Instagram's "Log in with Facebook") |
| `/post` | 🎣 Victim | Receives the form, stores the entry, returns the "validating" page |
| `/admin` | 🛡️ Operator 🔑 | Tabbed dashboard: Overview · Souls · Duck control · Recon suite (live AJAX refresh) |
| `/settings` | 🛡️ Operator 🔑 | Web config form (GET) / apply + persist (POST) |
| `/export.csv` | 🛡️ Operator 🔑 | Download all captures as CSV |
| `/export.json` | 🛡️ Operator 🔑 | Download all captures as JSON |
| `/capture.pcap` | 🛡️ Operator 🔑 | Download captured WPA handshake(s) as `.pcap` |
| `/files` | 🛡️ Operator 🔑 | LittleFS file manager — browse, download, delete |
| `/ota` | 🛡️ Operator 🔑 | OTA firmware update — upload a `.bin` over Wi-Fi |
| `/clear` | 🛡️ Operator 🔑 | Clears all stored entries |
| `/api/status` | 🛡️ Operator 🔑 | Live JSON status (captures, uptime, heap/PSRAM, battery, ambient soundtrack, event count, recon module data incl. the 9 newest tools, Post-Connection toggles and HTTP log count) |
| `/api/ambient` (POST) | 🛡️ Operator 🔑 | Toggle the macabre ambient soundtrack (`on=1` / `on=0`), persisted to NVS |
| `/api/netscan` | 🛡️ Operator 🔑 | Network scan results as JSON, with the STA uplink context (SSID, own IP, gateway, mask, DNS) in `ctx` |
| `/api/survey` | 🛡️ Operator 🔑 | Wi-Fi survey from the last on-device scan: per-channel (1–13) AP counts + congestion score (2.4 GHz overlap heuristic, 0–100), quietest channel (`best`), scan age (`age_s`) and the AP list (SSID/BSSID/channel/RSSI/encrypted) |
| `/api/ir/list` · `/api/ir/replay` · `/api/ir/delete` · `/api/ir/export.json` | 🛡️ Operator 🔑 | IR Lab: list, replay, delete and export saved IR captures |
| `/api/ble/list` · `/api/ble/export.json` | 🛡️ Operator 🔑 | BLE Crypt: advertiser timeline with heuristic tracker/beacon classification |
| `/api/events.json` | 🛡️ Operator 🔑 | Event timeline: this boot's observed moments (uptime-stamped) + 15-minute activity buckets |
| `/api/events.csv` | 🛡️ Operator 🔑 | Same timeline as a downloadable CSV |
| `/api/skull-life.json` | 🛡️ Operator 🔑 | Skull Life lifetime stats as JSON |
| `/api/httplog` | 🛡️ Operator 🔑 | HTTP Logger: last 60 client requests (method, host, URI, user-agent, age) |

### WiFi Duck mode

| Path | Description |
| --- | --- |
| `/` (any URL) | 🛡️ Operator 🔑 — the control panel |
| `/duck/run` (POST) | Run the posted script |
| `/duck/runsaved?name=` | Run a saved payload directly |
| `/duck/stop` | Abort the running script |
| `/duck/save` · `/duck/load` · `/duck/del` · `/duck/list` | Manage saved payloads |
| `/duck/library` | Built-in payload catalog (JSON) |
| `/duck/export` · `/duck/import` | Export/import all payloads as a `.duck` bundle |
| `/duck/autorun?on=1\|0` | Toggle auto-exec on start |
| `/duck/status` | Live JSON status (running / progress / HID / autorun) |

> 🔑 endpoints are protected by HTTP Basic Auth when login is enabled (default **on**). Victim-facing routes are never gated. Captures are saved to flash and survive reboots; **Clear all** erases the flash history too.

---

## <a id="roadmap"></a>🗺️ Roadmap

- Karma that answers probes with probe-responses (true KARMA)
- Onboard PMKID extraction with on-screen QR
- Telegram bot integration (bidirectional control, not just webhook)
- Web-based BLE GATT explorer (read/write characteristics from the browser)
- Pre-compiled releases via GitHub Actions (`.bin` download, no build needed)
- CSI Motion Detector (Wi-Fi channel state information for presence sensing)
- Wardriving mode with GPS module support

---

<div align="center">

**[MIT](LICENSE)**

</div>
