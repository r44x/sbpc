/* platform/window.h and platform/sound.h: the overlay drawn over play.c's picture in the game window,
   and the launcher's own window (win_open_canvas). */
#include "launcher/window_icon.h"
#include "platform/sound.h"
#include "platform/window.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *layer_tex, *tex;
static int layer_w, layer_h, tex_w, tex_h;
static bool own;               /* the launcher's window: opened, cleared and presented here */
static bool (*event_hook)(void *sdl_event);
static char capture_path[1024];
static bool capture_ok;

void win_attach(void *sdl_window, void *sdl_renderer)
{
    if (layer_tex) SDL_DestroyTexture(layer_tex);
    layer_tex = NULL;
    layer_w = layer_h = 0;
    win = sdl_window;
    ren = sdl_renderer;
}

bool win_open_canvas(const char *title, int w, int h, char *msg, size_t cap)
{
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        snprintf(msg, cap, "no window: %s", SDL_GetError());
        return false;
    }
    if (!SDL_CreateWindowAndRenderer(title, w, h, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY, &win, &ren)) {
        snprintf(msg, cap, "no window: %s", SDL_GetError());
        SDL_Quit();
        return false;
    }
    ui_set_window_icon(win);
    SDL_SetRenderVSync(ren, 1);
    own = true;
    return true;
}

void win_close(void)
{
    if (!own) return;
    if (tex) SDL_DestroyTexture(tex);
    if (layer_tex) SDL_DestroyTexture(layer_tex);
    if (ren) SDL_DestroyRenderer(ren);
    if (win) SDL_DestroyWindow(win);
    tex = layer_tex = NULL;
    tex_w = tex_h = layer_w = layer_h = 0;
    ren = NULL;
    win = NULL;
    own = false;
    event_hook = NULL;
    SDL_Quit();
}

void win_set_event_hook(bool (*hook)(void *sdl_event)) { event_hook = hook; }

bool win_pump(void)
{
    SDL_Event e;
    bool open = true;
    while (SDL_PollEvent(&e)) {
        /* the hook first: the launcher asks before it closes (a hook that keeps a close request) */
        if (event_hook && event_hook(&e)) continue;
        if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) open = false;
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.scancode == SDL_SCANCODE_F11) win_set_fullscreen(!win_fullscreen());
    }
    return open;
}

void win_present_frame(const win_frame *f)
{
    if (!ren) return;
    if (own) {   /* the launcher's window: the picture letterboxed on black */
        int ow, oh;
        SDL_GetCurrentRenderOutputSize(ren, &ow, &oh);
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        if (f->rgba && f->w > 0 && f->h > 0) {
            if (!tex || tex_w != f->w || tex_h != f->h) {
                if (tex) SDL_DestroyTexture(tex);
                tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, f->w, f->h);   /* RGBA bytes */
                tex_w = f->w;
                tex_h = f->h;
            }
            if (tex) {
                float s = (float)ow / (float)f->w < (float)oh / (float)f->h ? (float)ow / (float)f->w : (float)oh / (float)f->h;
                SDL_FRect dst;
                dst.w = (float)f->w * s;
                dst.h = (float)f->h * s;
                dst.x = ((float)ow - dst.w) / 2;
                dst.y = ((float)oh - dst.h) / 2;
                SDL_SetTextureScaleMode(tex, f->smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
                SDL_UpdateTexture(tex, NULL, f->rgba, f->w * 4);
                SDL_RenderTexture(ren, tex, NULL, &dst);
            }
        }
    }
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
    if (own) {
        if (capture_path[0]) {
            SDL_Surface *shot = SDL_RenderReadPixels(ren, NULL);
            capture_ok = shot && SDL_SaveBMP(shot, capture_path);
            SDL_DestroySurface(shot);
            capture_path[0] = 0;
        }
        SDL_RenderPresent(ren);
    }
}

void win_capture_next(const char *path)
{
    snprintf(capture_path, sizeof capture_path, "%s", path);
    capture_ok = false;
}

bool win_capture_ok(void) { return capture_ok; }

float win_display_scale(void)
{
    float s = win ? SDL_GetWindowDisplayScale(win) : 1.0f;
    return s > 0 ? s : 1.0f;
}

float win_pixel_density(void)
{
    float d = win ? SDL_GetWindowPixelDensity(win) : 1.0f;
    return d > 0 ? d : 1.0f;
}

void win_set_size(int w, int h, int min_w, int min_h)
{
    if (!win) return;
    SDL_SetWindowMinimumSize(win, min_w, min_h);
    if (!win_fullscreen()) {
        SDL_SetWindowSize(win, w, h);
        SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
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
