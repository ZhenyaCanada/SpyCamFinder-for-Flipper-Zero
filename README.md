# CamFinder for Flipper Zero: Wi-Fi camera finder for home research

> ⚠️ **For research only. Use at your own risk.** Use CamFinder only in your own home and only on your own cameras. Do not use it in public places, or in rented places such as hotels and Airbnb. It can miss cameras and give false alarms. The authors accept no responsibility for how it is used. [Read all warnings](#warnings-and-disclaimer) and the [full disclaimer](DISCLAIMER.md).

**CamFinder is a hobby research project. It lets you see how your own Wi-Fi cameras look over the air and track their signal at home.**

It turns a **Flipper Zero** with the official **Wi-Fi Dev Board** (ESP32-S2) into a simple camera finder. It works with its own firmware or with **ESP32 Marauder**. It listens to the Wi-Fi around you, shows which devices look like cameras, and helps you walk to them.

<p align="center">
  <img src="screenshots/3-list.png" width="45%" alt="List of devices that look like cameras">
  <img src="screenshots/6-close.png" width="45%" alt="Signal at 92 percent: VERY CLOSE">
</p>

Use it at home to:

- See which of your own Wi-Fi cameras it can recognize
- Learn how the signal of an active and an idle camera differs
- Study how distance and walls change a camera's signal

CamFinder only listens: it does not join, attack or disconnect any network.

> **CamFinder finds only Wi-Fi (IP) cameras on 2.4 GHz.** It can't see cameras that record only to a memory card, wired cameras or mobile-network cameras, so an empty list does not mean there are no cameras. See [what it can't detect](#what-it-cant-detect).

**[See the full list of cameras it recognizes](#cameras-camfinder-recognizes)**

## Is the camera active or idle?

Watch the signal on the tracking screen for a minute or two.

| What you see | What it usually means |
|---|---|
| **Constant signal**, the line has no gaps | The camera is active: someone may be watching live, or it is sending video to an app or the cloud |
| **Signal comes and goes**, with gaps or "SIGNAL LOST" | The camera is idle: it sends only a short message from time to time |

<p>
  <img src="screenshots/6-close.png" width="45%" alt="Constant signal without gaps">
  <img src="screenshots/8-lost.png" width="45%" alt="Signal lost: the device stopped sending">
</p>

- **Be patient with an idle camera.** It may take a few minutes to appear. When the signal disappears, stay where you are and wait for it to come back.
- **Check more than once.** Many cameras start sending when they detect movement, so walk in front of your camera and look again.
- **A constant signal is a clue, not proof** that someone is watching. A camera that makes its own Wi-Fi hotspot (flag `A`) has a constant signal even when idle, and so does a router. The flag `U` (steady upload) is a stronger sign of video.

## Features

- Scores each device by how much it looks like a camera, so you know what to check first
- Recognizes [80+ camera makers](#cameras-camfinder-recognizes), plus the chips and brands often found in cameras, using 2,278 address prefixes from the IEEE registry
- Spots camera-style network names, such as `IPC-...` or `MV12345678`
- Spots steady uploads, which are typical of a camera streaming video
- Vibrates and beeps once for each new strong suspect
- Tracks one device live, with a percentage, graph and optional beeps
- Records signal readings to a CSV file on the SD card
- Works with its own firmware **or** with ESP32 Marauder

## What you need

- Flipper Zero. The ready-made app is for firmware API 87.x. This includes official firmware 1.4.2 and 1.4.3, and Momentum mntm-012.
- Official Flipper Zero Wi-Fi Dev Board (ESP32-S2)
- USB-C cable

The board plugs straight into the Flipper. No wiring is needed.

## Installation

### 1. Choose the board firmware

The app detects which firmware is on the board.

| | CamFinder firmware | Marauder v1.14 or newer | Marauder with the add-on |
|---|---|---|---|
| Best for | Fastest and most complete results | Keeping Marauder on the board | Marauder plus upload detection |
| List refresh | About 2.6 seconds | About 15 seconds per full scan | About 15 seconds per full scan |
| Upload detection (`U`, `u`) | Yes | No | Yes |
| Signal shown for connected devices | Yes | No, shows `?` | Only while uploading |

If Marauder is already on your board, go to step 3. The Marauder side was tested with v1.21.1.

### 2. Flash the CamFinder firmware

> This replaces the firmware on your board. Back it up first if you have settings you want to keep.

1. Unplug the board from the Flipper and connect it to your computer.
2. Hold **BOOT**, tap **RESET**, then release **BOOT**.
3. Install the **esp32** board package, version 3.x, in the Arduino IDE or arduino-cli.
4. Compile and upload, using your own port:

```bash
cd devboard_fw
arduino-cli compile --fqbn esp32:esp32:esp32s2 --output-dir build camfinder_devboard
arduino-cli upload --fqbn esp32:esp32:esp32s2 -p /dev/cu.usbmodem01 --input-dir build camfinder_devboard
```

5. Tap **RESET** when it finishes.

To go back to the official firmware later, run `python3 -m ufbt devboard_flash`.

### 3. Install the Flipper app

Copy `flipper_app/dist/cam_finder.fap` to `apps/GPIO/` on the SD card, using the qFlipper file manager.

Want to build it yourself? See [Compile the app](#compile-the-app).

## How to use the app

### 1. Open the app

Plug the board into the Flipper and open **Apps → GPIO → CamFinder**. Give it a few minutes.

<p>
  <img src="screenshots/1-waking.png" width="45%" alt="Waking Wi-Fi board">
  <img src="screenshots/2-listening.png" width="45%" alt="Listening on channels 1 to 13">
</p>

### 2. Read the list

The most camera-like devices are at the top.

<img src="screenshots/3-list.png" width="45%" alt="Suspect list">

Take the first row, `5 Hikvisio 4A:1C  CU -63`:

- `5` is the score. Higher means more camera-like.
- `Hikvisio 4A:1C` is the maker, shortened, and the end of the device's address.
- `CU` are the flags: a camera maker, and uploading steadily.
- `-63` is the signal in dBm. Closer to zero is stronger.

At the top right, `[susp] 6/24` means 6 suspects shown out of 24 devices heard.

### 3. Filter it (optional)

Press **Left**, then tick the flags you want with **OK**. The list shows devices with any ticked flag.

<img src="screenshots/4-filter.png" width="45%" alt="Filter screen">

### 4. Walk to the device

Select a device and press **OK**. Walk slowly: the line goes up as you get closer.

<p>
  <img src="screenshots/5-far.png" width="45%" alt="Weak signal: 22 percent, Far">
  <img src="screenshots/6-close.png" width="45%" alt="Strong signal: 92 percent, VERY CLOSE">
</p>

**Tip:** your body blocks some of the signal. Turn around slowly; the highest number points towards the device.

With Marauder, you may see **Finding in scan...** for up to about 15 seconds before the readings start.

### 5. Record it (optional)

Press **Up** to start or stop recording. Files are saved in `apps_data/cam_finder/` on the SD card, with one row every 200 ms: time, signal and number of Wi-Fi frames heard. A signal of `-128` means nothing was heard.

<img src="screenshots/7-recording.png" width="45%" alt="Recording to the SD card">

### Buttons

| Screen | Button | Action |
|---|---|---|
| List | Up / Down | Choose a device |
| List | OK | Track it |
| List | Left | Open the filter |
| List | Back | Exit |
| Filter | OK | Tick or untick |
| Filter | Back or Left | Return to the list |
| Tracking | OK | Beeps on or off |
| Tracking | Up | Start or stop recording |
| Tracking | Back | Return to the list |

## What the flags mean

| Flag | Meaning | Score |
|---|---|---|
| `C` | Made by a camera company | +3 |
| `S` | Camera-style network name | +3 |
| `U` | Uploading 150 kbit/s or more | +2 |
| `u` | Uploading 40 to 149 kbit/s | +1 |
| `I` | Common smart-device chip, or a brand that also sells cameras | +1 |
| `A` | Access point: a router, or a camera with its own hotspot | 0 |
| `R` | Random address, usually a phone or laptop | 0 |

A score of 2 or more is a suspect. A score of 3 or more triggers the alert.

**A suspect is not proof of a camera.** Smart plugs and bulbs use the same chips as cheap cameras, a laptop on a video call uploads steadily, and a network called "Campus" matches because it contains "cam". A neighbour's doorbell or security camera can also appear. Leave it alone: do not track or record it.

## Cameras CamFinder recognizes

CamFinder knows a device in two ways: by its **maker** and by its **Wi-Fi name**. The Flipper shows a short maker name, cut to 8 letters, so Hikvision appears as `Hikvisio`.

### Camera makers (flag `C`, +3)

These companies mainly make cameras, so a match is a strong clue. Names in `code` are what the app uses when they differ from the brand.

| Type | Makers |
|---|---|
| **Home and indoor cameras** | Wyze (also `Hualai`, its factory), Ring, Blink, Arlo, Nest and Dropcam (`Nest`), Reolink, Ezviz, Amcrest, YI, Imilab, 360, Canary, Zmodo, SpotCam, Y-cam, INSTAR, Reecam, Yoosee (`Gwell`) |
| **Baby monitors** | Nanit, iBaby |
| **Security camera systems** | Hikvision, Dahua, Uniview, Tiandy, TVT, Raysharp, Jovision, Milesight, Lorex, Swann, Night Owl, CP Plus, Provision, Qualvision, Hankvision, Zmvision, Watchnet, Network Video Technologies (`NVT`), Safe Vision (`SafeVision`), Focus Vision (`FocusVis`), Smarteye |
| **Business cameras** | Axis, Bosch, Honeywell, Hanwha and Samsung Techwin (`Hanwha`), i-PRO, Mobotix, Avigilon, Verkada, GeoVision, ACTi, Vivotek, Infinova, Grandeye, EarthCam |
| **Dash and vehicle cameras** | 70mai, BlackVue, Thinkware, Lytx, Samsara |
| **Action cameras and drones** | GoPro, DJI, DJI Osmo, Skydio |
| **Camera glasses** | Ray-Ban Meta (`RayBanMeta`), Vuzix, Rokid |
| **Body and plate-reader cameras** | Axon, WatchGuard Video (`WatchGuard`), Digital Ally (`DigAlly`), Flock, Genetec |
| **Thermal cameras** | FLIR |
| **Chips made for cameras** | Ingenic, SigmaStar, Goke |
| **Smaller camera companies** | Grouped as `CCTV`, `Surveil`, `VideoCam` and `Cam` |

### Brands and chips that may be a camera (flag `I`, +1)

These are also used in many other products, so a match alone is only a weak clue.

| Type | Names |
|---|---|
| **Brands that sell cameras and other devices** | TP-Link (including Tapo), Xiaomi, Amazon, Google, D-Link, Tenda, Mercury, FAST, Logitech, Aqara, VTech, Netatmo, SimpliSafe, Vivint, Ademco, Uniden, Parrot, 360 (some devices) |
| **Chips and Wi-Fi modules found in cheap cameras** | Espressif, Tuya, Beken, Bouffalo, Fn-Link, Bilian, Quectel, High-Flying (`HF`), MXCHIP, Lierda, WinnerMicro, ASR, AMPAK, AltoBeam, iComm, XRadio, Allwinner, Ai-Thinker, Novatek, HiSilicon, Realtek |

### Wi-Fi names used by cameras (flag `S`, +3)

Many small hidden cameras create their own Wi-Fi network for setup. Capital or small letters don't matter for most names.

| Type | Names |
|---|---|
| **General words** | Any name containing `cam`, `ipc`, `spy` or `nanny` |
| **Mini and hidden cameras** | `V380`, `MV` + 6 or more digits, `HDWiFi`, `DGK-`, `ACCQ-`, `BCCQ-`, `XCCQ-`, `ACCQ_`, `BCCQ_`, `XCCQ_`, `NAX_`, `MEYE_`, `GW_AP`, `Yoosee`, and names like `ABCD-123456-ABCDE` |
| **Camera brands** | `Ezviz`, `Imou`, `Dahua`, `Hikvision`, `Wansview` |
| **Tuya and Smart Life devices** | `SmartLife`, `Smart Life`, `Tuya`, `SL-` or `SL_` + 3 to 6 letters or digits |
| **Dash cameras** | `VIOFO`, `BlackVue`, `70mai`, `Thinkware`, `Nextbase`, `ROVE_R`, `Redtiger`, `Vantrue` |
| **Body and plate-reader cameras** | `AXON-`, `AB2-` to `AB4-`, `Flock-`, `Flock Camera` |

Tuya and Smart Life names are also used by smart plugs and bulbs during setup.

### If a brand is not on the list

No list is complete. For example, Eufy and Foscam are not in the maker list. Such a camera can still appear if it uses a chip or Wi-Fi name from the tables above, or if it uploads steadily (flag `U`).

A camera inside a clock or USB charger usually shows the name of its Wi-Fi chip, not a camera brand. To see every device nearby, press **Left** and choose **all devices**.

## What it can't detect

- Cameras that save only to a memory card
- Wired cameras and 4G/LTE cameras
- Cameras on 5 GHz Wi-Fi
- Bluetooth devices
- Cameras that are switched off

An idle camera may also be missed if its maker and name are not recognized.

## Troubleshooting

<p>
  <img src="screenshots/9-error.png" width="45%" alt="No data from board">
  <img src="screenshots/8-lost.png" width="45%" alt="Signal lost">
</p>

| Problem | What to try |
|---|---|
| **No data from board** | Check that the board is pushed in fully and has CamFinder or Marauder v1.14+ on it. Then press OK. |
| **No suspects (yet)** | Wait a few minutes. Press Left and choose "all devices" to see everything it hears. |
| **SIGNAL LOST** | Nothing was heard for 3 seconds. The device may be idle, or you moved too far away. Wait a few minutes in the same place before you move on. |
| **Marauder low on memory: restarting it** | Wait. The app restarts the board and continues. |
| The filter says **Upload: needs -cf fw** | Your Marauder doesn't have the upload add-on. Everything else works. |
| The computer doesn't see the board | Reconnect it while holding BOOT. It may take a few tries. |
| The app doesn't start because of an API error | [Compile the app](#compile-the-app) for your firmware. |

## Compile the app

You only need this if you want to change the code, or if the ready-made app doesn't match your Flipper firmware. The app is built with [ufbt](https://pypi.org/project/ufbt/), the official small build tool for Flipper apps.

### 1. Install the tools

You need [Python 3](https://www.python.org/downloads/) and [Git](https://git-scm.com/downloads).

macOS and Linux:

```bash
python3 -m pip install --upgrade ufbt
```

Windows:

```powershell
py -m pip install --upgrade ufbt
```

On Windows, use `py` instead of `python3` in all the commands below.

### 2. Download the code

On this page, click the green **Code** button, then **Download ZIP**, and unpack it. Or copy the address shown there and use `git clone`. Then open a terminal in the project folder and run:

```bash
cd flipper_app
```

Keep the whole project together. The app also uses the camera list in `devboard_fw/camfinder_devboard/camera_ouis.h`.

### 3. Choose your Flipper firmware

The app must be built for the firmware on your Flipper.

Official firmware:

```bash
python3 -m ufbt update --index-url=https://update.flipperzero.one/firmware/directory.json --channel=release
```

Momentum firmware:

```bash
python3 -m ufbt update --index-url=https://up.momentum-fw.dev/firmware/directory.json --channel=release
```

For a development version of the firmware, use `--channel=dev`.

### 4. Build

```bash
python3 -m ufbt
```

The first build takes longer because it downloads the build tools. The finished app is `dist/cam_finder.fap`.

### 5. Put it on your Flipper

**With qFlipper:** copy `dist/cam_finder.fap` to `apps/GPIO/` on the SD card. Open it from **Apps → GPIO → CamFinder**.

**Or over USB:** close qFlipper, connect the Flipper, then run:

```bash
python3 -m ufbt launch
```

This builds, copies and starts the app. It is saved under **Apps → my app**, because that is the category set in `application.fam`. To change it, edit `fap_category`.

### If the build fails

| Problem | What to try |
|---|---|
| `ufbt` is not found | Use `python3 -m ufbt`, as shown above |
| `camera_ouis.h` is not found | Download the whole project, not only the `flipper_app` folder |
| The Flipper is not found | Close qFlipper, unlock the Flipper and use a USB cable that carries data |
| The Flipper shows an API error | Repeat step 3 for your firmware, then build again |
| Strange errors after changing firmware | Run `python3 -m ufbt -c` to clean, then build again |

To compile the firmware for the Wi-Fi board, see [Flash the CamFinder firmware](#2-flash-the-camfinder-firmware).

## How it works

1. The board listens on channels 1 to 13, 200 ms on each. A full sweep takes about 2.6 seconds.
2. For each device it notes the address, network name, signal and amount of data uploaded.
3. It compares the address with the list of makers, checks the name, adds up the score and sends the list to the Flipper.
4. When you track a device, the board stays on its channel and reports the strongest signal five times a second.

It measures how much data is sent, not what is in it. It can't show you a camera's video.

With Marauder, the board does the scanning and the Flipper app does the scoring.

<details>
<summary><b>Marauder upload add-on</b></summary>

Standard Marauder doesn't report how much each device uploads. The patch `marauder_mod/marauder-v1.21.1-uprate.patch` adds one command, `uprate`, which is off after every restart.

To build it, run these commands in the CamFinder folder:

```bash
git clone --depth 1 --branch v1.21.1 https://github.com/justcallmekoko/ESP32Marauder.git
cd ESP32Marauder
git apply ../marauder_mod/marauder-v1.21.1-uprate.patch
```

Then follow Marauder's own instructions to build and flash it for the Flipper Dev Board.

</details>

<details>
<summary><b>Serial protocol</b></summary>

UART, 115200 baud, 8N1, one text line per message.

| Flipper sends | CamFinder board replies |
|---|---|
| `PING` | `READY` |
| `HUNT` | After each sweep: `B\|devices\|sweep`, up to 60 lines of `D\|mac\|rssi\|channel\|score\|flags\|kbps\|vendor\|name`, then `E` |
| `TRACK <mac> <channel>` | `R\|rssi\|frames` or `R\|none` every 200 ms |
| `STOP` | Stops listening |

</details>

<details>
<summary><b>Update the list of makers</b></summary>

Download the current registry from <https://standards-oui.ieee.org/oui/oui.csv>, save it as `tools/oui.csv`, then run:

```bash
python3 tools/gen_ouis.py --ieee tools/oui.csv
```

Rebuild both the board firmware and the Flipper app afterwards. The rules for each maker are in `tools/gen_ouis.py`.

</details>

## Warnings and disclaimer

By using CamFinder, you confirm that you understand the following. This is a summary. The complete terms are in [DISCLAIMER.md](DISCLAIMER.md).

### Allowed use

- For research and learning only.
- Only in your own home.
- Only on your own cameras and devices.

### Do not use it

- In public places.
- In rented places, such as hotels, Airbnb and other short-term rentals.
- On other people's homes, businesses, cameras or devices. This may be illegal where you live.
- To track, watch or harass anyone.
- To find, avoid, disable or interfere with someone else's security cameras or police equipment.
- For any illegal purpose.

### Your responsibility

- Laws on radio scanning, Wi-Fi monitoring and privacy differ by country. Check yours before use.
- You alone are responsible for how you use this software and for any result.

### No guarantee of results

- CamFinder can miss cameras. An empty list does not mean there are no cameras.
- It can show devices that are not cameras. A suspect is not proof. Do not accuse anyone based only on this app.
- It is not a security tool. Do not rely on it for your safety. If you feel unsafe, contact the police.

### Hardware risk

- Flashing firmware can erase data or stop your board from working. Back it up first.

### No warranty and no liability

- The software is provided "as is", without warranty of any kind.
- To the extent the law allows, the authors are not liable for any damage, data loss, legal problem, claim or other loss from using it or being unable to use it.

### No support

- This is a free project. Questions, bug reports and requests may not be answered.
- Nothing on this page is legal or security advice.

### No affiliation

- This project is not connected with any company or brand named here. A brand on the list does not mean its products are used for spying.

## License

CamFinder is open source under the **GNU General Public License v3.0 (GPL-3.0)**. You may use, study, change and share it. If you share it or a changed version, you must keep the same license and make the source code available. See [LICENSE](LICENSE).

The Marauder add-on is based on ESP32 Marauder, which stays under its own [MIT License](marauder_mod/LICENSE-ESP32Marauder). See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

The warnings above are safety and legal notices. They do not change the license.

## Credits

- [ESP32 Marauder](https://github.com/justcallmekoko/ESP32Marauder) by justcallmekoko (MIT License). The optional add-on is a modified version of v1.21.1.
- [SquachWatch-CYD](https://github.com/skizzophrenic/SquachWatch-CYD) by skizzophrenic, used to cross-check camera names and makers. No code was copied.
- Maker addresses come from the IEEE registry.

---

Images show the app's real screens, rendered from its source code with example devices.

This is an independent project, not affiliated with or endorsed by Flipper Devices, Espressif, IEEE, Airbnb or any company named here. Brand names belong to their owners.
