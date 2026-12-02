/* Battle Game additions: colour swaps for every character (L/R on the character select), and the extra characters
 * Ziria and Pretty Bomber, cut before release, rebuilt from the pre-release build on the player's own Flash
 * SegaSaturn disc, and Mecha, SBPC's own character (drawn from White Bomber's frames when the game runs). See
 * DESIGN.md, "Characters cut before release", "Mecha" and "Colour swaps". */
#ifndef SBPC_SATURN_EXTRAS_H
#define SBPC_SATURN_EXTRAS_H

#include <stdbool.h>
#include <stdint.h>

struct saturn;
struct sh2_state;

#define EXTRAS_FIRST 12   /* character numbers: 12 Ziria, 13 Pretty Bomber, 14 Mecha */
#define EXTRAS_COUNT 3

/* Sets up the Battle Game additions for this machine's version: colour swaps on the character select (L/R) and,
 * when dir is given, the extra characters from the imported assets there (base2.bin, battle1.bin from the Flash
 * SegaSaturn build). False (and nothing changes) if the version isn't mapped or the assets don't look right. */
bool extras_load(struct saturn *m, const char *dir, char *err, int errlen);
/* The extra characters on or off at any time (the overlay switch); takes effect on the next frame. On, Manto and
 * Yuna are unlocked (in memory only) and Mecha joins, with Ziria and Pretty Bomber when imported. Off by default
 * without a folder (the game window sets it from the player's settings). */
void extras_set_enabled(struct saturn *m, bool on);
bool extras_active(const struct saturn *m);     /* the extra characters are switched on */
bool extras_imported(const struct saturn *m);   /* Ziria and Pretty Bomber are imported */
/* Once per frame: keeps the game's code and data patched (or restored) to match the switch. */
void extras_frame(struct saturn *m);
/* Dispatcher hook: runs the replaced game functions. Returns 1 if it handled s->pc. */
int extras_override(struct sh2_state *s);
void extras_free(struct saturn *m);

#endif
