/* SBPC's overlay.json and its settings (no SDL, no game data): every setting of SBPC 0.3 keeps its ini
   key and default, RecompLauncher still gets them all, and 0.3's bindings move to the per-player keys. */
#include "test.h"

#include "launcher/settings_migrate.h"
#include "ui/overlay.h"

extern const char sbpc_overlay_json[];
extern const size_t sbpc_overlay_json_len;

static const char *def_of(const ov_def *d, const char *ini)
{
    const ov_row *r = ov_def_find_ini(d, ini, NULL);
    return r ? r->def : "(missing)";
}

int main(void)
{
    ov_def d;
    config c;
    char err[256];
    static char man[1 << 16];

    CHECK(ov_def_load(&d, sbpc_overlay_json, sbpc_overlay_json_len, err, sizeof err));
    CHECK_STR(d.initials, "SS");
    CHECK(d.max_players == 10 && d.pauses && !d.per_player_prompts);

    /* 0.3's keys and defaults (settings_load in its overlay.c) */
    CHECK_STR(def_of(&d, "video_fullscreen"), "0");
    CHECK_STR(def_of(&d, "video_scale"), "0");
    CHECK_STR(def_of(&d, "video_vsync"), "1");
    CHECK_STR(def_of(&d, "video_widescreen"), "0");
    CHECK_STR(def_of(&d, "video_framerate"), "1");
    CHECK_STR(def_of(&d, "audio_master"), "100");
    CHECK_STR(def_of(&d, "audio_music"), "100");
    CHECK_STR(def_of(&d, "audio_sfx"), "100");
    CHECK_STR(def_of(&d, "input_ports"), "0");
    CHECK_STR(def_of(&d, "game_extras"), "0");
    {   /* Controller ports is one setting for everyone, not per player */
        const ov_row *r = ov_def_find_ini(&d, "input_ports", NULL);
        CHECK(r && !r->per_player && r->nchoices == 5);
    }
    {   /* the bindings: 0.3's defaults, for every Saturn button */
        static const char *const keys[SB_COUNT] = {"W", "S", "A", "D", "H", "J", "K", "Y", "U", "I", "6", "8", "Return"};
        static const char *const pads[SB_COUNT] = {"dpad_up", "dpad_down", "dpad_left", "dpad_right", "south", "east", "rb",
                                                   "west", "north", "rt", "lb", "lt", "start"};
        for (int b = 0; b < SB_COUNT; b++) {
            char key[32];
            const ov_row *r;
            int player = 0;
            snprintf(key, sizeof key, "p1_key_%s", SATURN_BUTTON_KEYS[b]);
            r = ov_def_find_ini(&d, key, &player);
            CHECK(r && r->type == OVR_BINDING && player == 1);
            if (r) {
                CHECK_STR(r->key_def, keys[b]);
                CHECK_STR(r->pad_def, pads[b]);
            }
        }
    }
    {   /* RecompLauncher's settings: the same ids as 0.3's manifest, and player 1's keys */
        static const char *const ids[] = {"\"fullscreen\"", "\"scale\"", "\"widescreen\"", "\"framerate\"", "\"vsync\"",
                                          "\"master\"", "\"music\"", "\"sfx\"", "\"ports\"", "\"extras\"", "\"keys\"",
                                          "\"p1_key_start\": \"Return\""};
        CHECK(ov_def_manifest_settings(&d, man, sizeof man, 2));
        for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++)
            if (!strstr(man, ids[i])) { fprintf(stderr, "manifest lacks %s\n", ids[i]); CHECK(0); }
        CHECK(!strstr(man, "p1_device") && !strstr(man, "\"debug\""));
    }
    ov_def_free(&d);

    /* pad names: SDL's as 0.3 saved them, the overlay's now */
    CHECK_STR(settings_pad_name_from_sdl("a"), "south");
    CHECK_STR(settings_pad_name_from_sdl("rightshoulder"), "rb");
    CHECK_STR(settings_pad_name_from_sdl("+lefttrigger"), "lt");
    CHECK_STR(settings_pad_name_from_sdl("-lefty"), "stick_l_up");
    CHECK(settings_pad_name_from_sdl("touchpad") == NULL);

    /* a rebound keyboard key and pad button move; the rest stay defaults; other settings stay */
    config_init(&c);
    config_set(&c, "video_scale", "4");
    config_set(&c, "key_a", "Space");
    config_set(&c, "pad_c", "+righttrigger");
    CHECK(settings_migrate(&c));
    CHECK_STR(config_get(&c, "video_scale", ""), "4");
    CHECK_STR(config_get(&c, "p1_key_a", ""), "Space");
    CHECK(config_get(&c, "p2_key_a", NULL) == NULL);         /* the keyboard was player 1's */
    CHECK_STR(config_get(&c, "p1_pad_c", ""), "rt");
    CHECK_STR(config_get(&c, "p10_pad_c", ""), "rt");        /* the pad layout was everyone's */
    CHECK(config_get(&c, "key_a", NULL) == NULL && config_get(&c, "pad_c", NULL) == NULL);
    CHECK(config_get(&c, "p1_key_up", NULL) == NULL);        /* not rebound: the default */
    CHECK(!settings_migrate(&c));                             /* once */
    config_free(&c);

    /* 0.1.0 saved its whole default layout: that counts as unset */
    config_init(&c);
    {
        static const char *const old_keys[SB_COUNT] = {"Up", "Down", "Left", "Right", "Z", "X", "C", "A", "S", "D", "Q", "E", "Return"};
        for (int b = 0; b < SB_COUNT; b++) {
            char key[32];
            snprintf(key, sizeof key, "key_%s", SATURN_BUTTON_KEYS[b]);
            config_set(&c, key, old_keys[b]);
        }
    }
    CHECK(settings_migrate(&c));
    CHECK(c.count == 0);
    config_free(&c);

    /* the player's own new binding isn't overwritten */
    config_init(&c);
    config_set(&c, "key_b", "X");
    config_set(&c, "p1_key_b", "Z");
    settings_migrate(&c);
    CHECK_STR(config_get(&c, "p1_key_b", ""), "Z");
    config_free(&c);

    TEST_DONE();
}
