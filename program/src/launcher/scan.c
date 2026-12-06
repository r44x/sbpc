#include "launcher/scan.h"
#include "core/log.h"
#include "core/paths.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Identifying a disc hashes its whole data track: a minute for a folder of CHDs, and the launcher scans
   at every start and whenever its window comes back. What each file was is kept in
   <data>/scan_cache.txt, keyed by its path, size and time (a .cue's: its folder's, where its tracks
   are), and identified again only when one of those changes. A line per file:
   path TAB size TAB time TAB status TAB version id or extras disc name TAB region TAB reason. */
typedef struct {
    char path[SBPC_PATH_MAX];
    int64_t size, time;
    disc_identity id;
} cached;

static struct {
    cached *items;
    int count, cap;
    bool changed;
} cache;

typedef struct { int64_t size, time; } stamp_sum;

static bool stamp_cb(const char *name, bool is_dir, void *user)
{
    stamp_sum *s = ((void **)user)[0];
    const char *dir = ((void **)user)[1];
    char full[SBPC_PATH_MAX];
    int64_t t;
    if (is_dir || !fs_join(full, dir, name)) return true;
    s->size += fs_size(full) > 0 ? fs_size(full) : 0;
    t = fs_mtime(full);
    if (t > s->time) s->time = t;
    return true;
}

/* The file's size and time; for a .cue, every file in its folder (its tracks), summed and the latest. */
static stamp_sum file_stamp(const char *path)
{
    stamp_sum s = {fs_size(path), fs_mtime(path)};
    char dir[SBPC_PATH_MAX];
    if (fs_has_ext(path, ".cue") && fs_dirname(dir, path)) {
        void *ctx[2] = {&s, dir};
        s.size = 0;
        s.time = 0;
        fs_list_dir(dir, stamp_cb, ctx);
    }
    return s;
}

static void cache_path(char *out)
{
    if (!fs_join(out, paths_data_dir(), "scan_cache.txt")) out[0] = 0;
}

static void cache_load(void)
{
    char path[SBPC_PATH_MAX], line[SBPC_PATH_MAX + 512];
    FILE *f;
    cache.count = 0;
    cache.changed = false;
    cache_path(path);
    if (!path[0] || !(f = fs_open(path, "rb"))) return;
    while (fgets(line, sizeof line, f)) {
        char *field[7], *p = line;
        cached c;
        int n = 0, status;
        line[strcspn(line, "\r\n")] = 0;
        while (n < 7) {
            field[n++] = p;
            if (!(p = strchr(p, '\t'))) break;
            *p++ = 0;
        }
        if (n < 7) continue;
        memset(&c, 0, sizeof c);
        snprintf(c.path, sizeof c.path, "%s", field[0]);
        c.size = strtoll(field[1], NULL, 10);
        c.time = strtoll(field[2], NULL, 10);
        status = atoi(field[3]);
        c.id.status = (id_status)status;
        for (int i = 0; status == ID_SUPPORTED && i < GAME_VERSION_COUNT; i++)
            if (strcmp(GAME_VERSIONS[i].id, field[4]) == 0) c.id.version = &GAME_VERSIONS[i];
        for (int i = 0; status == ID_EXTRAS && i < EXTRAS_DISC_COUNT; i++)
            if (strcmp(EXTRAS_DISCS[i].name, field[4]) == 0) c.id.extras = &EXTRAS_DISCS[i];
        if ((status == ID_SUPPORTED && !c.id.version) || (status == ID_EXTRAS && !c.id.extras)) continue;   /* an older table */
        if (c.id.version) snprintf(c.id.data_sha1, sizeof c.id.data_sha1, "%s", c.id.version->data_sha1);
        snprintf(c.id.region, sizeof c.id.region, "%s", field[5]);
        snprintf(c.id.reason, sizeof c.id.reason, "%s", field[6]);
        if (cache.count == cache.cap) {
            int cap = cache.cap ? cache.cap * 2 : 16;
            cached *m = realloc(cache.items, (size_t)cap * sizeof *m);
            if (!m) break;
            cache.items = m;
            cache.cap = cap;
        }
        cache.items[cache.count++] = c;
    }
    fclose(f);
}

static void cache_save(void)
{
    char path[SBPC_PATH_MAX], tmp[SBPC_PATH_MAX + 8];
    FILE *f;
    if (!cache.changed) return;
    cache_path(path);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (!path[0] || !(f = fs_open(tmp, "wb"))) return;
    for (int i = 0; i < cache.count; i++) {
        const cached *c = &cache.items[i];
        const char *key = c->id.version ? c->id.version->id : c->id.extras ? c->id.extras->name : "";
        fprintf(f, "%s\t%lld\t%lld\t%d\t%s\t%s\t%s\n", c->path, (long long)c->size, (long long)c->time, (int)c->id.status, key,
                c->id.region, c->id.reason);
    }
    if (fclose(f) != 0 || !fs_rename(tmp, path)) LOGW(SUB_LAUNCHER, "could not save %s", path);
}

/* What the disc is: from the cache while its file is unchanged, else identified (and remembered). */
static void identify_cached(const char *cue, disc_identity *out)
{
    stamp_sum s = file_stamp(cue);
    cached *c = NULL;
    for (int i = 0; i < cache.count && !c; i++)
        if (strcmp(cache.items[i].path, cue) == 0) c = &cache.items[i];
    if (c && c->size == s.size && c->time == s.time && s.size > 0) {
        *out = c->id;
        return;
    }
    identify_disc(cue, out, NULL, NULL);
    if (s.size <= 0) return;
    if (!c && cache.count == cache.cap) {
        int cap = cache.cap ? cache.cap * 2 : 16;
        cached *m = realloc(cache.items, (size_t)cap * sizeof *m);
        if (!m) return;
        cache.items = m;
        cache.cap = cap;
    }
    if (!c) c = &cache.items[cache.count++];
    snprintf(c->path, sizeof c->path, "%s", cue);
    c->size = s.size;
    c->time = s.time;
    c->id = *out;
    cache.changed = true;
}

typedef struct {
    scan_result *r;
    const char *dir;
    int depth;
} walk_ctx;

static bool push(scan_result *r, const char *path)
{
    if (r->count == r->cap) {
        int cap = r->cap ? r->cap * 2 : 16;
        scan_entry *n = realloc(r->items, (size_t)cap * sizeof *n);
        if (!n)
            return false;
        r->items = n;
        r->cap = cap;
    }
    memset(&r->items[r->count], 0, sizeof r->items[0]);
    strcpy(r->items[r->count].cue_path, path);
    r->count++;
    return true;
}

static bool walk(const char *name, bool is_dir, void *user);

static void walk_dir(scan_result *r, const char *dir, int depth)
{
    walk_ctx ctx = {r, dir, depth};
    fs_list_dir(dir, walk, &ctx);
}

static bool walk(const char *name, bool is_dir, void *user)
{
    walk_ctx *ctx = user;
    char full[SBPC_PATH_MAX];
    if (name[0] == '.' || !fs_join(full, ctx->dir, name))
        return true;
    if (is_dir) {
        if (ctx->depth < 2)
            walk_dir(ctx->r, full, ctx->depth + 1);
    } else if (disc_is_image_name(name)) {
        push(ctx->r, full);
    }
    return true;
}

static int rank(id_status s) { return s == ID_SUPPORTED ? 0 : s == ID_UNKNOWN_VERSION ? 1 : 2; }

static int cmp_entries(const void *a, const void *b)
{
    const scan_entry *x = a, *y = b;
    int d = rank(x->id.status) - rank(y->id.status);
    return d ? d : strcmp(x->cue_path, y->cue_path);
}

bool scan_folder(const char *dir, scan_result *out, scan_progress_cb progress, void *user)
{
    memset(out, 0, sizeof *out);
    if (!fs_is_dir(dir)) {
        LOGW(SUB_LAUNCHER, "games folder not found: %s", dir);
        return false;
    }
    walk_dir(out, dir, 0);
    LOGI(SUB_LAUNCHER, "found %d cue sheet(s) in %s", out->count, dir);
    cache_load();
    for (int i = 0; i < out->count; i++) {
        scan_entry *e = &out->items[i];
        if (progress)
            progress(i, out->count, fs_basename(e->cue_path), user);
        identify_cached(e->cue_path, &e->id);
        LOGI(SUB_LAUNCHER, "%s -> %s%s%s", fs_basename(e->cue_path), id_status_name(e->id.status),
             e->id.reason[0] ? ": " : "", e->id.reason);
    }
    cache_save();
    qsort(out->items, (size_t)out->count, sizeof out->items[0], cmp_entries);
    return true;
}

void scan_add_installed(scan_result *r)
{
    const char *gen = paths_built_dir();
    scan_result inst;
    int added = 0;
    if (!fs_is_dir(gen) || !scan_folder(gen, &inst, NULL, NULL))
        return;
    for (int i = 0; i < inst.count; i++) {
        const scan_entry *e = &inst.items[i];
        bool have = false;
        if (e->id.status != ID_SUPPORTED || !e->id.version) continue;
        for (int k = 0; k < r->count && !have; k++)
            have = r->items[k].id.status == ID_SUPPORTED && r->items[k].id.version == e->id.version;
        if (have || !push(r, e->cue_path)) continue;   /* the original dump is listed: it plays this copy anyway */
        r->items[r->count - 1].id = e->id;
        r->items[r->count - 1].installed = true;
        added++;
    }
    scan_free(&inst);
    if (added) {
        LOGI(SUB_LAUNCHER, "%d built game(s) without their original dump", added);
        qsort(r->items, (size_t)r->count, sizeof r->items[0], cmp_entries);
    }
}

void scan_free(scan_result *r)
{
    free(r->items);
    memset(r, 0, sizeof *r);
}
