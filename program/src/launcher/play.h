/* Runs a game in an SDL window. `what` is a .cue path, a version id (usa/jpn/eur) looked up in
 * the saved games folder, or "built" (the game "sbpc --cli prepare" built last). Returns a process exit
 * code: 3 when "built" finds no built game. Only available when built with SDL3. */
#ifndef SBPC_LAUNCHER_PLAY_H
#define SBPC_LAUNCHER_PLAY_H

/* restart_argv and launcher_argv (NULL-terminated) are what the overlay's Restart and Back to Launcher
 * start; NULL hides the row (Back to Launcher: the game wasn't started from SBPC's launcher). */
int play_run(const char *what, const char *const *restart_argv, const char *const *launcher_argv);

#endif
