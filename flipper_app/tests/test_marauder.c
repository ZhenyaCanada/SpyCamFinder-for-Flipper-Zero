// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 CamFinder authors
// Host tests for cf_marauder.h. Lines follow Marauder v1.21.1 output, with made-up names and addresses.
//   cc -Wall -Wextra -I. tests/test_marauder.c -o /tmp/t && /tmp/t     (run from flipper_app/)
#include <stdio.h>
#include "cf_marauder.h"

static int fails = 0;
#define CHECK(c)                                                \
    do {                                                        \
        if(!(c)) {                                              \
            printf("FAIL line %d: %s\n", __LINE__, #c);         \
            fails++;                                            \
        }                                                       \
    } while(0)

static bool mac_is(const uint8_t m[6], const char* s) {
    uint8_t o[6];
    return cf_parse_mac(s, o) && memcmp(o, m, 6) == 0;
}

int main(void) {
    int r, ch, idx;
    uint8_t mac[6], sta[6], ap[6];
    char name[33];

    // AP lines
    CHECK(cf_parse_ap_line("-67 Ch: 2 02:00:00:00:00:10 ESSID: Net 11 15", &r, &ch, mac, name, sizeof name));
    CHECK(r == -67 && ch == 2 && mac_is(mac, "02:00:00:00:00:10") && !strcmp(name, "Net"));
    CHECK(cf_parse_ap_line("> -67 Ch: 2 02:00:00:00:00:10 ESSID: Net 11 15", &r, &ch, mac, name, sizeof name));
    CHECK(cf_parse_ap_line(
        "-72 Ch: 11 02:00:00:00:00:15 ESSID: A long example network name 11 15", &r, &ch, mac, name, sizeof name));
    CHECK(ch == 11 && !strcmp(name, "A long example network name"));
    // UTF-8 names: one char per character, curly apostrophe -> plain one
    CHECK(cf_parse_ap_line("-86 Ch: 6 11:22:33:44:55:66 ESSID: Bob\xe2\x80\x99s Wifi 11 15", &r, &ch, mac, name, sizeof name));
    CHECK(!strcmp(name, "Bob's Wifi"));
    CHECK(cf_parse_ap_line("-86 Ch: 6 11:22:33:44:55:66 ESSID: Caf\xc3\xa9 11 15", &r, &ch, mac, name, sizeof name));
    CHECK(!strcmp(name, "Caf?"));
    CHECK(cf_parse_ap_line("-85 Ch: 3 02:00:00:00:00:11 ESSID:  02:00:00:00:00:11 11 1C", &r, &ch, mac, name, sizeof name));
    CHECK(name[0] == 0 && mac_is(mac, "02:00:00:00:00:11")); // hidden
    CHECK(cf_parse_ap_line("-79 Ch: 6 02:00:00:00:00:16 ESSID: SmartLife-1A2B 21 00", &r, &ch, mac, name, sizeof name));
    CHECK(!strcmp(name, "SmartLife-1A2B"));
    CHECK(cf_parse_ap_line("-73 Ch: 9 02:00:00:00:00:17 ESSID: Bob\xE2\x80\x99s Wifi 11 04", &r, &ch, mac, name, sizeof name));
    CHECK(!strcmp(name, "Bob's Wifi"));
    CHECK(cf_parse_ap_line("-60 Ch: 1 00:11:22:33:44:55 ESSID: A|B 11 15\r", &r, &ch, mac, name, sizeof name));
    CHECK(!strcmp(name, "A?B")); // '|' would break nothing here, but keep names printable
    CHECK(!cf_parse_ap_line("15: sta: 02:00:00:00:00:12 -> ap: 02:00:00:00:00:13", &r, &ch, mac, name, sizeof name));
    CHECK(!cf_parse_ap_line("[0][CH:11] example net -86", &r, &ch, mac, name, sizeof name));
    CHECK(!cf_parse_ap_line("Scanning for APs and Stations. Stop with stopscan", &r, &ch, mac, name, sizeof name));

    // client lines
    CHECK(cf_parse_sta_line("15: sta: 02:00:00:00:00:12 -> ap: 02:00:00:00:00:13", &idx, sta, ap));
    CHECK(idx == 14 && mac_is(sta, "02:00:00:00:00:12") && mac_is(ap, "02:00:00:00:00:13"));
    CHECK(cf_parse_sta_line("> 14: ap: 02:00:00:00:00:14 -> sta: 01:00:5e:00:00:16", &idx, sta, ap));
    CHECK(idx == 13 && mac_is(ap, "02:00:00:00:00:14") && mac_is(sta, "01:00:5e:00:00:16"));
    CHECK(!cf_parse_sta_line("-67 Ch: 2 02:00:00:00:00:10 ESSID: Net 11 15", &idx, sta, ap));
    CHECK(!cf_parse_sta_line("[0] Net -66:", &idx, sta, ap));

    // help + foxhunt
    CHECK(cf_help_has_foxhunt("foxhunt -w <ap>/-s <ap> <station>/-b <ble>/-t <findmy>/-f <flipper>"));
    CHECK(cf_help_has_foxhunt("> foxhunt -w <ap>"));
    CHECK(!cf_help_has_foxhunt("#foxhunt -w 3"));
    CHECK(!cf_help_has_foxhunt("scanall"));
    CHECK(cf_parse_fox_line("02:00:00:00:00:12 RSSI: -67", &r) && r == -67);
    CHECK(cf_parse_fox_line("> Net RSSI: -44", &r) && r == -44);
    CHECK(cf_parse_fox_line("My RSSI: net RSSI: -50", &r) && r == -50);
    CHECK(!cf_parse_fox_line("    RSSI: -82x", &r) || r == -82);
    CHECK(!cf_parse_fox_line("StartingStation Fox Hunt. Stop with stopscan", &r));

    // classification (same rules as the devboard firmware)
    char fl[8];
    uint8_t m[6];
    cf_parse_mac("FC:B6:9D:00:00:01", m); // Dahua prefix in camera_ouis.h
    uint8_t v = cf_vendor_of(m);
    CHECK(v != CF_NO_VENDOR && VENDORS[v].camera);
    CHECK(cf_score(v, false, false, false, 0, fl) == 3 && !strcmp(fl, "C"));
    cf_parse_mac("FC:B4:67:00:00:01", m); // Espressif
    v = cf_vendor_of(m);
    CHECK(v != CF_NO_VENDOR && !VENDORS[v].camera);
    CHECK(cf_score(v, true, true, false, 0, fl) == 4 && !strcmp(fl, "ISA"));
    cf_parse_mac("02:00:00:00:00:18", m); // randomized bit set
    CHECK(cf_vendor_of(m) == CF_NO_VENDOR);
    CHECK(cf_score(CF_NO_VENDOR, false, true, true, 0, fl) == 0 && !strcmp(fl, "AR"));
    CHECK(cf_score(CF_NO_VENDOR, false, false, false, 0, fl) == 0 && !strcmp(fl, "-"));
    // upload rate (uprate add-on)
    CHECK(cf_score(CF_NO_VENDOR, false, false, false, 39, fl) == 0 && !strcmp(fl, "-"));
    CHECK(cf_score(CF_NO_VENDOR, false, false, false, 40, fl) == 1 && !strcmp(fl, "u"));
    CHECK(cf_score(v, false, false, false, 150, fl) == 3 && !strcmp(fl, "IU"));
    CHECK(cf_help_has_uprate("uprate [on/off] (client upload kbit/s during scanall)"));
    CHECK(!cf_help_has_uprate("#uprate on"));
    {
        uint32_t k;
        int c, rr;
        CHECK(cf_parse_uprate_line("UPRATE 02:00:00:00:00:16 312 6 -58", mac, &k, &c, &rr));
        CHECK(mac_is(mac, "02:00:00:00:00:16") && k == 312 && c == 6 && rr == -58);
        CHECK(cf_parse_uprate_line("> UPRATE 02:00:00:00:00:16 8 11 -90", mac, &k, &c, &rr) && k == 8);
        CHECK(!cf_parse_uprate_line("UPRATE 02:00:00:00:00:16 8 0 -90", mac, &k, &c, &rr));
        CHECK(!cf_parse_uprate_line("UPRATE 02:00:00:00:00 8 6 -90", mac, &k, &c, &rr));
        CHECK(!cf_parse_uprate_line("uprate: on", mac, &k, &c, &rr));
    }
    CHECK(cf_camera_like_name("SmartLife-1A2B"));
    CHECK(cf_camera_like_name("MV123456"));
    CHECK(cf_camera_like_name("ABCD-123456-ABCDE"));
    CHECK(cf_camera_like_name("IPC_AP_1"));
    CHECK(!cf_camera_like_name("BELL000"));
    // research 2026-12-12: A9/V720, Tuya, Sricam setup hotspots
    CHECK(cf_camera_like_name("ACCQ_A9_1F2E"));
    CHECK(cf_camera_like_name("NAX_8A21"));
    CHECK(cf_camera_like_name("Smart Life_3C4"));
    CHECK(cf_camera_like_name("TUYA_IPC-1A2B"));
    CHECK(cf_camera_like_name("SL-1A2B"));
    CHECK(cf_camera_like_name("SL_A1B2C3"));
    CHECK(cf_camera_like_name("IPC_123456"));
    CHECK(!cf_camera_like_name("SL-Guest-Network"));
    CHECK(cf_camera_like_name("AB3-X1234567"));  // Axon Body 3
    CHECK(cf_camera_like_name("AXON-FLEET-12"));
    CHECK(cf_camera_like_name("flock-a1b2c3"));
    CHECK(!cf_camera_like_name("ABC-Home"));
    CHECK(!cf_camera_like_name("AB5-Router"));
    CHECK(!cf_camera_like_name("SLOWPOKE"));
    CHECK(!cf_camera_like_name("Rogers0000"));
    // new vendors from the IEEE registry
    {
        uint8_t m2[6];
        cf_parse_mac("08:76:83:00:00:01", m2); // AltoBeam: Wi-Fi chip in IP cameras -> I
        uint8_t v2 = cf_vendor_of(m2);
        CHECK(v2 != CF_NO_VENDOR && !strcmp(VENDORS[v2].name, "AltoBeam") && !VENDORS[v2].camera);
        cf_parse_mac("08:1A:1E:00:00:01", m2); // iComm
        v2 = cf_vendor_of(m2);
        CHECK(v2 != CF_NO_VENDOR && !strcmp(VENDORS[v2].name, "iComm"));
        cf_parse_mac("04:41:69:00:00:01", m2); // GoPro: a camera -> C
        v2 = cf_vendor_of(m2);
        CHECK(v2 != CF_NO_VENDOR && !strcmp(VENDORS[v2].name, "GoPro") && VENDORS[v2].camera);
        cf_parse_mac("38:47:12:00:00:01", m2); // Luxottica: Ray-Ban Meta camera glasses
        v2 = cf_vendor_of(m2);
        CHECK(v2 != CF_NO_VENDOR && !strcmp(VENDORS[v2].name, "RayBanMeta") && VENDORS[v2].camera);
        cf_parse_mac("60:60:1F:00:00:01", m2); // DJI drone
        v2 = cf_vendor_of(m2);
        CHECK(v2 != CF_NO_VENDOR && !strcmp(VENDORS[v2].name, "DJI") && VENDORS[v2].camera);
    }
    CHECK(!cf_camera_like_name(""));

    char out[18];
    cf_parse_mac("02:00:00:00:00:12", m);
    cf_format_mac(m, out);
    CHECK(!strcmp(out, "02:00:00:00:00:12"));

    printf(fails ? "%d FAILED\n" : "all marauder tests passed\n", fails);
    return fails != 0;
}
