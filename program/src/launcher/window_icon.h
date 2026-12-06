/* The program icon on a window (ui_font.c), for code that doesn't use the launcher's drawing: its
 * ui_rgb would clash with the overlay's canvas (ui/ui_canvas.h). */
#ifndef SBPC_LAUNCHER_WINDOW_ICON_H
#define SBPC_LAUNCHER_WINDOW_ICON_H

#include <SDL3/SDL.h>

void ui_set_window_icon(SDL_Window *win);

#endif
