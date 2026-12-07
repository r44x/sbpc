/* --play: boots the game and shows it in a window. Each player has a device and bindings (input.c);
 * a gamepad that no player has joins as the next player, up to the game's limit (10) through two
 * multitaps (smpc_layout). F1 or L3+R3 opens the PCUP overlay (platform/overlay_host.c, overlay.json):
 * video, audio, controls, the extra characters, recompilation and quitting. */
#include "launcher/play.h"
#include "core/config.h"
#include "core/log.h"
#include "core/paths.h"
#include "disc/disc.h"
#include "disc/identify.h"
#include "disc/iso9660.h"
#include "launcher/launcher.h"
#include "launcher/input.h"
#include "launcher/scan.h"
#include "launcher/settings_migrate.h"
#include "launcher/window_icon.h"
#include "platform/overlay_host.h"
#include "platform/window.h"
#include "saturn/saturn_extras.h"
#include "saturn/saturn.h"
#include "core/png.h"
#include "core/fs.h"
#include "saturn/saturn_rec.h"
#include "codegen/codegen.h"
#include "sh2/sbpc_rt.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* overlay.json, embedded by the build */
extern const char sbpc_overlay_json[];
extern const size_t sbpc_overlay_json_len;

enum { SCALE_SHARP, SCALE_SMOOTH, SCALE_INTEGER, SCALE_STRETCH, SCALE_SHARP_BILINEAR, SCALE_COUNT };

/* What the overlay's hooks reach: the window, the machine, the players. */
typedef struct {
    saturn *m;
    const disc_identity *id;
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_AudioStream *audio;
    input_state in;
    int scale;                      /* SCALE_* */
    int ports;                      /* PORTS_* */
    bool input_changed;             /* a player, device or binding changed in the overlay */
    bool start;                     /* applying the saved settings at start-up */
    /* gamepads left without a player after the player changed the devices: they don't join again
       until they are plugged in again */
    SDL_JoystickID declined[INPUT_MAX_PADS];
    int ndeclined;
    /* the Recompilation tab's figures */
    double native_share;
    uint64_t frame_ns;
    uint32_t hot_addr[3], hot_count[3];
    int hot_n;
} play_ctx;

static int clamp_int(const char *v, int lo, int hi)
{
    int n = atoi(v);
    return n < lo ? lo : n > hi ? hi : n;
}

static const char *setting(void *user, const char *key)
{
    (void)user;
    return overlay_value(ovh_overlay(), key);
}

/* ---- the overlay's hooks ------------------------------------------------------------------- */

static void ctx_apply(void *user, const char *key, const char *value)
{
    play_ctx *c = user;
    saturn *m = c->m;
    if (strcmp(key, "video_fullscreen") == 0) {
        SDL_SetWindowFullscreen(c->win, strcmp(value, "1") == 0);
    } else if (strcmp(key, "video_vsync") == 0) {
        SDL_SetRenderVSync(c->ren, strcmp(value, "0") != 0 ? 1 : 0);
    } else if (strcmp(key, "video_scale") == 0) {
        c->scale = clamp_int(value, 0, SCALE_COUNT - 1);
    } else if (strcmp(key, "video_widescreen") == 0) {
        m->wide_extra = strcmp(value, "1") == 0 ? 53 : 0;   /* 320 + 2 * 53 = 426 wide: 16:9 */
    } else if (strcmp(key, "video_framerate") == 0) {
        /* 60 Hz: a European disc runs as in an NTSC Saturn. Its port wasn't adjusted for 50 Hz (the battle
           clock counts a second every 60 frames), so this is also the game's intended speed. */
        bool hz60 = strcmp(value, "0") != 0;
        if (m->force_60hz != hz60) saturn_set_60hz(m, hz60);
    } else if (strcmp(key, "audio_master") == 0) {
        if (c->audio) SDL_SetAudioStreamGain(c->audio, (float)clamp_int(value, 0, 100) / 100.0f);
    } else if (strcmp(key, "audio_music") == 0) {
        m->scsp.gain_music = clamp_int(value, 0, 100) * 256 / 100;
    } else if (strcmp(key, "audio_sfx") == 0) {
        m->scsp.gain_sfx = clamp_int(value, 0, 100) * 256 / 100;
    } else if (strcmp(key, "input_ports") == 0) {
        c->ports = clamp_int(value, 0, PORTS_COUNT - 1);
    } else if (strcmp(key, "game_extras") == 0) {
        extras_set_enabled(m, strcmp(value, "1") == 0);
    } else if (!c->start && (strcmp(key, "players") == 0 || (key[0] == 'p' && key[1] >= '0' && key[1] <= '9'))) {
        c->input_changed = true;
    }
}

static int ctx_list(void *user, const char *source, int player, ov_choice *out, int cap)
{
    play_ctx *c = user;
    if (strcmp(source, "input_devices") == 0) return input_device_list(&c->in, player, out, cap);
    return -1;
}

static bool ctx_text(void *user, const char *source, char *out, size_t cap)
{
    play_ctx *c = user;
    saturn *m = c->m;
    if (strcmp(source, "framerate_note") == 0) {
        snprintf(out, cap, "%s", c->id->version->pal ? "" : "This disc runs at 60 Hz");
        return true;
    }
    if (strcmp(source, "sbpc_debug") == 0) {
        /* what was built: the modules, the generator and module interface, the disc they came from */
        char names[160] = "";
        size_t n;
        for (int i = 0; i < m->dispatch.module_count; i++)
            snprintf(names + strlen(names), sizeof names - strlen(names), "%s%s", i ? ", " : "",
                     m->dispatch.modules[i]->name);
        snprintf(out, cap,
                 "%s %s\nRecompiled entry points: %d\nRecompiled share (last s): %.1f%%\nFrame time: %.2f ms, frame %llu\n"
                 "Modules: %s\nBuild: codegen %d, ABI %d, disc %.8s\n",
                 c->id->version->name, c->id->version->version, m->dispatch.count, c->native_share,
                 (double)c->frame_ns / 1e6, (unsigned long long)m->frame,
                 m->dispatch.module_count ? names : "none (interpreter)", SBPC_CODEGEN_VERSION, SBPC_MODULE_ABI,
                 m->dispatch.module_count ? m->dispatch.modules[0]->source_hash : c->id->data_sha1);
        n = strlen(out);
        /* the busiest 256-byte blocks the interpreter ran: candidates for versions.c hints */
        if (c->hot_n == 0) {
            snprintf(out + n, cap - n, "Interpreted (last s): nothing");
        } else {
            snprintf(out + n, cap - n, "Interpreted (last s), busiest:");
            for (int i = 0; i < c->hot_n; i++) {
                n = strlen(out);
                snprintf(out + n, cap - n, "%s%08X (%u)", i ? ", " : " ", (unsigned)c->hot_addr[i], (unsigned)c->hot_count[i]);
            }
        }
        return true;
    }
    return false;
}

static int ctx_has_action(void *user, const char *action)
{
    (void)user;
    if (strcmp(action, "reset_recompilation") == 0) return 1;
    /* no Saves tab: the game manages its saves itself, on the Game Over screen */
    if (strcmp(action, "open_saves") == 0 || strcmp(action, "export_saves") == 0 || strcmp(action, "import_saves") == 0)
        return 0;
    return -1;
}

static bool ctx_action(void *user, const char *action, int player)
{
    play_ctx *c = user;
    (void)player;
    if (strcmp(action, "reset_recompilation") == 0) {
        if (!launcher_reset_build(c->id)) LOGW(SUB_LAUNCHER, "could not reset the recompilation");
        return true;
    }
    return false;
}

static int ctx_row_state(void *user, const char *row_id)
{
    play_ctx *c = user;
    if (strcmp(row_id, "framerate") == 0) return c->id->version->pal ? OVRS_NORMAL : OVRS_DISABLED;
    if (strcmp(row_id, "extras") == 0) return c->m->extras ? OVRS_NORMAL : OVRS_HIDDEN;   /* this version has them */
    return OVRS_NORMAL;
}

/* ---- players ------------------------------------------------------------------------------- */

static bool declined(const play_ctx *c, SDL_JoystickID id)
{
    for (int i = 0; i < c->ndeclined; i++)
        if (c->declined[i] == id) return true;
    return false;
}

static void forget_declined(play_ctx *c, SDL_JoystickID id)
{
    for (int i = 0; i < c->ndeclined; i++)
        if (c->declined[i] == id) c->declined[i--] = c->declined[--c->ndeclined];
}

/* A gamepad no player has joins: in place of a player whose device is None, or as a new player, as
   long as the game has room. Saved like a choice made in the overlay. */
static void join_new_pads(play_ctx *c)
{
    input_state *in = &c->in;
    config *cfg = ovh_settings();
    for (;;) {
        bool skip[INPUT_MAX_PADS] = {false};
        char key[32], value[96];
        int pad, slot = -1;
        for (int i = 0; i < in->npads; i++) skip[i] = declined(c, SDL_GetGamepadID(in->pads[i]));
        if ((pad = input_unclaimed_pad(in, skip)) < 0) return;
        for (int p = 1; p < in->players && slot < 0; p++)
            if (strcmp(in->p[p].device, "none") == 0) slot = p;
        if (slot < 0) {
            if (in->players >= in->max_players) return;
            slot = in->players;
            snprintf(value, sizeof value, "%d", in->players + 1);
            config_set(cfg, "players", value);
        }
        input_pad_value(in, pad, value, sizeof value);
        snprintf(key, sizeof key, "p%d_device", slot + 1);
        config_set(cfg, key, value);
        overlay_sync_players(ovh_overlay());
        ovh_overlay()->save = true;
        input_load(in, setting, NULL);
        LOGI(SUB_INPUT, "%s plays player %d", SDL_GetGamepadName(in->pads[pad]), slot + 1);
    }
}

/* The players changed in the overlay: pads now left without a player stay out until replugged. */
static void reload_input(play_ctx *c)
{
    input_state *in = &c->in;
    input_load(in, setting, NULL);
    c->ndeclined = 0;
    for (int i = 0; i < in->npads && c->ndeclined < INPUT_MAX_PADS; i++) {
        bool used = false;
        for (int p = 0; p < in->players && !used; p++) used = in->p[p].bound == in->pads[i];
        if (!used) c->declined[c->ndeclined++] = SDL_GetGamepadID(in->pads[i]);
    }
}

/* ---- the game window ----------------------------------------------------------------------- */

static bool find_cue(const char *what, char *out, size_t cap)
{
    size_t n = strlen(what);
    config cfg;
    scan_result r;
    const char *dir;
    bool found = false;
    if (n > 4 && disc_is_image_name(what)) {   /* a .cue or .chd path (else a version id) */
        snprintf(out, cap, "%s", what);
        return true;
    }
    for (int i = 0; i < GAME_VERSION_COUNT; i++) {   /* the game's own copy, made by its recompilation, first */
        disc_identity built;
        memset(&built, 0, sizeof built);
        built.version = &GAME_VERSIONS[i];
        if (strcmp(GAME_VERSIONS[i].id, what) == 0 && launcher_installed_image(&built, out, cap)) return true;
    }
    config_init(&cfg);
    config_load(&cfg, launcher_config_path());
    dir = config_get(&cfg, "games_dir", paths_games_dir());   /* default: SBPC/games */
    if (!dir) {
        fprintf(stderr, "no games folder set: run 'sbpc --cli set-games-folder <folder>' or use the launcher\n");
        config_free(&cfg);
        return false;
    }
    if (scan_folder(dir, &r, NULL, NULL)) {
        for (int i = 0; i < r.count && !found; i++) {
            const scan_entry *e = &r.items[i];
            if (e->id.status == ID_SUPPORTED && e->id.version && strcmp(e->id.version->id, what) == 0) {
                snprintf(out, cap, "%s", e->cue_path);
                found = true;
            }
        }
        scan_free(&r);
        if (!found)
            fprintf(stderr, "no supported '%s' disc found in %s\n", what, dir);
    }
    config_free(&cfg);
    return found;
}

/* Settings saved by SBPC 0.3 and earlier: moved to the overlay's keys once. */
static void migrate_settings(void)
{
    config c;
    config_init(&c);
    if (config_load(&c, launcher_config_path()) && settings_migrate(&c)) {
        if (config_save(&c, launcher_config_path()))
            LOGI(SUB_CORE, "settings moved to the per-player controls of SBPC %s", SBPC_VERSION_STRING);
        else
            LOGW(SUB_CORE, "could not save settings to %s", launcher_config_path());
    }
    config_free(&c);
}

/* Draws the game's picture, sized by the Scaling setting. */
static void draw_picture(play_ctx *c, SDL_Texture *tex, SDL_Texture **pre, int *pre_w, int *pre_h, int w, int h)
{
    SDL_Renderer *ren = c->ren;
    /* the picture's shape: a 320/352-wide frame fills a 4:3 TV; widescreen frames are wider */
    float aspect = 4.0f / 3.0f * (float)w / (float)(w - 2 * c->m->render_extra);
    int ow, oh;
    SDL_FRect dst;
    SDL_SetTextureScaleMode(tex, c->scale == SCALE_SMOOTH ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    SDL_GetCurrentRenderOutputSize(ren, &ow, &oh);
    if (c->scale == SCALE_STRETCH) {
        dst = (SDL_FRect){0, 0, (float)ow, (float)oh};
    } else {
        dst.w = (float)ow;
        dst.h = (float)ow / aspect;
        if (dst.h > (float)oh) { dst.h = (float)oh; dst.w = (float)oh * aspect; }
        if (c->scale == SCALE_INTEGER) {   /* whole multiples of the Saturn's line count */
            int k = (int)dst.h / h;
            if (k >= 1) { dst.h = (float)(k * h); dst.w = dst.h * aspect; }
        }
        dst.x = ((float)ow - dst.w) / 2;
        dst.y = ((float)oh - dst.h) / 2;
    }
    if (c->scale == SCALE_SHARP_BILINEAR) {
        /* GPU "sharp bilinear": scale up by whole numbers with hard pixels, then smooth only the last
           fractional step, so pixels stay crisp and even */
        int kx = (int)(dst.w / (float)w), ky = (int)(dst.h / (float)h);
        if (kx < 1) kx = 1;
        if (ky < 1) ky = 1;
        if (!*pre || *pre_w != w * kx || *pre_h != h * ky) {
            if (*pre) SDL_DestroyTexture(*pre);
            *pre = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w * kx, h * ky);
            if (*pre) SDL_SetTextureScaleMode(*pre, SDL_SCALEMODE_LINEAR);
            *pre_w = w * kx;
            *pre_h = h * ky;
        }
        if (*pre && SDL_SetRenderTarget(ren, *pre)) {
            SDL_RenderTexture(ren, tex, NULL, NULL);
            SDL_SetRenderTarget(ren, NULL);
            SDL_RenderTexture(ren, *pre, NULL, &dst);
            return;
        }
    }
    SDL_RenderTexture(ren, tex, NULL, &dst);
}

/* Developer: SBPC_PLAY_SHOT=<frame> opens the overlay there on the tab SBPC_PLAY_SHOT_PAGE (video, audio,
 * controls, game, recompilation, system; "none": the game's picture alone), saves the window to
 * <logs>/play_shot.png and quits. SBPC_PLAY_SHOT_SIZE=WxH sets the window's size first. */
static void save_shot(SDL_Renderer *ren)
{
    SDL_Surface *sf = SDL_RenderReadPixels(ren, NULL);
    SDL_Surface *cv = sf ? SDL_ConvertSurface(sf, SDL_PIXELFORMAT_ARGB8888) : NULL;
    char path[SBPC_PATH_MAX];
    if (cv && fs_join(path, paths_log_dir(), "play_shot.png")) {
        uint32_t *buf = malloc((size_t)cv->w * (size_t)cv->h * 4);
        if (buf) {
            for (int y = 0; y < cv->h; y++)
                memcpy(buf + (size_t)y * (size_t)cv->w, (uint8_t *)cv->pixels + (size_t)y * (size_t)cv->pitch, (size_t)cv->w * 4);
            LOGI(SUB_CORE, "play shot %s: %s", path, png_write(path, buf, cv->w, cv->h) ? "saved" : "failed");
            free(buf);
        }
    }
    SDL_DestroySurface(cv);
    SDL_DestroySurface(sf);
}

static int shot_tab(const char *page)
{
    for (int t = 0; t < OV_TABS; t++)
        if (strcmp(page, ov_tab_ids[t]) == 0) return t;
    return OV_TAB_VIDEO;
}

int play_run(const char *what, const char *const *restart_argv, const char *const *launcher_argv)
{
    char cue[SBPC_PATH_MAX], err[256];
    disc d;
    iso_fs fs;
    disc_identity id;
    saturn *m;
    play_ctx ctx;
    SDL_Texture *tex = NULL, *pre = NULL;   /* pre: integer-scaled copy for "Sharp bilinear" */
    int pre_w = 0, pre_h = 0;
    int slot[SMPC_SLOTS], layout_players = -1, layout_mode = -1;
    static uint32_t pix[704 * 512];
    int tw = 0, th = 0, track, rc = 1;
    bool running = true, was_open = false;
    uint64_t stat_at = 0, stat_native = 0, stat_interp = 0;
    long shot_at = getenv("SBPC_PLAY_SHOT") ? atol(getenv("SBPC_PLAY_SHOT")) : -1;
    const char *shot_page = getenv("SBPC_PLAY_SHOT_PAGE");
    bool shot_bare = shot_page && strcmp(shot_page, "none") == 0;

    if (strcmp(what, "built") == 0) {   /* RecompLauncher's Play: the game its setup step built */
        if (!launcher_prepared_image(cue, sizeof cue)) {
            fprintf(stderr, "no prepared game: run 'sbpc --cli prepare <image>' first\n");
            return 3;
        }
    } else if (!find_cue(what, cue, sizeof cue)) {
        return 1;
    }
    identify_disc(cue, &id, NULL, NULL);
    if (id.status != ID_SUPPORTED) {
        fprintf(stderr, "%s\n", id.reason[0] ? id.reason : "unsupported disc");
        return 1;
    }
    if (launcher_rebuild_requested(&id)) {   /* the overlay's Reset recompilation, last time */
        char msg[SBPC_PATH_MAX + 128];
        fprintf(stderr, "recompiling %s (Reset recompilation)...\n", id.version->name);
        LOGI(SUB_LAUNCHER, "recompiling %s, as Reset recompilation asked", id.version->name);
        if (!launcher_build(cue, false, msg, sizeof msg))
            LOGW(SUB_LAUNCHER, "recompiling failed: %s", msg);
    }
    if (!disc_open(&d, cue, err, sizeof err)) { fprintf(stderr, "%s\n", err); return 1; }
    track = disc_first_data_track(&d);
    if (track < 0 || !iso_open(&fs, &d, track, err, sizeof err)) {
        fprintf(stderr, "%s\n", track < 0 ? "no data track" : err);
        disc_close(&d);
        return 1;
    }
    m = saturn_create();
    if (!m) { fprintf(stderr, "out of memory\n"); return 1; }
    m->version = id.version;
    memset(&ctx, 0, sizeof ctx);
    ctx.m = m;
    ctx.id = &id;
    {   /* Normal Game saves its progress to backup memory at Game Over (three slots; slot 1 is BOMBERSS_01, 12 bytes):
           keep it in {data}/saves/<version folder>/backup.bin, written once the game first saves. */
        char bup[SBPC_PATH_MAX], dir[SBPC_PATH_MAX];
        if (fs_join(dir, paths_data_dir(), "saves") && fs_join(bup, dir, id.version->folder) &&
            fs_join(dir, bup, "backup.bin") && !saturn_backup_attach(m, dir, err, sizeof err))
            LOGW(SUB_LAUNCHER, "%s; saves stay in memory this time", err);
    }
    if (!saturn_boot(m, &fs, err, sizeof err)) {
        fprintf(stderr, "%s\n", err);
        goto done;
    }
    if (!launcher_load_modules(m, &id))
        LOGW(SUB_CORE, "no recompiled code loaded: the game runs on the interpreter");
    launcher_attach_extras(m);   /* colour swaps; the extra characters (the Game tab's switch), Ziria and Pretty Bomber when imported */
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO)) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        goto done;
    }
    if (!SDL_CreateWindowAndRenderer(id.version->name, 960, 720, SDL_WINDOW_RESIZABLE, &ctx.win, &ctx.ren)) {
        fprintf(stderr, "window failed: %s\n", SDL_GetError());
        goto quit;
    }
    ui_set_window_icon(ctx.win);
    SDL_SetRenderVSync(ctx.ren, 1);
    win_attach(ctx.win, ctx.ren);
    {   /* the SCSP mixes 44.1 kHz stereo into a ring buffer; we feed it to the audio device every frame */
        SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, 44100};
        ctx.audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (ctx.audio) SDL_ResumeAudioStreamDevice(ctx.audio);
        else LOGW(SUB_CORE, "no audio: %s", SDL_GetError());
        m->scsp.out_r = m->scsp.out_w;
    }
    migrate_settings();
    {
        ovh_config oc;
        static const char *const keys[] = {"video_fullscreen", "video_vsync", "video_scale", "video_widescreen",
                                           "video_framerate", "audio_master", "audio_music", "audio_sfx",
                                           "input_ports", "game_extras"};
        memset(&oc, 0, sizeof oc);
        oc.json = sbpc_overlay_json;
        oc.json_len = sbpc_overlay_json_len;
        oc.ini_path = launcher_config_path();
        oc.save_dir = "";   /* no Saves tab (see ctx_has_action) */
        oc.restart_argv = restart_argv;
        oc.launcher_argv = launcher_argv;
        oc.project.user = &ctx;
        oc.project.apply = ctx_apply;
        oc.project.list = ctx_list;
        oc.project.text = ctx_text;
        oc.project.has_action = ctx_has_action;
        oc.project.action = ctx_action;
        oc.project.row_state = ctx_row_state;
        if (!ovh_init(&oc, err, sizeof err)) {
            fprintf(stderr, "overlay.json: %s\n", err);   /* the build checks it, so this can't happen */
            goto quit;
        }
        ctx.start = true;
        for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) ctx_apply(&ctx, keys[i], setting(NULL, keys[i]));
        ctx.start = false;
        {   /* started from RecompLauncher's Big Picture mode (a controller on the couch): full screen, not saved */
            const char *mode = getenv("RECOMPLAUNCHER_MODE");
            if (mode && strcmp(mode, "bigpicture") == 0) SDL_SetWindowFullscreen(ctx.win, true);
        }
        if (strcmp(setting(NULL, "video_widescreen"), "1") == 0 && !(SDL_GetWindowFlags(ctx.win) & SDL_WINDOW_FULLSCREEN))
            SDL_SetWindowSize(ctx.win, 1280, 720);   /* a 16:9 window for a 16:9 picture */
        if (getenv("SBPC_PLAY_SHOT_SIZE")) {
            int sw, sh;
            if (sscanf(getenv("SBPC_PLAY_SHOT_SIZE"), "%dx%d", &sw, &sh) == 2) SDL_SetWindowSize(ctx.win, sw, sh);
        }
    }
    input_load_mappings();
    input_init(&ctx.in, id.version->max_players);
    input_load(&ctx.in, setting, NULL);
    {   /* gamepads already plugged in, in SDL's order */
        int n = 0;
        SDL_JoystickID *ids = SDL_GetGamepads(&n);
        for (int i = 0; ids && i < n; i++) input_pad_added(&ctx.in, ids[i]);
        SDL_free(ids);
    }
    LOGI(SUB_CORE, "playing %s", id.version->name);

    input_rec rec = {0};
    {   /* the session's pad input, frame by frame, for replaying a problem headless (SBPC_REPLAY) */
        char path[SBPC_PATH_MAX], old[SBPC_PATH_MAX];
        if (fs_join(path, paths_log_dir(), "input.rec") && fs_join(old, paths_log_dir(), "input.rec.1")) {
            if (fs_is_file(path))
                fs_rename(path, old);
            if (!rec_create(&rec, path, m->rtc_start))
                LOGW(SUB_CORE, "can't record input to %s", path);
        }
    }
    uint64_t next = SDL_GetTicksNS();
    /* An unseen window (another virtual desktop, minimised, covered) gets no frames from the compositor,
     * so a vsync'd present blocks for long stretches and the game slows down with it. While unseen, or
     * while presents take several frames, the game keeps its own 60/50 Hz timer and draws only now and
     * then (a present is how the compositor can tell us we're visible again). */
    bool unseen = false;
    uint64_t slow_until = 0, last_present = 0;
    while (running) {
        SDL_Event ev;
        bool open;
        while (SDL_PollEvent(&ev)) {
            /* F11 switches full screen, overlay open or not (saved like the Window mode row) */
            if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat && ev.key.scancode == SDL_SCANCODE_F11 &&
                !overlay_capturing(ovh_overlay())) {
                bool full = !(SDL_GetWindowFlags(ctx.win) & SDL_WINDOW_FULLSCREEN);
                config_set(ovh_settings(), "video_fullscreen", full ? "1" : "0");
                ovh_overlay()->save = true;
                ovh_overlay()->dirty = true;
                ctx_apply(&ctx, "video_fullscreen", full ? "1" : "0");
                continue;
            }
            if (ev.type == SDL_EVENT_GAMEPAD_ADDED) {         /* before the overlay, so its lists see it */
                forget_declined(&ctx, ev.gdevice.which);
                input_pad_added(&ctx.in, ev.gdevice.which);
            } else if (ev.type == SDL_EVENT_GAMEPAD_REMOVED) {
                forget_declined(&ctx, ev.gdevice.which);
                input_pad_removed(&ctx.in, ev.gdevice.which);
            }
            /* Esc alone never opens the overlay: Steam Input maps controller B to Esc */
            ovh_event(&ev);
            if (ev.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (ev.type == SDL_EVENT_WINDOW_HIDDEN || ev.type == SDL_EVENT_WINDOW_MINIMIZED ||
                       ev.type == SDL_EVENT_WINDOW_OCCLUDED) {
                unseen = true;
            } else if (ev.type == SDL_EVENT_WINDOW_SHOWN || ev.type == SDL_EVENT_WINDOW_RESTORED ||
                       ev.type == SDL_EVENT_WINDOW_EXPOSED) {
                unseen = false;
                slow_until = 0;
            }
        }
        ovh_tick();
        if (ovh_request() == OVH_QUIT) running = false;
        if (!running) break;
        if (ctx.input_changed) {
            ctx.input_changed = false;
            reload_input(&ctx);
        }
        open = ovh_is_open();
        if (!open) join_new_pads(&ctx);
        if (input_active_players(&ctx.in) != layout_players || ctx.ports != layout_mode) {
            /* plug the right number of pads (and multitaps) into the emulated ports */
            int placed;
            layout_players = input_active_players(&ctx.in);
            layout_mode = ctx.ports;
            placed = smpc_layout(m, layout_players, layout_mode, slot);
            for (int i = 0; i < SMPC_SLOTS; i++) m->smpc.pad[i] = 0xFFFF;
            LOGI(SUB_INPUT, "%d player(s), ports: %s%s", placed, smpc_layout_name(layout_mode),
                 placed < layout_players ? " (not enough ports for everyone)" : "");
        }
        if (open != was_open && ctx.audio) {   /* the game is paused while the overlay is open */
            if (open) SDL_PauseAudioStreamDevice(ctx.audio);
            else { SDL_ClearAudioStream(ctx.audio); SDL_ResumeAudioStreamDevice(ctx.audio); }
        }
        was_open = open;
        if (shot_at >= 0 && !shot_bare && !open && (long)m->frame >= shot_at) {
            ovh_open();
            overlay_goto(ovh_overlay(), shot_page ? shot_tab(shot_page) : OV_TAB_VIDEO, 0, NULL);
            open = true;
        }
        if (!open) {
            uint64_t t0 = SDL_GetTicksNS();
            for (int pl = 0; pl < layout_players && pl < SMPC_SLOTS; pl++)
                if (slot[pl] >= 0)   /* active low; the three low bits read 1 */
                    m->smpc.pad[slot[pl]] = (uint16_t)~input_read(&ctx.in, pl) | 0x0007;
            if (rec.f) {
                rec_frame fr;
                fr.players = (uint8_t)layout_players;
                fr.ports = (uint8_t)layout_mode;
                memcpy(fr.pad, m->smpc.pad, sizeof fr.pad);
                rec_write(&rec, &fr);
            }
            saturn_run_frame(m);
            ctx.frame_ns = (ctx.frame_ns * 15 + (SDL_GetTicksNS() - t0)) / 16;
            if (SDL_GetTicks() - stat_at >= 1000) {   /* share of guest work done in recompiled code */
                uint64_t nat = m->dispatch.native_calls - stat_native, itp = m->dispatch.interp_steps - stat_interp;
                /* a native entry runs a whole function: weigh it as ~20 instructions for this rough figure */
                ctx.native_share = nat + itp ? 100.0 * (double)(nat * 20) / (double)(nat * 20 + itp) : 0;
                stat_native = m->dispatch.native_calls;
                stat_interp = m->dispatch.interp_steps;
                ctx.hot_n = rt_hot_top(&m->dispatch, ctx.hot_addr, ctx.hot_count, 3);
                rt_hot_reset(&m->dispatch);
                stat_at = SDL_GetTicks();
            }
        }
        if (ctx.audio && !open) {
            scsp_state *sp = &m->scsp;
            /* keep about 100 ms queued at most: drop audio rather than fall behind */
            if (SDL_GetAudioStreamQueued(ctx.audio) > 44100 * 4 / 10) sp->out_r = sp->out_w;
            while (sp->out_r != sp->out_w) {
                uint32_t at = sp->out_r % SCSP_OUT_FRAMES;
                uint32_t n = sp->out_w - sp->out_r;
                if (n > SCSP_OUT_FRAMES - at) n = SCSP_OUT_FRAMES - at;
                SDL_PutAudioStreamData(ctx.audio, &sp->out[at * 2], (int)(n * 4));
                sp->out_r += n;
            }
        } else {
            m->scsp.out_r = m->scsp.out_w;
        }
        uint64_t now_ns = SDL_GetTicksNS();
        if ((!unseen && now_ns >= slow_until) || now_ns - last_present >= 250000000ull) {
            int w, h;
            saturn_render(m, pix, &w, &h);
            if (!tex || w != tw || h != th) {
                if (tex) SDL_DestroyTexture(tex);
                tex = SDL_CreateTexture(ctx.ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
                if (!tex) { fprintf(stderr, "texture failed: %s\n", SDL_GetError()); break; }
                tw = w; th = h;
            }
            SDL_UpdateTexture(tex, NULL, pix, w * 4);
            draw_picture(&ctx, tex, &pre, &pre_w, &pre_h, w, h);
            ovh_present(NULL, 0, 0, false);   /* the overlay over the picture, while open */
            if (shot_at >= 0 && (open || (shot_bare && (long)m->frame >= shot_at))) {
                save_shot(ctx.ren);
                running = false;
            }
            now_ns = SDL_GetTicksNS();
            SDL_RenderPresent(ctx.ren);
            last_present = SDL_GetTicksNS();
            if (last_present - now_ns > 50000000ull)   /* blocked for 3+ frames: the compositor is holding us */
                slow_until = last_present + 500000000ull;
        }
        /* pace to 60 Hz when vsync isn't doing it */
        next += m->pal ? 20000000ull : 16666667ull;   /* 50 Hz on PAL */
        {
            uint64_t now = SDL_GetTicksNS();
            if (next > now) SDL_DelayNS(next - now);
            else next = now;
        }
    }
    rc = 0;
    rec_close(&rec);
    ovh_shutdown();
    win_attach(NULL, NULL);
    if (pre) SDL_DestroyTexture(pre);
    if (tex) SDL_DestroyTexture(tex);
    input_close(&ctx.in);
    if (ctx.audio) SDL_DestroyAudioStream(ctx.audio);
    SDL_DestroyRenderer(ctx.ren);
    SDL_DestroyWindow(ctx.win);
quit:
    SDL_Quit();
done:
    saturn_destroy(m);
    iso_close(&fs);
    disc_close(&d);
    return rc;
}
