/* Overlay menu logic and settings persistence. No game data. */
#include "launcher/overlay.h"
#include "saturn/saturn.h"
#include "test.h"

int main(void)
{
    overlay o;
    play_settings s;
    config c;
    char items[OV_MAX_ITEMS][OV_TEXT];
    const char *title;
    int first, n;

    settings_defaults(&s);
    CHECK(!s.fullscreen && s.vsync && s.scale == SCALE_SHARP && s.master == 100);
    overlay_init(&o, &s);

    /* closed: keys do nothing */
    overlay_key(&o, OV_OK);
    CHECK(!o.open && !o.quit);

    overlay_toggle(&o);
    CHECK(o.open && o.page == OV_PAGE_MAIN && o.sel == 0);
    n = overlay_items(&o, items, &title, &first);
    CHECK(n == 6 && first == 0);                   /* no Game page: the version has no extras */
    CHECK_STR(title, "Paused");
    CHECK_STR(items[3], "Input");
    CHECK_STR(items[4], "Info");
    CHECK_STR(items[5], "Quit game");
    CHECK(overlay_main_line(&o, OV_PAGE_GAME) == -1 && overlay_main_line(&o, OV_PAGE_INFO) == 4);

    /* wraps around */
    overlay_key(&o, OV_UP);
    CHECK(o.sel == 5);
    overlay_key(&o, OV_DOWN);
    CHECK(o.sel == 0);

    /* Video: toggle fullscreen, cycle scaling both ways */
    overlay_key(&o, OV_DOWN);
    overlay_key(&o, OV_OK);
    CHECK(o.page == OV_PAGE_VIDEO && o.sel == 0);
    overlay_key(&o, OV_RIGHT);
    CHECK(o.set.fullscreen && o.changed);
    o.changed = false;
    overlay_key(&o, OV_DOWN);
    overlay_key(&o, OV_LEFT);
    CHECK(o.set.scale == SCALE_SHARP_BILINEAR && o.changed);   /* wraps to the last mode */
    overlay_key(&o, OV_RIGHT);
    CHECK(o.set.scale == SCALE_SHARP);
    overlay_items(&o, items, &title, &first);
    CHECK(strstr(items[1], "< Sharp >") != NULL);
    overlay_key(&o, OV_DOWN);
    overlay_key(&o, OV_DOWN);                              /* Ratio */
    overlay_key(&o, OV_OK);
    CHECK(o.set.widescreen);
    overlay_items(&o, items, &title, &first);
    CHECK(strstr(items[3], "16:9") != NULL);
    o.game_hz = 50;                                        /* Frame rate: 60 Hz by default, or the game's own */
    overlay_items(&o, items, &title, &first);
    CHECK(o.set.hz60 && strstr(items[4], "< 60 Hz >") != NULL);
    overlay_key(&o, OV_DOWN);
    overlay_key(&o, OV_RIGHT);
    CHECK(!o.set.hz60);
    overlay_items(&o, items, &title, &first);
    CHECK(strstr(items[4], "Original (50 Hz)") != NULL);
    overlay_key(&o, OV_RIGHT);
    CHECK(o.set.hz60);
    o.game_hz = 60;                                        /* a 60 Hz disc: fixed, left/right does nothing */
    o.changed = false;
    overlay_key(&o, OV_LEFT);
    CHECK(o.set.hz60 && !o.changed);
    overlay_items(&o, items, &title, &first);
    CHECK(strstr(items[4], "60 Hz (original)") != NULL && strchr(items[4], '<') == NULL);

    /* Back returns to the main page on the Video line; Back again closes */
    overlay_key(&o, OV_BACK);
    CHECK(o.page == OV_PAGE_MAIN && o.sel == 1 && o.open);

    /* Audio: volumes move in steps of 10 and clamp */
    overlay_key(&o, OV_DOWN);
    overlay_key(&o, OV_OK);
    CHECK(o.page == OV_PAGE_AUDIO);
    overlay_key(&o, OV_RIGHT);
    CHECK(o.set.master == 100);
    for (int i = 0; i < 12; i++) overlay_key(&o, OV_LEFT);
    CHECK(o.set.master == 0);
    overlay_key(&o, OV_DOWN);
    overlay_key(&o, OV_LEFT);
    CHECK(o.set.music == 90);
    /* the last line is Back */
    overlay_key(&o, OV_DOWN);
    overlay_key(&o, OV_DOWN);
    overlay_key(&o, OV_OK);
    CHECK(o.page == OV_PAGE_MAIN && o.sel == 2);

    /* Input: player lines, then Ports / Rebind keyboard / Rebind gamepads / Reset / Back */
    snprintf(o.players[0], OV_TEXT, "P1 Keyboard");
    o.nplayers = 1;
    overlay_key(&o, OV_DOWN);
    overlay_key(&o, OV_OK);
    CHECK(o.page == OV_PAGE_INPUT && o.sel == 1);          /* on Ports */
    n = overlay_items(&o, items, &title, &first);
    CHECK(n == 6 && first == 1 && strstr(items[1], "Auto") != NULL);
    overlay_key(&o, OV_RIGHT);
    CHECK(o.set.ports == PORTS_DIRECT && o.changed);
    overlay_key(&o, OV_LEFT);
    CHECK(o.set.ports == PORTS_AUTO);
    o.changed = false;
    overlay_key(&o, OV_DOWN);                              /* Rebind keyboard */
    overlay_key(&o, OV_OK);
    CHECK(o.rebind == 1 && o.rebind_step == 0);
    n = overlay_items(&o, items, &title, &first);
    CHECK(strstr(items[0], "Up") != NULL && first == 3 && n == 4);
    for (int i = 0; i < SB_COUNT; i++) overlay_rebind_next(&o);
    CHECK(o.rebind == 0 && o.changed);
    o.changed = false;
    o.sel = 3;                                             /* Rebind gamepads, then cancel with Back */
    overlay_key(&o, OV_OK);
    CHECK(o.rebind == 2);
    overlay_key(&o, OV_BACK);
    CHECK(o.rebind == 0 && o.page == OV_PAGE_INPUT && !o.changed);
    o.sel = 4;                                             /* Reset bindings */
    overlay_key(&o, OV_OK);
    CHECK(o.reset_bindings && o.changed);
    o.reset_bindings = o.changed = false;

    /* with two or more pads the player lines can be picked: left/right asks to move that pad to the
     * previous/next player, the selection follows it, nothing is saved; the ends don't move */
    CHECK(o.swap_player == -1);
    snprintf(o.players[1], OV_TEXT, "P2 Pad");
    snprintf(o.players[2], OV_TEXT, "P3 Pad");
    o.nplayers = 3;
    n = overlay_items(&o, items, &title, &first);
    CHECK(first == 0 && n == 8 && strncmp(items[1], "< P2 Pad >", 10) == 0);
    o.sel = 1;
    overlay_key(&o, OV_RIGHT);
    CHECK(o.swap_player == 1 && o.swap_dir == 1 && o.sel == 2 && !o.changed);
    o.swap_player = -1;
    overlay_key(&o, OV_RIGHT);                             /* P3 is the last: nothing to swap with */
    CHECK(o.swap_player == -1 && o.sel == 2);
    overlay_key(&o, OV_LEFT);
    CHECK(o.swap_player == 2 && o.swap_dir == -1 && o.sel == 1);
    o.swap_player = -1;
    o.nplayers = 1;
    o.sel = 1;

    overlay_key(&o, OV_BACK);
    CHECK(o.page == OV_PAGE_MAIN && o.sel == 3);

    /* Info: information lines aren't selectable; only Back is */
    snprintf(o.info[0], OV_TEXT, "line one");
    snprintf(o.info[1], OV_TEXT, "line two");
    o.ninfo = 2;
    overlay_key(&o, OV_DOWN);
    overlay_key(&o, OV_OK);
    CHECK(o.page == OV_PAGE_INFO && o.sel == 2);   /* lands on Back */
    n = overlay_items(&o, items, &title, &first);
    CHECK(n == 3 && first == 2);
    overlay_key(&o, OV_UP);
    CHECK(o.sel == 2);
    overlay_key(&o, OV_OK);
    CHECK(o.page == OV_PAGE_MAIN);

    CHECK(o.sel == 4);                             /* back on Info's line */

    /* Game: the extra characters switch, a page only when the version has them */
    o.extras_available = true;
    o.changed = false;
    n = overlay_items(&o, items, &title, &first);
    CHECK(n == 7);
    CHECK_STR(items[4], "Game");
    CHECK_STR(items[5], "Info");
    CHECK(overlay_main_line(&o, OV_PAGE_GAME) == 4 && overlay_main_line(&o, OV_PAGE_INFO) == 5);
    o.sel = 4;
    overlay_key(&o, OV_OK);
    CHECK(o.page == OV_PAGE_GAME && o.sel == 0 && !o.set.extras);   /* off until the player switches them on */
    n = overlay_items(&o, items, &title, &first);
    CHECK(n == 2 && first == 0);
    overlay_key(&o, OV_RIGHT);
    CHECK(o.set.extras && o.changed);
    overlay_key(&o, OV_BACK);
    CHECK(o.page == OV_PAGE_MAIN && o.sel == 4);

    /* Quit game */
    o.sel = 6;
    overlay_key(&o, OV_OK);
    CHECK(o.quit && !o.open);

    /* settings round trip through the config, with out-of-range values clamped */
    config_init(&c);
    settings_store(&o.set, &c);
    settings_load(&s, &c);
    CHECK(s.fullscreen && s.scale == SCALE_SHARP && s.master == 0 && s.music == 90 && s.sfx == 100 && s.hz60);
    CHECK(s.ports == PORTS_AUTO && s.widescreen);
    config_set(&c, "audio_sfx", "250");
    config_set(&c, "video_scale", "9");
    settings_load(&s, &c);
    CHECK(s.sfx == 100 && s.scale == SCALE_COUNT - 1);

    /* unset removes one key and keeps the others in order (unrebound buttons leave no key behind) */
    {
        int before = c.count;
        config_unset(&c, "audio_sfx");
        config_unset(&c, "no_such_key");
        CHECK(c.count == before - 1 && config_get(&c, "audio_sfx", NULL) == NULL);
        CHECK(strcmp(config_get(&c, "video_scale", ""), "9") == 0);
    }

    TEST_DONE();
}
