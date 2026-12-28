// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 CamFinder authors
// CamFinder — Flipper Zero app.
// Shows the hidden-camera suspects that the ESP32-S2 Wi-Fi devboard hears (USART, pins 13/14),
// and tracks one device's signal strength live so you can walk to it.
//
// Works with two board firmwares, detected at start:
//  - CamFinder firmware (devboard_fw/): the board scores devices itself and sends D|/R| lines.
//  - ESP32 Marauder v1.14+: the app runs "scanall", scores what it reports here on the Flipper
//    (same rules and MAC-prefix table, see cf_marauder.h) and tracks with "foxhunt". Marauder has no
//    per-device upload rate, so the U/u flags only exist with the CamFinder firmware.

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_serial.h>
#include <furi_hal_serial_control.h>
#include <gui/gui.h>
#include <gui/elements.h>
#include <input/input.h>
#include <expansion/expansion.h>
#include <storage/storage.h>
#include <furi_hal_rtc.h>
#include <datetime/datetime.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "cf_marauder.h"

#define TAG "CamFinder"

#define MAX_DEV       60
#define MAX_ALERTED   32
#define HIST_LEN      128
#define RSSI_NONE     (-128)
#define LOG_DIR       "/ext/apps_data/cam_finder"
#define PEND_MAX      16
#define LIST_ROWS     5
#define NO_DATA_MS    12000
#define LOST_MS       3000
#define RSSI_MIN      (-100)
#define RSSI_MAX      (-30)
#define SUSPECT_SCORE 2
#define ALERT_SCORE   3

// Board detection: PING (CamFinder answers READY) + help (Marauder lists foxhunt), repeated while
// the board may still be booting.
#define PROBE_EVERY_MS 1500
#define DETECT_MAX_MS  4500

// Marauder backend
#define M_MAX_DEV      80     // devices remembered on the Flipper
#define M_CYCLE_MS     15000  // restart scanall: devboard hops 1 ch/s, and it re-reports every AP
#define M_COMMIT_MS    2500   // rebuild the shown list (like one CamFinder-firmware sweep)
#define M_FORGET_MS    120000 // drop APs not reported for 2 min (clients are reported once only)
#define M_NO_DATA_MS   20000
#define M_TRACK_WIN_MS 200    // same sample window as the CamFinder firmware's R| lines
#define M_TXQ_LEN      6
#define M_GAP_MS       200
#define M_RATE_STALE_MS 8000  // no UPRATE line for this long -> upload rate back to 0
#define M_DUP_LIMIT    3      // same AP reported this often in one scan -> Marauder is out of memory
#define M_REBOOT_MS    3000   // wait after "reboot" before identifying the board again
#define M_WRONG_LIMIT  15     // foxhunt readings from another device before giving up on an index

// filter screen: row 0 = suspects/all, rows 1..6 = flags, row 7 = clear
#define FLAG_CHARS    "CSUIAR"
#define FLAG_COUNT    6
#define FILTER_ROWS   (FLAG_COUNT + 2)
#define FILTER_VIS    5
static const char* const flag_names[FLAG_COUNT] = {
    "Camera maker",
    "Camera-like name",
    "Uploading (U/u)",
    "IoT chip",
    "Access point",
    "Random MAC (phone)",
};

typedef enum {
    StateWaiting,
    StateHunt,
    StateTrack,
    StateFilter,
    StateError,
} AppState;

typedef struct {
    char mac[18];
    int8_t rssi;
    uint8_t ch;
    uint8_t score;
    char flags[8];
    uint16_t kbps;
    char vendor[14];
    char name[33];
} Dev;

typedef struct {
    uint32_t ms;
    int16_t rssi;
    uint32_t frames;
} LogRow;

typedef enum {
    BoardUnknown,
    BoardCamFinder,
    BoardMarauder,
} BoardKind;

// A device as reported by Marauder's scanall, remembered across scans.
typedef struct {
    uint8_t mac[6];
    uint8_t bssid[6]; // client: its AP
    char name[33]; // AP: network name ("" = hidden)
    int8_t rssi; // AP: smoothed; client: from "uprate" lines, else RSSI_NONE
    uint8_t ch;
    bool is_ap;
    bool ssid_hit;
    uint8_t vendor;
    uint16_t cycle; // AP: the scan it was last reported in
    uint16_t ap_idx; // AP: its index in Marauder's AP list during that scan
    int16_t sta_idx; // client: its index in Marauder's station list during sta_cycle
    uint16_t sta_cycle; // client: the scan it was last reported in (station list is cleared per scan)
    uint32_t last_ms;
    uint16_t kbps; // client upload, from the "uprate" add-on (Marauder v1.21.1-cf)
    uint32_t rate_ms; // last UPRATE line for it
} MDev;

typedef struct {
    char cmd[32];
    uint16_t gap_ms;
} MTx;

typedef struct {
    FuriMutex* mutex;
    ViewPort* view_port;
    Gui* gui;
    FuriMessageQueue* input_queue;
    FuriHalSerialHandle* serial;
    FuriStreamBuffer* rx_stream;
    FuriThread* worker;
    Expansion* expansion;
    volatile bool running;
    bool otg_was_enabled;

    AppState state;
    uint32_t state_tick;
    uint32_t last_list_tick;

    Dev devs[MAX_DEV]; // shown list
    uint8_t dev_count;
    Dev staging[MAX_DEV]; // list being received
    uint8_t staging_count;
    uint16_t total_devices;
    uint32_t sweep;
    bool show_all;
    uint8_t flag_mask; // bit i = FLAG_CHARS[i]; 0 = no flag filter
    uint8_t filter_sel;
    uint8_t filter_scroll;
    uint8_t selected; // index among visible rows
    uint8_t scroll;

    char alerted[MAX_ALERTED][18];
    uint8_t alerted_count;
    bool alert_pending;

    Dev target;
    int8_t hist[HIST_LEN];
    uint8_t hist_head;
    float smooth;
    bool have_signal;
    uint32_t last_seen;
    bool sound;
    uint16_t beep_freq;

    Storage* storage;
    File* log_file;
    volatile bool want_log; // set by input thread
    bool logging;           // UI mirror, mutex-guarded
    uint32_t log_rows;      // UI mirror, mutex-guarded
    uint32_t log_start;
    LogRow pend[PEND_MAX];   // rows waiting to be written (worker-only, filled under mutex)
    uint8_t pend_n;

    // Board detection
    BoardKind board;
    uint32_t probe_tick; // last probe; may lie in the future to delay the first one
    uint32_t detect_until; // give up identifying the board after this tick
    const char* notice; // extra line on the "Waking" screen

    // Marauder backend (all mutex-guarded)
    MTx txq[M_TXQ_LEN];
    uint8_t txq_head;
    uint8_t txq_n;
    uint32_t txq_next;
    MDev mdev[M_MAX_DEV];
    uint8_t mdev_count;
    uint8_t m_dups; // APs reported twice in the current scan: Marauder has stopped storing them
    bool m_scanning; // scanall running (seen its start message, not its stop)
    bool m_scan_starting; // scanall sent, its start message not seen yet
    bool m_sta_cleared; // clearlist -c sent since the current scan started: client indices invalid
    bool m_uprate; // board's help lists "uprate": it can report client upload rates
    uint16_t m_cycle; // +1 per scanall start
    uint16_t m_cycle_aps; // APs reported in this scan = next AP index
    uint32_t m_cycle_tick;
    uint32_t m_commit_tick;
    bool m_track_pending; // waiting for the target's AP to show up in the running scan
    bool m_tracking; // foxhunt running
    char m_fox_prefix[33]; // what foxhunt prints before " RSSI:" for the target ("" = don't check)
    int m_win_best;
    uint32_t m_win_frames;
    uint32_t m_win_tick;
    uint32_t m_fps_frames;
    uint32_t m_fps_tick;
    uint16_t fps; // target frames per second x10, smoothed (Marauder tracking screen)
    uint32_t m_fox_good; // foxhunt readings from the target since tracking started
    uint32_t m_fox_other; // ... and from something else (wrong index)
} App;

// ---------- serial ----------

static void serial_rx_cb(FuriHalSerialHandle* handle, FuriHalSerialRxEvent event, void* ctx) {
    App* app = ctx;
    if(event == FuriHalSerialRxEventData) {
        uint8_t b = furi_hal_serial_async_rx(handle);
        furi_stream_buffer_send(app->rx_stream, &b, 1, 0);
    }
}

// call with mutex held
static void send_cmd(App* app, const char* cmd) {
    furi_hal_serial_tx(app->serial, (const uint8_t*)cmd, strlen(cmd));
    furi_hal_serial_tx(app->serial, (const uint8_t*)"\n", 1);
    furi_hal_serial_tx_wait_complete(app->serial);
}

// ---------- list helpers (mutex held) ----------

static bool has_flag(const Dev* d, uint8_t i) {
    char c = FLAG_CHARS[i];
    if(strchr(d->flags, c)) return true;
    return c == 'U' && strchr(d->flags, 'u'); // "U" item covers moderate upload too
}

// flags ticked: show devices having any of them; none ticked: suspects or all
static bool visible(const App* app, const Dev* d) {
    if(app->flag_mask) {
        for(uint8_t i = 0; i < FLAG_COUNT; i++)
            if((app->flag_mask & (1 << i)) && has_flag(d, i)) return true;
        return false;
    }
    return app->show_all || d->score >= SUSPECT_SCORE;
}

static void filter_label(const App* app, char* out, size_t size) {
    if(!app->flag_mask) {
        strlcpy(out, app->show_all ? "all" : "susp", size);
        return;
    }
    size_t k = 0;
    for(uint8_t i = 0; i < FLAG_COUNT && k + 1 < size; i++)
        if(app->flag_mask & (1 << i)) out[k++] = FLAG_CHARS[i];
    out[k] = 0;
}

static uint8_t visible_count(const App* app) {
    uint8_t n = 0;
    for(uint8_t i = 0; i < app->dev_count; i++)
        if(visible(app, &app->devs[i])) n++;
    return n;
}

static Dev* visible_at(App* app, uint8_t k) {
    for(uint8_t i = 0; i < app->dev_count; i++) {
        if(!visible(app, &app->devs[i])) continue;
        if(k-- == 0) return &app->devs[i];
    }
    return NULL;
}

static uint8_t suspect_count(const App* app) {
    uint8_t n = 0;
    for(uint8_t i = 0; i < app->dev_count; i++)
        if(app->devs[i].score >= SUSPECT_SCORE) n++;
    return n;
}

static void fix_scroll(App* app) {
    uint8_t n = visible_count(app);
    if(n == 0) {
        app->selected = 0;
    } else if(app->selected >= n) {
        app->selected = n - 1;
    }
    if(app->selected < app->scroll) app->scroll = app->selected;
    if(app->selected >= app->scroll + LIST_ROWS) app->scroll = app->selected - LIST_ROWS + 1;
}

static void m_start_hunt(App* app);
static void m_start_track(App* app);

static void start_hunt(App* app) {
    app->state = StateHunt;
    app->state_tick = furi_get_tick();
    app->last_list_tick = furi_get_tick();
    if(app->board == BoardMarauder)
        m_start_hunt(app);
    else
        send_cmd(app, "HUNT");
}

static void start_track(App* app, const Dev* d) {
    app->target = *d;
    for(int i = 0; i < HIST_LEN; i++)
        app->hist[i] = RSSI_NONE;
    app->hist_head = 0;
    app->have_signal = false;
    app->last_seen = 0;
    app->want_log = false;
    app->pend_n = 0;
    app->fps = 0;
    app->state = StateTrack;
    app->state_tick = furi_get_tick();
    if(app->board == BoardMarauder) {
        m_start_track(app);
        return;
    }
    char cmd[40];
    snprintf(cmd, sizeof(cmd), "TRACK %s %u", d->mac, d->ch ? d->ch : 1);
    send_cmd(app, cmd);
}

static void push_sample(App* app, int8_t v) {
    app->hist[app->hist_head] = v;
    app->hist_head = (app->hist_head + 1) % HIST_LEN;
}

static int strength_pct(float rssi) {
    int p = (int)((rssi - (-95.0f)) * 100.0f / 60.0f);
    if(p < 0) p = 0;
    if(p > 100) p = 100;
    return p;
}

// ---------- protocol ----------

static void parse_dev(App* app, char* p) {
    if(app->staging_count >= MAX_DEV) return;
    char* f[7];
    for(int k = 0; k < 7; k++) {
        f[k] = p;
        p = strchr(p, '|');
        if(!p) return;
        *p++ = 0;
    }
    // f: mac rssi ch score flags kbps vendor ; p: name
    if(strlen(f[0]) != 17) return;
    Dev* d = &app->staging[app->staging_count];
    strlcpy(d->mac, f[0], sizeof(d->mac));
    d->rssi = (int8_t)atoi(f[1]);
    d->ch = (uint8_t)atoi(f[2]);
    d->score = (uint8_t)atoi(f[3]);
    strlcpy(d->flags, f[4], sizeof(d->flags));
    int k = atoi(f[5]);
    d->kbps = k > 65535 ? 65535 : (uint16_t)k;
    strlcpy(d->vendor, f[6], sizeof(d->vendor));
    size_t j = 0;
    for(; p[j] && j < sizeof(d->name) - 1; j++) {
        char c = p[j];
        d->name[j] = (c >= 32 && c < 127) ? c : '?';
    }
    d->name[j] = 0;
    app->staging_count++;
}

static void commit_list(App* app) {
    // keep the cursor on the same device
    char sel_mac[18] = {0};
    Dev* sel = visible_at(app, app->selected);
    if(sel) strlcpy(sel_mac, sel->mac, sizeof(sel_mac));

    memcpy(app->devs, app->staging, sizeof(Dev) * app->staging_count);
    app->dev_count = app->staging_count;
    app->last_list_tick = furi_get_tick();

    if(sel_mac[0]) {
        uint8_t k = 0;
        for(uint8_t i = 0; i < app->dev_count; i++) {
            if(!visible(app, &app->devs[i])) continue;
            if(strcmp(app->devs[i].mac, sel_mac) == 0) {
                app->selected = k;
                break;
            }
            k++;
        }
    }
    fix_scroll(app);

    // alert once per new strong suspect
    for(uint8_t i = 0; i < app->dev_count; i++) {
        if(app->devs[i].score < ALERT_SCORE) continue;
        bool known = false;
        for(uint8_t a = 0; a < app->alerted_count; a++)
            if(strcmp(app->alerted[a], app->devs[i].mac) == 0) known = true;
        if(known) continue;
        if(app->alerted_count < MAX_ALERTED)
            strlcpy(app->alerted[app->alerted_count++], app->devs[i].mac, 18);
        app->alert_pending = true;
    }
}

// One 200 ms tracking sample, from either firmware: best RSSI heard and frame count, or RSSI_NONE.
static void track_sample(App* app, int r, uint32_t frames) {
    if(r == RSSI_NONE) {
        push_sample(app, RSSI_NONE);
        if(app->want_log && app->pend_n < PEND_MAX)
            app->pend[app->pend_n++] = (LogRow){furi_get_tick(), RSSI_NONE, 0};
        return;
    }
    if(app->want_log && app->pend_n < PEND_MAX)
        app->pend[app->pend_n++] = (LogRow){furi_get_tick(), (int16_t)r, frames};
    app->smooth = app->have_signal ? app->smooth * 0.6f + r * 0.4f : (float)r;
    app->have_signal = true;
    app->last_seen = furi_get_tick();
    push_sample(app, (int8_t)app->smooth);
    if(app->sound) app->beep_freq = 300 + strength_pct(app->smooth) * 15;
}

// ---------- Marauder backend (mutex held) ----------

// Commands go out from the worker loop with a gap after each, never with a blocking delay.
static void m_queue(App* app, const char* cmd, uint16_t gap_ms) {
    if(app->txq_n >= M_TXQ_LEN) {
        FURI_LOG_W(TAG, "TX queue full, dropping %s", cmd);
        return;
    }
    MTx* t = &app->txq[(app->txq_head + app->txq_n) % M_TXQ_LEN];
    strlcpy(t->cmd, cmd, sizeof(t->cmd));
    t->gap_ms = gap_ms;
    app->txq_n++;
}

static void m_pump(App* app, uint32_t now) {
    while(app->txq_n && (int32_t)(now - app->txq_next) >= 0) {
        MTx* t = &app->txq[app->txq_head];
        FURI_LOG_D(TAG, "TX: %s", t->cmd);
        send_cmd(app, t->cmd);
        // until its start message arrives, AP indices are in flux: don't pick a foxhunt index
        if(strcmp(t->cmd, "scanall") == 0) app->m_scan_starting = true;
        if(strncmp(t->cmd, "clearlist -c", 12) == 0) app->m_sta_cleared = true;
        app->txq_next = now + t->gap_ms;
        app->txq_head = (app->txq_head + 1) % M_TXQ_LEN;
        app->txq_n--;
    }
}

static MDev* m_find(App* app, const uint8_t mac[6]) {
    for(uint8_t i = 0; i < app->mdev_count; i++)
        if(memcmp(app->mdev[i].mac, mac, 6) == 0) return &app->mdev[i];
    return NULL;
}

static MDev* m_find_or_add(App* app, const uint8_t mac[6], uint32_t now) {
    MDev* d = m_find(app, mac);
    if(d) return d;
    uint8_t i;
    if(app->mdev_count < M_MAX_DEV) {
        i = app->mdev_count++;
    } else {
        // full: evict the oldest device with no vendor / name hit (like the CamFinder firmware)
        int evict = -1;
        for(uint8_t k = 0; k < app->mdev_count; k++) {
            const MDev* e = &app->mdev[k];
            bool boring = e->vendor == CF_NO_VENDOR && !e->ssid_hit;
            if(evict < 0 || (boring && e->last_ms < app->mdev[evict].last_ms)) evict = k;
        }
        i = (uint8_t)evict;
    }
    d = &app->mdev[i];
    memset(d, 0, sizeof(*d));
    memcpy(d->mac, mac, 6);
    d->rssi = RSSI_NONE;
    d->vendor = cf_vendor_of(mac);
    d->sta_idx = -1;
    d->last_ms = now;
    return d;
}

// (Re)start scanall. Marauder keeps every client it has ever seen (scanall clears only the AP
// list); in a busy place that list grows until Marauder runs out of memory and stops storing
// anything, so clear it every scan. Clients are then reported again in each scan, with new indices.
static void m_queue_scan(App* app) {
    m_queue(app, "stopscan", M_GAP_MS);
    m_queue(app, "clearlist -c", M_GAP_MS);
    m_queue(app, "scanall", 0);
    app->m_cycle_tick = furi_get_tick();
}

static void m_start_hunt(App* app) {
    app->m_track_pending = false;
    app->m_tracking = false;
    if(app->m_uprate) m_queue(app, "uprate on", M_GAP_MS); // count client uploads during scanall
    m_queue_scan(app);
}

// Start foxhunt for the target if Marauder's current AP list has what it needs.
static void m_try_track(App* app) {
    uint8_t mac[6];
    if(app->m_scan_starting) return;
    if(!cf_parse_mac(app->target.mac, mac)) return;
    MDev* d = m_find(app, mac);
    if(!d) return;
    char cmd[32];
    if(d->is_ap) {
        if(d->cycle != app->m_cycle) return; // its index belongs to an older scan
        snprintf(cmd, sizeof(cmd), "foxhunt -w %u", d->ap_idx);
        strlcpy(app->m_fox_prefix, d->name, sizeof(app->m_fox_prefix));
    } else {
        MDev* ap = m_find(app, d->bssid);
        if(!ap || !ap->is_ap || ap->cycle != app->m_cycle) return;
        // the client index is only valid in the scan that reported it, before the next clearlist
        if(d->sta_idx < 0 || d->sta_cycle != app->m_cycle || app->m_sta_cleared) return;
        snprintf(cmd, sizeof(cmd), "foxhunt -s %u %d", ap->ap_idx, d->sta_idx);
        strlcpy(app->m_fox_prefix, app->target.mac, sizeof(app->m_fox_prefix));
    }
    // A queued scanall (scan restart) would clear the AP list: drop it. Stopping keeps the list,
    // so the index stays valid.
    app->txq_n = 0;
    m_queue(app, "stopscan", M_GAP_MS);
    m_queue(app, cmd, 0);
    app->m_track_pending = false;
    app->m_tracking = true;
    app->m_win_best = RSSI_NONE;
    app->m_win_frames = 0;
    app->m_win_tick = furi_get_tick();
    app->m_fps_frames = 0;
    app->m_fps_tick = app->m_win_tick;
    app->m_fox_good = 0;
    app->m_fox_other = 0;
    FURI_LOG_I(TAG, "Tracking %s with '%s'", app->target.mac, cmd);
}

static void m_start_track(App* app) {
    app->m_tracking = false;
    app->m_track_pending = true;
    m_try_track(app);
    if(app->m_track_pending && !app->m_scanning && !app->txq_n)
        m_queue_scan(app); // the target must be reported by a running scan first
}

// Marauder stopped storing what it reports (out of memory): its list indices are meaningless.
// Restart it, then identify it again; the list on the Flipper is kept.
static void m_recover(App* app, const char* why) {
    FURI_LOG_W(TAG, "Restarting Marauder: %s", why);
    uint32_t now = furi_get_tick();
    app->txq_n = 0;
    app->txq_next = now;
    m_queue(app, "stopscan", M_GAP_MS);
    m_queue(app, "reboot", 0);
    app->m_tracking = false;
    app->m_track_pending = false;
    app->m_scanning = false;
    app->m_scan_starting = false;
    app->m_dups = 0;
    app->board = BoardUnknown;
    app->notice = "Marauder low on memory: restarting it";
    app->state = StateWaiting;
    app->state_tick = now;
    app->probe_tick = now + M_REBOOT_MS - PROBE_EVERY_MS; // first probe once it has rebooted
    app->detect_until = now + M_REBOOT_MS + DETECT_MAX_MS;
}

// Build the shown list from what Marauder reported (like one CamFinder-firmware sweep).
static void m_commit(App* app, uint32_t now) {
    // uprate prints only devices that upload: no line for a while means it went quiet
    for(uint8_t i = 0; i < app->mdev_count; i++)
        if(app->mdev[i].kbps && now - app->mdev[i].rate_ms > M_RATE_STALE_MS) app->mdev[i].kbps = 0;
    // forget APs not reported for a while (clients are reported once, keep them)
    for(uint8_t i = 0; i < app->mdev_count;) {
        if(app->mdev[i].is_ap && now - app->mdev[i].last_ms > M_FORGET_MS) {
            app->mdev[i] = app->mdev[--app->mdev_count];
        } else {
            i++;
        }
    }

    static int8_t score[M_MAX_DEV];
    static uint8_t order[M_MAX_DEV];
    static char flags[M_MAX_DEV][8];
    uint8_t n = app->mdev_count;
    if(n == 0) return; // nothing heard: leave last_list_tick alone so "No data" can show
    for(uint8_t i = 0; i < n; i++) {
        const MDev* d = &app->mdev[i];
        score[i] = (int8_t)cf_score(d->vendor, d->ssid_hit, d->is_ap, d->mac[0] & 0x02, d->kbps, flags[i]);
        order[i] = i;
    }
    // best suspects first, then strongest signal (clients have no signal reading: last)
    for(uint8_t i = 1; i < n; i++) {
        uint8_t t = order[i];
        int j = i - 1;
        while(j >= 0 && (score[order[j]] < score[t] ||
                         (score[order[j]] == score[t] && app->mdev[order[j]].rssi < app->mdev[t].rssi))) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = t;
    }

    app->staging_count = 0;
    for(uint8_t k = 0; k < n && app->staging_count < MAX_DEV; k++) {
        const MDev* d = &app->mdev[order[k]];
        Dev* o = &app->staging[app->staging_count++];
        memset(o, 0, sizeof(*o));
        cf_format_mac(d->mac, o->mac);
        o->rssi = d->rssi;
        o->ch = d->ch;
        o->kbps = d->kbps;
        o->score = (uint8_t)score[order[k]];
        strlcpy(o->flags, flags[order[k]], sizeof(o->flags));
        if(d->vendor != CF_NO_VENDOR) strlcpy(o->vendor, VENDORS[d->vendor].name, sizeof(o->vendor));
        if(d->is_ap) {
            strlcpy(o->name, d->name, sizeof(o->name));
        } else {
            const MDev* ap = m_find(app, d->bssid); // client: show the network it is on
            if(ap && ap->is_ap) {
                strlcpy(o->name, ap->name, sizeof(o->name));
                if(!o->ch) o->ch = ap->ch;
            }
        }
    }
    app->total_devices = n;
    app->sweep++;
    commit_list(app);
    FURI_LOG_D(TAG, "List %lu: %u devices, %u suspects", (unsigned long)app->sweep, n, suspect_count(app));
    for(uint8_t k = 0; k < app->dev_count && k < 4; k++) {
        const Dev* d = &app->devs[k];
        FURI_LOG_D(
            TAG, "  %u %s %s %d ch%u %s '%s'", d->score, d->mac, d->flags, d->rssi, d->ch, d->vendor, d->name);
    }
}

static void m_handle_line(App* app, const char* line, uint32_t now) {
    int r, ch, idx;
    uint8_t mac[6], sta[6], ap[6];
    char name[33];

    if(strstr(line, "Scanning for APs and Stations")) {
        // scanall started: Marauder cleared its AP list, indices restart at 0
        app->m_scanning = true;
        app->m_scan_starting = false;
        app->m_sta_cleared = false;
        app->m_dups = 0;
        app->m_cycle++;
        app->m_cycle_aps = 0;
        app->m_cycle_tick = now;
        return;
    }
    if(strstr(line, "Stopping WiFi tran/recv")) {
        app->m_scanning = false;
        return;
    }

    if(app->m_tracking) {
        if(!cf_parse_fox_line(line, &r)) return;
        // foxhunt prints the AP's name / the client's MAC first: ignore anything else
        const char* p = cf_skip_prompt(line);
        size_t pl = strlen(app->m_fox_prefix);
        bool ours = true;
        for(size_t i = 0; i < pl && ours; i++)
            if(tolower((unsigned char)p[i]) != tolower((unsigned char)app->m_fox_prefix[i])) ours = false;
        if(pl && ours && p[pl] != ' ') ours = false;
        if(!ours) {
            // foxhunt is following another device: the index was wrong. Find the target again.
            if(++app->m_fox_other >= M_WRONG_LIMIT && app->m_fox_good == 0) {
                FURI_LOG_W(TAG, "foxhunt follows another device, finding %s again", app->target.mac);
                app->m_tracking = false;
                app->m_track_pending = true;
                m_queue_scan(app);
            }
            return;
        }
        app->m_fox_good++;
        if(r > app->m_win_best) app->m_win_best = r;
        app->m_win_frames++;
        app->m_fps_frames++;
        return;
    }

    uint32_t kbps;
    if(cf_parse_uprate_line(line, mac, &kbps, &ch, &r)) {
        // a client uploading (to-DS data). It also gives the client's signal, which scanall lacks.
        MDev* d = m_find_or_add(app, mac, now);
        if(d->is_ap) return; // an AP relaying: not what the U flag is about
        d->kbps = kbps > 65535 ? 65535 : (uint16_t)kbps;
        d->rate_ms = now;
        d->rssi = d->rssi == RSSI_NONE ? (int8_t)r : (int8_t)((d->rssi * 3 + r) / 4);
        if(!d->ch) d->ch = (uint8_t)ch;
        d->last_ms = now;
        return;
    }
    if(cf_parse_ap_line(line, &r, &ch, mac, name, sizeof(name))) {
        MDev* d = m_find_or_add(app, mac, now);
        if(d->is_ap && d->cycle == app->m_cycle && app->m_scanning) {
            // scanall reports an AP once per scan; again means Marauder didn't store it
            if(++app->m_dups >= M_DUP_LIMIT) {
                m_recover(app, "APs reported twice in one scan");
                return;
            }
            d->rssi = (int8_t)((d->rssi * 3 + r) / 4);
            d->last_ms = now;
            return; // keep the index it got the first time
        }
        d->is_ap = true;
        strlcpy(d->name, name, sizeof(d->name));
        if(cf_camera_like_name(name)) d->ssid_hit = true;
        d->rssi = d->rssi == RSSI_NONE ? (int8_t)r : (int8_t)((d->rssi * 3 + r) / 4);
        d->ch = (uint8_t)ch;
        d->cycle = app->m_cycle;
        d->ap_idx = app->m_cycle_aps++;
        d->last_ms = now;
        if(app->m_track_pending) m_try_track(app);
    } else if(cf_parse_sta_line(line, &idx, sta, ap)) {
        if(sta[0] & 0x01) return; // multicast / broadcast "station": not a device
        MDev* d = m_find_or_add(app, sta, now);
        if(d->is_ap) return; // a MAC we know as an AP
        memcpy(d->bssid, ap, 6);
        d->sta_idx = (int16_t)idx;
        d->sta_cycle = app->m_cycle;
        d->last_ms = now;
        const MDev* a = m_find(app, ap);
        if(a && a->is_ap) d->ch = a->ch;
        if(app->m_track_pending) m_try_track(app);
    }
}

// Timed work for the Marauder backend, every worker loop (mutex held).
static void m_tick(App* app, uint32_t now) {
    static uint32_t status_tick = 0;
    if(now - status_tick >= 5000) {
        status_tick = now;
        FURI_LOG_D(
            TAG,
            "Status: state=%d mdev=%u devs=%u scanning=%d starting=%d txq=%u cycle=%u aps=%u track=%d/%d",
            app->state,
            app->mdev_count,
            app->dev_count,
            app->m_scanning,
            app->m_scan_starting,
            app->txq_n,
            app->m_cycle,
            app->m_cycle_aps,
            app->m_tracking,
            app->m_track_pending);
    }
    m_pump(app, now);
    if(app->m_tracking) {
        if(now - app->m_win_tick >= M_TRACK_WIN_MS) {
            app->m_win_tick = now;
            if(app->state == StateTrack)
                track_sample(app, app->m_win_frames ? app->m_win_best : RSSI_NONE, app->m_win_frames);
            app->m_win_best = RSSI_NONE;
            app->m_win_frames = 0;
        }
        if(now - app->m_fps_tick >= 1000) {
            // tenths of a frame per second, smoothed over a few seconds: a weak target sends only
            // a frame now and then, and a plain per-second count flickers between 0 and 1
            uint32_t f10 = app->m_fps_frames * 10000 / (now - app->m_fps_tick);
            app->fps = (uint16_t)((app->fps * 2 + f10) / 3);
            app->m_fps_frames = 0;
            app->m_fps_tick = now;
        }
        return;
    }
    if(app->state == StateHunt || app->state == StateFilter || app->m_track_pending) {
        if(now - app->m_commit_tick >= M_COMMIT_MS) {
            app->m_commit_tick = now;
            if(app->state != StateTrack) m_commit(app, now);
        }
        // restart scanall now and then: it re-reports every AP with a fresh RSSI
        if(app->m_scanning && !app->txq_n && now - app->m_cycle_tick >= M_CYCLE_MS) m_queue_scan(app);
    }
}

// ---------- board detection + line routing (mutex held) ----------

static void probe_board(App* app) {
    send_cmd(app, "PING"); // CamFinder firmware answers READY; Marauder ignores it
    m_queue(app, "stopscan", M_GAP_MS);
    m_queue(app, "help", 0); // Marauder lists foxhunt; CamFinder firmware ignores it
    app->probe_tick = furi_get_tick();
}

static void handle_line(App* app, char* line);

static void dispatch_line(App* app, char* line, uint32_t now) {
    FURI_LOG_T(TAG, "RX: %s", line);
    if(app->board != BoardCamFinder && cf_help_has_uprate(line)) app->m_uprate = true;
    if(app->board == BoardUnknown) {
        if(strcmp(line, "READY") == 0) {
            app->board = BoardCamFinder;
            app->txq_n = 0; // don't send Marauder commands to it
            FURI_LOG_I(TAG, "Board: CamFinder firmware");
            if(app->state == StateWaiting) start_hunt(app);
        } else if(cf_help_has_foxhunt(line)) {
            app->board = BoardMarauder;
            app->notice = NULL;
            FURI_LOG_I(TAG, "Board: Marauder%s", app->m_uprate ? " with uprate" : "");
            if(app->state == StateWaiting) start_hunt(app);
        }
        return;
    }
    if(app->board == BoardMarauder)
        m_handle_line(app, line, now);
    else
        handle_line(app, line);
}

static void handle_line(App* app, char* line) {
    if(strncmp(line, "D|", 2) == 0) {
        parse_dev(app, line + 2);
    } else if(strncmp(line, "B|", 2) == 0) {
        app->staging_count = 0;
        app->total_devices = (uint16_t)atoi(line + 2);
        char* s = strchr(line + 2, '|');
        if(s) app->sweep = (uint32_t)atoi(s + 1);
    } else if(strcmp(line, "E") == 0) {
        if(app->state == StateHunt || app->state == StateFilter) commit_list(app);
    } else if(strncmp(line, "R|", 2) == 0) {
        if(app->state != StateTrack) return;
        if(strncmp(line + 2, "none", 4) == 0) {
            track_sample(app, RSSI_NONE, 0);
            return;
        }
        int r = atoi(line + 2);
        if(r >= 0 || r < -127) return;
        int frames = 0;
        char* f2 = strchr(line + 2, '|');
        if(f2) frames = atoi(f2 + 1);
        track_sample(app, r, (uint32_t)frames);
    }
}

// ---------- SD logging (file I/O runs in the worker, never under a long mutex) ----------

static void log_open(App* app) {
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    Dev tgt = app->target;
    furi_mutex_release(app->mutex);

    storage_common_mkdir(app->storage, "/ext/apps_data");
    storage_common_mkdir(app->storage, LOG_DIR);

    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);
    char mac[18];
    strlcpy(mac, tgt.mac, sizeof(mac));
    for(char* q = mac; *q; q++)
        if(*q == ':') *q = '-';
    char path[96];
    snprintf(
        path, sizeof(path), "%s/cam_%s_%02u%02u-%02u%02u%02u.csv", LOG_DIR, mac, dt.month, dt.day, dt.hour,
        dt.minute, dt.second);

    app->log_file = storage_file_alloc(app->storage);
    if(!storage_file_open(app->log_file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        storage_file_free(app->log_file);
        app->log_file = NULL;
        app->want_log = false; // couldn't open: give up, don't retry every loop
        return;
    }
    char hdr[180];
    int hl = snprintf(
        hdr, sizeof(hdr),
        "# CamFinder passive log (receive-only)\n# mac=%s vendor=%s ch=%u flags=%s\n"
        "# t_ms,rssi_dbm,frames  (rssi -128 = no frame heard in that 200ms window)\n",
        tgt.mac, tgt.vendor[0] ? tgt.vendor : "-", tgt.ch, tgt.flags);
    storage_file_write(app->log_file, hdr, hl);
    app->log_start = furi_get_tick();

    furi_mutex_acquire(app->mutex, FuriWaitForever);
    app->logging = true;
    app->log_rows = 0;
    furi_mutex_release(app->mutex);
}

static void log_close(App* app) {
    if(!app->log_file) return;
    storage_file_close(app->log_file);
    storage_file_free(app->log_file);
    app->log_file = NULL;
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    app->logging = false;
    furi_mutex_release(app->mutex);
}

// ---------- worker ----------

static int32_t worker_thread(void* ctx) {
    App* app = ctx;
    char line[128];
    size_t len = 0;
    uint8_t buf[64];
    uint32_t last_redraw = 0;

    while(app->running) {
        size_t n = furi_stream_buffer_receive(app->rx_stream, buf, sizeof(buf), 50);
        bool changed = false;
        uint16_t beep = 0;
        bool alert = false;

        furi_mutex_acquire(app->mutex, FuriWaitForever);
        uint32_t now = furi_get_tick();
        for(size_t i = 0; i < n; i++) {
            char c = (char)buf[i];
            if(c == '\n' || c == '\r') {
                if(len) {
                    line[len] = 0;
                    dispatch_line(app, line, now);
                    len = 0;
                    changed = true;
                }
            } else if(len < sizeof(line) - 1) {
                line[len++] = c;
            }
        }
        // Handling lines can start a hunt and stamp ticks later than `now`: read the clock again,
        // or "now - stamp" wraps around and e.g. the "No data" timeout fires at once.
        now = furi_get_tick();
        if(app->state == StateWaiting) {
            if((int32_t)(now - app->probe_tick) >= PROBE_EVERY_MS) probe_board(app);
            if((int32_t)(now - app->detect_until) > 0) {
                // no answer to PING or help: behave as before (CamFinder firmware assumed)
                FURI_LOG_W(TAG, "Board not identified, assuming CamFinder firmware");
                app->board = BoardCamFinder;
                app->txq_n = 0;
                start_hunt(app);
                changed = true;
            }
        }
        if(app->board != BoardCamFinder) m_pump(app, now);
        if(app->board == BoardMarauder) m_tick(app, now);
        uint32_t no_data_ms = app->board == BoardMarauder ? M_NO_DATA_MS : NO_DATA_MS;
        if(app->state == StateHunt && app->dev_count == 0 &&
           (int32_t)(now - app->last_list_tick) > (int32_t)no_data_ms) {
            app->state = StateError;
            changed = true;
        }
        beep = app->beep_freq;
        app->beep_freq = 0;
        alert = app->alert_pending;
        app->alert_pending = false;
        furi_mutex_release(app->mutex);

        if(alert) {
            furi_hal_vibro_on(true);
            if(furi_hal_speaker_acquire(20)) {
                furi_hal_speaker_start(1800, 0.8f);
                furi_delay_ms(150);
                furi_hal_speaker_stop();
                furi_hal_speaker_release();
            } else {
                furi_delay_ms(150);
            }
            furi_hal_vibro_on(false);
        }
        if(beep && furi_hal_speaker_acquire(20)) {
            furi_hal_speaker_start(beep, 0.6f);
            furi_delay_ms(12);
            furi_hal_speaker_stop();
            furi_hal_speaker_release();
        }

        if(app->want_log && !app->log_file) log_open(app);
        if(!app->want_log && app->log_file) log_close(app);
        if(app->log_file) {
            LogRow rows[PEND_MAX];
            uint8_t rn;
            furi_mutex_acquire(app->mutex, FuriWaitForever);
            rn = app->pend_n;
            memcpy(rows, app->pend, rn * sizeof(LogRow));
            app->pend_n = 0;
            furi_mutex_release(app->mutex);
            for(uint8_t i = 0; i < rn; i++) {
                char out[32];
                int l = snprintf(
                    out, sizeof(out), "%lu,%d,%lu\n", (unsigned long)(rows[i].ms - app->log_start),
                    (int)rows[i].rssi, (unsigned long)rows[i].frames);
                storage_file_write(app->log_file, out, l);
            }
            if(rn) {
                furi_mutex_acquire(app->mutex, FuriWaitForever);
                app->log_rows += rn;
                furi_mutex_release(app->mutex);
            }
        }

        if(changed || now - last_redraw > 250) {
            last_redraw = now;
            view_port_update(app->view_port);
        }
    }
    return 0;
}

// ---------- drawing ----------

// short label. AP: its network name. Client: vendor + MAC tail ("Quectel E1:CC"), a camera-like name it
// probed for (">IPC-123"), or the last half of its MAC — so devices on the same network stay distinguishable.
static void dev_label(const Dev* d, char* out, size_t size) {
    if(d->name[0] && strchr(d->flags, 'A')) {
        strlcpy(out, d->name, size);
    } else if(d->vendor[0]) {
        char v[9];
        strlcpy(v, d->vendor, sizeof(v));
        snprintf(out, size, "%s %s", v, d->mac + 12);
    } else if(d->name[0] && strchr(d->flags, 'S') && size > 1) {
        out[0] = '>';
        strlcpy(out + 1, d->name, size - 1);
    } else {
        strlcpy(out, d->mac + 9, size);
    }
}

// Shorten str (in place) until it fits in max_w pixels of the current font, ending it with '.'.
static void fit_text(Canvas* canvas, char* str, int max_w) {
    size_t len = strlen(str);
    if(max_w <= 0 || canvas_string_width(canvas, str) <= max_w) return;
    while(len > 1) {
        str[--len] = 0;
        str[len - 1] = '.';
        if(canvas_string_width(canvas, str) <= max_w) return;
    }
}

static void draw_list(Canvas* canvas, App* app) {
    char s[40];
    canvas_set_font(canvas, FontPrimary);
    snprintf(s, sizeof(s), "Suspects %u", suspect_count(app));
    canvas_draw_str(canvas, 0, 9, s);
    canvas_set_font(canvas, FontSecondary);
    char fl[8];
    filter_label(app, fl, sizeof(fl));
    snprintf(s, sizeof(s), "[%s] %u/%u", fl, visible_count(app), app->total_devices);
    canvas_draw_str_aligned(canvas, 127, 1, AlignRight, AlignTop, s);

    uint8_t n = visible_count(app);
    if(n == 0) {
        const char* msg = !app->dev_count ? (app->board == BoardMarauder ? "Marauder scanning..." :
                                                                           "Listening ch 1-13...") :
                          app->flag_mask  ? "Nothing with these flags" :
                                            "No suspects (yet)";
        canvas_draw_str_aligned(canvas, 64, 30, AlignCenter, AlignCenter, msg);
        canvas_draw_str_aligned(canvas, 64, 44, AlignCenter, AlignCenter, "Left = filter");
        return;
    }
    for(uint8_t i = 0; i < LIST_ROWS; i++) {
        uint8_t idx = app->scroll + i;
        if(idx >= n) break;
        const Dev* d = visible_at(app, idx);
        int y = 13 + i * 10;
        if(idx == app->selected) {
            canvas_set_color(canvas, ColorBlack);
            canvas_draw_box(canvas, 0, y, 123, 10);
            canvas_set_color(canvas, ColorWhite);
        }
        // right: flags + signal; left: score in its own column, then the label cut to the space left
        if(d->rssi == RSSI_NONE) // Marauder doesn't report a client's signal
            snprintf(s, sizeof(s), "%.4s ?", d->flags);
        else
            snprintf(s, sizeof(s), "%.4s %d", d->flags, d->rssi);
        canvas_draw_str_aligned(canvas, 121, y + 1, AlignRight, AlignTop, s);
        int label_max = 121 - canvas_string_width(canvas, s) - 4 - 11;
        snprintf(s, sizeof(s), "%u", d->score);
        canvas_draw_str_aligned(canvas, 6, y + 1, AlignCenter, AlignTop, s);
        char label[16];
        dev_label(d, label, sizeof(label));
        fit_text(canvas, label, label_max);
        canvas_draw_str(canvas, 12, y + 8, label);
        canvas_set_color(canvas, ColorBlack);
    }
    elements_scrollbar_pos(canvas, 128, 13, 51, app->selected, n); // below the header
}

static const char* proximity_label(float rssi) {
    if(rssi >= -45) return "VERY CLOSE";
    if(rssi >= -60) return "Close";
    if(rssi >= -72) return "Near";
    if(rssi >= -85) return "Far";
    return "Very far";
}

static int rssi_to_y(int rssi, int top, int bottom) {
    if(rssi < RSSI_MIN) rssi = RSSI_MIN;
    if(rssi > RSSI_MAX) rssi = RSSI_MAX;
    return bottom - (rssi - RSSI_MIN) * (bottom - top) / (RSSI_MAX - RSSI_MIN);
}

static void draw_track(Canvas* canvas, App* app) {
    char s[40];
    char label[16];
    dev_label(&app->target, label, sizeof(label));
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 0, 9, label);
    canvas_set_font(canvas, FontSecondary);
    snprintf(s, sizeof(s), "%s%s ch%u", app->logging ? "REC " : "", app->sound ? "))" : "", app->target.ch);
    canvas_draw_str_aligned(canvas, 127, 1, AlignRight, AlignTop, s);

    bool lost = !app->have_signal || (furi_get_tick() - app->last_seen > LOST_MS);
    if(lost) {
        canvas_set_font(canvas, FontPrimary);
        canvas_draw_str(
            canvas,
            0,
            20,
            app->m_track_pending ? "Finding in scan..." :
            app->have_signal     ? "SIGNAL LOST" :
                                   "Listening...");
    } else {
        canvas_set_font(canvas, FontBigNumbers);
        snprintf(s, sizeof(s), "%d", strength_pct(app->smooth));
        canvas_draw_str(canvas, 0, 26, s);
        int w = canvas_string_width(canvas, s);
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str(canvas, w + 2, 26, "%");
        snprintf(s, sizeof(s), "%d %s", (int)app->smooth, proximity_label(app->smooth));
        canvas_draw_str(canvas, 52, 18, s);
    }
    canvas_set_font(canvas, FontSecondary);
    if(lost) {
        // under the status line, not beside it: the status text is as wide as the screen
        if(app->logging)
            snprintf(s, sizeof(s), "REC %lu rows", (unsigned long)app->log_rows);
        else if(app->m_track_pending)
            snprintf(s, sizeof(s), "Marauder must see ch%u first", app->target.ch);
        else
            s[0] = 0;
        canvas_draw_str(canvas, 0, 28, s);
    } else if(app->logging)
        snprintf(s, sizeof(s), "REC %lu rows", (unsigned long)app->log_rows);
    else if(app->board == BoardMarauder) // no upload rate from Marauder: show frames/s heard instead
        snprintf(s, sizeof(s), "%s %u.%u fr/s", app->target.flags, app->fps / 10, app->fps % 10);
    else
        snprintf(s, sizeof(s), "%s %ukb/s", app->target.flags, app->target.kbps);
    if(!lost) canvas_draw_str(canvas, 52, 27, s);

    const int top = 30, bottom = 63;
    for(int r = -90; r <= -40; r += 25) {
        int y = rssi_to_y(r, top, bottom);
        for(int x = 0; x < 128; x += 4)
            canvas_draw_dot(canvas, x, y);
    }
    int prev_x = -1, prev_y = 0;
    for(int i = 0; i < HIST_LEN; i++) {
        int8_t v = app->hist[(app->hist_head + i) % HIST_LEN];
        if(v == RSSI_NONE) {
            prev_x = -1;
            continue;
        }
        int y = rssi_to_y(v, top, bottom);
        if(prev_x >= 0) canvas_draw_line(canvas, prev_x, prev_y, i, y);
        else canvas_draw_dot(canvas, i, y);
        prev_x = i;
        prev_y = y;
    }
}

static void draw_filter(Canvas* canvas, App* app) {
    char s[40];
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 0, 9, "Filter");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str_aligned(canvas, 127, 1, AlignRight, AlignTop, "OK = tick");
    for(uint8_t i = 0; i < FILTER_VIS; i++) {
        uint8_t row = app->filter_scroll + i;
        if(row >= FILTER_ROWS) break;
        int y = 13 + i * 10;
        if(row == app->filter_sel) {
            canvas_set_color(canvas, ColorBlack);
            canvas_draw_box(canvas, 0, y, 123, 10);
            canvas_set_color(canvas, ColorWhite);
        }
        if(row == 0) {
            snprintf(s, sizeof(s), "No flags: %s", app->show_all ? "all devices" : "suspects only");
        } else if(row <= FLAG_COUNT) {
            uint8_t f = row - 1;
            const char* fname = flag_names[f];
            if(FLAG_CHARS[f] == 'U' && app->board == BoardMarauder && !app->m_uprate)
                fname = "Upload: needs -cf fw";
            snprintf(
                s,
                sizeof(s),
                "[%c] %c  %s",
                (app->flag_mask & (1 << f)) ? 'x' : ' ',
                FLAG_CHARS[f],
                fname);
        } else {
            strlcpy(s, "Clear all flags", sizeof(s));
        }
        canvas_draw_str(canvas, 2, y + 8, s);
        canvas_set_color(canvas, ColorBlack);
    }
    elements_scrollbar_pos(canvas, 128, 13, 51, app->filter_sel, FILTER_ROWS);
}

static void draw_cb(Canvas* canvas, void* ctx) {
    App* app = ctx;
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    canvas_clear(canvas);
    switch(app->state) {
    case StateWaiting:
        canvas_set_font(canvas, FontPrimary);
        canvas_draw_str_aligned(canvas, 64, 24, AlignCenter, AlignCenter, "Waking Wi-Fi board...");
        if(app->notice) {
            canvas_set_font(canvas, FontSecondary);
            canvas_draw_str_aligned(canvas, 64, 40, AlignCenter, AlignCenter, app->notice);
        }
        break;
    case StateHunt:
        draw_list(canvas, app);
        break;
    case StateTrack:
        draw_track(canvas, app);
        break;
    case StateFilter:
        draw_filter(canvas, app);
        break;
    case StateError:
        canvas_set_font(canvas, FontPrimary);
        canvas_draw_str_aligned(canvas, 64, 10, AlignCenter, AlignTop, "No data from board");
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str_aligned(canvas, 64, 26, AlignCenter, AlignTop, "Needs CamFinder firmware");
        canvas_draw_str_aligned(canvas, 64, 36, AlignCenter, AlignTop, "or Marauder v1.14+ on board");
        canvas_draw_str_aligned(canvas, 64, 52, AlignCenter, AlignTop, "OK = retry  Back = exit");
        break;
    }
    furi_mutex_release(app->mutex);
}

static void input_cb(InputEvent* ev, void* ctx) {
    App* app = ctx;
    furi_message_queue_put(app->input_queue, ev, FuriWaitForever);
}

// ---------- main ----------

int32_t cam_finder_app(void* p) {
    UNUSED(p);
    App* app = malloc(sizeof(App));
    memset(app, 0, sizeof(App));

    app->expansion = furi_record_open(RECORD_EXPANSION);
    expansion_disable(app->expansion);

    app->serial = furi_hal_serial_control_acquire(FuriHalSerialIdUsart);
    if(!app->serial) {
        expansion_enable(app->expansion);
        furi_record_close(RECORD_EXPANSION);
        free(app);
        return -1;
    }

    app->otg_was_enabled = furi_hal_power_is_otg_enabled();
    for(int i = 0; i < 5 && !furi_hal_power_is_otg_enabled(); i++) {
        furi_hal_power_enable_otg();
        furi_delay_ms(10);
    }

    app->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    app->input_queue = furi_message_queue_alloc(8, sizeof(InputEvent));
    app->rx_stream = furi_stream_buffer_alloc(4096, 1);
    app->storage = furi_record_open(RECORD_STORAGE);
    app->state = StateWaiting;
    app->state_tick = furi_get_tick();
    app->probe_tick = app->state_tick - PROBE_EVERY_MS; // probe at once
    app->detect_until = app->state_tick + DETECT_MAX_MS;

    furi_hal_serial_init(app->serial, 115200);
    furi_hal_serial_async_rx_start(app->serial, serial_rx_cb, app, false);

    app->view_port = view_port_alloc();
    view_port_draw_callback_set(app->view_port, draw_cb, app);
    view_port_input_callback_set(app->view_port, input_cb, app);
    app->gui = furi_record_open(RECORD_GUI);
    gui_add_view_port(app->gui, app->view_port, GuiLayerFullscreen);

    app->running = true;
    app->worker = furi_thread_alloc_ex("CamFinderRx", 2048, worker_thread, app);
    furi_thread_start(app->worker);

    bool exit = false;
    while(!exit) {
        InputEvent ev;
        if(furi_message_queue_get(app->input_queue, &ev, 100) != FuriStatusOk) continue;
        if(ev.type != InputTypeShort && ev.type != InputTypeRepeat) continue;

        furi_mutex_acquire(app->mutex, FuriWaitForever);
        switch(app->state) {
        case StateHunt: {
            uint8_t n = visible_count(app);
            if(ev.key == InputKeyUp && app->selected > 0) {
                app->selected--;
            } else if(ev.key == InputKeyDown && app->selected + 1 < n) {
                app->selected++;
            } else if(ev.key == InputKeyLeft && ev.type == InputTypeShort) {
                app->state = StateFilter;
            } else if(ev.key == InputKeyOk && ev.type == InputTypeShort) {
                Dev* d = visible_at(app, app->selected);
                if(d) start_track(app, d);
            } else if(ev.key == InputKeyBack) {
                exit = true;
            }
            fix_scroll(app);
            break;
        }
        case StateTrack:
            if(ev.key == InputKeyOk && ev.type == InputTypeShort) {
                app->sound = !app->sound;
            } else if(ev.key == InputKeyUp && ev.type == InputTypeShort) {
                app->want_log = !app->want_log; // worker opens/closes the CSV
            } else if(ev.key == InputKeyBack) {
                app->want_log = false;
                start_hunt(app);
            }
            break;
        case StateFilter:
            if(ev.key == InputKeyUp && app->filter_sel > 0) {
                app->filter_sel--;
            } else if(ev.key == InputKeyDown && app->filter_sel + 1 < FILTER_ROWS) {
                app->filter_sel++;
            } else if(ev.key == InputKeyOk && ev.type == InputTypeShort) {
                if(app->filter_sel == 0) app->show_all = !app->show_all;
                else if(app->filter_sel <= FLAG_COUNT) app->flag_mask ^= 1 << (app->filter_sel - 1);
                else app->flag_mask = 0;
            } else if(ev.key == InputKeyBack || ev.key == InputKeyLeft) {
                app->state = StateHunt; // the list keeps updating in the background
                app->selected = 0;
                app->scroll = 0;
            }
            if(app->filter_sel < app->filter_scroll) app->filter_scroll = app->filter_sel;
            if(app->filter_sel >= app->filter_scroll + FILTER_VIS)
                app->filter_scroll = app->filter_sel - FILTER_VIS + 1;
            break;
        case StateError:
            if(ev.key == InputKeyOk) {
                // identify the board again (its firmware may have been changed)
                app->board = BoardUnknown;
                app->txq_n = 0;
                app->state = StateWaiting;
                app->state_tick = furi_get_tick();
                app->probe_tick = app->state_tick - PROBE_EVERY_MS;
                app->detect_until = app->state_tick + DETECT_MAX_MS;
            } else if(ev.key == InputKeyBack) {
                exit = true;
            }
            break;
        default:
            if(ev.key == InputKeyBack) exit = true;
            break;
        }
        furi_mutex_release(app->mutex);
        view_port_update(app->view_port);
    }

    app->running = false;
    furi_thread_join(app->worker);
    furi_thread_free(app->worker);

    if(app->log_file) log_close(app);
    furi_record_close(RECORD_STORAGE);

    furi_mutex_acquire(app->mutex, FuriWaitForever);
    send_cmd(app, app->board == BoardMarauder ? "stopscan" : "STOP");
    furi_mutex_release(app->mutex);

    gui_remove_view_port(app->gui, app->view_port);
    view_port_free(app->view_port);
    furi_record_close(RECORD_GUI);

    furi_hal_serial_async_rx_stop(app->serial);
    furi_hal_serial_deinit(app->serial);
    furi_hal_serial_control_release(app->serial);

    if(!app->otg_was_enabled && furi_hal_power_is_otg_enabled()) furi_hal_power_disable_otg();

    expansion_enable(app->expansion);
    furi_record_close(RECORD_EXPANSION);

    furi_stream_buffer_free(app->rx_stream);
    furi_message_queue_free(app->input_queue);
    furi_mutex_free(app->mutex);
    free(app);
    return 0;
}
