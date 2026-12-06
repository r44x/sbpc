#include "launcher/input.h"
#include "core/fs.h"
#include "core/log.h"
#include "core/paths.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Saturn pad bits (active high here; the SMPC wants them inverted), high byte: R L D U Start A C B;
 * low byte: R X Y Z L 1 1 1 */
static const uint16_t SB_BIT[SB_COUNT] = {
    1 << 12, 1 << 13, 1 << 14, 1 << 15,     /* up down left right */
    1 << 10, 1 << 8, 1 << 9,                /* A B C */
    1 << 6, 1 << 5, 1 << 4,                 /* X Y Z */
    1 << 3, 1 << 7,                         /* L R */
    1 << 11                                 /* Start */
};

/* ---- bindings ------------------------------------------------------------------------------ */

static int key_code(const char *name)
{
    static const struct { const char *name; int button; } MOUSE[] = {
        {"Mouse Left", SDL_BUTTON_LEFT}, {"Mouse Right", SDL_BUTTON_RIGHT}, {"Mouse Middle", SDL_BUTTON_MIDDLE},
        {"Mouse X1", SDL_BUTTON_X1}, {"Mouse X2", SDL_BUTTON_X2}};
    SDL_Scancode sc;
    if (!name || !name[0]) return -1;
    for (size_t i = 0; i < sizeof MOUSE / sizeof MOUSE[0]; i++)
        if (strcmp(name, MOUSE[i].name) == 0) return INPUT_MOUSE + MOUSE[i].button;
    sc = SDL_GetScancodeFromName(name);
    return sc == SDL_SCANCODE_UNKNOWN ? -1 : (int)sc;
}

/* The overlay's pad names (platform/overlay_host.c, ui/ui_prompts.c). */
static int pad_code(const char *name)
{
    static const struct { const char *name; int code; } PAD[] = {
        {"south", SDL_GAMEPAD_BUTTON_SOUTH}, {"east", SDL_GAMEPAD_BUTTON_EAST}, {"west", SDL_GAMEPAD_BUTTON_WEST},
        {"north", SDL_GAMEPAD_BUTTON_NORTH}, {"back", SDL_GAMEPAD_BUTTON_BACK}, {"guide", SDL_GAMEPAD_BUTTON_GUIDE},
        {"start", SDL_GAMEPAD_BUTTON_START}, {"l3", SDL_GAMEPAD_BUTTON_LEFT_STICK}, {"r3", SDL_GAMEPAD_BUTTON_RIGHT_STICK},
        {"lb", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}, {"rb", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
        {"dpad_up", SDL_GAMEPAD_BUTTON_DPAD_UP}, {"dpad_down", SDL_GAMEPAD_BUTTON_DPAD_DOWN},
        {"dpad_left", SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {"dpad_right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
        {"lt", PAD_AXIS_POS + SDL_GAMEPAD_AXIS_LEFT_TRIGGER}, {"rt", PAD_AXIS_POS + SDL_GAMEPAD_AXIS_RIGHT_TRIGGER},
        {"stick_l_left", PAD_AXIS_NEG + SDL_GAMEPAD_AXIS_LEFTX}, {"stick_l_right", PAD_AXIS_POS + SDL_GAMEPAD_AXIS_LEFTX},
        {"stick_l_up", PAD_AXIS_NEG + SDL_GAMEPAD_AXIS_LEFTY}, {"stick_l_down", PAD_AXIS_POS + SDL_GAMEPAD_AXIS_LEFTY},
        {"stick_r_left", PAD_AXIS_NEG + SDL_GAMEPAD_AXIS_RIGHTX}, {"stick_r_right", PAD_AXIS_POS + SDL_GAMEPAD_AXIS_RIGHTX},
        {"stick_r_up", PAD_AXIS_NEG + SDL_GAMEPAD_AXIS_RIGHTY}, {"stick_r_down", PAD_AXIS_POS + SDL_GAMEPAD_AXIS_RIGHTY}};
    if (!name || !name[0]) return -1;
    for (size_t i = 0; i < sizeof PAD / sizeof PAD[0]; i++)
        if (strcmp(name, PAD[i].name) == 0) return PAD[i].code;
    return -1;
}

/* ---- devices ------------------------------------------------------------------------------- */

static void guid_of(SDL_Gamepad *g, char *out, size_t cap)
{
    char guid[64];
    SDL_GUIDToString(SDL_GetGamepadGUIDForID(SDL_GetGamepadID(g)), guid, (int)sizeof guid);
    snprintf(out, cap, "%s", guid);
}

void input_pad_value(const input_state *in, int pad, char *out, size_t cap)
{
    char guid[64], other[64];
    int nth = 1;
    guid_of(in->pads[pad], guid, sizeof guid);
    for (int i = 0; i < pad; i++) {
        guid_of(in->pads[i], other, sizeof other);
        if (strcmp(guid, other) == 0) nth++;
    }
    if (nth == 1) snprintf(out, cap, "pad:%s", guid);
    else snprintf(out, cap, "pad:%s#%d", guid, nth);
}

static int pad_of_value(const input_state *in, const char *value)
{
    char v[96];
    for (int i = 0; i < in->npads; i++) {
        input_pad_value(in, i, v, sizeof v);
        if (strcmp(v, value) == 0) return i;
    }
    return -1;
}

/* Matches each player's device to a connected gamepad. */
static void resolve(input_state *in)
{
    bool taken[INPUT_MAX_PADS] = {false};
    for (int p = 0; p < INPUT_MAX_PLAYERS; p++) {
        input_player *pl = &in->p[p];
        pl->bound = NULL;
        pl->keyboard = strcmp(pl->device, "keyboard") == 0 || (p == 0 && strcmp(pl->device, "auto") == 0);
        if (p < in->players && strncmp(pl->device, "pad:", 4) == 0) {
            int i = pad_of_value(in, pl->device);
            if (i >= 0 && !taken[i]) {
                pl->bound = in->pads[i];
                taken[i] = true;
            }
        }
    }
    if (strcmp(in->p[0].device, "auto") == 0)   /* player 1: the keyboard and the first pad nobody has */
        for (int i = 0; i < in->npads; i++)
            if (!taken[i]) { in->p[0].bound = in->pads[i]; break; }
}

void input_init(input_state *in, int max_players)
{
    memset(in, 0, sizeof *in);
    in->max_players = max_players > 0 && max_players < INPUT_MAX_PLAYERS ? max_players : INPUT_MAX_PLAYERS;
    in->players = 1;
    for (int p = 0; p < INPUT_MAX_PLAYERS; p++) {
        snprintf(in->p[p].device, sizeof in->p[p].device, "%s", p == 0 ? "auto" : "none");
        for (int b = 0; b < SB_COUNT; b++) in->p[p].key[b] = in->p[p].pad[b] = -1;
    }
}

void input_load(input_state *in, input_get_fn get, void *user)
{
    in->players = atoi(get(user, "players"));
    if (in->players < 1) in->players = 1;
    if (in->players > in->max_players) in->players = in->max_players;
    for (int p = 0; p < INPUT_MAX_PLAYERS; p++) {
        input_player *pl = &in->p[p];
        char key[48];
        const char *v;
        snprintf(key, sizeof key, "p%d_device", p + 1);
        v = get(user, key);
        snprintf(pl->device, sizeof pl->device, "%s", v[0] ? v : p == 0 ? "auto" : "none");
        for (int b = 0; b < SB_COUNT; b++) {
            snprintf(key, sizeof key, "p%d_key_%s", p + 1, SATURN_BUTTON_KEYS[b]);
            pl->key[b] = key_code(get(user, key));
            snprintf(key, sizeof key, "p%d_pad_%s", p + 1, SATURN_BUTTON_KEYS[b]);
            pl->pad[b] = pad_code(get(user, key));
        }
    }
    resolve(in);
}

void input_pad_added(input_state *in, SDL_JoystickID id)
{
    SDL_Gamepad *g;
    for (int i = 0; i < in->npads; i++)
        if (SDL_GetGamepadID(in->pads[i]) == id) return;
    if (in->npads >= INPUT_MAX_PADS || !(g = SDL_OpenGamepad(id)))
        return;
    in->pads[in->npads++] = g;
    LOGI(SUB_INPUT, "gamepad connected: %s", SDL_GetGamepadName(g));
    resolve(in);
}

void input_pad_removed(input_state *in, SDL_JoystickID id)
{
    for (int i = 0; i < in->npads; i++)
        if (SDL_GetGamepadID(in->pads[i]) == id) {
            LOGI(SUB_INPUT, "gamepad disconnected: %s", SDL_GetGamepadName(in->pads[i]));
            SDL_CloseGamepad(in->pads[i]);
            memmove(&in->pads[i], &in->pads[i + 1], (size_t)(in->npads - i - 1) * sizeof in->pads[0]);
            in->npads--;
            resolve(in);
            return;
        }
}

void input_close(input_state *in)
{
    for (int i = 0; i < in->npads; i++) SDL_CloseGamepad(in->pads[i]);
    in->npads = 0;
    for (int p = 0; p < INPUT_MAX_PLAYERS; p++) in->p[p].bound = NULL;
}

int input_unclaimed_pad(const input_state *in, const bool *skip)
{
    for (int i = 0; i < in->npads; i++) {
        bool used = false;
        for (int p = 0; p < in->players && !used; p++) used = in->p[p].bound == in->pads[i];
        if (!used && !(skip && skip[i])) return i;
    }
    return -1;
}

int input_device_list(const input_state *in, int player, ov_choice *out, int cap)
{
    int n = 0;
    if (cap < 3) return 0;
    if (player == 0) {
        snprintf(out[n].label, sizeof out[n].label, "Keyboard and controller");
        snprintf(out[n].value, sizeof out[n].value, "auto");
        n++;
    }
    snprintf(out[n].label, sizeof out[n].label, "Keyboard");
    snprintf(out[n].value, sizeof out[n].value, "keyboard");
    n++;
    for (int i = 0; i < in->npads && n < cap - 1; i++) {
        const char *name = SDL_GetGamepadName(in->pads[i]);
        char guid[64], other[64];
        int nth = 1, same = 0;
        guid_of(in->pads[i], guid, sizeof guid);
        for (int k = 0; k < in->npads; k++) {
            guid_of(in->pads[k], other, sizeof other);
            if (strcmp(guid, other) == 0) { same++; if (k < i) nth++; }
        }
        /* two pads of one model: numbered, so each player can tell theirs */
        if (same > 1) snprintf(out[n].label, sizeof out[n].label, "%.50s (%d)", name ? name : "Controller", nth);
        else snprintf(out[n].label, sizeof out[n].label, "%.60s", name ? name : "Controller");
        input_pad_value(in, i, out[n].value, sizeof out[n].value);
        n++;
    }
    snprintf(out[n].label, sizeof out[n].label, "None");
    snprintf(out[n].value, sizeof out[n].value, "none");
    n++;
    return n;
}

int input_active_players(const input_state *in)
{
    int n = 1;
    for (int p = 1; p < in->players; p++)
        if (in->p[p].bound || in->p[p].keyboard) n = p + 1;
    return n;
}

/* ---- reading ------------------------------------------------------------------------------- */

static bool pad_down(SDL_Gamepad *g, int code)
{
    if (code < 0) return false;
    if (code >= PAD_AXIS_NEG) return SDL_GetGamepadAxis(g, (SDL_GamepadAxis)(code - PAD_AXIS_NEG)) < -16000;
    if (code >= PAD_AXIS_POS) return SDL_GetGamepadAxis(g, (SDL_GamepadAxis)(code - PAD_AXIS_POS)) > 16000;
    return SDL_GetGamepadButton(g, (SDL_GamepadButton)code);
}

uint16_t input_read(const input_state *in, int player)
{
    const input_player *pl;
    uint16_t p = 0;
    if (player < 0 || player >= in->players) return 0;
    pl = &in->p[player];
    if (pl->keyboard) {
        const bool *k = SDL_GetKeyboardState(NULL);
        SDL_MouseButtonFlags mouse = SDL_GetMouseState(NULL, NULL);
        for (int b = 0; b < SB_COUNT; b++) {
            int c = pl->key[b];
            if (c >= INPUT_MOUSE ? (mouse & SDL_BUTTON_MASK(c - INPUT_MOUSE)) != 0 : c >= 0 && k[c]) p |= SB_BIT[b];
        }
    }
    if (pl->bound) {
        SDL_Gamepad *g = pl->bound;
        int lx = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX), ly = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);
        for (int b = 0; b < SB_COUNT; b++)
            if (pad_down(g, pl->pad[b])) p |= SB_BIT[b];
        /* the left stick always works as the d-pad too */
        if (ly < -16000) p |= SB_BIT[SB_UP];
        if (ly > 16000) p |= SB_BIT[SB_DOWN];
        if (lx < -16000) p |= SB_BIT[SB_LEFT];
        if (lx > 16000) p |= SB_BIT[SB_RIGHT];
    }
    return p;
}

void input_load_mappings(void)
{
    char dir[SBPC_PATH_MAX], path[SBPC_PATH_MAX];
    const char *dirs[2] = {NULL, paths_data_dir()};
    if (fs_exe_dir(dir)) dirs[0] = dir;
    for (int i = 0; i < 2; i++) {
        int n;
        if (!dirs[i] || !fs_join(path, dirs[i], "gamecontrollerdb.txt") || !fs_is_file(path)) continue;
        n = SDL_AddGamepadMappingsFromFile(path);
        if (n < 0) LOGW(SUB_INPUT, "can't read %s: %s", path, SDL_GetError());
        else LOGI(SUB_INPUT, "loaded %d gamepad mappings from %s", n, path);
    }
}
