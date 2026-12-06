/* The window, for the PCUP overlay host (overlay_host.c) and the template's launcher (launcher_gui.c).
   Two ways to have one:
   - the game window is play.c's: it draws the game's picture with its own scaling (Sharp bilinear,
     Integer, widescreen ...), then hands the window to these functions (win_attach) to put the
     overlay on top, and presents the frame itself;
   - the launcher's is opened here (win_open_canvas): RGBA pictures through win_present_frame, which
     then also clears and presents. */
#ifndef SBPC_PLATFORM_WINDOW_H
#define SBPC_PLATFORM_WINDOW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* play.c's window and renderer (an SDL_Window *, an SDL_Renderer *); NULL, NULL lets go of them. */
void win_attach(void *sdl_window, void *sdl_renderer);

/* The launcher's window, with SDL's 2D renderer; win_close closes it. */
bool win_open_canvas(const char *title, int w, int h, char *msg, size_t cap);
void win_close(void);
/* Handles pending events (the hook sees each first); false once the user closed the window. F11
   switches full screen. */
bool win_pump(void);
/* Sees every event first (an SDL_Event *); returning true keeps it. */
void win_set_event_hook(bool (*hook)(void *sdl_event));
/* Saves the next frame shown (launcher window) to a BMP file; win_capture_ok() says whether it worked. */
void win_capture_next(const char *path);
bool win_capture_ok(void);
/* How much bigger than at 100% the display wants things drawn (1.5 at 150%), and the window's pixels
   per window unit (2 on a Retina display, 1 on Windows). */
float win_display_scale(void);
float win_pixel_density(void);
/* The window's size and its smallest, in window units; centred (kept as is in full screen). */
void win_set_size(int w, int h, int min_w, int min_h);

/* A frame in layers: the picture (the launcher's; in the game window SBPC has already drawn its
   picture, so rgba stays NULL), a dim over the whole window and a straight-alpha layer shown 1:1 at
   (lx, ly) in window pixels, uploaded only when layer_changed. Its texture is let go of once a frame
   comes without it. */
typedef struct {
    const uint8_t *rgba;    /* NULL in the game window: the picture is already drawn */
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
