// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 CamFinder authors
// CamFinder — firmware for the Flipper Zero Wi-Fi devboard (ESP32-S2).
// Passive, receive-only hidden-camera finder for 2.4 GHz Wi-Fi. Nothing is ever transmitted to any
// network: the radio only listens (promiscuous mode) while hopping channels 1..13.
//
// For every device it hears it scores how camera-like it is:
//   C  MAC prefix belongs to a camera maker (Hikvision, Dahua, Wyze, ...)          +3
//   I  MAC prefix belongs to a cheap IoT Wi-Fi chip maker (Espressif, Tuya, Beken) +1
//   S  network name looks like a camera's own hotspot (IPC-..., V380, GW_AP...)    +3
//   U  steady heavy upload (>= 150 kbit/s) — typical of a camera streaming video   +2
//   u  moderate upload (>= 40 kbit/s)                                              +1
//   A  it is an access point     R  randomized MAC (phones/laptops; never a vendor match)
//
// UART to the Flipper: UART0, GPIO43 = TX -> Flipper pin 14, GPIO44 = RX <- Flipper pin 13
// (fixed wiring on the official devboard). 115200 8N1, text lines.
//
// Flipper -> devboard:
//   HUNT                      hop channels, report the device list after every sweep
//   TRACK AA:BB:CC:DD:EE:FF 6 lock to channel 6, report RSSI of frames sent by that MAC
//   STOP                      stop listening
//   PING                      answers READY
// Devboard -> Flipper:
//   READY
//   B|<devices>|<sweep>       start of a list
//   D|<mac>|<rssi>|<ch>|<score>|<flags>|<kbps>|<vendor>|<name>   (best suspects first)
//   E                         end of a list
//   R|<rssi>|<frames>  /  R|none     every 200 ms while tracking
//
// Build: board "ESP32S2 Dev Module" (esp32 Arduino core 3.x), USB CDC On Boot: Disabled.

#include <WiFi.h>
#include "esp_wifi.h"
#include "camera_ouis.h"

#define FLIPPER Serial0
#define FLIPPER_TX_PIN 43
#define FLIPPER_RX_PIN 44

static const uint32_t DWELL_MS = 200;        // per channel; a sweep of 1..13 takes ~2.6 s
static const uint32_t FORGET_MS = 120000;    // drop devices not heard for 2 min
static const uint32_t TRACK_WINDOW_MS = 200;
static const int MAX_DEV = 128;
static const int MAX_REPORT = 60;
static const uint8_t NO_VENDOR = 0xFF;

struct Dev {
  uint8_t mac[6];
  uint8_t bssid[6];   // client: the AP it talks to
  char ssid[33];      // AP: its network name; client: a camera-like name it probed for
  int8_t rssi;
  uint8_t ch;
  bool used;
  bool is_ap;
  bool has_bssid;
  bool ssid_hit;
  uint8_t vendor;
  uint32_t up_bytes;  // to-DS data bytes this sweep
  uint32_t kbps;      // smoothed upload, kbit/s of time spent on its channel
  uint32_t last_ms;
};

static Dev devs[MAX_DEV];
static Dev snap[MAX_DEV];
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

static volatile bool hunting = false;
static volatile bool tracking = false;
static volatile uint32_t now_ms = 0;
static volatile uint8_t cur_ch = 1;
static uint32_t hop_start = 0;
static uint32_t dwell[14];
static uint32_t sweep_no = 0;

static uint8_t target[6];
static int track_best = -127;
static uint32_t track_frames = 0;
static uint32_t track_window = 0;

static char line[96];
static size_t line_len = 0;

// ---------- classification ----------

static uint8_t vendor_of(const uint8_t* m) {
  if(m[0] & 0x02) return NO_VENDOR;  // locally administered (randomized) — not a real vendor prefix
  uint32_t o = ((uint32_t)m[0] << 16) | ((uint32_t)m[1] << 8) | m[2];
  int lo = 0, hi = (int)OUI_COUNT - 1;
  while(lo <= hi) {
    int mid = (lo + hi) / 2;
    if(OUIS[mid].oui == o) return OUIS[mid].vendor;
    if(OUIS[mid].oui < o) lo = mid + 1;
    else hi = mid - 1;
  }
  return NO_VENDOR;
}

static bool contains_ci(const char* s, const char* sub) {
  size_t n = strlen(sub);
  for(; *s; s++) {
    size_t i = 0;
    while(i < n && s[i] && tolower((unsigned char)s[i]) == sub[i]) i++;
    if(i == n) return true;
  }
  return false;
}

// Names cameras give their own setup / offline hotspot. Heuristic: "cam" also matches e.g. "Campus".
// P2P camera setup hotspot named after the camera's UID: "ABCD-123456-ABCDE"
// (3-4 capitals, 6 digits, 5 capitals). Rule from SquachWatch-CYD by skizzophrenic.
static bool p2p_uid_name(const char* s) {
  int n = 0;
  while(s[n] >= 'A' && s[n] <= 'Z') n++;
  if(n < 3 || n > 4 || s[n] != '-') return false;
  s += n + 1;
  for(int i = 0; i < 6; i++)
    if(!isdigit((unsigned char)*s++)) return false;
  if(*s++ != '-') return false;
  for(int i = 0; i < 5; i++, s++)
    if(*s < 'A' || *s > 'Z') return false;
  return *s == 0;
}

static bool camera_like_name(const char* s) {
  static const char* const pats[] = {
    // generic / brand words
    "cam", "ipc", "v380", "yoosee", "gw_ap", "hdwifi", "smartlife", "ezviz", "imou", "dahua", "hikvision", "spy",
    "nanny", "wansview",
    // hidden / mini camera setup hotspots: DGK- (HDWifiCam), ?CCQ- (LookCam), MEYE_ (Sricam);
    // HCAM-, CLOUDCAM_ (YCC365), GW_IPC (Yoosee), IPC_AP_ (Zosi) are already caught by "cam" / "ipc"
    "dgk-", "accq-", "bccq-", "xccq-", "meye_",
    // A9 / V720 mini cameras ("ACCQ_A9_xxxx", "NAX_xxxx"); Tuya ("Smart Life_xxx", "Tuya Smart...",
    // TUYA_IPC-xxxx is caught by "ipc"); Sricam ("IPC_xxxx", also "ipc")
    "accq_", "bccq_", "xccq_", "nax_", "smart life", "tuya",
    // police / plate cameras (from SquachWatch-CYD): Axon body cams "AXON-", Flock setup "flock-"
    "axon-", "flock-", "flock camera",
    // dashcam hotspots
    "viofo", "blackvue", "70mai", "thinkware", "nextbase", "rove_r", "redtiger", "vantrue"};
  if(!s[0]) return false;
  for(const char* p : pats)
    if(contains_ci(s, p)) return true;
  // V380-style "MV" + digits
  if((s[0] == 'M' || s[0] == 'm') && (s[1] == 'V' || s[1] == 'v')) {
    int d = 0;
    while(isdigit((unsigned char)s[2 + d])) d++;
    if(d >= 6) return true;
  }
  // Axon Body 2/3/4 cameras: "AB2-" .. "AB4-"
  if(s[0] == 'A' && s[1] == 'B' && s[2] >= '2' && s[2] <= '4' && s[3] == '-') return true;
  // Tuya setup hotspot "SL-XXXX" / "SL_XXXX"
  if((s[0] == 'S' || s[0] == 's') && (s[1] == 'L' || s[1] == 'l') && (s[2] == '-' || s[2] == '_')) {
    int n = 0;
    while(isalnum((unsigned char)s[3 + n])) n++;
    if(n >= 3 && n <= 6 && !s[3 + n]) return true;
  }
  return p2p_uid_name(s);
}

static int score_of(const Dev& d, char* flags) {
  int sc = 0;
  char* f = flags;
  if(d.vendor != NO_VENDOR) {
    if(VENDORS[d.vendor].camera) { sc += 3; *f++ = 'C'; }
    else { sc += 1; *f++ = 'I'; }
  }
  if(d.ssid_hit) { sc += 3; *f++ = 'S'; }
  if(!d.is_ap) {
    if(d.kbps >= 150) { sc += 2; *f++ = 'U'; }
    else if(d.kbps >= 40) { sc += 1; *f++ = 'u'; }
  }
  if(d.is_ap) *f++ = 'A';
  if(d.mac[0] & 0x02) *f++ = 'R';
  if(f == flags) *f++ = '-';
  *f = 0;
  return sc;
}

// ---------- sniffer (Wi-Fi task) ----------

// call inside the critical section
static Dev* find_or_add(const uint8_t* mac) {
  int free_i = -1, evict = -1;
  for(int i = 0; i < MAX_DEV; i++) {
    if(devs[i].used) {
      if(memcmp(devs[i].mac, mac, 6) == 0) return &devs[i];
      // prefer evicting the oldest device with no vendor / name hit
      bool boring = devs[i].vendor == NO_VENDOR && !devs[i].ssid_hit;
      if(evict < 0 || (boring && devs[i].last_ms < devs[evict].last_ms)) evict = i;
    } else if(free_i < 0) {
      free_i = i;
    }
  }
  int i = free_i >= 0 ? free_i : evict;
  Dev* d = &devs[i];
  memset(d, 0, sizeof(*d));
  memcpy(d->mac, mac, 6);
  d->used = true;
  d->rssi = -127;
  d->vendor = vendor_of(mac);
  return d;
}

static void copy_ssid(char* out, const uint8_t* src, uint8_t len) {
  if(len > 32) len = 32;
  bool any = false;
  for(uint8_t i = 0; i < len; i++) {
    char c = (char)src[i];
    if(src[i]) any = true;
    out[i] = (c < 32 || c > 126 || c == '|') ? '?' : c;
  }
  out[any ? len : 0] = 0;
}

// walk the information elements: SSID (0) and DS parameter / channel (3)
static void parse_ies(const uint8_t* ie, int len, char* ssid_out, uint8_t* ch_out) {
  int pos = 0;
  while(pos + 2 <= len) {
    uint8_t id = ie[pos], l = ie[pos + 1];
    if(pos + 2 + l > len) break;
    if(id == 0 && ssid_out) copy_ssid(ssid_out, ie + pos + 2, l);
    else if(id == 3 && l == 1 && ch_out) *ch_out = ie[pos + 2];
    pos += 2 + l;
  }
}

static void sniff_cb(void* buf, wifi_promiscuous_pkt_type_t type) {
  const wifi_promiscuous_pkt_t* p = (const wifi_promiscuous_pkt_t*)buf;
  int len = p->rx_ctrl.sig_len - 4;  // minus FCS
  if(len < 24) return;
  const uint8_t* f = p->payload;
  const uint8_t* a1 = f + 4;
  const uint8_t* a2 = f + 10;  // transmitter
  int8_t rssi = p->rx_ctrl.rssi;

  if(tracking) {
    if(memcmp(a2, target, 6) != 0) return;
    portENTER_CRITICAL(&mux);
    if(rssi > track_best) track_best = rssi;
    track_frames++;
    portEXIT_CRITICAL(&mux);
    return;
  }
  if(!hunting || (a2[0] & 0x01)) return;  // multicast transmitter = junk

  uint8_t ftype = (f[0] >> 2) & 3, sub = f[0] >> 4, fl = f[1];
  portENTER_CRITICAL(&mux);
  Dev* d = nullptr;
  if(type == WIFI_PKT_MGMT && ftype == 0) {
    if(sub == 8 || sub == 5) {  // beacon / probe response: transmitter is an AP
      if(len >= 36) {
        d = find_or_add(a2);
        d->is_ap = true;
        uint8_t ch = 0;
        parse_ies(f + 36, len - 36, d->ssid, &ch);
        d->ch = ch ? ch : cur_ch;
        if(camera_like_name(d->ssid)) d->ssid_hit = true;
      }
    } else if(sub == 4) {  // probe request from a client
      d = find_or_add(a2);
      char s[33] = {0};
      parse_ies(f + 24, len - 24, s, nullptr);
      if(camera_like_name(s)) {
        d->ssid_hit = true;
        strcpy(d->ssid, s);
      }
      d->ch = cur_ch;
    } else if(sub == 0 || sub == 2) {  // (re)association request: client -> AP
      d = find_or_add(a2);
      memcpy(d->bssid, a1, 6);
      d->has_bssid = true;
      d->ch = cur_ch;
    }
  } else if(type == WIFI_PKT_DATA && ftype == 2) {
    bool to_ds = fl & 0x01, from_ds = fl & 0x02;
    if(to_ds && !from_ds) {  // client uploading to its AP
      d = find_or_add(a2);
      memcpy(d->bssid, a1, 6);
      d->has_bssid = true;
      d->up_bytes += len;
      d->ch = cur_ch;
    } else if(from_ds && !to_ds) {  // AP sending to a client
      d = find_or_add(a2);
      d->is_ap = true;
      if(!d->ch) d->ch = cur_ch;
    }
  }
  if(d) {
    d->rssi = d->rssi == -127 ? rssi : (int8_t)((d->rssi * 3 + rssi) / 4);
    d->last_ms = now_ms;
  }
  portEXIT_CRITICAL(&mux);
}

// ---------- modes ----------

static void radio_off() {
  hunting = false;
  tracking = false;
  esp_wifi_set_promiscuous(false);
}

static void set_channel(uint8_t ch) {
  cur_ch = ch;
  esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
}

static void start_hunt() {
  radio_off();
  memset(dwell, 0, sizeof(dwell));
  esp_wifi_set_promiscuous(true);
  set_channel(1);
  hop_start = millis();
  hunting = true;
}

static void start_track(const char* args) {
  unsigned int m[6], ch;
  if(sscanf(args, "%x:%x:%x:%x:%x:%x %u", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5], &ch) != 7 || ch < 1 ||
     ch > 13) {
    FLIPPER.println("ERR|bad TRACK");
    return;
  }
  radio_off();
  for(int i = 0; i < 6; i++) target[i] = (uint8_t)m[i];
  portENTER_CRITICAL(&mux);
  track_best = -127;
  track_frames = 0;
  portEXIT_CRITICAL(&mux);
  esp_wifi_set_promiscuous(true);
  set_channel((uint8_t)ch);
  track_window = millis();
  tracking = true;
}

// ---------- reporting ----------

static void end_sweep() {
  int n = 0;
  portENTER_CRITICAL(&mux);
  for(int i = 0; i < MAX_DEV; i++) {
    Dev& d = devs[i];
    if(!d.used) continue;
    if(now_ms - d.last_ms > FORGET_MS) {
      d.used = false;
      continue;
    }
    uint8_t ch = d.ch >= 1 && d.ch <= 13 ? d.ch : 0;
    if(ch && dwell[ch]) {
      uint32_t inst = d.up_bytes * 8 / dwell[ch];  // bytes*8/ms = kbit/s
      d.kbps = (d.kbps + inst) / 2;
    }
    d.up_bytes = 0;
    snap[n++] = d;
  }
  memset(dwell, 0, sizeof(dwell));
  portEXIT_CRITICAL(&mux);

  // clients: take the channel of their AP if we know it
  for(int i = 0; i < n; i++) {
    if(snap[i].is_ap || !snap[i].has_bssid) continue;
    for(int j = 0; j < n; j++)
      if(snap[j].is_ap && memcmp(snap[j].mac, snap[i].bssid, 6) == 0 && snap[j].ch) {
        snap[i].ch = snap[j].ch;
        break;
      }
  }

  static int8_t score[MAX_DEV];
  static uint8_t order[MAX_DEV];
  static char flags[MAX_DEV][8];
  for(int i = 0; i < n; i++) {
    score[i] = (int8_t)score_of(snap[i], flags[i]);
    order[i] = (uint8_t)i;
  }
  // best suspects first, then strongest signal
  for(int i = 1; i < n; i++) {
    uint8_t t = order[i];
    int j = i - 1;
    while(j >= 0 && (score[order[j]] < score[t] ||
                     (score[order[j]] == score[t] && snap[order[j]].rssi < snap[t].rssi))) {
      order[j + 1] = order[j];
      j--;
    }
    order[j + 1] = t;
  }

  sweep_no++;
  FLIPPER.printf("B|%d|%lu\n", n, (unsigned long)sweep_no);
  for(int k = 0; k < n && k < MAX_REPORT; k++) {
    const Dev& d = snap[order[k]];
    const char* name = d.ssid;
    if(!d.is_ap && !name[0] && d.has_bssid) {  // client: show the network it is on
      for(int j = 0; j < n; j++)
        if(snap[j].is_ap && memcmp(snap[j].mac, d.bssid, 6) == 0) {
          name = snap[j].ssid;
          break;
        }
    }
    FLIPPER.printf("D|%02X:%02X:%02X:%02X:%02X:%02X|%d|%u|%d|%s|%lu|%s|%s\n", d.mac[0], d.mac[1], d.mac[2],
                   d.mac[3], d.mac[4], d.mac[5], d.rssi, d.ch, score[order[k]], flags[order[k]],
                   (unsigned long)d.kbps, d.vendor == NO_VENDOR ? "" : VENDORS[d.vendor].name, name);
  }
  FLIPPER.println("E");
}

static void handle_line(char* s) {
  if(strcmp(s, "HUNT") == 0) {
    start_hunt();
  } else if(strncmp(s, "TRACK ", 6) == 0) {
    start_track(s + 6);
  } else if(strcmp(s, "STOP") == 0) {
    radio_off();
  } else if(strcmp(s, "PING") == 0) {
    FLIPPER.println("READY");
  }
}

void setup() {
  FLIPPER.begin(115200, SERIAL_8N1, FLIPPER_RX_PIN, FLIPPER_TX_PIN);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  wifi_country_t country = {};
  strcpy(country.cc, "EU");
  country.schan = 1;
  country.nchan = 13;
  country.policy = WIFI_COUNTRY_POLICY_MANUAL;
  esp_wifi_set_country(&country);  // listen on 1..13 (receive only)
  esp_wifi_set_promiscuous_rx_cb(&sniff_cb);
  wifi_promiscuous_filter_t flt = {};
  flt.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA;
  esp_wifi_set_promiscuous_filter(&flt);
  FLIPPER.println("READY");
}

void loop() {
  now_ms = millis();
  while(FLIPPER.available()) {
    char c = (char)FLIPPER.read();
    if(c == '\n' || c == '\r') {
      if(line_len) {
        line[line_len] = 0;
        handle_line(line);
        line_len = 0;
      }
    } else if(line_len < sizeof(line) - 1) {
      line[line_len++] = c;
    }
  }

  if(hunting && now_ms - hop_start >= DWELL_MS) {
    dwell[cur_ch] += now_ms - hop_start;
    hop_start = now_ms;
    if(cur_ch >= 13) {
      end_sweep();  // printing takes ~0.3 s: don't count it as listening time
      if(hunting) set_channel(1);
      hop_start = now_ms = millis();
    } else {
      set_channel(cur_ch + 1);
    }
  }

  if(tracking && now_ms - track_window >= TRACK_WINDOW_MS) {
    track_window = now_ms;
    int r;
    uint32_t n;
    portENTER_CRITICAL(&mux);
    r = track_best;
    n = track_frames;
    track_best = -127;
    track_frames = 0;
    portEXIT_CRITICAL(&mux);
    if(n) FLIPPER.printf("R|%d|%lu\n", r, (unsigned long)n);
    else FLIPPER.println("R|none");
  }
  delay(2);
}
