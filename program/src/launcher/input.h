/* Host input for the game window: keyboard, mouse buttons and SDL gamepads -> Saturn pads, one set
 * of bindings and one device per player, as the overlay's Controls tab saves them in sbpc.ini
 * (players, p<N>_device, p<N>_key_<button>, p<N>_pad_<button>; docs/OVERLAY.md).
 *
 * Devices: "auto" (player 1 only: the keyboard and the first gamepad no other player has),
 * "keyboard", "none", or "pad:<SDL GUID>" for a gamepad. Two pads of the same model share a GUID, so
 * the second, third ... of them are "pad:<GUID>#2", "#3" in connection order. */
#ifndef SBPC_LAUNCHER_INPUT_H
#define SBPC_LAUNCHER_INPUT_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "launcher/settings_migrate.h"
#include "ui/overlay_def.h"

#define INPUT_MAX_PADS 16
#define INPUT_MAX_PLAYERS 10    /* the game's most, through two multitaps */
/* Binding codes. Keys: an SDL scancode, or INPUT_MOUSE + an SDL mouse button. Gamepads:
 * 0..SDL_GAMEPAD_BUTTON_COUNT-1 a button; PAD_AXIS_POS / PAD_AXIS_NEG + axis an axis pushed past half
 * way (triggers, sticks). -1: nothing bound. */
#define INPUT_MOUSE 0x10000
#define PAD_AXIS_POS 100
#define PAD_AXIS_NEG 200

typedef struct {
    int key[SB_COUNT];
    int pad[SB_COUNT];
    char device[96];
    SDL_Gamepad *bound;         /* the gamepad its device names, while connected */
    bool keyboard;              /* reads the keyboard and mouse ("auto", "keyboard") */
} input_player;

typedef struct {
    input_player p[INPUT_MAX_PLAYERS];
    int players;                /* from the settings, 1..max_players */
    int max_players;            /* the version's limit */
    SDL_Gamepad *pads[INPUT_MAX_PADS];   /* connected, in connection order */
    int npads;
} input_state;

/* A setting's current value (the overlay's, defaults included). */
typedef const char *(*input_get_fn)(void *user, const char *key);

void input_init(input_state *in, int max_players);
/* Reads the players, their devices and bindings, then matches devices to the gamepads. */
void input_load(input_state *in, input_get_fn get, void *user);
void input_close(input_state *in);

/* Gamepad hot-plug (then the devices are matched again). */
void input_pad_added(input_state *in, SDL_JoystickID id);
void input_pad_removed(input_state *in, SDL_JoystickID id);

/* A connected gamepad's device value ("pad:<GUID>", "pad:<GUID>#2" ...). */
void input_pad_value(const input_state *in, int pad, char *out, size_t cap);
/* The first connected gamepad no player has (-1: none), skipping those with skip[pad] set. */
int input_unclaimed_pad(const input_state *in, const bool *skip);
/* The overlay's Input device list for a player (0-based): Keyboard and controller (player 1),
 * Keyboard, each gamepad, None. */
int input_device_list(const input_state *in, int player, ov_choice *out, int cap);

/* Players to plug into the emulated ports: up to the last one with a device in use (at least 1). */
int input_active_players(const input_state *in);

/* Active-high Saturn bits (P_* layout, see play.c) for player p (0-based). */
uint16_t input_read(const input_state *in, int player);
/* Loads gamecontrollerdb.txt from the exe folder and the data folder, if present. */
void input_load_mappings(void);

#endif
