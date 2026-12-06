/* platform/window.h and platform/sound.h for the game window: the overlay drawn over play.c's
   picture. */
#include "platform/sound.h"
#include "platform/window.h"

#include <SDL3/SDL.h>
#include <stdio.h>

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *layer_tex;
static int layer_w, layer_h;

void win_attach(void *sdl_window, void *sdl_renderer)
{
    if (layer_tex) SDL_DestroyTexture(layer_tex);
    layer_tex = NULL;
    layer_w = layer_h = 0;
    win = sdl_window;
    ren = sdl_renderer;
}

void win_present_frame(const win_frame *f)
{
    if (!ren) return;
    if (f->dim_a) {
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(ren, f->dim_r, f->dim_g, f->dim_b, f->dim_a);
        SDL_RenderFillRect(ren, NULL);
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
    }
    if (f->layer && f->lw > 0 && f->lh > 0) {
        bool fresh = false;
        if (!layer_tex || layer_w != f->lw || layer_h != f->lh) {
            if (layer_tex) SDL_DestroyTexture(layer_tex);
            /* the canvas holds RGBA bytes */
            layer_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, f->lw, f->lh);
            layer_w = f->lw;
            layer_h = f->lh;
            fresh = true;
            if (layer_tex) {
                SDL_SetTextureBlendMode(layer_tex, SDL_BLENDMODE_BLEND);   /* straight alpha */
                SDL_SetTextureScaleMode(layer_tex, SDL_SCALEMODE_NEAREST);
            }
        }
        if (layer_tex) {
            SDL_FRect dst = {(float)f->lx, (float)f->ly, (float)f->lw, (float)f->lh};
            if (fresh || f->layer_changed) SDL_UpdateTexture(layer_tex, NULL, f->layer, f->lw * 4);
            SDL_RenderTexture(ren, layer_tex, NULL, &dst);
        }
    } else if (layer_tex) {
        SDL_DestroyTexture(layer_tex);
        layer_tex = NULL;
        layer_w = layer_h = 0;
    }
}

bool win_fullscreen(void) { return win && (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0; }
void win_set_fullscreen(bool on) { if (win) SDL_SetWindowFullscreen(win, on); }
void win_set_vsync(bool on) { if (ren) SDL_SetRenderVSync(ren, on ? 1 : 0); }
void *win_sdl_window(void) { return win; }

void win_pixel_size(int *w, int *h)
{
    *w = *h = 0;
    if (ren) SDL_GetCurrentRenderOutputSize(ren, w, h);
}

bool win_open_folder(const char *path)
{
    char url[1200];
    snprintf(url, sizeof url, "file:///%s", path[0] == '/' ? path + 1 : path);
    return SDL_OpenURL(url);
}

void sound_set_volume(float v)
{
    (void)v;
}
