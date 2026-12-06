/* What the PCUP overlay host (overlay_host.c) needs from the window, for SBPC's game window.
   The template has a window module of its own; SBPC keeps play.c's: it draws the game's picture with
   its own scaling (Sharp bilinear, Integer, widescreen ...), then hands the window to these functions
   to put the overlay on top. play.c presents the frame. */
#ifndef SBPC_PLATFORM_WINDOW_H
#define SBPC_PLATFORM_WINDOW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* play.c's window and renderer (an SDL_Window *, an SDL_Renderer *); NULL, NULL lets go of them. */
void win_attach(void *sdl_window, void *sdl_renderer);

/* A frame in layers: SBPC has already drawn the game's picture, so rgba stays NULL here; then a dim
   over the whole window and a straight-alpha layer shown 1:1 at (lx, ly) in window pixels, uploaded
   only when layer_changed. Its texture is let go of once a frame comes without it. */
typedef struct {
    const uint8_t *rgba;    /* NULL in SBPC: the picture is already drawn */
    int w, h;
    bool smooth;
    uint8_t dim_r, dim_g, dim_b, dim_a;   /* dim_a 0: none */
    const uint8_t *layer;   /* NULL: none */
    int lx, ly, lw, lh;
    bool layer_changed;
} win_frame;
void win_present_frame(const win_frame *f);

bool win_fullscreen(void);
void win_set_fullscreen(bool on);
void win_set_vsync(bool on);
void win_pixel_size(int *w, int *h);
void *win_sdl_window(void);
bool win_open_folder(const char *path);

#endif
