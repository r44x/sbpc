#include "launcher/settings_migrate.h"

#include <stdio.h>
#include <string.h>

const char *const SATURN_BUTTON_KEYS[SB_COUNT] = {"up", "down", "left", "right", "a", "b", "c",
                                                  "x", "y", "z", "l", "r", "start"};

/* SBPC 0.1.0 saved every binding whenever any setting changed, so an untouched layout was stored with
   that release's defaults: such a layout is treated as unset, so its players get the current defaults. */
static const char *const OLD_KEYS[SB_COUNT] = {
    "Up", "Down", "Left", "Right", "Z", "X", "C", "A", "S", "D", "Q", "E", "Return"};
static const char *const OLD_PADS[SB_COUNT] = {
    "dpup", "dpdown", "dpleft", "dpright", "a", "b", "rightshoulder", "x", "y", "leftshoulder",
    "+lefttrigger", "+righttrigger", "start"};

/* SDL3's gamepad strings (SDL_GetGamepadStringForButton / ForAxis) and the overlay's names. */
static const char *const PAD_NAMES[][2] = {
    {"a", "south"}, {"b", "east"}, {"x", "west"}, {"y", "north"},
    {"back", "back"}, {"guide", "guide"}, {"start", "start"},
    {"leftstick", "l3"}, {"rightstick", "r3"}, {"leftshoulder", "lb"}, {"rightshoulder", "rb"},
    {"dpup", "dpad_up"}, {"dpdown", "dpad_down"}, {"dpleft", "dpad_left"}, {"dpright", "dpad_right"},
    {"+lefttrigger", "lt"}, {"+righttrigger", "rt"},
    {"-leftx", "stick_l_left"}, {"+leftx", "stick_l_right"}, {"-lefty", "stick_l_up"}, {"+lefty", "stick_l_down"},
    {"-rightx", "stick_r_left"}, {"+rightx", "stick_r_right"}, {"-righty", "stick_r_up"}, {"+righty", "stick_r_down"},
};

static bool same_nocase(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a, y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
        if (x != y) return false;
    }
    return *a == *b;
}

const char *settings_pad_name_from_sdl(const char *old)
{
    for (size_t i = 0; i < sizeof PAD_NAMES / sizeof PAD_NAMES[0]; i++)
        if (same_nocase(old, PAD_NAMES[i][0])) return PAD_NAMES[i][1];
    return NULL;
}

static bool stored_layout_is(const config *c, const char *prefix, const char *const old[SB_COUNT])
{
    for (int b = 0; b < SB_COUNT; b++) {
        char key[32];
        const char *v;
        snprintf(key, sizeof key, "%s%s", prefix, SATURN_BUTTON_KEYS[b]);
        v = config_get(c, key, "");
        if (v[0] && !same_nocase(v, old[b])) return false;
    }
    return true;
}

bool settings_migrate(config *c)
{
    bool changed = false, old_keys = stored_layout_is(c, "key_", OLD_KEYS), old_pads = stored_layout_is(c, "pad_", OLD_PADS);
    for (int b = 0; b < SB_COUNT; b++) {
        char key[32], to[48], val[CONFIG_VAL_MAX];
        const char *v;
        snprintf(key, sizeof key, "key_%s", SATURN_BUTTON_KEYS[b]);
        if ((v = config_get(c, key, NULL)) != NULL) {
            snprintf(val, sizeof val, "%s", v);
            snprintf(to, sizeof to, "p1_key_%s", SATURN_BUTTON_KEYS[b]);
            if (!old_keys && val[0] && !config_get(c, to, NULL)) config_set(c, to, val);
            config_unset(c, key);
            changed = true;
        }
        snprintf(key, sizeof key, "pad_%s", SATURN_BUTTON_KEYS[b]);
        if ((v = config_get(c, key, NULL)) != NULL) {
            const char *name = settings_pad_name_from_sdl(v);
            for (int p = 1; !old_pads && name && p <= SETTINGS_MIGRATE_PLAYERS; p++) {
                snprintf(to, sizeof to, "p%d_pad_%s", p, SATURN_BUTTON_KEYS[b]);
                if (!config_get(c, to, NULL)) config_set(c, to, name);
            }
            config_unset(c, key);
            changed = true;
        }
    }
    return changed;
}
