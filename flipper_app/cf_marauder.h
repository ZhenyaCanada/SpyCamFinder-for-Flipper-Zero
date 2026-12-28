// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 CamFinder authors
#pragma once

// CamFinder on ESP32 Marauder (v1.14+, checked against v1.21.1 on the Flipper Wi-Fi devboard).
// Plain C, no Flipper headers, so it can be unit-tested on a PC (tests/test_marauder.c).
//
// Marauder lines this app uses (after an optional "> " prompt):
//   help     "foxhunt -w <ap>/-s <ap> <station>/..."           -> board runs Marauder
//   scanall  "-67 Ch: 2 02:00:00:00:00:10 ESSID: Net 11 15"     AP: rssi, channel, BSSID, name, 2 codes
//            "-85 Ch: 3 02:00:00:00:00:11 ESSID:  02:00:00:00:00:11 11 1C"   hidden AP (name = BSSID)
//            "15: sta: 02:00:00:00:00:12 -> ap: 02:00:00:00:00:13"           client N (index N-1)
//            "14: ap: 02:00:00:00:00:14 -> sta: 01:00:5e:00:00:16"           same, other direction
//   foxhunt  "Net RSSI: -66" / "02:00:00:00:00:12 RSSI: -67"   one line per frame from the target
// scanall clears Marauder's AP list, so an AP's index is its position in the current scan's output.
// The client list is NOT cleared by scanall (only by "clearlist -c").
//
// Camera classification is the same as the CamFinder devboard firmware (camfinder_devboard.ino), minus
// the upload-rate flags U/u: Marauder has no per-device byte counts. Keep both in step.

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// camera_ouis.h is written for C++ ("static const VendorInfo VENDORS[]"); declare the type names for C.
typedef struct VendorInfo VendorInfo;
typedef struct OuiEntry OuiEntry;
#include "../devboard_fw/camfinder_devboard/camera_ouis.h"

#define CF_NO_VENDOR 0xFF

static inline const char* cf_skip_prompt(const char* p) {
    while(*p == '>' || *p == ' ' || *p == '\t')
        p++;
    return p;
}

static inline int cf_hex(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// "aa:bb:cc:dd:ee:ff" (either case) at s -> 6 bytes. Does not require s to end there.
static inline bool cf_parse_mac(const char* s, uint8_t out[6]) {
    for(int i = 0; i < 6; i++) {
        int h = cf_hex(s[i * 3]), l = cf_hex(s[i * 3 + 1]);
        if(h < 0 || l < 0) return false;
        if(i < 5 && s[i * 3 + 2] != ':') return false;
        out[i] = (uint8_t)(h * 16 + l);
    }
    return true;
}

// Canonical upper-case "AA:BB:CC:DD:EE:FF" (what the CamFinder app shows and logs).
static inline void cf_format_mac(const uint8_t m[6], char out[18]) {
    static const char hx[] = "0123456789ABCDEF";
    for(int i = 0; i < 6; i++) {
        out[i * 3] = hx[m[i] >> 4];
        out[i * 3 + 1] = hx[m[i] & 15];
        out[i * 3 + 2] = i < 5 ? ':' : 0;
    }
}

static inline uint8_t cf_vendor_of(const uint8_t* m) {
    if(m[0] & 0x02) return CF_NO_VENDOR; // locally administered (randomized): not a vendor prefix
    uint32_t o = ((uint32_t)m[0] << 16) | ((uint32_t)m[1] << 8) | m[2];
    int lo = 0, hi = (int)OUI_COUNT - 1;
    while(lo <= hi) {
        int mid = (lo + hi) / 2;
        if(OUIS[mid].oui == o) return OUIS[mid].vendor;
        if(OUIS[mid].oui < o)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return CF_NO_VENDOR;
}

static inline bool cf_contains_ci(const char* s, const char* sub) {
    size_t n = strlen(sub);
    for(; *s; s++) {
        size_t i = 0;
        while(i < n && s[i] && tolower((unsigned char)s[i]) == sub[i])
            i++;
        if(i == n) return true;
    }
    return false;
}

// P2P camera setup hotspot named after the camera's UID: "ABCD-123456-ABCDE".
static inline bool cf_p2p_uid_name(const char* s) {
    int n = 0;
    while(s[n] >= 'A' && s[n] <= 'Z')
        n++;
    if(n < 3 || n > 4 || s[n] != '-') return false;
    s += n + 1;
    for(int i = 0; i < 6; i++)
        if(!isdigit((unsigned char)*s++)) return false;
    if(*s++ != '-') return false;
    for(int i = 0; i < 5; i++, s++)
        if(*s < 'A' || *s > 'Z') return false;
    return *s == 0;
}

static inline bool cf_camera_like_name(const char* s) {
    static const char* const pats[] = {
        "cam",   "ipc",      "v380",  "yoosee",    "gw_ap",    "hdwifi", "smartlife", "ezviz",
        "imou",  "dahua",    "hikvision", "spy",   "nanny",    "wansview",
        "dgk-",  "accq-",    "bccq-", "xccq-",     "meye_",
        // A9 / V720 mini cameras, Tuya setup hotspots (see camfinder_devboard.ino)
        "accq_", "bccq_",    "xccq_", "nax_",      "smart life", "tuya",
        // police / plate cameras (from SquachWatch-CYD): Axon body cams "AXON-", Flock setup "flock-"
        "axon-", "flock-", "flock camera",
        "viofo", "blackvue", "70mai", "thinkware", "nextbase", "rove_r", "redtiger",  "vantrue"};
    if(!s[0]) return false;
    for(size_t i = 0; i < sizeof(pats) / sizeof(pats[0]); i++)
        if(cf_contains_ci(s, pats[i])) return true;
    if((s[0] == 'M' || s[0] == 'm') && (s[1] == 'V' || s[1] == 'v')) {
        int d = 0;
        while(isdigit((unsigned char)s[2 + d]))
            d++;
        if(d >= 6) return true;
    }
    // Axon Body 2/3/4 cameras: "AB2-" .. "AB4-"
    if(s[0] == 'A' && s[1] == 'B' && s[2] >= '2' && s[2] <= '4' && s[3] == '-') return true;
    // Tuya setup hotspot "SL-XXXX" / "SL_XXXX"
    if((s[0] == 'S' || s[0] == 's') && (s[1] == 'L' || s[1] == 'l') && (s[2] == '-' || s[2] == '_')) {
        int n = 0;
        while(isalnum((unsigned char)s[3 + n]))
            n++;
        if(n >= 3 && n <= 6 && !s[3 + n]) return true;
    }
    return cf_p2p_uid_name(s);
}

// Flags + score, as the firmware's score_of() without U/u.
// kbps: client upload rate from Marauder's "uprate" add-on (0 when unknown). Same thresholds as the
// CamFinder firmware: U >= 150 kbit/s (+2, steady video), u >= 40 kbit/s (+1).
static inline int
    cf_score(uint8_t vendor, bool ssid_hit, bool is_ap, bool randomized, uint32_t kbps, char flags[8]) {
    int sc = 0;
    char* f = flags;
    if(vendor != CF_NO_VENDOR) {
        if(VENDORS[vendor].camera) {
            sc += 3;
            *f++ = 'C';
        } else {
            sc += 1;
            *f++ = 'I';
        }
    }
    if(ssid_hit) {
        sc += 3;
        *f++ = 'S';
    }
    if(kbps >= 150) {
        sc += 2;
        *f++ = 'U';
    } else if(kbps >= 40) {
        sc += 1;
        *f++ = 'u';
    }
    if(is_ap) *f++ = 'A';
    if(randomized) *f++ = 'R';
    if(f == flags) *f++ = '-';
    *f = 0;
    return sc;
}

// True if a "help" line documents foxhunt (Marauder v1.14+).
static inline bool cf_help_has_foxhunt(const char* line) {
    const char* p = cf_skip_prompt(line);
    if(strncmp(p, "foxhunt", 7) != 0) return false;
    return p[7] == 0 || p[7] == ' ' || p[7] == '\r';
}

// True if a "help" line documents the CamFinder "uprate" add-on (Marauder v1.21.1-cf).
static inline bool cf_help_has_uprate(const char* line) {
    const char* p = cf_skip_prompt(line);
    return strncmp(p, "uprate ", 7) == 0;
}

// "UPRATE aa:bb:cc:dd:ee:ff <kbit/s> <ch> <rssi>" from the uprate add-on.
static inline bool cf_parse_uprate_line(const char* line, uint8_t mac[6], uint32_t* kbps, int* ch, int* rssi) {
    const char* p = cf_skip_prompt(line);
    if(strncmp(p, "UPRATE ", 7) != 0) return false;
    p += 7;
    if(!cf_parse_mac(p, mac)) return false;
    p += 17;
    char* end;
    unsigned long k = strtoul(p, &end, 10);
    if(end == p) return false;
    p = end;
    long c = strtol(p, &end, 10);
    if(end == p || c < 1 || c > 14) return false;
    p = end;
    long r = strtol(p, &end, 10);
    if(end == p || r < -127 || r > 0) return false;
    *kbps = (uint32_t)k;
    *ch = (int)c;
    *rssi = (int)r;
    return true;
}

static inline void cf_sanitize_copy(char* out, size_t size, const char* src, size_t len) {
    if(!size) return;
    // One output char per input character: a UTF-8 sequence (e.g. the curly apostrophe in
    // "Bob’s Wifi") becomes one char, not one '?' per byte. Curly quotes become plain ones.
    size_t o = 0;
    for(size_t i = 0; i < len && o + 1 < size; i++) {
        unsigned char c = (unsigned char)src[i];
        if(c >= 0x80 && c < 0xC0) continue; // continuation byte of a sequence already written
        char ch = (char)c;
        if(c >= 0xC0) {
            if(c == 0xE2 && i + 2 < len && (unsigned char)src[i + 1] == 0x80) {
                unsigned char k = (unsigned char)src[i + 2];
                ch = (k == 0x98 || k == 0x99) ? '\'' : (k == 0x9C || k == 0x9D) ? '"' : '?';
            } else {
                ch = '?';
            }
        } else if(c < 32 || c == 127 || c == '|') {
            ch = '?';
        }
        out[o++] = ch;
    }
    out[o] = 0;
}

// scanall AP line. name gets "" for hidden networks (Marauder prints the BSSID as the name).
static inline bool cf_parse_ap_line(
    const char* line,
    int* rssi,
    int* ch,
    uint8_t mac[6],
    char* name,
    size_t name_size) {
    const char* p = cf_skip_prompt(line);
    char* end;
    long r = strtol(p, &end, 10);
    if(end == p || r < -127 || r > 0) return false;
    if(strncmp(end, " Ch: ", 5) != 0) return false;
    p = end + 5;
    long c = strtol(p, &end, 10);
    if(end == p || c < 1 || c > 14 || *end != ' ') return false;
    p = end + 1;
    if(!cf_parse_mac(p, mac)) return false;
    p += 17;
    if(strncmp(p, " ESSID: ", 8) != 0) return false;
    p += 8;

    // Drop trailing CR/spaces, then the two short code fields Marauder appends ("11 15").
    size_t len = strlen(p);
    while(len && (p[len - 1] == '\r' || p[len - 1] == '\n' || p[len - 1] == ' '))
        len--;
    for(int k = 0; k < 2; k++) {
        size_t sp = len;
        while(sp && p[sp - 1] != ' ')
            sp--;
        if(!sp || len - sp > 4) break; // no short trailing token: leave the name alone
        len = sp - 1;
    }

    // Hidden network: the name is the BSSID itself (with an extra leading space).
    const char* nm = p;
    size_t nl = len;
    while(nl && *nm == ' ') {
        nm++;
        nl--;
    }
    uint8_t m2[6];
    if(nl == 17 && cf_parse_mac(nm, m2) && memcmp(m2, mac, 6) == 0) nl = 0;

    if(name) cf_sanitize_copy(name, name_size, nm, nl);
    if(rssi) *rssi = (int)r;
    if(ch) *ch = (int)c;
    return true;
}

// scanall client line: "N: sta: S -> ap: A" or "N: ap: A -> sta: S". *index = N - 1.
static inline bool cf_parse_sta_line(const char* line, int* index, uint8_t sta[6], uint8_t ap[6]) {
    const char* p = cf_skip_prompt(line);
    char* end;
    long n = strtol(p, &end, 10);
    if(end == p || n < 1 || strncmp(end, ": ", 2) != 0) return false;
    p = end + 2;
    uint8_t* first;
    uint8_t* second;
    const char* mid;
    if(strncmp(p, "sta: ", 5) == 0) {
        p += 5;
        first = sta;
        second = ap;
        mid = " -> ap: ";
    } else if(strncmp(p, "ap: ", 4) == 0) {
        p += 4;
        first = ap;
        second = sta;
        mid = " -> sta: ";
    } else {
        return false;
    }
    if(!cf_parse_mac(p, first)) return false;
    p += 17;
    size_t ml = strlen(mid);
    if(strncmp(p, mid, ml) != 0) return false;
    if(!cf_parse_mac(p + ml, second)) return false;
    if(index) *index = (int)(n - 1);
    return true;
}

// foxhunt reading "<name or MAC> RSSI: <n>": uses the last "RSSI: " preceded by a space or line start.
static inline bool cf_parse_fox_line(const char* line, int* rssi) {
    const char* key = "RSSI: ";
    const char* hit = NULL;
    const char* p = line;
    while((p = strstr(p, key)) != NULL) {
        if(p == line || p[-1] == ' ' || p[-1] == '>') hit = p;
        p++;
    }
    if(!hit) return false;
    const char* num = hit + 6;
    char* end;
    long r = strtol(num, &end, 10);
    if(end == num || r < -127 || r >= 0) return false;
    if(rssi) *rssi = (int)r;
    return true;
}
