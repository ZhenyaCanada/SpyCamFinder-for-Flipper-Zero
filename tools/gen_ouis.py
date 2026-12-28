#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 CamFinder authors
"""Generate devboard_fw/camfinder_devboard/camera_ouis.h.

Two sources:
  gen_ouis.py --ieee oui.csv   all MAC prefixes from the official IEEE registry whose company name matches
                               a rule below (https://standards-oui.ieee.org/oui/oui.csv, or the oui.txt one)
  gen_ouis.py                  only tools/seed_ouis.txt (hand-picked, not checked against the registry)
"""
import argparse
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "devboard_fw" / "camfinder_devboard" / "camera_ouis.h"
SEED = ROOT / "tools" / "seed_ouis.txt"

# (regex on the IEEE company name, short name shown on the Flipper, 1 = camera maker / 0 = IoT chip maker)
RULES = [
    (r"hikvision", "Hikvision", 1),
    (r"ezviz", "Ezviz", 1),
    (r"dahua", "Dahua", 1),
    (r"\bimou\b", "Imou", 1),
    (r"wyze", "Wyze", 1),
    (r"reolink", "Reolink", 1),
    (r"amcrest", "Amcrest", 1),
    (r"foscam", "Foscam", 1),
    (r"uniview", "Uniview", 1),
    (r"xiongmai", "Xiongmai", 1),
    (r"\barlo\b", "Arlo", 1),
    (r"immedia semiconductor|blink by amazon", "Blink", 1),
    (r"^ring llc", "Ring", 1),
    (r"shanghai xiaoyi", "YI", 1),
    (r"imilab", "Imilab", 1),
    (r"gwelltimes", "Gwell", 1),       # Yoosee cameras
    (r"lorex", "Lorex", 1),
    (r"swann communications", "Swann", 1),
    (r"wansview", "Wansview", 1),
    (r"vivotek", "Vivotek", 1),
    (r"axis communications", "Axis", 1),
    (r"hanwha (techwin|vision)", "Hanwha", 1),
    (r"ingenic semiconductor", "Ingenic", 1),  # camera SoCs ("ingenic" alone also hits Ingenico)
    (r"sigmastar", "SigmaStar", 1),   # camera SoCs
    (r"fullhan", "Fullhan", 1),       # camera SoCs
    (r"espressif", "Espressif", 0),
    (r"tuya", "Tuya", 0),
    (r"beken", "Beken", 0),
    (r"bouffalo", "Bouffalo", 0),
    (r"fn-link", "Fn-Link", 0),       # Wi-Fi modules in cheap cameras
    (r"shenzhen bilian", "Bilian", 0),  # Wi-Fi modules in cheap cameras
    (r"quectel", "Quectel", 0),        # Wi-Fi modules (FC41D...) in cheap cameras
    (r"high-flying|hi-flying", "HF", 0),
    (r"mxchip", "MXCHIP", 0),
    (r"lierda", "Lierda", 0),
    (r"winner micro", "WinnerMicro", 0),
    (r"asr microelectronics", "ASR", 0),
    (r"ampak", "AMPAK", 0),
    (r"goke microelectronics", "Goke", 1),  # camera SoCs
    # Wi-Fi chips / modules found in cheap and hidden cameras (research 2026-12-12)
    (r"altobeam", "AltoBeam", 0),      # ATBM6031/6441/6062: "widely used in IP cameras", Wyze Cam v4
    (r"shenzhen icomm semiconductor|^icomm hk", "iComm", 0),  # SSV6x5x Wi-Fi in cheap Hi35xx/Anyka cams
    (r"xradio technology", "XRadio", 0),  # Allwinner XR819/XR872 Wi-Fi
    (r"^allwinner technology", "Allwinner", 0),  # V3s/V851 camera SoCs (also tablets)
    (r"ai-thinker", "Ai-Thinker", 0),  # ESP32-CAM boards

    # --- more camera / CCTV makers (camera-only companies: +3) ---
    (r"hualai", "Hualai", 1),          # factory behind Wyze cameras
    (r"shenzhen qihu|shenzhen qihoo", "360", 1),  # 360 smart cameras
    (r"tiandy", "Tiandy", 1),
    (r"infinova", "Infinova", 1),
    (r"honeywell (video|security)", "Honeywell", 1),
    (r"bosch security", "Bosch", 1),
    (r"samsung techwin", "Hanwha", 1),
    (r"^i-pro", "i-PRO", 1),
    (r"mobotix", "Mobotix", 1),
    (r"avigilon", "Avigilon", 1),
    (r"geovision", "GeoVision", 1),
    (r"acti corporation", "ACTi", 1),
    (r"jovision", "Jovision", 1),
    (r"^tvt co", "TVT", 1),
    (r"raysharp", "Raysharp", 1),
    (r"cp plus", "CP Plus", 1),
    (r"provision-isr|provision thai", "Provision", 1),
    (r"milesight", "Milesight", 1),
    (r"zmodo", "Zmodo", 1),
    (r"dropcam|nest labs", "Nest", 1),
    (r"canary connect", "Canary", 1),
    (r"spotcam", "SpotCam", 1),
    (r"y-cam", "Y-cam", 1),
    (r"reecam", "Reecam", 1),
    (r"ibaby", "iBaby", 1),
    (r"nanit", "Nanit", 1),
    (r"night owl", "Night Owl", 1),
    (r"grandeye", "Grandeye", 1),
    (r"watchnet", "Watchnet", 1),
    (r"cctv", "CCTV", 1),
    (r"surveillance", "Surveil", 1),
    (r"earthcam", "EarthCam", 1),
    (r"flock safety", "Flock", 1),
    (r"network video tech", "NVT", 1),
    (r"hankvision", "Hankvision", 1),
    (r"safe vision", "SafeVision", 1),
    (r"focus vision security", "FocusVis", 1),
    (r"(santachi|streaming|hotek|acto digital|ray shine|rsi|tenveo|new seaunion|co-edifice|optical network) video",
     "VideoCam", 1),
    (r"zepcam|modcam|inetcam|^netcam|mini-cam|drivecam", "Cam", 1),
    (r"smarteye digital", "Smarteye", 1),
    (r"qualvision", "Qualvision", 1),
    (r"zmvision", "Zmvision", 1),
    (r"verkada", "Verkada", 1),
    (r"^instar deutschland", "INSTAR", 1),
    # cross-checked with SquachWatch-CYD (GPL-3.0, skizzophrenic) 2026-12-12; each re-read from the registry
    (r"^axon enterprise", "Axon", 1),        # police body cameras
    (r"^watchguard video", "WatchGuard", 1), # body / dash cameras (Motorola), not WatchGuard firewalls
    (r"^digital ally", "DigAlly", 1),       # body / dash cameras
    (r"^genetec", "Genetec", 1),             # AutoVu plate-reader cameras
    (r"^flir systems", "FLIR", 1),           # thermal cameras
    (r"luxottica", "RayBanMeta", 1),         # Ray-Ban / Oakley Meta camera glasses
    (r"^vuzix", "Vuzix", 1),                 # camera glasses
    (r"lingban technology", "Rokid", 1),     # camera glasses
    (r"^sz dji technology|^dji baiwang", "DJI", 1),  # camera drones
    (r"^skydio", "Skydio", 1),               # camera drones
    (r"^parrot sa", "Parrot", 0),            # drones, but its old blocks are car hands-free kits
    (r"^gopro", "GoPro", 1),           # action cameras (Wi-Fi hotspot "GP...")
    (r"dji osmo", "DJI Osmo", 1),      # pocket / action cameras
    # dashcams / fleet cameras (prefixes cross-checked with SquachWatch-CYD, GPL-3.0, by skizzophrenic)
    (r"^70mai", "70mai", 1),
    (r"^pittasoft", "BlackVue", 1),
    (r"^thinkware", "Thinkware", 1),
    (r"^lytx", "Lytx", 1),
    (r"samsara networks", "Samsara", 1),

    # --- big brands that also sell cameras, but mostly phones/routers/TVs/speakers: +1 only ---
    (r"^xiaomi|beijing xiaomi", "Xiaomi", 0),
    (r"tp-link", "TP-Link", 0),        # Tapo cameras
    (r"mercury communication|shenzhen mercury", "Mercury", 0),  # TP-Link sub-brand, cameras too
    (r"shenzhen fast technologies", "FAST", 0),
    (r"d-link", "D-Link", 0),
    (r"tenda technology|shen zhen tenda", "Tenda", 0),
    (r"^amazon technologies|^amazon\.com", "Amazon", 0),
    (r"^google, inc", "Google", 0),
    (r"logitech", "Logitech", 0),
    (r"lumi united", "Aqara", 0),
    (r"^vtech (telecommunications|communications|electronics)", "VTech", 0),  # baby monitors
    (r"netatmo", "Netatmo", 0),
    (r"simplisafe", "SimpliSafe", 0),
    (r"vivint", "Vivint", 0),
    (r"ademco", "Ademco", 0),
    (r"uniden", "Uniden", 0),
    (r"qihoo\s+360", "360", 0),
    (r"novatek", "Novatek", 0),        # dashcam / camera SoCs
    (r"hisilicon", "HiSilicon", 0),    # camera SoCs, also TV boxes
    (r"^realtek semiconductor", "Realtek", 0),  # Wi-Fi in many cheap cameras, but in everything else too
]


def from_ieee(path):
    out = {}
    if str(path).endswith(".csv"):
        import csv
        with open(path, encoding="utf-8", errors="replace") as f:
            for r in csv.reader(f):
                if len(r) < 3 or r[0] != "MA-L" or len(r[1]) != 6:
                    continue
                org = r[2].lower()
                for rx, name, cam in RULES:
                    if re.search(rx, org):
                        out[int(r[1], 16)] = (name, cam)
                        break
        return out
    pat = re.compile(r"^\s*([0-9A-F]{2})-([0-9A-F]{2})-([0-9A-F]{2})\s+\(hex\)\s+(.+?)\s*$")
    for raw in pathlib.Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
        m = pat.match(raw)
        if not m:
            continue
        org = m.group(4).lower()
        for rx, name, cam in RULES:
            if re.search(rx, org):
                out[int(m.group(1) + m.group(2) + m.group(3), 16)] = (name, cam)
                break
    return out


def from_seed():
    cams = {name: cam for _, name, cam in RULES}
    out = {}
    for raw in SEED.read_text().splitlines():
        raw = raw.split("#")[0].strip()
        if not raw:
            continue
        prefix, name = raw.split(None, 1)
        out[int(prefix.replace(":", ""), 16)] = (name.strip(), cams[name.strip()])
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ieee", help="path to the IEEE oui.txt")
    args = ap.parse_args()
    table = from_ieee(args.ieee) if args.ieee else from_seed()
    names = sorted({v for v in table.values()}, key=lambda v: (-v[1], v[0]))
    idx = {v: i for i, v in enumerate(names)}
    src = "IEEE registry" if args.ieee else "tools/seed_ouis.txt (hand-picked, unverified)"
    lines = [
        "// Generated by tools/gen_ouis.py from " + src + ". Do not edit.",
        "#pragma once",
        "#include <stdint.h>",
        "",
        "struct VendorInfo { const char* name; uint8_t camera; };",
        "struct OuiEntry { uint32_t oui; uint8_t vendor; };",
        "",
        "static const VendorInfo VENDORS[] = {",
    ]
    lines += [f'  {{"{n}", {c}}},' for n, c in names]
    lines += ["};", "", "static const OuiEntry OUIS[] = {"]
    lines += [f"  {{0x{o:06X}, {idx[table[o]]}}},  // {table[o][0]}" for o in sorted(table)]
    lines += ["};", "static const uint32_t OUI_COUNT = sizeof(OUIS) / sizeof(OUIS[0]);", ""]
    OUT.write_text("\n".join(lines))
    print(f"{OUT}: {len(table)} prefixes, {len(names)} vendors")
    for n, c in names:
        print(f"  {n:10s} {'camera' if c else 'iot   '} {sum(1 for v in table.values() if v == (n, c))}")


if __name__ == "__main__":
    main()
