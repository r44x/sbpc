#include "launcher/overlay.h"
#include "saturn/saturn.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const SATURN_BUTTON_NAMES[SB_COUNT] = {"Up", "Down", "Left", "Right", "A", "B", "C",
                                                    "X", "Y", "Z", "L", "R", "Start"};
const char *const SATURN_BUTTON_KEYS[SB_COUNT] = {"up", "down", "left", "right", "a", "b", "c",
                                                   "x", "y", "z", "l", "r", "start"};

static const char *const SCALE_NAMES[SCALE_COUNT] = {"Sharp", "Smooth", "Integer", "Stretch", "Sharp bilinear"};

const char *scale_name(int mode) { return mode >= 0 && mode < SCALE_COUNT ? SCALE_NAMES[mode] : "?"; }

void settings_defaults(play_settings *s)
{
    s->fullscreen = false;
    s->vsync = true;
    s->widescreen = false;
    s->scale = SCALE_SHARP;
    s->hz60 = true;    /* Europe at 60 Hz: smooth, and the speed the game was made for */
    s->master = s->music = s->sfx = 100;
    s->ports = PORTS_AUTO;
    s->extras = false;   /* the game as it shipped until the player switches the extra characters on */
}

static int get_int(const config *c, const char *key, int fallback, int lo, int hi)
{
    const char *v = config_get(c, key, NULL);
    int n;
    if (!v) return fallback;
    n = atoi(v);
    return n < lo ? lo : n > hi ? hi : n;
}

void settings_load(play_settings *s, const config *c)
{
    settings_defaults(s);
    s->fullscreen = get_int(c, "video_fullscreen", 0, 0, 1) != 0;
    s->vsync = get_int(c, "video_vsync", 1, 0, 1) != 0;
    s->widescreen = get_int(c, "video_widescreen", 0, 0, 1) != 0;
    s->scale = get_int(c, "video_scale", SCALE_SHARP, 0, SCALE_COUNT - 1);
    s->hz60 = get_int(c, "video_framerate", 1, 0, 1) != 0;
    s->master = get_int(c, "audio_master", 100, 0, 100);
    s->music = get_int(c, "audio_music", 100, 0, 100);
    s->sfx = get_int(c, "audio_sfx", 100, 0, 100);
    s->ports = get_int(c, "input_ports", PORTS_AUTO, 0, PORTS_COUNT - 1);
    s->extras = get_int(c, "game_extras", 0, 0, 1) != 0;
}

void settings_store(const play_settings *s, config *c)
{
    char v[16];
#define PUT(key, val) do { snprintf(v, sizeof v, "%d", (int)(val)); config_set(c, key, v); } while (0)
    PUT("video_fullscreen", s->fullscreen);
    PUT("video_vsync", s->vsync);
    PUT("video_widescreen", s->widescreen);
    PUT("video_scale", s->scale);
    PUT("video_framerate", s->hz60);
    PUT("audio_master", s->master);
    PUT("audio_music", s->music);
    PUT("audio_sfx", s->sfx);
    PUT("input_ports", s->ports);
    PUT("game_extras", s->extras);
#undef PUT
}

void overlay_init(overlay *o, const play_settings *s)
{
    memset(o, 0, sizeof *o);
    o->set = *s;
    o->swap_player = -1;
}

void overlay_toggle(overlay *o)
{
    o->open = !o->open;
    o->page = OV_PAGE_MAIN;
    o->sel = 0;
    o->rebind = 0;
}

void overlay_rebind_next(overlay *o)
{
    if (!o->rebind)
        return;
    if (++o->rebind_step >= SB_COUNT) {
        o->rebind = 0;
        o->changed = true;
    }
}

/* The main page's pages, in order (after Resume, before Quit game). Game only holds the extra characters'
 * switch, so it's there only when they're imported. */
static int main_pages(const overlay *o, ov_page *pages)
{
    int n = 0;
    pages[n++] = OV_PAGE_VIDEO;
    pages[n++] = OV_PAGE_AUDIO;
    pages[n++] = OV_PAGE_INPUT;
    if (o->extras_available) pages[n++] = OV_PAGE_GAME;
    pages[n++] = OV_PAGE_INFO;
    return n;
}

static const char *page_name(ov_page p)
{
    return p == OV_PAGE_VIDEO ? "Video" : p == OV_PAGE_AUDIO ? "Audio" : p == OV_PAGE_INPUT ? "Input" :
           p == OV_PAGE_GAME ? "Game" : "Info";
}

int overlay_main_line(const overlay *o, ov_page page)
{
    ov_page pages[8];
    int n = main_pages(o, pages);
    for (int i = 0; i < n; i++)
        if (pages[i] == page) return i + 1;
    return -1;
}

int overlay_items(const overlay *o, char items[OV_MAX_ITEMS][OV_TEXT], const char **title, int *first_sel)
{
    int n = 0;
    *first_sel = 0;
    switch (o->page) {
    case OV_PAGE_MAIN:
        *title = "Paused";
        snprintf(items[n++], OV_TEXT, "Resume");
        {
            ov_page pages[8];
            int np = main_pages(o, pages);
            for (int i = 0; i < np; i++) snprintf(items[n++], OV_TEXT, "%s", page_name(pages[i]));
        }
        snprintf(items[n++], OV_TEXT, "Quit game");
        break;
    case OV_PAGE_VIDEO:
        *title = "Video";
        snprintf(items[n++], OV_TEXT, "%-14s< %s >", "Fullscreen", o->set.fullscreen ? "On" : "Off");
        snprintf(items[n++], OV_TEXT, "%-14s< %s >", "Scaling", scale_name(o->set.scale));
        snprintf(items[n++], OV_TEXT, "%-14s< %s >", "VSync", o->set.vsync ? "On" : "Off");
        snprintf(items[n++], OV_TEXT, "%-14s< %s >", "Ratio", o->set.widescreen ? "16:9 (experimental)" : "4:3");
        if (o->game_hz == 60)   /* already 60 Hz: nothing to choose */
            snprintf(items[n++], OV_TEXT, "%-14s60 Hz (original)", "Frame rate");
        else if (o->set.hz60)
            snprintf(items[n++], OV_TEXT, "%-14s< 60 Hz >", "Frame rate");
        else if (o->game_hz)
            snprintf(items[n++], OV_TEXT, "%-14s< Original (%d Hz) >", "Frame rate", o->game_hz);
        else
            snprintf(items[n++], OV_TEXT, "%-14s< Original >", "Frame rate");
        snprintf(items[n++], OV_TEXT, "Back");
        break;
    case OV_PAGE_AUDIO:
        *title = "Audio";
        snprintf(items[n++], OV_TEXT, "%-14s< %3d%% >", "Master", o->set.master);
        snprintf(items[n++], OV_TEXT, "%-14s< %3d%% >", "Music", o->set.music);
        snprintf(items[n++], OV_TEXT, "%-14s< %3d%% >", "Sound effects", o->set.sfx);
        snprintf(items[n++], OV_TEXT, "Back");
        break;
    case OV_PAGE_INPUT:
        if (o->rebind) {
            *title = o->rebind == 1 ? "Rebind keyboard" : "Rebind gamepads";
            snprintf(items[n++], OV_TEXT, "Press the %s for Saturn %s", o->rebind == 1 ? "key" : "button",
                     SATURN_BUTTON_NAMES[o->rebind_step]);
            snprintf(items[n++], OV_TEXT, "(%d of %d)", o->rebind_step + 1, SB_COUNT);
            snprintf(items[n++], OV_TEXT, "%s keeps the current one", o->rebind == 1 ? "Esc" : "Back/Select");
            *first_sel = n;
            snprintf(items[n++], OV_TEXT, "Cancel");
            break;
        }
        *title = "Input";
        /* with two or more pads, each player line can be picked: left/right moves its pad to another player */
        for (int i = 0; i < o->nplayers && n < OV_MAX_ITEMS - 5; i++)
            snprintf(items[n++], OV_TEXT, o->nplayers > 1 ? "< %.74s >" : "%s", o->players[i]);
        *first_sel = o->nplayers > 1 ? 0 : n;
        snprintf(items[n++], OV_TEXT, "%-14s< %s >", "Ports", smpc_layout_name(o->set.ports));
        snprintf(items[n++], OV_TEXT, "Rebind keyboard");
        snprintf(items[n++], OV_TEXT, "Rebind gamepads");
        snprintf(items[n++], OV_TEXT, "Reset bindings");
        snprintf(items[n++], OV_TEXT, "Back");
        break;
    case OV_PAGE_GAME:
        *title = "Game";
        snprintf(items[n++], OV_TEXT, "%-17s< %s >", "Extra characters", o->set.extras ? "On" : "Off");
        snprintf(items[n++], OV_TEXT, "Back");
        break;
    case OV_PAGE_INFO:
        *title = "Info";
        for (int i = 0; i < o->ninfo && n < OV_MAX_ITEMS - 1; i++)
            snprintf(items[n++], OV_TEXT, "%s", o->info[i]);
        *first_sel = n;
        snprintf(items[n++], OV_TEXT, "Back");
        break;
    }
    return n;
}

static int clamp_vol(int v) { return v < 0 ? 0 : v > 100 ? 100 : v; }

/* Left/right (or OK) on a setting line. */
static void adjust(overlay *o, int dir)
{
    play_settings *s = &o->set;
    if (o->page == OV_PAGE_VIDEO) {
        switch (o->sel) {
        case 0: s->fullscreen = !s->fullscreen; break;
        case 1: s->scale = (s->scale + dir + SCALE_COUNT) % SCALE_COUNT; break;
        case 2: s->vsync = !s->vsync; break;
        case 3: s->widescreen = !s->widescreen; break;
        case 4:
            if (o->game_hz == 60) return;   /* the saved choice stays for a 50 Hz disc */
            s->hz60 = !s->hz60;
            break;
        default: return;
        }
    } else if (o->page == OV_PAGE_GAME) {
        if (o->sel != 0) return;
        s->extras = !s->extras;
    } else if (o->page == OV_PAGE_AUDIO) {
        int *v = o->sel == 0 ? &s->master : o->sel == 1 ? &s->music : o->sel == 2 ? &s->sfx : NULL;
        if (!v) return;
        *v = clamp_vol(*v + dir * 10);
    } else if (o->page == OV_PAGE_INPUT && !o->rebind && o->sel == o->nplayers) {
        s->ports = (s->ports + dir + PORTS_COUNT) % PORTS_COUNT;
    } else if (o->page == OV_PAGE_INPUT && !o->rebind && o->sel < o->nplayers) {
        int to = o->sel + dir;
        if (o->nplayers < 2 || to < 0 || to >= o->nplayers) return;
        o->swap_player = o->sel;       /* the caller swaps the pads; the selection follows the moved pad */
        o->swap_dir = dir;
        o->sel = to;
        return;                        /* not a saved setting */
    } else {
        return;
    }
    o->changed = true;
}

static void back(overlay *o)
{
    if (o->rebind) {
        o->rebind = 0;               /* cancel: bindings captured so far stay until saved by a finish */
        return;
    }
    if (o->page == OV_PAGE_MAIN) {
        o->open = false;
    } else {
        int line = overlay_main_line(o, o->page);
        o->sel = line > 0 ? line : 0;   /* back on its line in the main page */
        o->page = OV_PAGE_MAIN;
    }
}

void overlay_key(overlay *o, ov_key k)
{
    char items[OV_MAX_ITEMS][OV_TEXT];
    const char *title;
    int first, n;
    if (!o->open)
        return;
    n = overlay_items(o, items, &title, &first);
    if (o->sel < first) o->sel = first;
    switch (k) {
    case OV_UP: o->sel = o->sel > first ? o->sel - 1 : n - 1; break;
    case OV_DOWN: o->sel = o->sel < n - 1 ? o->sel + 1 : first; break;
    case OV_LEFT: adjust(o, -1); break;
    case OV_RIGHT: adjust(o, 1); break;
    case OV_BACK: back(o); break;
    case OV_OK:
        if (o->sel == n - 1 && o->page != OV_PAGE_MAIN) { back(o); break; }
        if (o->page == OV_PAGE_MAIN) {
            ov_page pages[8];
            int np = main_pages(o, pages);
            if (o->sel == 0) { o->open = false; break; }
            if (o->sel > np) { o->quit = true; o->open = false; break; }
            o->page = pages[o->sel - 1];
            switch (o->page) {
            case OV_PAGE_INPUT: o->sel = o->nplayers; break;   /* on Ports */
            case OV_PAGE_INFO: o->sel = o->ninfo < OV_MAX_ITEMS - 1 ? o->ninfo : OV_MAX_ITEMS - 1; break;  /* on Back */
            default: o->sel = 0; break;
            }
        } else if (o->page == OV_PAGE_INPUT && !o->rebind && o->sel > o->nplayers) {
            int act = o->sel - o->nplayers;   /* 1 rebind keyboard, 2 rebind gamepads, 3 reset */
            if (act == 1 || act == 2) { o->rebind = act; o->rebind_step = 0; o->sel = 3; }
            else if (act == 3) { o->reset_bindings = true; o->changed = true; }
        } else {
            adjust(o, 1);
        }
        break;
    }
}
