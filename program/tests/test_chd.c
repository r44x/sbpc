/* CHD support: the Deflate, LZMA and FLAC decoders against reference data (generated with Python's
 * zlib and lzma modules and hand-assembled FLAC frames, see chd_vectors.h), and CHD open errors.
 * a hand-made uncompressed CHD read on several threads (chd_read_frames). A whole real CHD is checked with `sbpc --cli chdverify <file.chd>` (every hunk's CRC-16). */
#include "disc/chd.h"
#include "disc/disc.h"
#include "disc/flac.h"
#include "disc/inflate.h"
#include "disc/lzma.h"
#include "test.h"
#include "chd_vectors.h"

static uint8_t out[8192];

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)(v >> 32)); put32(p + 4, (uint32_t)v); }

enum { T_FRAMES = 300, T_PER = 4, T_HUNK = T_PER * CHD_FRAME, T_HUNKS = T_FRAMES / T_PER };

static uint8_t frame_byte(uint32_t frame, uint32_t i) { return (uint8_t)(frame * 7 + i * 13 + (i >> 8)); }

/* An uncompressed v5 CD CHD by hand: header, one CHT2 track, the raw map (offsets in hunks; hunk k
 * stored at hunk k + 1, since offset 0 means a hunk of zeros), then the frames. */
static bool write_test_chd(const char *path)
{
    size_t size = (size_t)(T_HUNKS + 1) * T_HUNK;
    uint8_t *f = calloc(1, size);
    const char *meta = "TRACK:1 TYPE:MODE1_RAW SUBTYPE:NONE FRAMES:300 PREGAP:0 PGTYPE:MODE1 PGSUB:RW POSTGAP:0";
    bool ok;
    if (!f) return false;
    memcpy(f, "MComprHD", 8);
    put32(f + 8, 124);
    put32(f + 12, 5);
    put64(f + 32, (uint64_t)T_FRAMES * CHD_FRAME);   /* logical bytes */
    put64(f + 40, 1024);                             /* map */
    put64(f + 48, 128);                              /* metadata */
    put32(f + 56, T_HUNK);
    put32(f + 60, CHD_FRAME);
    memcpy(f + 128, "CHT2", 4);
    put32(f + 132, (uint32_t)strlen(meta) + 1);
    memcpy(f + 144, meta, strlen(meta) + 1);
    for (uint32_t k = 0; k < T_HUNKS; k++) put32(f + 1024 + k * 4, k + 1);
    for (uint32_t fr = 0; fr < T_FRAMES; fr++)
        for (uint32_t i = 0; i < CHD_FRAME; i++) f[(size_t)T_HUNK + (size_t)fr * CHD_FRAME + i] = frame_byte(fr, i);
    ok = write_file(path, (const char *)f, size);
    free(f);
    return ok;
}

typedef struct { uint32_t next, bad, calls; } frames_seen;

static bool check_frames(const uint8_t *frames, uint32_t n, void *user)
{
    frames_seen *s = user;
    for (uint32_t k = 0; k < n; k++, s->next++)
        for (uint32_t i = 0; i < CHD_FRAME; i += 97)
            if (frames[(size_t)k * CHD_FRAME + i] != frame_byte(s->next, i)) s->bad++;
    s->calls++;
    return true;
}

static bool stop_early(const uint8_t *frames, uint32_t n, void *user)
{
    (void)frames;
    (void)n;
    return ++*(int *)user < 2;
}

int main(void)
{
    /* Deflate: fixed, dynamic and stored blocks; truncated input fails */
    memset(out, 0xAA, sizeof out);
    CHECK(sbpc_inflate(DEFLATED, sizeof DEFLATED, out, sizeof PAYLOAD) == (long)sizeof PAYLOAD);
    CHECK(memcmp(out, PAYLOAD, sizeof PAYLOAD) == 0);
    CHECK(sbpc_inflate(STORED, sizeof STORED, out, 100) == 100 && memcmp(out, PAYLOAD, 100) == 0);
    CHECK(sbpc_inflate(DEFLATED, sizeof DEFLATED / 2, out, sizeof PAYLOAD) < 0);
    /* a dynamic-Huffman block */
    memset(out, 0xAA, sizeof out);
    CHECK(sbpc_inflate(DYNAMIC, sizeof DYNAMIC, out, sizeof PAYLOAD2) == (long)sizeof PAYLOAD2);
    CHECK(memcmp(out, PAYLOAD2, sizeof PAYLOAD2) == 0);
    /* a smaller output buffer just stops early */
    CHECK(sbpc_inflate(DEFLATED, sizeof DEFLATED, out, 50) == 50 && memcmp(out, PAYLOAD, 50) == 0);

    /* LZMA (raw, lc 3 lp 0 pb 2, as CHD's cdlz) */
    memset(out, 0xAA, sizeof out);
    CHECK(sbpc_lzma_decode(LZMA_RAW, sizeof LZMA_RAW, out, sizeof PAYLOAD, 3, 0, 2) == 0);
    CHECK(memcmp(out, PAYLOAD, sizeof PAYLOAD) == 0);
    CHECK(sbpc_lzma_decode(LZMA_RAW, sizeof LZMA_RAW / 3, out, sizeof PAYLOAD, 3, 0, 2) < 0);

    /* FLAC: three 16-sample stereo frames (independent, left/side, mid/side; constant, verbatim
     * and fixed-predictor subframes), written big-endian as CHD stores CD audio */
    {
        size_t samples = sizeof FLAC_EXPECT / sizeof FLAC_EXPECT[0] / 2;
        long used = sbpc_flac_decode(FLAC_FRAMES, sizeof FLAC_FRAMES, out, samples);
        int bad = 0;
        CHECK(used == (long)sizeof FLAC_FRAMES);
        for (size_t i = 0; i < samples * 2; i++) {
            int16_t v = (int16_t)(out[i * 2] << 8 | out[i * 2 + 1]);
            if (v != FLAC_EXPECT[i]) bad++;
        }
        CHECK(bad == 0);
        CHECK(sbpc_flac_decode(FLAC_FRAMES, 20, out, samples) < 0);
    }

    /* CHD open errors: not a CHD, and a missing file */
    {
        char err[256];
        disc d;
        CHECK(write_file("t_not.chd", "not a chd file, just text....................................................................................................", 120));
        CHECK(chd_open("t_not.chd", err, sizeof err) == NULL);
        CHECK(strstr(err, "not a CHD") != NULL);
        CHECK(!disc_open(&d, "t_not.chd", err, sizeof err));
        CHECK(chd_open("t_missing.chd", err, sizeof err) == NULL);
        CHECK(disc_is_image_name("Game (Japan).CHD") && disc_is_image_name("a.cue") && !disc_is_image_name("a.bin"));
        remove("t_not.chd");
    }

    /* Reading frames on several threads gives what one frame at a time gives, in order, from any
       start; `each` can stop it */
    {
        char err[256];
        chd *c;
        uint8_t one[CHD_FRAME];
        CHECK(write_test_chd("t_frames.chd"));
        c = chd_open("t_frames.chd", err, sizeof err);
        CHECK(c != NULL);
        if (c) {
            int threads[] = {1, 3, 16}, calls = 0;
            CHECK(chd_track_count(c) == 1 && chd_get_track(c, 0)->frames == T_FRAMES);
            CHECK(chd_read_frame(c, 123, one, false) && one[0] == frame_byte(123, 0) && one[2000] == frame_byte(123, 2000));
            for (int t = 0; t < 3; t++) {
                frames_seen s = {5, 0, 0};
                CHECK(chd_read_frames(c, 5, T_FRAMES - 7, threads[t], check_frames, &s));
                CHECK(s.bad == 0 && s.next == T_FRAMES - 2);
            }
            CHECK(!chd_read_frames(c, 0, T_FRAMES, 2, stop_early, &calls) && calls == 2);
            CHECK(chd_read_frame(c, 7, one, false) && one[50] == frame_byte(7, 50));   /* still reads after */
            chd_close(c);
        }
        remove("t_frames.chd");
    }
    TEST_DONE();
}
