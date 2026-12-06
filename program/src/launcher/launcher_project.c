/* SBPC's launcher provider (launcher_provider.h, the template's docs/LAUNCHER.md).
     scan     every Saturn Bomberman version (disc/versions.c): its disc in the games folder or the
              game's own copy made by its recompilation (launcher/scan.c identifies each disc by its
              data track's hash), Ready once built by this SBPC, else Not recompiled; Not found for a
              version with neither. The product code is the disc header's (MK-81070, T-14302G).
              The Flash SegaSaturn demo disc (EXTRAS_DISCS) is an add-on cartridge after them, "extras":
              Not imported while it is in the games folder and its characters aren't imported, Imported
              once they are (with or without the disc).
     prepare  "extras": import Ziria and Pretty Bomber from that disc. A version: recompile it
              (launcher_build), importing them first when the disc is there and they aren't yet.
     play     the game window (play_run)
     picture  the Battle Game menu's bomb pattern the build saves (launcher_bg.bmp), repeated to 4:3 */
#include "launcher/launcher_provider.h"

#include "core/config.h"
#include "core/fs.h"
#include "core/log.h"
#include "launcher/launcher.h"
#include "launcher/play.h"
#include "launcher/scan.h"
#include "ui/ui_image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What the last scan found that a version's entry doesn't hold: its disc, and the extras disc. Read
   by prepare, in the child process that scanned. */
static struct {
    char cue[8][SBPC_PATH_MAX];   /* by GAME_VERSIONS index */
    char extras[SBPC_PATH_MAX];
} found;

#define EXTRAS_ID "extras"   /* the add-on cartridge's id: no version has it */

static const char *region_of(const game_version *v)
{
    return v->pal ? "Europe" : strcmp(v->id, "usa") == 0 ? "USA" : "Japan";
}

static int version_index(const char *id)
{
    for (int i = 0; i < GAME_VERSION_COUNT; i++)
        if (strcmp(GAME_VERSIONS[i].id, id) == 0) return i;
    return -1;
}

static const char *format_of(const scan_entry *s)
{
    if (s->installed) return "ISO + WAV";   /* the game's own copy */
    return fs_has_ext(s->cue_path, ".chd") ? "CHD" : "BIN/CUE";
}

typedef struct {
    void (*progress)(void *ctx, float done, const char *what);
    void *ctx;
} scan_ctx;

/* scan_folder's file-by-file progress, in the launcher's words */
static void scan_step(int index, int total, const char *name, void *user)
{
    scan_ctx *s = user;
    char what[160];
    if (!s->progress) return;
    snprintf(what, sizeof what, "Checking %s (%d of %d)", name, index + 1, total);
    s->progress(s->ctx, total > 0 ? (float)index / (float)total : 0, what);
}

static int scan(void *user, const char *games_dir, void (*progress)(void *ctx, float done, const char *what), void *ctx,
                lv_entry *out, int cap)
{
    scan_result r;
    scan_ctx sc = {progress, ctx};
    const char *extras_format = "";
    bool imported;
    int n = 0;
    (void)user;
    memset(&r, 0, sizeof r);
    memset(&found, 0, sizeof found);
    if (fs_is_dir(games_dir) && !scan_folder(games_dir, &r, scan_step, &sc)) LOGW(SUB_LAUNCHER, "can't read %s", games_dir);
    scan_add_installed(&r);   /* a built game plays without its dump */
    for (int i = 0; i < r.count; i++)
        if (r.items[i].id.status == ID_EXTRAS && !found.extras[0]) {
            snprintf(found.extras, sizeof found.extras, "%s", r.items[i].cue_path);
            extras_format = format_of(&r.items[i]);
        }
    for (int v = 0; v < GAME_VERSION_COUNT && v < 8 && n < cap; v++) {
        const game_version *gv = &GAME_VERSIONS[v];
        const scan_entry *best = NULL;
        lv_entry *e = &out[n++];
        for (int i = 0; i < r.count; i++) {   /* the dump if it's there, else the game's own copy */
            const scan_entry *s = &r.items[i];
            if (s->id.status != ID_SUPPORTED || s->id.version != gv) continue;
            if (!best || (best->installed && !s->installed)) best = s;
        }
        memset(e, 0, sizeof *e);
        snprintf(e->id, sizeof e->id, "%s", gv->id);
        snprintf(e->release, sizeof e->release, "%s", gv->id);   /* each version is a release of its own */
        snprintf(e->name, sizeof e->name, "%s", gv->name);
        snprintf(e->version, sizeof e->version, "%s", gv->version[0] == 'V' ? gv->version + 1 : gv->version);
        snprintf(e->product_code, sizeof e->product_code, "%s", gv->product);
        snprintf(e->region, sizeof e->region, "%s", region_of(gv));
        e->pic_w = 4;
        e->pic_h = 3;
        if (!best) {
            snprintf(e->format, sizeof e->format, "%s", "CHD, BIN/CUE");
            e->state = LV_NOT_FOUND;
            snprintf(e->problem, sizeof e->problem, "Put your dump of %s (a .chd, or a .cue with its .bin files) in the games folder.",
                     gv->name);
            continue;
        }
        snprintf(found.cue[v], sizeof found.cue[v], "%s", best->cue_path);
        snprintf(e->format, sizeof e->format, "%s", format_of(best));
        e->state = launcher_build_current(&best->id) ? LV_READY : LV_NOT_RECOMPILED;
        if (!launcher_art_path(&best->id, e->picture, sizeof e->picture)) e->picture[0] = 0;
    }
    scan_free(&r);
    imported = launcher_extras_imported();
    if ((found.extras[0] || imported) && n < cap) {   /* the demo disc: shown while it can be imported, and once it is */
        const extras_disc *x = &EXTRAS_DISCS[0];
        lv_entry *e = &out[n++];
        const char *paren = strstr(x->name, " (");
        memset(e, 0, sizeof *e);
        e->addon = true;
        snprintf(e->id, sizeof e->id, "%s", EXTRAS_ID);
        snprintf(e->release, sizeof e->release, "%s", EXTRAS_ID);
        snprintf(e->name, sizeof e->name, "%.*s", paren ? (int)(paren - x->name) : (int)strlen(x->name), x->name);
        snprintf(e->version, sizeof e->version, "%s", x->version[0] == 'V' ? x->version + 1 : x->version);
        snprintf(e->product_code, sizeof e->product_code, "%s", x->product);
        snprintf(e->region, sizeof e->region, "%s", "Japan");
        snprintf(e->format, sizeof e->format, "%s", extras_format);
        e->pic_w = 4;
        e->pic_h = 3;
        e->state = imported ? LV_READY : LV_NOT_RECOMPILED;
        snprintf(e->about, sizeof e->about, "%s",
                 imported ? "Imported: Ziria and Pretty Bomber are in every version's Battle Game. Extra characters in "
                            "the game's menu (F1) turns them on or off."
                          : "Adds Ziria and Pretty Bomber, from the early build on this disc, to every version's Battle "
                            "Game. Import them once; nothing is recompiled.");
    }
    return n;
}

typedef struct {
    void (*progress)(void *ctx, float done, const char *what);
    void *ctx;
} build_ctx;

static void build_progress(int step, int module, int modules, void *user)
{
    build_ctx *c = user;
    float per = 0.8f / (float)(modules > 0 ? modules : 1);
    char what[96];
    switch (step) {
    case BUILD_STEP_READ: c->progress(c->ctx, 0.02f, "Reading your disc"); break;
    case BUILD_STEP_FIND:
    case BUILD_STEP_TRANSLATE:
    case BUILD_STEP_COMPILE:
        snprintf(what, sizeof what, "%s (part %d of %d)", step == BUILD_STEP_FIND ? "Finding the game's code" : "Recompiling code",
                 module + 1, modules);
        c->progress(c->ctx, 0.05f + per * ((float)module + (float)(step - BUILD_STEP_FIND) * 0.3f), what);
        break;
    case BUILD_STEP_INSTALL: c->progress(c->ctx, 0.86f, "Copying the recompilation to your PC"); break;
    case BUILD_STEP_ART: c->progress(c->ctx, 0.95f, "Finishing up"); break;
    default: break;
    }
}

/* Imports Ziria and Pretty Bomber from the demo disc the scan found; the first import also turns them on,
   unless the player chose already. */
static bool import_extras(void (*progress)(void *ctx, float done, const char *what), void *ctx, char *msg, size_t cap)
{
    config c;
    progress(ctx, 0.01f, "Importing Ziria and Pretty Bomber");
    if (!launcher_import_extras(found.extras, msg, cap)) return false;
    config_init(&c);
    config_load(&c, launcher_config_path());
    if (!config_get(&c, "game_extras", NULL)) {
        config_set(&c, "game_extras", "1");
        if (!config_save(&c, launcher_config_path())) LOGW(SUB_LAUNCHER, "could not save %s", launcher_config_path());
    }
    config_free(&c);
    return true;
}

/* In the child process "--cli prepare <id>": launcher_build writes its stamp last. */
static bool prepare(void *user, const lv_entry *e, void (*progress)(void *ctx, float done, const char *what), void *ctx,
                    char *err, size_t cap)
{
    int v = version_index(e->id);
    char msg[512];
    disc_identity id;
    (void)user;
    if (e->addon) {
        if (!found.extras[0]) {
            snprintf(err, cap, "%s", "The disc is no longer in the games folder.");
            return false;
        }
        if (!import_extras(progress, ctx, err, cap)) return false;
        progress(ctx, 1.0f, "Imported");
        return true;
    }
    if (v < 0 || v >= 8 || !found.cue[v][0]) {
        snprintf(err, cap, "%s", "The disc is no longer in the games folder.");
        return false;
    }
    if (found.extras[0] && !launcher_extras_imported() && !import_extras(progress, ctx, msg, sizeof msg))
        LOGW(SUB_LAUNCHER, "extra characters not imported (the game plays without them): %s", msg);
    memset(&id, 0, sizeof id);
    id.version = &GAME_VERSIONS[v];
    if (!launcher_build_current(&id) || launcher_rebuild_requested(&id)) {
        build_ctx c = {progress, ctx};
        bool ok;
        launcher_set_build_progress(build_progress, &c);
        ok = launcher_build(found.cue[v], false, msg, sizeof msg);
        launcher_set_build_progress(NULL, NULL);
        if (!ok) {
            snprintf(err, cap, "%s", msg);
            return false;
        }
    }
    progress(ctx, 1.0f, "Ready");
    return true;
}

static int play(void *user, const lv_entry *e)
{
    (void)user;
    return play_run(e->id, NULL, NULL);
}

/* The bomb pattern (128 x 64, repeating) as a 4:3 picture: two across, three down. */
static bool picture(void *user, const lv_entry *e, uint8_t **rgba, int *w, int *h)
{
    uint8_t *tile, *px;
    int tw, th;
    (void)user;
    if (!e->picture[0] || !ui_image_load_bmp(e->picture, &tile, &tw, &th)) return false;
    *w = tw * 2;
    *h = tw * 3 / 2;   /* 4:3 */
    if (!(px = malloc((size_t)*w * (size_t)*h * 4))) {
        free(tile);
        return false;
    }
    for (int y = 0; y < *h; y++)
        for (int x = 0; x < *w; x++)
            memcpy(px + ((size_t)y * (size_t)*w + (size_t)x) * 4, tile + ((size_t)(y % th) * (size_t)tw + (size_t)(x % tw)) * 4, 4);
    free(tile);
    *rgba = px;
    return true;
}

const launcher_provider *launcher_project(void)
{
    static const launcher_provider p = {NULL, scan, prepare, play, picture, NULL, NULL};
    return &p;
}
