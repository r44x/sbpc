/* The Saturn pad's buttons, and moving settings saved by SBPC 0.3 and earlier to the PCUP Overlay's
 * keys. No SDL here, so it can be tested.
 *
 * Before 0.4 the keyboard layout was player 1's (key_<button>) and one gamepad layout served every
 * pad (pad_<button>, SDL's own names such as "rightshoulder" or "+lefttrigger"). The overlay keeps
 * bindings per player: p<N>_key_<button> and p<N>_pad_<button>, with its own pad names ("rb", "lt").
 * The old keyboard layout becomes player 1's, the old pad layout every player's, and the old keys go. */
#ifndef SBPC_LAUNCHER_SETTINGS_MIGRATE_H
#define SBPC_LAUNCHER_SETTINGS_MIGRATE_H

#include <stdbool.h>
#include <stddef.h>

#include "core/config.h"

/* Saturn buttons, in the overlay's order. */
enum { SB_UP, SB_DOWN, SB_LEFT, SB_RIGHT, SB_A, SB_B, SB_C, SB_X, SB_Y, SB_Z, SB_L, SB_R, SB_START, SB_COUNT };
extern const char *const SATURN_BUTTON_KEYS[SB_COUNT];   /* ini key suffixes and overlay row ids: "up", "a" ... */

/* The players whose pad layout the old settings are copied to (the game's most). */
#define SETTINGS_MIGRATE_PLAYERS 10

/* An old pad name ("a", "rightshoulder", "+lefttrigger", "-lefty") as the overlay's ("south", "rb",
   "lt", "stick_l_up"); NULL when the overlay has none for it. */
const char *settings_pad_name_from_sdl(const char *old);

/* Moves the old keys in c to the new ones. A layout that is exactly SBPC 0.1.0's defaults (that release
   saved every binding, rebound or not) counts as unset. True when c changed. */
bool settings_migrate(config *c);

#endif
