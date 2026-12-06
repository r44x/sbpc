/* The program icon on a window (res/icon.png, made into icon_rgba.h by scripts/icon_to_c.py). */
#include "launcher/window_icon.h"

#include "icon_rgba.h"

void ui_set_window_icon(SDL_Window *win)
{
    SDL_Surface *s = SDL_CreateSurfaceFrom(SBPC_ICON_SIZE, SBPC_ICON_SIZE, SDL_PIXELFORMAT_RGBA32,
                                           (void *)sbpc_icon_rgba, SBPC_ICON_SIZE * 4);
    if (!s)
        return;
    SDL_SetWindowIcon(win, s);
    SDL_DestroySurface(s);
}
