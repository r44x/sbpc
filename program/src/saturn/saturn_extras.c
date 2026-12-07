/* Extra Battle characters (see saturn_extras.h).
 *
 * Graphics. The game names a frame by a 1-based sprite number (an index into a sprite list) and an animation by
 * a 1-based animation number (an index into an animation list of scripts: u16 sprite number, u16 duration
 * pairs, ended by 0xFFFF). Each graphics file has its own pair of lists, found through its header pointer 8
 * (+0x20): `base2` (0x00200000) holds the characters (character c animates with 231 + 34c ... 264 + 34c) and
 * their palettes (header pointer 1, entry c + 4); `battle1` (0x00254000) holds the select screen's name plates
 * (animation 120 + c). The files fill low work RAM, so once one has loaded, longer copies of its lists are
 * built in RAM-cartridge space (0x02400000, which the game never uses) with the pre-release build's frames
 * and scripts added after the retail ones, and the file's header pair is pointed at them.
 *
 * Code. A few game functions are hooked: their first instruction is changed, so the recompiled versions stand
 * down, and the dispatcher runs extras_override instead, which either replaces the function (the character
 * select's step functions) or adjusts an argument, replays the changed instruction and lets the game go on.
 * Some constants in the code change too (loop counts 10 / 12 -> 15, the select layout). Everything is restored
 * when the extras are switched off. */
#include "saturn/saturn_extras.h"
#include "saturn/saturn.h"
#include "core/fs.h"
#include "core/log.h"
#include "core/paths.h"
#include "core/png.h"
#include "runtime/dispatch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CART 0x02400000u           /* where the extra data goes (1 MB) */
#define CART_SIZE 0x100000u
#define ANIM_FIRST 231             /* base2: character c animates with 231 + 34c ... 264 + 34c */
#define ANIM_PER_CHAR 34
/* battle1: the select screen's name plate for the character under the cursor is an animation from a table
 * (12 entries, 498-509); the pre-release build's own table gives Ziria 506 and Pretty Bomber 509 */
static const int SOURCE_PLATE[2] = {506, 509};
/* Mecha's plate frame when nothing is imported: a retail plate shaped like the pre-release ones (an 80x16 text part
 * over an 80x8 bottom; 498, White Bomber's, is one 80x24 part) */
#define RETAIL_PLATE 499
#define MECHA 2                    /* extra index of Mecha (character 14): SBPC's own, not in the pre-release build */
#define FIGURE_FIRST 483           /* battle1: character c's full-body figure */
#define LAYOUT 0xFF000u            /* the 15-character select layout, in cartridge RAM */
/* The picks as the computer players' code sees them (cartridge RAM): its tables have rows for the 12 retail
 * characters only, so a computer player with an extra character plays like a retail one (AI_LIKE). */
#define AI_PICKS 0xFF100u
static const uint8_t AI_LIKE[EXTRAS_COUNT] = {7, 2, 0};   /* Manjimaru, Miss Honey, White Bomber */
#define MARK 0x0009u               /* replaces a hooked function's first instruction (a nop) */
/* The select screen's figures use colour bank 0x200 + 16c, with an 80-colour palette after the 12th (0x2C0-0x30F);
 * 12, 13 and 14 get free banks instead. */
#define FIGURE_BANK 0x200
static const uint16_t EXTRA_BANK[EXTRAS_COUNT] = {0x330, 0x340, 0x350};
/* The match tally ("3 WIN MATCH") draws character c's figures with bank 0x200 + 16c too, but loads an 80-colour
 * palette of its own at 0x2C0-0x30F after the characters' (load_palette(37, 0x2C0)): 12, 13 and 14 would show
 * its pale row colours. These banks are unused on that screen (USA, frame 12000 of the tally route). */
static const uint16_t TALLY_BANK[EXTRAS_COUNT] = {0x0C0, 0x0D0, 0x0E0};

/* The two graphics files: where they load, and the cartridge space their extended lists use. */
enum { F_BASE2, F_BATTLE1, FILES };
static const struct { const char *name, *file; uint32_t base, size, out, out_size; } FILE_INFO[FILES] = {
    {"base2", "base2.bin", 0x00200000u, 0x54000u, 0x00000u, 0x80000u},
    {"battle1", "battle1.bin", 0x00254000u, 0x9C000u, 0x80000u, 0x7F000u},
};

typedef struct {
    const char *id;                /* game_version id */
    uint32_t sel_next, sel_prev, sel_prev_wrap;   /* character-select step functions */
    uint32_t player_palette;       /* (character, CRAM slot): loads entry character + 4 of the palette list;
                                      starts with mov.l r14,@-r15 */
    uint32_t load_palette, load_palette_to, select_palettes_ret;   /* (entry, CRAM slot): starts with a bra to
                                      load_palette_to; the select screen calls it for entries 4 + c, returning to
                                      select_palettes_ret */
    uint32_t set_anim, plate_ret;  /* (object, animation): starts with mov #84,r3; the select screen's name
                                      plate call returns to plate_ret, with the plate from a table by cursor */
    uint32_t cursor;               /* u8: the character under the select cursor */
    uint32_t id_keep;              /* the largest frame id in use in Battle mode (battle1's last) */
    uint32_t id_table;             /* u32: the table of frames in VDP1 memory, 10 bytes an id (first word: loaded) */
    uint32_t load_anim;            /* (animation): loads its frames into VDP1 memory (skips loaded ones);
                                      starts with mov.l r14,@-r15 */
    uint32_t cur_bank;             /* u32: the current sprite bank (a file's header pointer 8 value) */
    /* battle1's full-body figures (results, team screens) are animation 483 + c: loaded by load_anim returning
     * to fig_load_ret, shown by set_anim returning to fig_ret; plate2_ret: another name plate, for player
     * byte plate2_player's pick */
    uint32_t fig_load_ret, fig_ret[2], plate2_ret, plate2_player;
    /* the winner's voice clip (a file number): starts with mov.l @(disp,pc),r3; outside team play
     * ((mode & 0xC00) == 0x400) it's the winning player's (u8 winner) pick's; voices: the clips for 12 and 13
     * (s_vo23 "Jiraiya" and s_vo91 "Pretty Bomber", unused on the retail discs) */
    uint32_t voice_fn, winner, mode;
    int voices[EXTRAS_COUNT];
    uint32_t set_pos, set_pos_ret[2];   /* (object): starts with sts.l pr,@-r15; the select screen calls it right
                                      after giving a figure its colour bank (0x200 + 16c), returning to these */
    uint32_t unlock;               /* u32: Manto and Yuna unlocked when unlock_bit is set */
    uint32_t picks, flags, count;  /* per-player picks (u8), per-player flags (u8, & 3 = playing), player count (u8) */
    /* code changes while on: 16-bit words (instructions, constants), and 32-bit literals pointing at the
     * select layout table, which become the 15-character one */
    struct { uint32_t addr; uint16_t old, now; } words[20];
    struct { uint32_t addr, old; } layout_ptrs[4];
    /* the select screen's input step (starts with mov.l r14,@-r15), the function it reads the choosing player's
     * new presses with, and the sound call it makes when the cursor moves (sound 4) */
    uint32_t sel_input, sel_pad, play_sound;
    /* master1 (the Master Game's graphics file, at 0x00254000 like battle1): its Bomberman animates with
       master_anim ... master_anim + 33, in the same order and with the same timing as White Bomber's 231-264 */
    int master_anim;
    uint32_t unpack;               /* the graphics unpacker: (packed data + 4, output, unpacked size); starts with
                                      mov.l r14,@-r15 */
    uint32_t ai_picks;             /* the computer players' code reads a player's pick through this literal (it holds
                                      picks) into the current character, a row of its 12-row tables (USA 0x060B3D08) */
    uint32_t unlock_bit;           /* the bit of unlock the game tests (Japan 0x10, USA and Europe 0x04) */
    /* the match tally: its loop's player_palette(c, 0x200 + 16c) call returns to tally_pal_ret; tally_bank_set:
       its two mov.w Rm,@Rn that store a figure's colour bank (0x200 + 16 * pick) before drawing it (replaced
       by MARK while the extras are on, see extras_override) */
    uint32_t tally_pal_ret, tally_bank_set[2];
    /* the victory screen: its two mov.w r3,@(r0,r13) (r0 = 46) that give the winner's figures their colour bank
       (0x200 + 16 * pick; replaced by MARK while the extras are on) */
    uint32_t victory_bank_set[2];
} extras_addrs;

static const extras_addrs ADDRS[] = {
    {"jpn", 0x0602EC02u, 0x0602ECA6u, 0x0602ED4Eu, 0x06018B8Cu, 0x0600D1D2u, 0x0600D10Eu, 0x060393D2u,
     0x06069BF6u, 0x0602EB50u, 0x060C1F64u, 2815, 0x060FCC48u, 0x06069D44u, 0x060BEA6Cu,
     0x0602B8BAu, {0x0602BBDEu, 0x06060074u}, 0x0602F764u, 0x060C1D7Cu,
     0x0605F068u, 0x060C1377u, 0x060C1D80u, {27, 40},
     0x0606A674u, {0x0602E56Au, 0x0602F4E4u}, 0x060C1D78u, 0x060C1382u, 0x060C1378u, 0x060C1D7Cu,
     {{0x0603949Au, 12 * 34, 15 * 34},   /* the select screen loads figures and palettes for 12 characters */
      {0x0602E34Au, 0x7E0C, 0x7E10},     /* its object array 4 bytes later: 16 bytes of per-character flags */
      {0x0602E5E8u, 0x760C, 0x760F},     /* clear 15 flags, not 12 */
      {0x0602E4CAu, 0xE20C, 0xE20F}, {0x0602E4EEu, 0xE10A, 0xE10F},   /* pedestals laid out: 12 / 10 -> 15 */
      {0x0602E79Au, 0xE40C, 0xE40F}, {0x0602E7B8u, 0xE40A, 0xE40F},   /* the per-pedestal loops */
      {0x0602E8F0u, 0xE30C, 0xE30F}, {0x0602E904u, 0xE30A, 0xE30F},
      {0x0602EFA8u, 0xEB0C, 0xEB0F}, {0x0602EFAAu, 0xEB0A, 0xEB0F},
      {0x0603BC50u, 0xE20C, 0xE20F},     /* the match tally ("3 WIN MATCH") loads 6 animations and a palette for 12 */
      {0x0603C638u, 0x2231, MARK}, {0x0603C842u, 0x2C51, MARK},   /* and stores a figure's bank (tally_bank_set) */
      {0x0605F72Eu, 0x0D35, MARK}, {0x0605F79Eu, 0x0D35, MARK}},  /* the victory screen's (victory_bank_set) */
     {{0x0602E4E8u, 0x060B60A4u}, {0x0602E610u, 0x060B607Cu}, {0x0602EFF4u, 0x060B607Cu}, {0x0602EFF8u, 0x060B60A4u}},
     0x0602EE9Au, 0x0602EDEAu, 0x0600DC5Eu, 114, 0x0603EA08u, 0x06014914u, 0x10,
     0x0603BC4Eu, {0x0603C638u, 0x0603C842u}, {0x0605F72Eu, 0x0605F79Eu}},
    /* USA and Europe: the same code at other addresses (found by matching Japan's, masking PC-relative fields) */
    {"usa", 0x0602B7CAu, 0x0602B86Eu, 0x0602B916u, 0x06014F68u, 0x06008ECAu, 0x06008E06u, 0x06032976u,
     0x06068A8Eu, 0x0602B718u, 0x060C122Cu, 2911, 0x060FBF84u, 0x06068BDCu, 0x060BD904u,
     0x06027D3Eu, {0x06028062u, 0x0604A758u}, 0x0602C32Cu, 0x060C1044u,
     0x060496E4u, 0x060C063Fu, 0x060C1048u, {29, 64},
     0x0606950Cu, {0x0602B132u, 0x0602C0ACu}, 0x060C1040u, 0x060C064Au, 0x060C0640u, 0x060C1044u,
     {{0x06032A1Eu, 12 * 34, 15 * 34}, {0x0602AF12u, 0x7E0C, 0x7E10}, {0x0602B1B0u, 0x760C, 0x760F},
      {0x0602B092u, 0xE20C, 0xE20F}, {0x0602B0B6u, 0xE10A, 0xE10F}, {0x0602B362u, 0xE40C, 0xE40F},
      {0x0602B380u, 0xE40A, 0xE40F}, {0x0602B4B8u, 0xE30C, 0xE30F}, {0x0602B4CCu, 0xE30A, 0xE30F},
      {0x0602BB70u, 0xEB0C, 0xEB0F}, {0x0602BB72u, 0xEB0A, 0xEB0F}, {0x06056338u, 0xE20C, 0xE20F},
      {0x06056D48u, 0x2231, MARK}, {0x06056F52u, 0x2C51, MARK}, {0x06049DDEu, 0x0D35, MARK},
      {0x06049E4Eu, 0x0D35, MARK}},
     {{0x0602B0B0u, 0x060B5174u}, {0x0602B1D8u, 0x060B514Cu}, {0x0602BBBCu, 0x060B514Cu}, {0x0602BBC0u, 0x060B5174u}},
     0x0602BA62u, 0x0602B9B2u, 0x0600996Au, 154, 0x0603443Cu, 0x06010B20u, 0x04,
     0x06056336u, {0x06056D48u, 0x06056F52u}, {0x06049DDEu, 0x06049E4Eu}},
    {"eur", 0x0602B39Au, 0x0602B43Eu, 0x0602B4E6u, 0x06014DC0u, 0x06008EBEu, 0x06008DFAu, 0x06032546u,
     0x060685EEu, 0x0602B2E8u, 0x060C0D8Cu, 2911, 0x060FBAE4u, 0x0606873Cu, 0x060BD464u,
     0x06027B96u, {0x06027EBAu, 0x0604A328u}, 0x0602BEFCu, 0x060C0BA4u,
     0x060492B4u, 0x060C019Fu, 0x060C0BA8u, {29, 64},
     0x0606906Cu, {0x0602AD02u, 0x0602BC7Cu}, 0x060C0BA0u, 0x060C01AAu, 0x060C01A0u, 0x060C0BA4u,
     {{0x060325EEu, 12 * 34, 15 * 34}, {0x0602AAE2u, 0x7E0C, 0x7E10}, {0x0602AD80u, 0x760C, 0x760F},
      {0x0602AC62u, 0xE20C, 0xE20F}, {0x0602AC86u, 0xE10A, 0xE10F}, {0x0602AF32u, 0xE40C, 0xE40F},
      {0x0602AF50u, 0xE40A, 0xE40F}, {0x0602B088u, 0xE30C, 0xE30F}, {0x0602B09Cu, 0xE30A, 0xE30F},
      {0x0602B740u, 0xEB0C, 0xEB0F}, {0x0602B742u, 0xEB0A, 0xEB0F}, {0x06055F08u, 0xE20C, 0xE20F},
      {0x06056918u, 0x2231, MARK}, {0x06056B22u, 0x2C51, MARK}, {0x060499AEu, 0x0D35, MARK},
      {0x06049A1Eu, 0x0D35, MARK}},
     {{0x0602AC80u, 0x060B4CD4u}, {0x0602ADA8u, 0x060B4CACu}, {0x0602B78Cu, 0x060B4CACu}, {0x0602B790u, 0x060B4CD4u}},
     0x0602B632u, 0x0602B582u, 0x0600995Eu, 154, 0x0603400Cu, 0x06010B14u, 0x04,
     0x06055F06u, {0x06056918u, 0x06056B22u}, {0x060499AEu, 0x06049A1Eu}},
};

/* The pre-release build's character numbers for the two (in its base2 and battle1). */
static const int SOURCE_CHAR[EXTRAS_COUNT] = {5, 11, -1};

/* Hooked functions (fn_addr order). The first three serve the colour swaps and stay hooked; the others only
 * while the extra characters are on. */
#define HOOKS 10
enum { H_PLAYER_PALETTE, H_LOAD_PALETTE, H_SEL_INPUT, H_SEL_NEXT, H_SEL_PREV, H_SEL_PREV_WRAP, H_SET_ANIM, H_SET_POS,
       H_LOAD_ANIM, H_VOICE };
#define COLOUR_HOOKS 3

#define MAX_SETS 4                 /* colour sets a character can have, its own included */

typedef struct extras_state {
    const extras_addrs *a;
    uint8_t *src[FILES];           /* the pre-release files, or NULL (not imported: colour swaps only) */
    bool chars;                    /* Ziria and Pretty Bomber's files are here (imported) */
    bool enabled;                  /* the extra characters are switched on: Manto, Yuna and Mecha, and Ziria and
                                      Pretty Bomber when imported */
    bool want;                     /* the player's switch: enabled follows it once no battle file is extended */
    bool forced_unlock;            /* we set the game's unlock bit for Manto and Yuna (cleared again when off) */
    bool patched_code;             /* the extra characters' code changes are in */
    bool hooked[HOOKS];
    uint16_t saved[HOOKS];         /* the original first instruction of each hooked function */
    int colour[16];                /* each character's colour set (0 = its own) */
    int pal_r4[16][MAX_SETS];      /* what to pass the palette loaders for a character's set (entry - 4), 0 = none */
    uint32_t retail_pl;            /* base2's own palette list, once ours replaces it */
    int pal_same;                  /* base2's palettes unchanged for this many frames */
    uint32_t pal_hash;
    struct { uint32_t hash; int same; } load[FILES];   /* a file in memory, last frame: files load over several frames */
    int plate_anim[EXTRAS_COUNT];  /* battle1: the two name plates' animation numbers */
    int figure_anim[EXTRAS_COUNT]; /* battle1: their full-body figures */
    uint32_t next_id;              /* the next frame id to give a copied record part */
    uint32_t base2_an, retail_an;  /* base2's extended animation list (cart) and the retail one it copies, or 0 */
    uint8_t *master1;              /* the Master Game's graphics file, from the disc (NULL: not found) */
    bool master_tried;
    int master_an;                 /* base2: the first of the copies of master1's Bomberman animations, or 0 */
    uint32_t b1_retail_an;         /* battle1's own animation list (in work RAM), once ours replaces it */
    bool mecha_drawn;              /* Mecha's frames are drawn into their records (see draw_mecha) */
    /* the select screen's floor holes (see select_holes): the strip's own map entries while ours replace them, and
     * the layout the holes were drawn for */
    uint32_t hole_pn[4][28];
    uint8_t hole_layout[15 * 4];
    struct {                       /* the rim sprites' (see RIM_H): their first pixel data (VDP1), their pixels as the
                                      game drew them and as we did, and the layout they were drawn for */
        uint32_t src;
        uint8_t orig[24 * 224], ours[24 * 224], layout[15 * 4];
    } rim[2];
} extras_state;

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

bool extras_load(saturn *m, const char *dir, char *err, int errlen)
{
    char path[SBPC_PATH_MAX];
    extras_state *e;
    const extras_addrs *a = NULL;
    /* the Japan Demo's kernel is the retail Japanese one but for 176 bytes (0x06031E7A-0x0603202D), none of them
     * used here, and its PROGRAM.BIN is the retail file */
    const char *vid = m->version ? (strcmp(m->version->id, "jdemo") == 0 ? "jpn" : m->version->id) : "";
    for (size_t i = 0; i < sizeof ADDRS / sizeof ADDRS[0]; i++)
        if (strcmp(vid, ADDRS[i].id) == 0) a = &ADDRS[i];
    if (!a) { snprintf(err, (size_t)errlen, "extra characters aren't mapped for this version yet"); return false; }
    if (!(e = calloc(1, sizeof *e))) { snprintf(err, (size_t)errlen, "out of memory"); return false; }
    for (int f = 0; dir && f < FILES; f++) {
        FILE *fp = NULL;
        bool ok = fs_join(path, dir, FILE_INFO[f].file) && (fp = fs_open(path, "rb")) &&
                  (e->src[f] = malloc(FILE_INFO[f].size)) &&
                  fread(e->src[f], 1, FILE_INFO[f].size, fp) == FILE_INFO[f].size &&
                  memcmp(e->src[f] + 0x2C, FILE_INFO[f].name, strlen(FILE_INFO[f].name)) == 0;
        if (fp) fclose(fp);
        if (!ok) {
            snprintf(err, (size_t)errlen, "%s: missing or not the pre-release %s", path, FILE_INFO[f].name);
            for (int g = 0; g < FILES; g++) free(e->src[g]);
            free(e);
            return false;
        }
    }
    if (!m->cart_ram && !(m->cart_ram = calloc(1, CART_SIZE))) {
        for (int g = 0; g < FILES; g++) free(e->src[g]);
        free(e);
        snprintf(err, (size_t)errlen, "out of memory");
        return false;
    }
    for (int c = 0; c < 2; c++)
        m->cpu[c].page[CART >> SH2_PAGE_SHIFT] = m->cart_ram;
    e->a = a;
    e->chars = dir != NULL;
    e->enabled = e->want = dir != NULL;   /* the game window sets it from the player's settings */
    extras_free(m);
    m->extras = e;
    if (dir) LOGI(SUB_CORE, "extra characters loaded from %s", dir);
    return true;
}

void extras_free(saturn *m)
{
    if (m->extras) {
        for (int f = 0; f < FILES; f++) free(m->extras->src[f]);
        free(m->extras->master1);
        free(m->extras);
        m->extras = NULL;
    }
}

void extras_set_enabled(saturn *m, bool on)
{
    if (m->extras) m->extras->want = on;
}

bool extras_active(const saturn *m) { return m->extras && m->extras->want; }
bool extras_imported(const saturn *m) { return m->extras && m->extras->chars; }

/* ---- the extended lists ------------------------------------------------------------------------------------ */

typedef struct {
    const uint8_t *b;              /* the file's bytes */
    uint32_t base, size;           /* where it loads */
    uint32_t sp, an;               /* sprite and animation lists (file offsets) */
    uint32_t nsp, nan;             /* their lengths */
} gfile;

static bool in_file(const gfile *g, uint32_t addr) { return addr >= g->base && addr < g->base + g->size; }

static bool open_gfile(gfile *g, const uint8_t *b, uint32_t base, uint32_t size)
{
    uint32_t sub;
    g->b = b; g->base = base; g->size = size;
    sub = be32(b + 0x20) - base;
    if (sub > size - 8) return false;
    g->sp = be32(b + sub) - base;
    g->an = be32(b + sub + 4) - base;
    if (g->sp >= size || g->an >= size || g->an < g->sp) return false;
    g->nsp = (g->an - g->sp) / 4;
    for (g->nan = 0; g->nan < 2000 && g->an + g->nan * 4 + 4 <= size && in_file(g, be32(b + g->an + g->nan * 4)); g->nan++)
        ;
    return g->nsp > 0 && g->nsp < 4096 && g->nan > 0;
}

/* Length of a sprite record: its 20-byte parts (data pointer at +16) and the end word (bit 31 set). */
static uint32_t record_len(const gfile *g, uint32_t off)
{
    uint32_t n = 0;
    while (off + n + 4 <= g->size && !(be32(g->b + off + n) & 0x80000000u) && n < 20 * 16)
        n += 20;
    return n + 4;
}

/* The packed data a record part points at runs to the next data pointer of any record. */
static uint32_t data_len(const gfile *g, uint32_t data)
{
    uint32_t next = g->base + g->size;
    for (uint32_t i = 0; i < g->nsp; i++) {
        uint32_t r = be32(g->b + g->sp + i * 4) - g->base, len;
        if (r >= g->size) continue;
        len = record_len(g, r);
        for (uint32_t k = 0; k + 20 <= len; k += 20) {
            uint32_t p = be32(g->b + r + k + 16);
            if (p > data && p < next) next = p;
        }
    }
    if (next - data > 0x4000u) next = data + 0x4000u;
    if (next - g->base > g->size) next = g->base + g->size;
    return next - data;
}

/* Record ids (+2) key the game's table of frames in VDP1 memory (10 bytes an id, first word non-zero when loaded),
 * found through a pointer (id_table) and sized for the ids of the files in use: in Battle mode base2 (Japan: ids
 * 256-1737) and battle1 (1792-2815), with other data right after. So once both are in, the table moves to
 * cartridge RAM with room up to 4095, and the copies take ids from 3072. */
#define ID_FIRST 3072
#define ID_LAST 4095
#define ID_TABLE 0xE0000u          /* the moved table, in cartridge RAM (4096 * 10 bytes) */

/* An animation to copy: from source file `from`, animation src, to number dst (0 = after the retail ones, in
 * order). like: a retail animation of the same shape; a frame the same as the one at the same step of it (same
 * parts and pixels, ids and data pointers aside) stays the retail frame, so it isn't loaded twice. fresh: its
 * frames are new records even when another copy already took them (they will be drawn over), and later copies
 * don't take its frames. */
typedef struct { int from, src, dst, like; bool fresh; } anim_copy;

/* Frame n of source s is the same as retail frame rn of r: same parts (ids and data pointers aside) and data. */
static bool same_frame(const gfile *s, uint32_t n, const gfile *r, uint32_t rn)
{
    uint32_t so, ro, len;
    if (n == 0 || n > s->nsp || rn == 0 || rn > r->nsp) return false;
    so = be32(s->b + s->sp + (n - 1) * 4) - s->base;
    ro = be32(r->b + r->sp + (rn - 1) * 4) - r->base;
    if (so >= s->size || ro >= r->size || (len = record_len(s, so)) != record_len(r, ro)) return false;
    for (uint32_t k = 0; k + 20 <= len; k += 20) {
        uint32_t sd = be32(s->b + so + k + 16), rd = be32(r->b + ro + k + 16), dl;
        if (memcmp(s->b + so + k, r->b + ro + k, 2) || memcmp(s->b + so + k + 4, r->b + ro + k + 4, 12)) return false;
        if (in_file(s, sd) != in_file(r, rd)) return false;
        if (!in_file(s, sd)) { if (sd != rd) return false; continue; }
        if ((dl = data_len(s, sd)) != data_len(r, rd) || memcmp(s->b + sd - s->base, r->b + rd - r->base, dl)) return false;
    }
    return true;
}

/* The retail frame at step `step` of retail animation a, or 0. */
static uint32_t retail_step(const gfile *r, int a, int step)
{
    uint32_t o;
    if (a <= 0 || (uint32_t)a > r->nan) return 0;
    o = be32(r->b + r->an + (uint32_t)(a - 1) * 4) - r->base;
    for (int i = 0; o + 4 <= r->size; i++, o += 4) {
        uint16_t num = be16(r->b + o);
        if (num == 0xFFFF) return 0;
        if (i == step) return num;
    }
    return 0;
}

#define SOURCES 3

/* Builds longer copies of the retail file's lists (r, in memory) at cart offset out, adding the animations
 * listed (from the source files src, with their frames renumbered), and points the file's header pair at them.
 * total: how many animations the new list has at least. Returns the first animation number given to a
 * "dst 0" copy (or 0). w_end gets the first unused cart offset. */
static int extend_lists(saturn *m, const gfile *r, const gfile *const *src, uint32_t out, uint32_t out_size,
                        const anim_copy *copies, int ncopies, uint32_t total, uint32_t *w_end)
{
    uint8_t *cart = m->cart_ram, *rb = m->wram_l + (r->base & 0xFFFFF);
    uint32_t extra_sp = 400, sp_new = out, an_new, ws, ws_end, w, empty, nsp = r->nsp, next_anim;
    int first_appended = 0;
    uint16_t *map[SOURCES] = {0};
    uint32_t next_id = m->extras->next_id;
    for (int f = 0; f < SOURCES; f++)
        if (src[f] && !(map[f] = calloc(src[f]->nsp + 1, sizeof *map[f]))) goto fail;
    if (total < r->nan + (uint32_t)ncopies) total = r->nan + (uint32_t)ncopies;
    an_new = sp_new + (r->nsp + extra_sp) * 4;
    ws = an_new + total * 4;
    ws_end = ws + 0x8000;
    w = ws_end;
    empty = ws;                                   /* an empty script, for animations nobody has */
    put16(cart + ws, 0xFFFF); put16(cart + ws + 2, 0); ws += 4;
    for (uint32_t i = 0; i < r->nsp; i++) put32(cart + sp_new + i * 4, be32(r->b + r->sp + i * 4));
    for (uint32_t i = 0; i < total; i++)
        put32(cart + an_new + i * 4, i < r->nan ? be32(r->b + r->an + i * 4) : CART + empty);
    next_anim = r->nan + 1;

    for (int c = 0; c < ncopies; c++) {
        const gfile *s = copies[c].from >= 0 && copies[c].from < SOURCES ? src[copies[c].from] : NULL;
        uint16_t *mp = s ? map[copies[c].from] : NULL;
        uint32_t sn = (uint32_t)copies[c].src, dn = copies[c].dst ? (uint32_t)copies[c].dst : next_anim++;
        uint32_t so, start = ws;
        if (!copies[c].dst && !first_appended) first_appended = (int)dn;
        if (!s || sn == 0 || sn > s->nan || dn == 0 || dn > total) continue;
        so = be32(s->b + s->an + (sn - 1) * 4) - s->base;
        for (int step = 0;; step++) {
            uint16_t num, dur, fn;
            uint32_t rn;
            if (so + 4 > s->size || ws + 8 > ws_end) { LOGW(SUB_CORE, "extend_lists: failed at line %d", __LINE__); goto fail; }
            num = be16(s->b + so); dur = be16(s->b + so + 2);
            so += 4;
            if (num == 0xFFFF) { put16(cart + ws, 0xFFFF); put16(cart + ws + 2, dur); ws += 4; break; }
            if (num == 0 || num > s->nsp || nsp >= r->nsp + extra_sp || w > out + out_size - 0x4000) { LOGW(SUB_CORE, "extend_lists: failed at line %d", __LINE__); goto fail; }
            fn = copies[c].fresh ? 0 : mp[num];
            if (!fn && copies[c].like && (rn = retail_step(r, copies[c].like, step)) && same_frame(s, num, r, rn))
            {
                fn = (uint16_t)rn;                /* the retail frame is the same */
                if (!copies[c].fresh) mp[num] = fn;
            }
            if (!fn) {                            /* first use of this frame: copy its record and data */
                uint32_t ro = be32(s->b + s->sp + (num - 1) * 4) - s->base, len, rec = w;
                if (ro >= s->size) { LOGW(SUB_CORE, "extend_lists: failed at line %d", __LINE__); goto fail; }
                len = record_len(s, ro);
                memcpy(cart + rec, s->b + ro, len);
                w += (len + 3) & ~3u;
                for (uint32_t k = 0; k + 20 <= len; k += 20) {   /* a fresh id for each part */
                    if (next_id > ID_LAST) { LOGW(SUB_CORE, "extend_lists: failed at line %d", __LINE__); goto fail; }
                    put16(cart + rec + k + 2, (uint16_t)next_id++);
                }
                for (uint32_t k = 0; k + 20 <= len; k += 20) {
                    uint32_t dp = be32(s->b + ro + k + 16), dl;
                    if (!in_file(s, dp)) continue;
                    dl = data_len(s, dp);
                    if (w + dl > out + out_size) { LOGW(SUB_CORE, "extend_lists: failed at line %d", __LINE__); goto fail; }
                    memcpy(cart + w, s->b + dp - s->base, dl);
                    put32(cart + rec + k + 16, CART + w);
                    w += (dl + 3) & ~3u;
                }
                put32(cart + sp_new + nsp * 4, CART + rec);
                fn = (uint16_t)++nsp;
                if (!copies[c].fresh) mp[num] = fn;
            }
            put16(cart + ws, fn); put16(cart + ws + 2, dur); ws += 4;
        }
        put32(cart + an_new + (dn - 1) * 4, CART + start);
    }
    for (int f = 0; f < SOURCES; f++) free(map[f]);
    m->extras->next_id = next_id;
    {   /* point the game at the new lists */
        uint32_t sub = be32(rb + 0x20) - r->base;
        put32(rb + sub, CART + sp_new);
        put32(rb + sub + 4, CART + an_new);
    }
    *w_end = w;
    LOGI(SUB_CORE, "extended %s: %u more sprites, %u animations (%u bytes at %08X)",
         r->base == FILE_INFO[F_BASE2].base ? FILE_INFO[F_BASE2].name : FILE_INFO[F_BATTLE1].name, (unsigned)(nsp - r->nsp), (unsigned)total, (unsigned)(w - out), (unsigned)(CART + out));
    return first_appended;
fail:
    for (int f = 0; f < SOURCES; f++) free(map[f]);
    return -1;
}

/* ---- Mecha ---------------------------------------------------------------------------------------------------
 * Mecha (character 14) is SBPC's own: a robot with a white helmet, a dark visor with a yellow slit, two antennas
 * swept back, a red chest, white legs, grey arms and fists, red boots. It has White Bomber's moves: its
 * animations are copies of his (base2 231-264 -> 707-740, battle1's figure 483 -> one after the extras'), each
 * frame a fresh record (at least 24 wide, for the antennas) pointing at a raw (type 5) block, drawn when the game first loads frames after the copies are made (draw_mecha): White
 * Bomber's frame is unpacked by the game's own unpacker, then redrawn here (mecha_frame), so nothing of his art
 * is stored in SBPC. */
#define MECHA_SCRATCH 0xFF800u     /* cart: where the unpacker leaves one of White Bomber's frames (to 0x100000) */
#define MECHA_W 32                 /* the largest frame redrawn (the full-body figure, 32x48) */
#define MECHA_H 48
#define MECHA_WHITE_FIGURE FIGURE_FIRST   /* battle1: White Bomber's full-body figure */
#define RGB(r, g, b) (uint16_t)(0x8000 | ((b) >> 3) << 10 | ((g) >> 3) << 5 | ((r) >> 3))
enum { M_OUT = 1, M_WH, M_LG, M_GR, M_R, M_RM, M_RD, M_G, M_K, M_V, M_Y };   /* 12: spare */
static const uint16_t MECHA_PAL[16] = {
    0x8000, RGB(40, 16, 16), RGB(248, 248, 248), RGB(200, 208, 224), RGB(128, 136, 160),    /* outline, white */
    RGB(248, 72, 56), RGB(200, 32, 32), RGB(120, 16, 24),                                   /* red */
    RGB(150, 150, 160), RGB(88, 88, 104), RGB(24, 24, 56), RGB(255, 224, 64), RGB(40, 40, 48), /* grey, visor */
    RGB(200, 120, 32), RGB(80, 80, 80), RGB(64, 64, 64)};
#undef RGB
/* White Bomber's colours: 1 outline, 2-4 blue suit (dark to light), 5, 6, 15 pink (antenna ball, hands, feet),
 * 7 belt, 8-10 white helmet (light to dark), 11 yellow (face, buckle), 12-14 face shading and greys */
static const uint8_t MECHA_FROM[16] = {0, M_OUT, M_RD, M_RM, M_R, 0, 0, M_K, M_WH, M_LG, M_GR, M_Y, 13, 14, 15, 0};
static bool w_pink(int v) { return v == 5 || v == 6 || v == 15; }
static bool w_helm(int v) { return v >= 8 && v <= 10; }
static bool w_face(int v) { return v >= 11 && v <= 13; }

/* Mecha's head, the approved design: rows 5-17 of a 24-pixel-wide frame, as left halves (the right half mirrors
 * them a shade darker). Views: front, back, facing left, facing right. */
#define HEAD_TOP 5
#define HEAD_ROWS 13
#define HEAD_W 24
static const char *const HEAD_PLAIN[HEAD_ROWS] = {"", "", "", "........1111", "......11WWWW", "......1WWWWW",
    ".....1WWWWWW", ".....1WWWWWW", ".....1WWWWWW", ".....1WWWWWW", ".....1WWWWWW", "......1wWWWW", ".......11www"};
static const char *const HEAD_VISOR[3] = {".....1W11111", ".....1W1vvYY", ".....1W11111"};   /* rows 12-14 */
static const char *const HEAD_SIDE[3] = {".....11111111", ".....1vYYvvv1", ".....11111111"};  /* columns 5-12 */
static const struct { int8_t y, x; char c; } HEAD_BLADE[] = {   /* the left antenna */
    {5, 2, '1'}, {6, 2, '1'}, {6, 3, 'R'}, {6, 4, '1'}, {7, 3, '1'}, {7, 4, 'R'}, {7, 5, 'W'}, {7, 6, '1'},
    {8, 4, '1'}, {8, 5, 'R'}, {8, 6, 'W'}, {8, 7, 'W'}, {9, 5, '1'}, {9, 6, '1'}, {9, 7, 'R'}, {9, 8, '1'}, {9, 9, '1'}};
enum { V_FRONT, V_BACK, V_LEFT, V_RIGHT };
static uint8_t mecha_head[4][HEAD_ROWS][HEAD_W];

static int head_code(char c)
{
    static const char codes[] = ".1WwgRrdGkvY";
    const char *p = strchr(codes, c);
    return c && p ? (int)(p - codes) : 0;
}

static char head_shade(char c) { return c == 'W' ? 'w' : c == 'w' ? 'g' : c == 'R' ? 'r' : c == 'r' ? 'd' : c; }

static void head_build(void)
{
    for (int v = 0; v < 4; v++) {
        uint8_t (*g)[HEAD_W] = mecha_head[v];
        memset(g, 0, sizeof mecha_head[v]);
        for (int r = 0; r < HEAD_ROWS; r++)
            for (int x = 0; x < HEAD_W / 2 && HEAD_PLAIN[r][x]; x++) {
                g[r][x] = (uint8_t)head_code(HEAD_PLAIN[r][x]);
                g[r][HEAD_W - 1 - x] = (uint8_t)head_code(head_shade(HEAD_PLAIN[r][x]));
            }
        for (size_t i = 0; i < sizeof HEAD_BLADE / sizeof HEAD_BLADE[0]; i++) {
            int r = HEAD_BLADE[i].y - HEAD_TOP, x = HEAD_BLADE[i].x;
            if (v != V_LEFT) g[r][x] = (uint8_t)head_code(HEAD_BLADE[i].c);          /* facing left: only the back one */
            if (v != V_RIGHT) g[r][HEAD_W - 1 - x] = (uint8_t)head_code(head_shade(HEAD_BLADE[i].c));
        }
        for (int k = 0; k < 3; k++) {
            int r = 12 + k - HEAD_TOP;
            if (v == V_FRONT)
                for (int x = 0; x < HEAD_W / 2; x++) {
                    g[r][x] = (uint8_t)head_code(HEAD_VISOR[k][x]);
                    g[r][HEAD_W - 1 - x] = (uint8_t)head_code(head_shade(HEAD_VISOR[k][x]));
                }
            for (int x = 5; x <= 12 && (v == V_LEFT || v == V_RIGHT); x++) {
                int c = head_code(HEAD_SIDE[k][x]);
                if (v == V_LEFT) g[r][x] = (uint8_t)c;
                else g[r][HEAD_W - 1 - x] = (uint8_t)c;
            }
        }
    }
}

/* One of White Bomber's frames (w x h colour indices) redrawn as Mecha's, mw wide (centred): his body recoloured
 * (red chest, grey belt and arms, white hips and legs, grey fists, red boots) and his head replaced by Mecha's,
 * facing the same way, standing where his stood. Frames without a head (the dying spin) only change colour. */
static void mecha_frame(const uint8_t px[MECHA_H][MECHA_W], uint8_t o[MECHA_H][MECHA_W], int w, int h, int mw)
{
    int top = -1, bot = -1, ht = -1, body = h, belt = -1, feet, off = (mw - w) / 2, a = MECHA_W, b = -1;
    int nface = 0, sumx = 0, lastface = -1, view = V_BACK, dx, dy;
    bool ball = false;
    if (!mecha_head[V_FRONT][0][2]) head_build();
    memset(o, 0, sizeof(uint8_t) * MECHA_H * MECHA_W);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int v = px[y][x];
            if (v) { if (top < 0) top = y; bot = y; }
            if (w_helm(v) && ht < 0) ht = y;
            if (v >= 2 && v <= 4 && body == h) body = y;
        }
    if (top < 0) return;
    for (int y = body; y < h && belt < 0; y++)
        for (int x = 0; x < w; x++)
            if (px[y][x] == 7) { belt = y; break; }
    feet = bot - ((bot - top + 1) / 4 > 4 ? (bot - top + 1) / 4 : 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int v = px[y][x], c = MECHA_FROM[v];
            bool below = belt >= 0 && y > belt;
            if (w_pink(v)) c = y <= feet ? (v == 15 ? M_LG : v == 5 ? M_G : M_K) : (v == 15 ? M_R : v == 5 ? M_RM : M_RD);
            else if (v >= 2 && v <= 4) c = below ? (v == 2 ? M_GR : v == 3 ? M_LG : M_WH) : (v == 2 ? M_RD : v == 3 ? M_RM : M_R);
            else if (w_helm(v) && y >= body && (belt < 0 || y <= belt)) c = v == 10 ? M_K : M_G;   /* arms */
            o[y][x + off] = (uint8_t)c;
        }
    if (ht < 0 || ht > h / 2) return;
    for (int y = 0; y <= ht; y++)
        for (int x = 0; x < w; x++) ball = ball || w_pink(px[y][x]);
    for (int y = ht; y < body; y++)
        for (int x = 0; x < w; x++) {
            if (w_helm(px[y][x])) { if (x < a) a = x; if (x > b) b = x; }
            if (w_face(px[y][x])) { nface++; sumx += x; lastface = y; }
        }
    if (b < 0 || !(ball || (nface && body - ht >= 6))) return;
    if (nface) {
        double cx = (double)sumx / nface, hc = (a + b) / 2.0;
        view = cx - hc < 1.5 && hc - cx < 1.5 ? V_FRONT : cx < hc ? V_LEFT : V_RIGHT;
    }
    /* his head goes (fists raised beside it stay: outline next to pink below the helmet's top) */
    for (int y = 0; y < body; y++)
        for (int x = a - 2 < 0 ? 0 : a - 2; x < w && x <= b + 2; x++) {
            int v = px[y][x];
            bool near_pink = false;
            for (int k = 0; k < 4; k++) {
                int yy = y + (k == 2) - (k == 3), xx = x + (k == 0) - (k == 1);
                near_pink = near_pink || (yy >= ht && yy < h && xx >= 0 && xx < w && w_pink(px[yy][xx]));
            }
            if (y < ht || w_helm(v) || w_face(v) || (v == 5 && y <= lastface) || (v == 1 && !near_pink) || v == 14)
                o[y][x + off] = 0;
        }
    dy = body - 1 - (HEAD_TOP + HEAD_ROWS - 1);
    dx = (int)((a + b) / 2.0 + off - (HEAD_W - 1) / 2.0 + 0.5 + 100) - 100;
    for (int r = 0; r < HEAD_ROWS; r++)
        for (int x = 0; x < HEAD_W; x++) {
            int y = HEAD_TOP + r + dy, xx = x + dx;
            if (mecha_head[view][r][x] && y >= 0 && y < h && xx >= 0 && xx < mw) o[y][xx] = mecha_head[view][r][x];
        }
}


/* Work RAM or cartridge bytes at a guest address, or NULL. */
static uint8_t *mem(saturn *m, uint32_t a)
{
    a &= 0x0FFFFFFFu;
    if (a >= CART && a < CART + CART_SIZE) return m->cart_ram + (a - CART);
    if (a >= 0x00200000u && a < 0x00300000u) return m->wram_l + (a & 0xFFFFF);
    if (a >= 0x06000000u && a < 0x06100000u) return m->wram_h + (a & 0xFFFFF);
    return NULL;
}

/* The graphics file at base: its sprite and animation lists (once extended, in cartridge RAM). */
static bool cart_lists(saturn *m, uint32_t base, uint32_t *spl, uint32_t *anl)
{
    const uint8_t *rb = m->wram_l + (base & 0xFFFFF);
    uint32_t sub = be32(rb + 0x20) - base;
    if (sub > 0x100000u - 8 - (base & 0xFFFFF)) return false;   /* inside low work RAM */
    *spl = be32(rb + sub); *anl = be32(rb + sub + 4);
    return *spl >= CART && *spl < CART + CART_SIZE && *anl >= CART && *anl < CART + CART_SIZE;
}

/* Points the record parts of animations first ... first + count - 1 (copies, in the extended lists of the file at
 * base) at blank raw blocks taken from cart offset *w (up to end), for Mecha's frames. */
static bool raw_blocks(saturn *m, uint32_t base, int first, int count, uint32_t *w, uint32_t end)
{
    uint8_t *cart = m->cart_ram;
    uint32_t spl, anl, raw0 = *w;
    if (!cart_lists(m, base, &spl, &anl)) return false;
    for (int an = first; an < first + count; an++) {
        uint32_t sc = be32(cart + (anl - CART) + (uint32_t)(an - 1) * 4);
        if (sc < CART || sc >= CART + CART_SIZE) return false;
        for (uint32_t o = sc - CART; o + 4 <= CART_SIZE && be16(cart + o) != 0xFFFF; o += 4) {
            uint32_t rec = be32(cart + (spl - CART) + (be16(cart + o) - 1u) * 4);
            if (rec < CART || rec >= CART + CART_SIZE) return false;
            for (uint32_t k = rec - CART; k + 20 <= CART_SIZE && !(be32(cart + k) & 0x80000000u); k += 20) {
                uint32_t sz = be16(cart + k + 8), len = (sz >> 8) * 8 * (sz & 0xFF) / 2, dp = be32(cart + k + 16);
                if (dp >= CART + raw0 && dp < CART + *w) continue;   /* a frame used twice: done */
                if ((sz >> 8) * 8 < HEAD_W) {       /* room for the antennas: 24 wide, still centred */
                    put16(cart + k + 10, (uint16_t)(be16(cart + k + 10) - (HEAD_W - (sz >> 8) * 8) / 2));
                    sz = (HEAD_W / 8) << 8 | (sz & 0xFF);
                    put16(cart + k + 8, (uint16_t)sz);
                    len = HEAD_W * (sz & 0xFF) / 2;
                }
                if (len == 0 || (sz >> 8) * 8 > MECHA_W || (sz & 0xFF) > MECHA_H || *w + 4 + len > end) return false;
                put16(cart + *w, (uint16_t)len);
                put16(cart + *w + 2, 5);
                memset(cart + *w + 4, 0, len);
                put32(cart + k + 16, CART + *w);
                *w += (4 + len + 3) & ~3u;
            }
        }
    }
    return true;
}

static uint32_t guest_call3(sh2_state *s, uint32_t fn, uint32_t r4, uint32_t r5, uint32_t r6);

/* Redraws White Bomber's frame (record at wrec) into Mecha's (mrec, raw blocks). */
static void mecha_record(sh2_state *s, saturn *m, uint32_t wrec, uint32_t mrec)
{
    uint8_t *wr = mem(m, wrec), *mr = mem(m, mrec), *in, *out;
    static uint8_t px[MECHA_H][MECHA_W], o[MECHA_H][MECHA_W];
    for (int part = 0; wr && mr && part < 16 && !(be32(wr) & 0x80000000u) && !(be32(mr) & 0x80000000u);
         part++, wr += 20, mr += 20) {
        uint32_t sz = be16(wr + 8), w = (sz >> 8) * 8, h = sz & 0xFF, len = w * h / 2, wd = be32(wr + 16);
        uint32_t mw = (be16(mr + 8) >> 8) * 8u, mlen = mw * h / 2;
        uint8_t *src = mem(m, wd);
        out = mem(m, be32(mr + 16));
        if (!src || !out || (be16(mr + 8) & 0xFFu) != h || mw < w || mw > MECHA_W || h > MECHA_H || be16(src) != len ||
            be16(out) != mlen)
            continue;
        if (be16(src + 2) == 5) {
            in = src + 4;
        } else {
            if (len > 0x100000u - MECHA_SCRATCH) continue;
            guest_call3(s, m->extras->a->unpack, wd + 4, CART + MECHA_SCRATCH, len);
            in = m->cart_ram + MECHA_SCRATCH;
        }
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++)
                px[y][x] = (uint8_t)(in[(y * w + x) / 2] >> (x % 2 ? 0 : 4) & 15);
        mecha_frame((const uint8_t (*)[MECHA_W])px, o, (int)w, (int)h, (int)mw);
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < mw; x += 2)
                out[4 + (y * mw + x) / 2] = (uint8_t)(o[y][x] << 4 | o[y][x + 1]);
    }
}

/* Mecha's animations (first ...) redrawn from White Bomber's at the same steps (white ..., whose scripts are in the
 * retail list at retail_an), in the file at base. */
static void mecha_anims(sh2_state *s, saturn *m, uint32_t base, uint32_t retail_an, int white, int first, int count)
{
    static uint8_t done[ID_LAST + 1];
    uint32_t spl, anl;
    uint8_t *cart = m->cart_ram;
    if (!cart_lists(m, base, &spl, &anl)) return;
    memset(done, 0, sizeof done);
    for (int k = 0; k < count; k++) {
        uint8_t *wl = mem(m, retail_an + (uint32_t)(white + k - 1) * 4), *ws, *ms;
        if (!wl || !(ws = mem(m, be32(wl))) || !(ms = mem(m, be32(cart + (anl - CART) + (uint32_t)(first + k - 1) * 4))))
            continue;
        for (int i = 0; i < 64; i++, ws += 4, ms += 4) {
            uint32_t wn = be16(ws), mn = be16(ms);
            if (wn == 0xFFFF || mn == 0xFFFF) break;
            if (wn == 0 || mn == 0 || mn > ID_LAST || done[mn]) continue;
            done[mn] = 1;
            mecha_record(s, m, be32(cart + (spl - CART) + (wn - 1) * 4), be32(cart + (spl - CART) + (mn - 1) * 4));
        }
    }
}

/* master1, read from the disc's PROGRAM.BIN (in BOMSS/ on the USA and European discs, at the root on the Japanese
 * ones; its files lie on sector boundaries, each named at +0x2C); NULL when it isn't there. */
#define MASTER1_BASE 0x00254000u
#define MASTER1_SIZE 0x9C000u
static uint8_t *read_master1(saturn *m)
{
    const iso_file *f = m->fs ? iso_find(m->fs, "/BOMSS/PROGRAM.BIN") : NULL;
    if (!f && m->fs) f = iso_find(m->fs, "/PROGRAM.BIN");
    uint8_t head[0x40], *b;
    if (!f) return NULL;
    for (uint32_t o = 0; o + MASTER1_SIZE / 2 <= f->size; o += 2048) {
        uint32_t len = f->size - o < MASTER1_SIZE ? f->size - o : MASTER1_SIZE;
        if (!iso_read(m->fs, f, o, head, sizeof head)) return NULL;
        if (memcmp(head + 0x2C, "master1", 7) != 0 || be32(head) != MASTER1_BASE + 0x34) continue;
        if (!(b = calloc(1, MASTER1_SIZE))) return NULL;
        if (!iso_read(m->fs, f, o, b, len)) { free(b); return NULL; }
        return b;
    }
    return NULL;
}

/* master1's Bomberman has White Bomber's 34 animations, step for step (same lengths and timing). */
static bool master_matches(const gfile *r, const gfile *ms, int first)
{
    if (first <= 0 || (uint32_t)first + ANIM_PER_CHAR - 1 > ms->nan) return false;
    for (int k = 0; k < ANIM_PER_CHAR; k++) {
        uint32_t ro = be32(r->b + r->an + (uint32_t)(ANIM_FIRST + k - 1) * 4) - r->base;
        uint32_t so = be32(ms->b + ms->an + (uint32_t)(first + k - 1) * 4) - ms->base;
        for (;; ro += 4, so += 4) {
            if (ro + 4 > r->size || so + 4 > ms->size) return false;
            if ((be16(r->b + ro) == 0xFFFF) != (be16(ms->b + so) == 0xFFFF) || be16(r->b + ro + 2) != be16(ms->b + so + 2))
                return false;
            if (be16(r->b + ro) == 0xFFFF) break;
        }
    }
    return true;
}

/* base2's extended lists: the extra characters' animations (when on, at their numbers: Ziria and Pretty Bomber's
 * from the imported file, or White Bomber's own frames as stand-ins when it isn't imported (they stay off screen);
 * Mecha's are copies of White Bomber's, redrawn later), then copies of master1's Bomberman (when it was found),
 * each like White Bomber's (shared frames stay his). */
static bool build_base2(saturn *m, extras_state *e)
{
    const uint32_t base = FILE_INFO[F_BASE2].base, size = FILE_INFO[F_BASE2].size;
    uint8_t *rb = m->wram_l + (base & 0xFFFFF);
    gfile r, s, ms;
    const gfile *src[SOURCES] = {NULL, NULL, NULL};
    anim_copy copies[(EXTRAS_COUNT + 1) * ANIM_PER_CHAR];
    int n = 0, total;
    uint32_t w;
    bool chars = e->enabled;
    memset(copies, 0, sizeof copies);
    if (!open_gfile(&r, rb, base, size)) { LOGW(SUB_CORE, "build_base2: open"); return false; }
    total = chars ? ANIM_FIRST + ANIM_PER_CHAR * (EXTRAS_FIRST + EXTRAS_COUNT) - 1 : (int)r.nan;
    if (chars) {
        if (e->chars) {
            if (!open_gfile(&s, e->src[F_BASE2], base, size)) { LOGW(SUB_CORE, "build_base2: open"); return false; }
            src[0] = &s;
        }
        src[2] = &r;
        for (int x = 0; x < EXTRAS_COUNT; x++)
            for (int k = 0; k < ANIM_PER_CHAR; k++, n++) {
                bool own = x != MECHA && e->chars;
                copies[n].from = own ? 0 : 2;
                copies[n].src = own ? ANIM_FIRST + ANIM_PER_CHAR * SOURCE_CHAR[x] + k : ANIM_FIRST + k;
                copies[n].dst = ANIM_FIRST + ANIM_PER_CHAR * (EXTRAS_FIRST + x) + k;
                if (x != MECHA && !own) {   /* a stand-in: White Bomber's own frames, shared with nobody */
                    copies[n].like = ANIM_FIRST + k;
                    copies[n].fresh = true;
                }
            }
    }
    e->master_an = 0;
    if (e->master1 && open_gfile(&ms, e->master1, MASTER1_BASE, MASTER1_SIZE) && master_matches(&r, &ms, e->a->master_anim)) {
        src[1] = &ms;
        for (int k = 0; k < ANIM_PER_CHAR; k++, n++) {
            copies[n].from = 1;
            copies[n].src = e->a->master_anim + k;
            copies[n].dst = total + 1 + k;
            copies[n].like = ANIM_FIRST + k;
        }
        e->master_an = total + 1;
        total += ANIM_PER_CHAR;
    }
    if (!n) return true;
    if (extend_lists(m, &r, src, FILE_INFO[F_BASE2].out, FILE_INFO[F_BASE2].out_size, copies, n, (uint32_t)total, &w) < 0 ||
        (chars && !raw_blocks(m, base, ANIM_FIRST + ANIM_PER_CHAR * (EXTRAS_FIRST + MECHA), ANIM_PER_CHAR, &w,
                              FILE_INFO[F_BASE2].out + FILE_INFO[F_BASE2].out_size))) {
        e->master_an = 0;
        return false;
    }
    e->mecha_drawn = false;
    e->retail_an = base + r.an;
    e->base2_an = be32(rb + (be32(rb + 0x20) - base) + 4);
    return true;
}

/* ---- palettes and colour swaps ----------------------------------------------------------------------------
 * base2's header pointer 1 lists its palettes: u32 count (16), then 16 RGB555 colours each. Character c uses entry
 * c + 4 (the loaders take c, or the entry). Once base2 is in, a copy of the list in cartridge RAM replaces it:
 * the retail entries, the extra characters' two (from the pre-release build), then every colour set. A set
 * recolours groups of a palette's indices (one material each: outfit, hair, ...): each group gets a hue,
 * saturation and middle lightness, and keeps its own light-to-dark spread. */
#define PALS 0xF0000u              /* the palette list and its new entries, in cartridge RAM (to 0xFF000) */
#define PALS_MAX 160

typedef struct { uint8_t idx[6]; int16_t hue; uint8_t sat, mid; } colour_group;   /* sat, mid: percent */
typedef struct { const char *name; colour_group g[3]; } colour_set;
#define G(...) {__VA_ARGS__}
/* White Bomber's last set is the Master Game's Bomberman: master1's own frames (copied into base2's lists, see
 * build_base2) and palette (master1's first), when the disc has them */
#define MASTER_SET "Master"
static const colour_set SETS[16][MAX_SETS - 1] = {
    /* White Bomber */   {{"Yellow", {{G(8, 9, 10), 54, 100, 56}, {G(2, 3, 4), 54, 100, 56}}},
                          {MASTER_SET, {{G(0), 0, 0, 0}}}},
    /* Black Bomber */   {{"Red", {{G(3, 8, 9, 10), 3, 72, 52}}}, {"Blue", {{G(3, 8, 9, 10), 220, 70, 42}}},
                          {"Green", {{G(3, 8, 9, 10), 125, 60, 36}}}},
    /* Miss Honey */     {{"Ivory", {{G(6, 7), 45, 45, 88}, {G(2, 3), 35, 35, 55}}},
                          {"Jeans", {{G(6, 7), 215, 55, 55}, {G(2, 3), 28, 40, 20}}}},
    /* Kotetsu */        {{"Orange", {{G(9, 10, 11), 26, 95, 52}, {G(6, 7), 220, 65, 50}}},
                          {"Green", {{G(9, 10, 11), 110, 70, 50}, {G(6, 7), 348, 75, 42}}}},
    /* Milon */          {{"Pine", {{G(6, 7), 150, 60, 30}}}, {"Yellow", {{G(6, 7), 50, 95, 50}}}},
    /* Master Higgins */ {{"Yellow", {{G(9, 10), 50, 95, 55}, {G(6, 7), 275, 55, 40}}},
                          {"Crimson", {{G(9, 10), 348, 80, 42}, {G(6, 7), 330, 75, 68}}}},
    /* Bonk */           {{"Beige", {{G(9, 10), 35, 45, 62}}}, {"Blue", {{G(9, 10), 215, 75, 50}}}},
    /* Manjimaru */      {{"Blue", {{G(3, 5, 8, 11, 12), 220, 70, 50}, {G(2, 4, 14), 25, 90, 45}}},
                          {"Dark", {{G(3, 5, 8, 11, 12), 250, 20, 22}, {G(2, 4, 14), 348, 75, 35}, {G(9, 10), 0, 0, 75}}}},
    /* Kabuki */         {{"Deep", {{G(5, 6, 7, 14, 15), 230, 85, 35}, {G(11), 50, 95, 50}, {G(12, 13), 28, 55, 25}}},
                          {"Blond", {{G(5, 6, 7, 14, 15), 48, 75, 65}, {G(11), 0, 0, 12}, {G(12, 13), 25, 95, 45}}}},
    /* Kinu */           {{"Sage", {{G(11, 13, 14, 15), 100, 25, 72}, {G(6, 7), 345, 65, 28}, {G(8, 9, 10), 330, 80, 70}}},
                          {"Dark", {{G(11, 13, 14, 15), 240, 15, 22}, {G(6, 7), 280, 55, 35}, {G(8, 9, 10), 0, 0, 75}}}},
    /* Manto */          {{"Grey", {{G(2, 3, 10), 0, 0, 62}}}, {"Dark", {{G(2, 3, 10), 20, 20, 20}}}},
    /* Yuna */           {{"Silver", {{G(7, 8, 10, 12), 0, 0, 72}, {G(2, 14, 15), 0, 0, 30}}},
                          {"Pink", {{G(7, 8, 10, 12), 330, 85, 65}, {G(2, 14, 15), 255, 30, 16}}}},
    /* Ziria */          {{"Dark", {{G(8, 11, 12), 20, 15, 15}, {G(4, 5, 6), 215, 55, 50}, {G(7), 230, 30, 20}}},
                          {"Neon", {{G(4, 5, 6, 8, 11, 12), 100, 100, 55}, {G(7, 9, 10, 14), 0, 0, 8}}}},
    /* Pretty Bomber */  {{"Aqua", {{G(3, 4, 6, 12, 13), 180, 80, 50}}}, {"Orange", {{G(3, 4, 6, 12, 13), 28, 95, 52}}}},
    /* Mecha */          {{"Teal", {{G(5, 6, 7), 172, 78, 40}, {G(2, 3, 4), 190, 10, 76}, {G(8, 9), 220, 8, 32}}},
                          {"Purple", {{G(5, 6, 7), 256, 68, 48}}}},
};
#undef G

static int set_count(int c)
{
    int n = 1;
    while (c >= 0 && c < 16 && n < MAX_SETS && SETS[c][n - 1].name) n++;
    return n;
}

static bool is_master(int c, int k) { return k > 0 && k < set_count(c) && strcmp(SETS[c][k - 1].name, MASTER_SET) == 0; }

/* The sets L / R cycle through: the character's own, then those whose palettes (and for Master, frames) are in. */
static int sets_ready(const extras_state *e, int c)
{
    int n = 1;
    if (c < 0 || c >= 16 || (!e->pal_r4[c][0] && c != 0)) return 1;
    while (n < set_count(c) && e->pal_r4[c][n] && !(is_master(c, n) && !e->master_an)) n++;
    return n;
}

static void to_hls(uint16_t v, double *h, double *l, double *sat)
{
    double r = (v & 31) / 31.0, g = ((v >> 5) & 31) / 31.0, b = ((v >> 10) & 31) / 31.0;
    double mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    *l = (mx + mn) / 2;
    *h = 0;
    *sat = 0;
    if (mx == mn) return;
    double d = mx - mn;
    *sat = *l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
    if (mx == r) *h = (g - b) / d + (g < b ? 6 : 0);
    else if (mx == g) *h = (b - r) / d + 2;
    else *h = (r - g) / d + 4;
    *h *= 60;
}

static double hue_part(double p, double q, double t)
{
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1.0 / 6) return p + (q - p) * 6 * t;
    if (t < 0.5) return q;
    if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
    return p;
}

static uint16_t from_hls(double h, double l, double sat)
{
    double r = l, g = l, b = l;
    if (sat > 0) {
        double q = l < 0.5 ? l * (1 + sat) : l + sat - l * sat, p = 2 * l - q, t = h / 360;
        r = hue_part(p, q, t + 1.0 / 3); g = hue_part(p, q, t); b = hue_part(p, q, t - 1.0 / 3);
    }
    return (uint16_t)(0x8000 | (int)(b * 31 + 0.5) << 10 | (int)(g * 31 + 0.5) << 5 | (int)(r * 31 + 0.5));
}

/* A palette (u32 count, 16 colours) recoloured by a set. */
static void recolour(uint8_t *out, const uint8_t *in, const colour_set *cs)
{
    memcpy(out, in, 0x24);
    for (int k = 0; k < 3; k++) {
        const colour_group *g = &cs->g[k];
        double ls[6], mean = 0;
        int n = 0;
        while (n < 6 && g->idx[n]) n++;
        if (!n) continue;
        for (int i = 0; i < n; i++) {
            double h, sat;
            to_hls(be16(in + 4 + g->idx[i] * 2), &h, &ls[i], &sat);
            mean += ls[i] / n;
        }
        for (int i = 0; i < n; i++) {
            double l = g->mid / 100.0 + ls[i] - mean;
            l = l < 0.04 ? 0.04 : l > 0.97 ? 0.97 : l;
            put16(out + 4 + g->idx[i] * 2, from_hls(g->hue, l, g->sat / 100.0));
        }
    }
}

/* Builds the palette list copy (see above) and points base2 at it. */
static bool build_palettes(saturn *m, extras_state *e)
{
    const uint32_t base = FILE_INFO[F_BASE2].base, size = FILE_INFO[F_BASE2].size;
    uint8_t *rb = m->wram_l + (base & 0xFFFFF), *cart = m->cart_ram;
    uint32_t list = be32(rb + 4), npl = 0, n, w;
    bool chars = e->enabled;
    if (list == CART + PALS) list = e->retail_pl;
    if (list < base || list >= base + size) return false;
    e->retail_pl = list;
    while (npl < 64 && be32(rb + (list - base) + npl * 4) >= base && be32(rb + (list - base) + npl * 4) < base + size) npl++;
    if (npl < 16) return false;
    memset(e->pal_r4, 0, sizeof e->pal_r4);
    n = npl;
    w = PALS + PALS_MAX * 4;
    for (uint32_t i = 0; i < npl; i++) put32(cart + PALS + i * 4, be32(rb + (list - base) + i * 4));
    for (int c = 0; c < 12; c++) e->pal_r4[c][0] = c;
    if (chars) {
        gfile sg = {0};
        uint32_t spl = 0;
        if (e->chars) {
            if (!open_gfile(&sg, e->src[F_BASE2], base, size)) return false;
            spl = be32(sg.b + 4) - base;
        }
        for (int x = 0; x < EXTRAS_COUNT; x++) {
            if (x == MECHA) {                    /* u32 count, 16 colours */
                put32(cart + w, 16);
                for (int i = 0; i < 16; i++) put16(cart + w + 4 + i * 2, MECHA_PAL[i]);
            } else if (e->chars) {
                uint32_t sp = be32(sg.b + spl + (uint32_t)(SOURCE_CHAR[x] + 3) * 4) - base;
                if (spl >= size || sp + 0x24 > size) return false;
                memcpy(cart + w, sg.b + sp, 0x24);
            } else {                             /* not imported: White Bomber's, for the off-screen stand-in */
                uint32_t wp = be32(rb + (list - base) + 4 * 4);
                if (wp < base || wp + 0x24 > base + size) return false;
                memcpy(cart + w, rb + (wp - base), 0x24);
            }
            put32(cart + PALS + n * 4, CART + w);
            w += 0x24;
            e->pal_r4[EXTRAS_FIRST + x][0] = (int)++n - 4;
        }
    }
    for (int c = 0; c < 16; c++) {
        uint32_t own;
        if (!e->pal_r4[c][0] && c != 0) continue;
        own = be32(cart + PALS + (uint32_t)(e->pal_r4[c][0] + 3) * 4);
        for (int k = 1; k < set_count(c) && n < PALS_MAX; k++) {
            const uint8_t *in = own >= CART ? cart + (own - CART) : m->wram_l + (own & 0xFFFFF);
            if (strcmp(SETS[c][k - 1].name, MASTER_SET) == 0) {   /* master1's first palette */
                uint32_t ml, mp;
                if (!e->master1 || (ml = be32(e->master1 + 4) - MASTER1_BASE) + 4 > MASTER1_SIZE ||
                    (mp = be32(e->master1 + ml) - MASTER1_BASE) + 0x24 > MASTER1_SIZE)
                    break;
                memcpy(cart + w, e->master1 + mp, 0x24);
            } else {
                recolour(cart + w, in, &SETS[c][k - 1]);
            }
            put32(cart + PALS + n * 4, CART + w);
            w += 0x24;
            e->pal_r4[c][k] = (int)++n - 4;
        }
    }
    put32(rb + 4, CART + PALS);
    LOGI(SUB_CORE, "colour swaps: %u palettes (%u new)", (unsigned)n, (unsigned)(n - npl));
    return true;
}

/* Palette r4 + 4 of our list (16 colours) straight into colour bank `bank`. */
static void put_palette(saturn *m, int r4, uint32_t bank)
{
    int mode = (m->vdp2_regs[0x0E] >> 4) & 3;
    const uint8_t *pal;
    uint32_t p = be32(m->cart_ram + PALS + (uint32_t)(r4 + 3) * 4);
    pal = p >= CART ? m->cart_ram + (p - CART) : m->wram_l + (p & 0xFFFFF);
    for (uint32_t i = 0; i < 16; i++) {
        uint16_t v = be16(pal + 4 + i * 2);
        if (mode >= 2) {   /* 32-bit colours */
            uint8_t *o = m->vdp2_cram + ((bank + i) & 0x3FF) * 4;
            o[0] = (uint8_t)(v >> 8 & 0x80); o[1] = (uint8_t)((v & 31) << 3);
            o[2] = (uint8_t)((v >> 5 & 31) << 3); o[3] = (uint8_t)((v >> 10 & 31) << 3);
        } else {
            put16(m->vdp2_cram + ((bank + i) & (mode == 0 ? 0x3FF : 0x7FF)) * 2, v);
        }
    }
}

/* A character's palette for its current colour set straight into its select-screen colour bank. */
static void show_colour(saturn *m, extras_state *e, int c)
{
    int x = c - EXTRAS_FIRST, r4 = e->pal_r4[c][e->colour[c]];
    if (!r4 && c != 0) return;
    put_palette(m, r4, x >= 0 ? EXTRA_BANK[x] : FIGURE_BANK + 16u * (uint32_t)c);
}

/* ---- English name plates (USA, Europe) ---------------------------------------------------------------------
 * The pre-release build only has Japanese plates, so the other versions get plates drawn here in the retail
 * ones' style: 80x16, 4 bits a pixel, letters filled with colour 10 and outlined with 15 (14 at the corners) on
 * 1, inside the same frame. Short names use the wide lettering (3-pixel strokes, like KABUKI), long ones the
 * condensed one (like MASTER HIGINS). These letter shapes are SBPC's own. */
typedef struct { char ch; const char *rows[10]; } glyph;
static const glyph WIDE_FONT[] = {
    {'Z', {"aaaaaaaaa", "aaaaaaaaa", ".....aaaa", "....aaaa.", "...aaaa..", "..aaaa...", ".aaaa....", "aaaa.....",
           "aaaaaaaaa", "aaaaaaaaa"}},
    {'I', {"aaa", "aaa", "aaa", "aaa", "aaa", "aaa", "aaa", "aaa", "aaa", "aaa"}},
    {'R', {"aaaaaaaa.", "aaaaaaaaa", "aaa...aaa", "aaa...aaa", "aaaaaaaaa", "aaaaaaaa.", "aaa.aaaa.", "aaa..aaaa",
           "aaa...aaa", "aaa...aaa"}},
    {'A', {"..aaaaa..", ".aaaaaaa.", "aaa...aaa", "aaa...aaa", "aaa...aaa", "aaa...aaa", "aaaaaaaaa", "aaaaaaaaa",
           "aaa...aaa", "aaa...aaa"}},
    {'M', {"aaa...aaa", "aaaa.aaaa", "aaaaaaaaa", "aaaaaaaaa", "aaa.a.aaa", "aaa...aaa", "aaa...aaa", "aaa...aaa",
           "aaa...aaa", "aaa...aaa"}},
    {'E', {"aaaaaaaa", "aaaaaaaa", "aaa.....", "aaa.....", "aaaaaaa.", "aaaaaaa.", "aaa.....", "aaa.....", "aaaaaaaa",
           "aaaaaaaa"}},
    {'C', {".aaaaaaa.", "aaaaaaaaa", "aaa....aa", "aaa......", "aaa......", "aaa......", "aaa......", "aaa....aa",
           "aaaaaaaaa", ".aaaaaaa."}},
    {'H', {"aaa...aaa", "aaa...aaa", "aaa...aaa", "aaa...aaa", "aaaaaaaaa", "aaaaaaaaa", "aaa...aaa", "aaa...aaa",
           "aaa...aaa", "aaa...aaa"}},
    {'\001', {"......aa.", "......aa.", "aa....aa.", ".aaa.aa..", "...aaa...", "...aaaa..", "..aa..aa.", ".aa....aa",
              "aa.......", "a........"}},                                       /* me */
    {'\002', {"...aa....", "...aa....", "aaaaaaaaa", "aaaaaaaaa", "...aa..aa", "...aa..aa", "..aa...aa", "..aa...aa",
              ".aa..aaaa", "aa...aaa."}},                                       /* ka */
};
static const glyph CONDENSED_FONT[] = {
    {'P', {"aaaa.", "aaaaa", "aa.aa", "aa.aa", "aaaaa", "aaaa.", "aa...", "aa...", "aa...", "aa..."}},
    {'R', {"aaaa.", "aaaaa", "aa.aa", "aa.aa", "aaaa.", "aaaaa", "aa.aa", "aa.aa", "aa.aa", "aa.aa"}},
    {'E', {"aaaa", "aaaa", "aa..", "aa..", "aaa.", "aaa.", "aa..", "aa..", "aaaa", "aaaa"}},
    {'T', {"aaaaa", "aaaaa", ".aa..", ".aa..", ".aa..", ".aa..", ".aa..", ".aa..", ".aa..", ".aa.."}},
    {'Y', {"aa.aa", "aa.aa", "aa.aa", "aa.aa", "aaaaa", ".aaa.", "..a..", "..a..", "..a..", "..a.."}},
    {'B', {"aaaa.", "aaaaa", "aa.aa", "aa.aa", "aaaa.", "aaaaa", "aa.aa", "aa.aa", "aaaaa", "aaaa."}},
    {'O', {".aaa.", "aaaaa", "aa.aa", "aa.aa", "aa.aa", "aa.aa", "aa.aa", "aa.aa", "aaaaa", ".aaa."}},
    {'M', {"aa...aa", "aaa.aaa", "aaaaaaa", "aaaaaaa", "aa.a.aa", "aa.a.aa", "aa...aa", "aa...aa", "aa...aa", "aa...aa"}},
};
static const struct { const char *text; bool wide; } PLATE_TEXT[EXTRAS_COUNT] = {
    {"ZIRIA", true}, {"PRETTY BOMBER", false}, {"MECHA", true}};
#define MECHA_KANA "\001\002"     /* the Japanese plate: me, ka (WIDE_FONT's \001 and \002) */

#define PLATE_W 80
#define PLATE_H 16

/* The packed data of a plate's 80x16 part: u16 size, u16 type 5 (raw), then 4-bit pixels. */
static uint32_t draw_plate(uint8_t *out, const char *text, bool wide)
{
    const glyph *font = wide ? WIDE_FONT : CONDENSED_FONT;
    int nfont = wide ? (int)(sizeof WIDE_FONT / sizeof WIDE_FONT[0]) : (int)(sizeof CONDENSED_FONT / sizeof CONDENSED_FONT[0]);
    int sep = wide ? 3 : 1, ncols = 0, x0;
    bool cols[PLATE_W][10], fill[PLATE_H][PLATE_W];
    uint8_t img[PLATE_H][PLATE_W];
    bool first = true;
    memset(cols, 0, sizeof cols);
    memset(fill, 0, sizeof fill);
    for (const char *c = text; *c && ncols < PLATE_W; c++) {
        const glyph *g = NULL;
        if (*c == ' ') { ncols += 3; first = true; continue; }
        for (int i = 0; i < nfont; i++) if (font[i].ch == *c) g = &font[i];
        if (!g) continue;
        if (!first) ncols += sep;
        for (int x = 0; g->rows[0][x] && ncols < PLATE_W; x++, ncols++)
            for (int y = 0; y < 10; y++) cols[ncols][y] = g->rows[y][x] == 'a';
        first = false;
    }
    x0 = 3 + (74 - ncols) / 2;
    for (int i = 0; i < ncols; i++)
        for (int y = 0; y < 10; y++)
            if (cols[i][y] && x0 + i >= 3 && x0 + i < 77) fill[4 + y][x0 + i] = true;
    for (int y = 0; y < PLATE_H; y++)
        for (int x = 0; x < PLATE_W; x++) {
            uint8_t v = 1;
            if (y == 0 || x == 0 || x == PLATE_W - 1) v = 15;
            else if (y == 1) v = x == PLATE_W - 2 ? 1 : 11;
            else if (x == 1) v = 11;
            else if (x == PLATE_W - 2) v = 14;
            else if (y >= 3 && y <= 14) {
                bool n4 = fill[y][x + 1] || fill[y][x - 1] || fill[y + 1][x] || fill[y - 1][x];
                bool n8 = fill[y + 1][x + 1] || fill[y + 1][x - 1] || fill[y - 1][x + 1] || fill[y - 1][x - 1];
                v = fill[y][x] ? 10 : n4 ? 15 : n8 ? 14 : 1;
            }
            img[y][x] = v;
        }
    put16(out, PLATE_W * PLATE_H / 2);
    put16(out + 2, 5);
    for (int y = 0; y < PLATE_H; y++)
        for (int x = 0; x < PLATE_W; x += 2)
            out[4 + (y * PLATE_W + x) / 2] = (uint8_t)(img[y][x] << 4 | img[y][x + 1]);
    return 4 + PLATE_W * PLATE_H / 2;
}

static bool build_battle1(saturn *m, extras_state *e)
{
    const uint32_t base = FILE_INFO[F_BATTLE1].base, size = FILE_INFO[F_BATTLE1].size;
    gfile r, s;
    const gfile *src[SOURCES] = {e->chars ? &s : NULL, &r, NULL};
    anim_copy copies[EXTRAS_COUNT * 2];
    uint32_t w;
    int first;
    if (!open_gfile(&r, m->wram_l + (base & 0xFFFFF), base, size) ||
        (e->chars && !open_gfile(&s, e->src[F_BATTLE1], base, size))) {
        LOGW(SUB_CORE, "build_battle1: open"); return false; }
    memset(copies, 0, sizeof copies);
    for (int x = 0; x < EXTRAS_COUNT; x++) {   /* the name plates, then the figures (not imported: none for Ziria
                                                  and Pretty Bomber, who stay off screen) */
        /* Mecha: Ziria's plate, or White Bomber's when Ziria isn't imported (a fresh copy, lettered below), and
         * White Bomber's figure (from battle1, redrawn) */
        copies[x].from = x == MECHA && !e->chars ? 1 : 0;
        copies[x].src = x == MECHA ? (e->chars ? SOURCE_PLATE[0] : RETAIL_PLATE) : SOURCE_PLATE[x];
        copies[x].fresh = x == MECHA;
        copies[EXTRAS_COUNT + x].from = x == MECHA ? 1 : 0;
        copies[EXTRAS_COUNT + x].src = x == MECHA ? MECHA_WHITE_FIGURE : FIGURE_FIRST + SOURCE_CHAR[x];
    }
    first = extend_lists(m, &r, src, FILE_INFO[F_BATTLE1].out, FILE_INFO[F_BATTLE1].out_size, copies, EXTRAS_COUNT * 2, 0, &w);
    if (first <= 0) { LOGW(SUB_CORE, "build_battle1: lists"); return false; }
    for (int x = 0; x < EXTRAS_COUNT; x++) {
        e->plate_anim[x] = first + x;
        e->figure_anim[x] = first + EXTRAS_COUNT + x;
    }
    e->b1_retail_an = base + r.an;
    if (!raw_blocks(m, base, e->figure_anim[MECHA], 1, &w, FILE_INFO[F_BATTLE1].out + FILE_INFO[F_BATTLE1].out_size))
        return false;
    e->mecha_drawn = false;
    {
        /* English plates, and Mecha's (in katakana on the Japanese version): the copied plate's text part (80x16)
         * shows a drawn one instead */
        bool jpn = strcmp(e->a->id, "jpn") == 0;
        uint8_t *rb = m->wram_l + (base & 0xFFFFF);
        uint32_t sub = be32(rb + 0x20) - base, splist = be32(rb + sub), anlist = be32(rb + sub + 4);
        for (int x = 0; x < EXTRAS_COUNT; x++) {
            uint32_t script = be32(m->cart_ram + (anlist - CART) + (uint32_t)(first + x - 1) * 4);
            uint32_t num = be16(m->cart_ram + (script - CART)), rec;
            if ((jpn || !e->chars) && x != MECHA) continue;
            if (splist < CART || num == 0 || num == 0xFFFF) { LOGW(SUB_CORE, "build_battle1: plate %d has no frame", x); return false; }
            rec = be32(m->cart_ram + (splist - CART) + (num - 1) * 4);
            if (rec < CART || rec >= CART + CART_SIZE || be16(m->cart_ram + (rec - CART) + 8) != ((PLATE_W / 8) << 8 | PLATE_H) ||
                w + 0x400 > FILE_INFO[F_BATTLE1].out + FILE_INFO[F_BATTLE1].out_size) {
                LOGW(SUB_CORE, "build_battle1: plate %d's frame isn't an 80x16 text part (%04X)", x,
                     rec >= CART && rec < CART + CART_SIZE ? be16(m->cart_ram + (rec - CART) + 8) : 0u);
                return false;
            }
            w = (w + 3) & ~3u;
            put32(m->cart_ram + (rec - CART) + 16, CART + w);
            w += draw_plate(m->cart_ram + w, jpn ? MECHA_KANA : PLATE_TEXT[x].text, PLATE_TEXT[x].wide);
        }
    }
    return true;
}

/* ---- character select ------------------------------------------------------------------------------------ */

static bool unlocked(const saturn *m)
{
    return (be32(m->wram_h + (m->extras->a->unlock & 0xFFFFF)) & m->extras->a->unlock_bit) != 0;
}

static int extra_index(int c) { return c >= EXTRAS_FIRST && c < EXTRAS_FIRST + EXTRAS_COUNT ? c - EXTRAS_FIRST : -1; }

/* Left to right on the select screen (all 15): characters 0-5, Ziria, 6-11, Pretty Bomber, Mecha. */
static const int8_t VISUAL_ORDER[15] = {0, 1, 2, 3, 4, 5, 12, 6, 7, 8, 9, 10, 11, 13, 14};

/* The characters on the select screen, left to right. */
static int order(const saturn *m, int *out)
{
    int n = 0;
    for (int v = 0; v < 15; v++) {
        int c = VISUAL_ORDER[v], x = extra_index(c);
        if (c < 10 || (c < 12 && unlocked(m)) || x == MECHA || (x >= 0 && m->extras->chars)) out[n++] = c;
    }
    return n;
}

/* Where character c stands left to right (-1: before the first, 99: after the last, as the game's cursor asks). */
static int rank(int c)
{
    for (int v = 0; v < 15; v++)
        if (VISUAL_ORDER[v] == c) return v;
    return c < 0 ? -1 : 99;
}

static void taken(const saturn *m, bool *t)
{
    const extras_addrs *a = m->extras->a;
    int players = m->wram_h[a->count & 0xFFFFF];
    memset(t, 0, 16);
    for (int j = 0; j < players && j < 12; j++)
        if (m->wram_h[(a->flags & 0xFFFFF) + (uint32_t)j] & 3) {
            int c = m->wram_h[(a->picks & 0xFFFFF) + (uint32_t)j];
            if (c < 16) t[c] = true;
        }
}

/* The next free character after cur in select order (-1: from the start), or -1. */
static int sel_next(const saturn *m, int cur)
{
    int ord[16], n = order(m, ord), i = 0;
    bool t[16];
    taken(m, t);
    while (i < n && rank(ord[i]) <= rank(cur)) i++;
    for (; i < n; i++)
        if (!t[ord[i]]) return ord[i];
    return -1;
}

/* The previous free character before cur in select order (cur past the end: from the end), or -1. */
static int sel_prev(const saturn *m, int cur)
{
    int ord[16], n = order(m, ord), i = n - 1;
    bool t[16];
    taken(m, t);
    while (i >= 0 && rank(ord[i]) >= rank(cur)) i--;
    for (; i >= 0; i--)
        if (!t[ord[i]]) return ord[i];
    return -1;
}

/* The select screen's pedestals, by character: centre x and row (0 front, y 188; 1 back, y 172).
 * All 15 (the approved layout): front and back alternate left to right: characters 0-5, Ziria, 6-11, Pretty
 * Bomber, Mecha, moved 10 left from where they were first drawn so Mecha's pedestal clears the stadium's right wall
 * (x ~312) with the same margin as the left (wall ~80). */
static const int16_t LAYOUT15[15][2] = {
    {99, 0}, {113, 1}, {127, 0}, {141, 1}, {155, 0}, {169, 1}, {194, 1}, {205, 0}, {219, 1}, {233, 0},
    {247, 1}, {261, 0}, {180, 0}, {275, 1}, {289, 0}};
/* Any other count (13: without Ziria and Pretty Bomber): left to right in the same order, evenly spaced around
 * the same centre, rows alternating from the front. Characters not shown stand off screen. */
#define LAYOUT_CENTRE 194
#define LAYOUT_HIDDEN (-80)

static void write_layout(saturn *m)
{
    uint8_t *t = m->cart_ram + LAYOUT;
    int ord[16], n = order(m, ord), step = n <= 12 ? 16 : n == 13 ? 15 : 14;
    for (int c = 0; c < 15; c++) {
        put16(t + c * 4, (uint16_t)(n == 15 ? LAYOUT15[c][0] : LAYOUT_HIDDEN));
        put16(t + c * 4 + 2, (uint16_t)(n == 15 ? LAYOUT15[c][1] : 0));
    }
    if (n == 15) return;
    for (int i = 0; i < n; i++) {
        put16(t + ord[i] * 4, (uint16_t)(LAYOUT_CENTRE - (n - 1) * step / 2 + i * step));
        put16(t + ord[i] * 4 + 2, (uint16_t)(i & 1));
    }
}

/* ---- hooks ------------------------------------------------------------------------------------------------ */

/* Runs a game function to its return from a hook, with r4 as its argument, keeping the caller's registers. */
#define PAD_L 0x0008u              /* the game's pad bits (Right 0x8000, Left 0x4000, ...) */
#define PAD_R 0x0080u
#define CALL_RETURN 0x06000FF0u    /* an address the game never runs: the nested call ends there */
static uint32_t guest_call3(sh2_state *s, uint32_t fn, uint32_t r4, uint32_t r5, uint32_t r6)
{
    uint32_t r[16], pr = s->pr, pc = s->pc, gbr = s->gbr, mach = s->mach, macl = s->macl, r0;
    int guard = 0;
    memcpy(r, s->r, sizeof r);
    s->r[4] = r4;
    s->r[5] = r5;
    s->r[6] = r6;
    s->pr = CALL_RETURN;
    s->pc = fn;
    while (s->pc != CALL_RETURN && guard++ < 1000) {
        if (s->cycles <= 0) s->cycles = 1000;
        rt_run_until(s, CALL_RETURN);
    }
    if (s->pc != CALL_RETURN)
        LOGW(SUB_CORE, "extra characters: %08X didn't return", (unsigned)fn);
    r0 = s->r[0];
    memcpy(s->r, r, sizeof r);
    s->pr = pr; s->pc = pc; s->gbr = gbr; s->mach = mach; s->macl = macl;
    return r0;
}

static uint32_t guest_call2(sh2_state *s, uint32_t fn, uint32_t r4, uint32_t r5) { return guest_call3(s, fn, r4, r5, 0); }
static uint32_t guest_call(sh2_state *s, uint32_t fn, uint32_t r4) { return guest_call3(s, fn, r4, 0, 0); }

static uint32_t fn_addr(const extras_addrs *a, int i)
{
    switch (i) {
    case H_PLAYER_PALETTE: return a->player_palette;
    case H_LOAD_PALETTE: return a->load_palette;
    case H_SEL_INPUT: return a->sel_input;
    case H_SEL_NEXT: return a->sel_next;
    case H_SEL_PREV: return a->sel_prev;
    case H_SEL_PREV_WRAP: return a->sel_prev_wrap;
    case H_SET_ANIM: return a->set_anim;
    case H_SET_POS: return a->set_pos;
    case H_LOAD_ANIM: return a->load_anim;
    default: return a->voice_fn;
    }
}

/* While Manto and Yuna are locked nobody sees them: their frames don't take VDP1 memory (the select screen fills
 * it with 12 characters' figures). Only in base2's bank: animation numbers are per file. */
static bool locked_unloaded(saturn *m, int anim)
{
    const extras_addrs *a = m->extras->a;
    int c = (anim - ANIM_FIRST) / ANIM_PER_CHAR;
    return anim >= ANIM_FIRST && (c == 10 || c == 11) && !unlocked(m) &&
           be32(m->wram_h + (a->cur_bank & 0xFFFFF)) == be32(m->wram_l + 0x20);
}

/* base2's extended list is the one in use (not another mode's base2, or a reload). */
static bool base2_extended(saturn *m, const extras_state *e)
{
    uint32_t sub = be32(m->wram_l + 0x20);
    return e->base2_an && sub >= 0x00200000u && sub < 0x00254000u && be32(m->wram_l + (sub & 0xFFFFF) + 4) == e->base2_an;
}

/* White Bomber's animations (231-264) in base2's extended list: the Master copies while his set is Master, else
 * his own. Returns whether they changed. */
static bool master_sprites(saturn *m, extras_state *e)
{
    bool master = is_master(0, e->colour[0]) && e->master_an, changed = false;
    uint8_t *an;
    if (!e->master_an || !base2_extended(m, e)) return false;
    an = m->cart_ram + (e->base2_an - CART);
    for (int k = 0; k < ANIM_PER_CHAR; k++) {
        uint32_t i = (uint32_t)(ANIM_FIRST + k - 1), want;
        want = master ? be32(an + (uint32_t)(e->master_an + k - 1) * 4) : be32(m->wram_l + (e->retail_an & 0xFFFFF) + i * 4);
        if (be32(an + i * 4) != want) { put32(an + i * 4, want); changed = true; }
    }
    return changed;
}


/* White Bomber's set changed on the select screen: point his animations at the other frames, load them (from
 * base2's bank), and restart the objects playing the old ones. set_anim (object index, animation) does nothing
 * when the object already has that animation number (+50), so that is cleared first; objects are 84 bytes, in
 * the array set_anim reads (its literal at set_anim + 2, which points at +50 of object 0). */
static void swap_figure(sh2_state *s, saturn *m, extras_state *e)
{
    const extras_addrs *a = e->a;
    uint32_t old[ANIM_PER_CHAR], bank, lit, objs;
    uint16_t insn = be16(m->wram_h + ((a->set_anim + 2) & 0xFFFFF));
    uint8_t *an;
    if (!e->master_an || !base2_extended(m, e)) return;
    an = m->cart_ram + (e->base2_an - CART);
    for (int k = 0; k < ANIM_PER_CHAR; k++) old[k] = be32(an + (uint32_t)(ANIM_FIRST + k - 1) * 4);
    if (!master_sprites(m, e)) return;
    bank = be32(m->wram_h + (a->cur_bank & 0xFFFFF));
    put32(m->wram_h + (a->cur_bank & 0xFFFFF), be32(m->wram_l + 0x20));
    for (int k = 0; k < ANIM_PER_CHAR; k++) guest_call(s, a->load_anim, (uint32_t)(ANIM_FIRST + k));
    put32(m->wram_h + (a->cur_bank & 0xFFFFF), bank);
    if ((insn & 0xFF00) != 0xD000) return;        /* mov.l @(disp,pc),r0 */
    lit = ((a->set_anim + 2 + 4) & ~3u) + (insn & 0xFFu) * 4;
    objs = be32(m->wram_h + (lit & 0xFFFFF)) - 50;
    if (objs < 0x06000000u || objs >= 0x060F0000u) return;
    for (uint32_t i = 0; i < 128; i++) {
        uint8_t *o = m->wram_h + ((objs + i * 84) & 0xFFFFF);
        int anim = be16(o + 50), k = anim - ANIM_FIRST;
        if (k < 0 || k >= ANIM_PER_CHAR || be32(o + 52) != old[k]) continue;
        put16(o + 50, 0);
        guest_call2(s, a->set_anim, i, (uint32_t)anim);
    }
}

/* Mecha wins with White Bomber's voice: the clip from the voice function's table (its literal, loaded by the
 * mov.l at +0x18; entry 0). */
static uint32_t mecha_voice(saturn *m)
{
    const extras_addrs *a = m->extras->a;
    uint16_t insn = be16(m->wram_h + ((a->voice_fn + 0x18) & 0xFFFFF));
    uint32_t lit = ((a->voice_fn + 0x18 + 4) & ~3u) + (insn & 0xFFu) * 4u, t;
    if ((insn & 0xFF00) != 0xD000) return (uint32_t)a->voices[0];
    t = be32(m->wram_h + (lit & 0xFFFFF));
    return t >= 0x06000000u && t < 0x06100000u ? be32(m->wram_h + (t & 0xFFFFF)) : (uint32_t)a->voices[0];
}

/* Mecha's frames, drawn once both battle files are extended (the game is between calls here: the unpacker is free). */
/* ---- Mecha's frames as PNG files -----------------------------------------------------------------------------
 * For development only: in the repository layout (the program in SBPC/builds), SBPC/recompiled/sprites/mecha/
 * (git-ignored) holds every frame of Mecha's as a PNG in its own colours, transparent where nothing is drawn, to
 * redraw in a paint program. Other installs (releases, RecompLauncher, the deep test's copy) neither write nor read
 * them, and Ziria and Pretty Bomber stay as the disc has them. Right after Mecha is drawn, each frame is written out
 * if its file isn't there, and read back in if it is and differs: each pixel takes the palette colour it matches
 * (the index it had, when that colour is the same), or the nearest; a file of another size is left out (logged).
 * Files: anim<NN>-<step>.png for the battle animations (NN 00-33, White Bomber's order), -<part> after the first
 * part of a frame of several, and figure.png for the results screen's full-body figure; a frame used again (one of
 * White Bomber's frames used again) keeps its first name. */
#define SPRITE_SEEN_MAX 1024
#define SPRITE_CHAR MECHA         /* only SBPC's own character */

typedef struct {
    saturn *m;
    int written, read, skipped;
    char dir[SBPC_PATH_MAX];
    uint32_t rgb[16];               /* the character's palette, 0xAARRGGBB (index 0: transparent) */
    int nseen, ndone;
    struct { uint32_t key; char name[24]; } seen[SPRITE_SEEN_MAX];
    uint32_t done[SPRITE_SEEN_MAX];   /* the records done (a frame used at several steps is one record) */
} sprite_job;

/* A part's pixels (w x h colour indices) from its raw block (Mecha's all are, see raw_blocks); false if it isn't. */
static uint8_t *part_pixels(sprite_job *j, uint32_t data, int w, int h, uint8_t *px)
{
    uint8_t *blk = mem(j->m, data);
    if (!blk || be16(blk) != (uint32_t)(w * h / 2) || be16(blk + 2) != 5) return NULL;
    for (int i = 0; i < w * h; i++) px[i] = (uint8_t)(blk[4 + i / 2] >> (i % 2 ? 0 : 4) & 15);
    return blk;
}

/* One record part (the 20 bytes at k), its file named name. */
static void sprite_part(sprite_job *j, uint8_t *k, const char *name, bool first)
{
    static uint8_t px[256 * 64];
    static uint32_t argb[256 * 64];
    char path[SBPC_PATH_MAX], file[40];
    uint32_t size = be16(k + 8), *in = NULL;
    int w = (int)(size >> 8) * 8, h = (int)(size & 0xFF), iw = 0, ih = 0;
    uint8_t *blk;
    if (w == 0 || h == 0 || w * h > (int)sizeof px || !(blk = part_pixels(j, be32(k + 16), w, h, px))) return;
    snprintf(file, sizeof file, "%s.png", name);
    if (!fs_join(path, j->dir, file)) return;
    if (!fs_is_file(path)) {
        if (!first) return;
        for (int i = 0; i < w * h; i++) argb[i] = j->rgb[px[i]];
        if (png_write_alpha(path, argb, w, h)) j->written++;
        return;
    }
    if (!png_read(path, &in, &iw, &ih)) { LOGW(SUB_CORE, "sprites: %s isn't a PNG this can read", path); j->skipped++; return; }
    if (iw != w || ih != h) {
        if (first) LOGW(SUB_CORE, "sprites: %s is %dx%d, the frame %dx%d; left out", path, iw, ih, w, h);
        j->skipped++;
        free(in);
        return;
    }
    static uint8_t was[256 * 64];
    memcpy(was, px, (size_t)(w * h));
    for (int i = 0; i < w * h; i++) {
        uint32_t c = in[i];
        int best = 0, bd = 1 << 30;
        if (c >> 24 >= 128) {
            if ((j->rgb[px[i]] & 0xFFFFFF) == (c & 0xFFFFFF) && px[i]) continue;   /* its own colour: keep the index */
            for (int q = 1; q < 16; q++) {
                int dr = (int)(c >> 16 & 255) - (int)(j->rgb[q] >> 16 & 255), dg = (int)(c >> 8 & 255) - (int)(j->rgb[q] >> 8 & 255);
                int db = (int)(c & 255) - (int)(j->rgb[q] & 255), d = dr * dr + dg * dg + db * db;
                if (d < bd) { bd = d; best = q; }
            }
        }
        px[i] = (uint8_t)best;
    }
    free(in);
    if (memcmp(was, px, (size_t)(w * h)) == 0) return;   /* the frame as it is */
    for (int i = 0; i < w * h / 2; i++) blk[4 + i] = (uint8_t)(px[i * 2] << 4 | px[i * 2 + 1]);
    j->read++;
}

/* Animation an of the file at base (extended lists in the cart): each step's record parts. White (0 for Ziria and
 * Pretty Bomber): White Bomber's animation in the retail list at retail_an, whose frames key Mecha's. */
static void sprite_anim(sprite_job *j, uint32_t base, int an, uint32_t retail_an, int white, const char *stem)
{
    uint32_t spl, anl;
    uint8_t *cart = j->m->cart_ram, *sc, *ws = NULL;
    if (!cart_lists(j->m, base, &spl, &anl) || !(sc = mem(j->m, be32(cart + (anl - CART) + (uint32_t)(an - 1) * 4)))) return;
    if (white) {
        uint8_t *wl = mem(j->m, retail_an + (uint32_t)(white - 1) * 4);
        if (!wl || !(ws = mem(j->m, be32(wl)))) return;
    }
    for (int step = 0; step < 64; step++, sc += 4) {
        uint32_t num = be16(sc), key, rec;
        uint8_t *k;
        if (num == 0xFFFF || (ws && be16(ws + step * 4) == 0xFFFF)) break;
        bool again = false;
        if (num == 0 || !(k = mem(j->m, rec = be32(cart + (spl - CART) + (num - 1) * 4)))) continue;
        for (int i = 0; i < j->ndone && !again; i++) again = j->done[i] == rec;
        if (again || j->ndone >= SPRITE_SEEN_MAX) continue;
        j->done[j->ndone++] = rec;
        key = ws ? be32(cart + (spl - CART) + (be16(ws + step * 4) - 1u) * 4) : rec;   /* Mecha: White's record */
        for (int part = 0; part < 16 && !(be32(k) & 0x80000000u); part++, k += 20) {
            const char *name = NULL;
            bool first = false;
            for (int i = 0; i < j->nseen && !name; i++)
                if (j->seen[i].key == key + (uint32_t)part) name = j->seen[i].name;
            if (!name && j->nseen < SPRITE_SEEN_MAX) {
                char *n = j->seen[j->nseen].name;
                j->seen[j->nseen++].key = key + (uint32_t)part;
                if (part) snprintf(n, sizeof j->seen[0].name, "%s-%d-%d", stem, step, part);
                else if (strcmp(stem, "figure") == 0 && step == 0) snprintf(n, sizeof j->seen[0].name, "figure");
                else snprintf(n, sizeof j->seen[0].name, "%s-%d", stem, step);
                name = n;
                first = true;
            }
            if (name) sprite_part(j, k, name, first);
        }
    }
}

static void sprite_files(saturn *m, extras_state *e)
{
    static sprite_job j;
    const char *games = paths_games_dir();   /* SBPC/games: set only in the repository layout */
    char repo[SBPC_PATH_MAX], rec[SBPC_PATH_MAX], root[SBPC_PATH_MAX];
    if (!games || !fs_dirname(repo, games) || !fs_join(rec, repo, "recompiled") || !fs_join(root, rec, "sprites")) return;
    {
        const int x = SPRITE_CHAR;
        uint32_t pl = be32(m->cart_ram + PALS + (uint32_t)(e->pal_r4[EXTRAS_FIRST + x][0] + 3) * 4);
        uint8_t *p = mem(m, pl);
        memset(&j, 0, sizeof j);
        j.m = m;
        if (!p || !fs_join(j.dir, root, "mecha") || !fs_mkdirs(j.dir)) return;
        for (int i = 1; i < 16; i++) {
            uint16_t v = be16(p + 4 + i * 2);
            uint32_t r = v & 31, g = v >> 5 & 31, b = v >> 10 & 31;
            j.rgb[i] = 0xFF000000u | (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
        }
        for (int k = 0; k < ANIM_PER_CHAR; k++) {
            char stem[16];
            snprintf(stem, sizeof stem, "anim%02d", k);
            sprite_anim(&j, FILE_INFO[F_BASE2].base, ANIM_FIRST + ANIM_PER_CHAR * (EXTRAS_FIRST + x) + k, e->retail_an,
                        x == MECHA ? ANIM_FIRST + k : 0, stem);
        }
        if (e->figure_anim[x])
            sprite_anim(&j, FILE_INFO[F_BATTLE1].base, e->figure_anim[x], e->b1_retail_an, x == MECHA ? MECHA_WHITE_FIGURE : 0, "figure");
        if (j.written || j.read || j.skipped)
            LOGI(SUB_CORE, "sprites: mecha: %d written, %d read in, %d left out (%s)", j.written, j.read, j.skipped, j.dir);
    }
}

static void draw_mecha(sh2_state *s, saturn *m, extras_state *e)
{
    if (e->mecha_drawn || !base2_extended(m, e) || !e->figure_anim[MECHA] || !e->b1_retail_an)
        return;
    e->mecha_drawn = true;
    if (be16(m->wram_h + (e->a->unpack & 0xFFFFF)) != 0x2FE6) {   /* mov.l r14,@-r15 */
        LOGW(SUB_CORE, "extra characters: the graphics unpacker isn't at %08X; Mecha stays blank", (unsigned)e->a->unpack);
        return;
    }
    mecha_anims(s, m, FILE_INFO[F_BASE2].base, e->retail_an, ANIM_FIRST, ANIM_FIRST + ANIM_PER_CHAR * (EXTRAS_FIRST + MECHA),
                ANIM_PER_CHAR);
    mecha_anims(s, m, FILE_INFO[F_BATTLE1].base, e->b1_retail_an, MECHA_WHITE_FIGURE, e->figure_anim[MECHA], 1);
    LOGI(SUB_CORE, "extra characters: Mecha drawn");
    sprite_files(m, e);
}

int extras_override(sh2_state *s)
{
    saturn *m = s->user;
    extras_state *e = m->extras;
    const extras_addrs *a;
    int x, r;
    if (!e || s->id != 0)
        return 0;
    a = e->a;
    if (s->pc == a->sel_input && e->hooked[H_SEL_INPUT]) {
        /* L / R: the next / previous colour set of the character under the cursor */
        uint32_t press = guest_call(s, a->sel_pad, 0);
        int c = m->wram_h[a->cursor & 0xFFFFF], n = sets_ready(e, c);
        if ((press & (PAD_L | PAD_R)) && n > 1) {
            e->colour[c] = (e->colour[c] + ((press & PAD_R) ? 1 : n - 1)) % n;
            show_colour(m, e, c);
            if (c == 0) swap_figure(s, m, e);
            guest_call(s, a->play_sound, 4);
        }
        s->r[15] -= 4;                            /* the replaced mov.l r14,@-r15 */
        sh2_wr32(s, s->r[15], s->r[14]);
        s->pc += 2;
        return 1;
    }
    if (s->pc == a->player_palette && e->hooked[H_PLAYER_PALETTE]) {
        /* the battle palette (entry c + 4): the character's colour set; 12 and 13 have theirs after the list's last */
        int c = (int)(s->r[4] & 0xFF);
        if (s->pr == a->tally_pal_ret && c < 16 && (e->colour[c] || extra_index(c) >= 0) && e->pal_r4[c][e->colour[c]]) {
            /* the match tally loads from another palette list than base2's (ours): the set's palette straight
               into the figure's bank, an extra character's into its tally bank (see TALLY_BANK) */
            x = extra_index(c);
            put_palette(m, e->pal_r4[c][e->colour[c]], x >= 0 ? TALLY_BANK[x] : s->r[5] & 0x7FF);
            s->pc = s->pr;
            return 1;
        }
        if (c < 16 && e->pal_r4[c][e->colour[c]])
            s->r[4] = (uint32_t)e->pal_r4[c][e->colour[c]];
        s->r[15] -= 4;                            /* the replaced mov.l r14,@-r15 */
        sh2_wr32(s, s->r[15], s->r[14]);
        s->pc += 2;
        return 1;
    }
    if (s->pc == a->load_palette && e->hooked[H_LOAD_PALETTE]) {
        /* the select screen's palettes (entries 4 + c): colour sets, and 12 and 13 into their own banks */
        int c = (int)(s->r[4] & 0xFFFF) - 4;
        if (s->pr == a->select_palettes_ret && c >= 0 && c < 16 && e->pal_r4[c][e->colour[c]]) {
            s->r[4] = (uint32_t)(e->pal_r4[c][e->colour[c]] + 4);
            if ((x = extra_index(c)) >= 0) s->r[5] = EXTRA_BANK[x];
        }
        s->pc = a->load_palette_to;               /* the replaced bra (its delay slot is a nop) */
        return 1;
    }
    if (!e->patched_code)
        return 0;
    if ((s->pc == a->tally_bank_set[0] || s->pc == a->tally_bank_set[1]) && be16(m->wram_h + (s->pc & 0xFFFFF)) == MARK) {
        /* the match tally gives a figure its bank (the replaced mov.w Rm,@Rn): an extra character's is its
           tally bank, past the screen's own palette at 0x2C0 */
        uint16_t w = s->pc == a->tally_bank_set[0] ? 0x2231 : 0x2C51, bank = (uint16_t)s->r[(w >> 4) & 15];
        x = extra_index((bank - FIGURE_BANK) / 16);
        if (bank >= FIGURE_BANK && (bank & 15) == 0 && x >= 0) bank = TALLY_BANK[x];
        sh2_wr16(s, s->r[(w >> 8) & 15], bank);
        s->pc += 2;
        return 1;
    }
    if ((s->pc == a->victory_bank_set[0] || s->pc == a->victory_bank_set[1]) && be16(m->wram_h + (s->pc & 0xFFFFF)) == MARK) {
        /* the victory screen gives the winner's figures their bank (the replaced mov.w r3,@(r0,r13)): it reloads
           every character's palette with the select screen's loader, which puts 12, 13 and 14 in their own banks
           (EXTRA_BANK), then its 80-colour palette over 0x2C0-0x30F */
        uint16_t bank = (uint16_t)s->r[3];
        x = extra_index((bank - FIGURE_BANK) / 16);
        if (bank >= FIGURE_BANK && (bank & 15) == 0 && x >= 0) bank = EXTRA_BANK[x];
        sh2_wr16(s, s->r[13] + s->r[0], bank);
        s->pc += 2;
        return 1;
    }
    if (s->pc == a->set_anim) {
        /* the select screen's name plate: past the table's end for 12 and 13, theirs are after battle1's last */
        x = extra_index(m->wram_h[a->cursor & 0xFFFFF]);
        if (s->pr == a->plate2_ret)   /* the other plate: the current player's pick */
            x = extra_index(m->wram_h[(a->picks & 0xFFFFF) + m->wram_h[a->plate2_player & 0xFFFFF]]);
        if ((s->pr == a->plate_ret || s->pr == a->plate2_ret) && x >= 0 && e->plate_anim[x]) {
            s->r[5] = (uint32_t)e->plate_anim[x];
            guest_call(s, a->load_anim, s->r[5]);   /* the screen preloads only the retail plates */
        } else if ((s->pr == a->fig_ret[0] || s->pr == a->fig_ret[1]) &&
                   (x = extra_index((int)(s->r[5] & 0xFFFF) - FIGURE_FIRST)) >= 0 && e->figure_anim[x]) {
            s->r[5] = (uint32_t)e->figure_anim[x];   /* a full-body figure (loaded at fig_load_ret) */
            LOGD(SUB_CORE, "extra characters: figure %d shown (%08X)", x, (unsigned)s->pr);
        }
        s->r[3] = 84;                             /* the replaced mov #84,r3 */
        s->pc += 2;
        return 1;
    }
    if (s->pc == a->load_anim) {
        int anim = (int)(s->r[4] & 0xFFFF);
        draw_mecha(s, m, e);
        if (s->pr == a->fig_load_ret && (x = extra_index(anim - FIGURE_FIRST)) >= 0 && e->figure_anim[x]) {
            s->r[4] = (uint32_t)e->figure_anim[x];   /* a full-body figure: theirs */
            LOGD(SUB_CORE, "extra characters: figure %d loaded", x);
            anim = -1;
        }
        if (anim >= 0 && locked_unloaded(m, anim)) {
            s->pc = s->pr;                        /* not loaded: nobody sees them */
            return 1;
        }
        s->r[15] -= 4;                            /* the replaced mov.l r14,@-r15 */
        sh2_wr32(s, s->r[15], s->r[14]);
        s->pc += 2;
        return 1;
    }
    if (s->pc == a->voice_fn) {
        if ((be32(m->wram_h + (a->mode & 0xFFFFF)) & 0xC00) == 0x400 &&
            (x = extra_index(m->wram_h[(a->picks & 0xFFFFF) + m->wram_h[a->winner & 0xFFFFF]])) >= 0) {
            s->r[0] = x == MECHA ? mecha_voice(m) : (uint32_t)a->voices[x];
            s->pc = s->pr;
            return 1;
        }
        s->r[3] = sh2_rd32(s, ((s->pc + 4) & ~3u) + (uint32_t)(e->saved[H_VOICE] & 0xFF) * 4);   /* the replaced mov.l */
        s->pc += 2;
        return 1;
    }
    if (s->pc == a->set_pos) {
        /* a select figure just got its colour bank: 12 and 13 use theirs */
        if (s->pr == a->set_pos_ret[0] || s->pr == a->set_pos_ret[1]) {
            uint32_t f = s->r[4] + 46;
            int bank = sh2_rd16(s, f);
            x = extra_index((bank - FIGURE_BANK) / 16);
            if (bank >= FIGURE_BANK && (bank & 15) == 0 && x >= 0) sh2_wr16(s, f, EXTRA_BANK[x]);
        }
        s->r[15] -= 4;                            /* the replaced sts.l pr,@-r15 */
        sh2_wr32(s, s->r[15], s->pr);
        s->pc += 2;
        return 1;
    }
    if (s->pc != a->sel_next && s->pc != a->sel_prev && s->pc != a->sel_prev_wrap)
        return 0;
    if (s->pc == a->sel_next) r = sel_next(m, (int16_t)s->r[4]);
    else if (s->pc == a->sel_prev) r = sel_prev(m, (int16_t)s->r[4]);
    else {
        r = sel_prev(m, (int16_t)s->r[4]);
        if (r < 0) r = sel_prev(m, 99);
    }
    s->r[0] = (uint32_t)r;
    s->pc = s->pr;
    s->cycles -= 60;
    return 1;
}

/* ---- per frame ------------------------------------------------------------------------------------------ */

/* Hooks a function (on) or gives it back its first instruction. */
static void hook(saturn *m, extras_state *e, int i, bool on)
{
    uint8_t *p = m->wram_h + (fn_addr(e->a, i) & 0xFFFFF);
    if (on == e->hooked[i]) return;
    if (on) { e->saved[i] = be16(p); put16(p, MARK); }
    else put16(p, e->saved[i]);
    e->hooked[i] = on;
    rt_bump_epoch();
}

/* The extra characters' code changes: their hooks, constants and the layout table pointers. */
static void patch_code(saturn *m, extras_state *e, bool on)
{
    const extras_addrs *a = e->a;
    for (int i = COLOUR_HOOKS; i < HOOKS; i++)
        hook(m, e, i, on);
    for (int i = 0; i < 20 && a->words[i].addr; i++) {
        uint8_t *p = m->wram_h + (a->words[i].addr & 0xFFFFF);
        if (on && be16(p) == a->words[i].old) put16(p, a->words[i].now);
        if (!on && be16(p) == a->words[i].now) put16(p, a->words[i].old);
    }
    for (int i = 0; i < 4 && a->layout_ptrs[i].addr; i++) {
        uint8_t *p = m->wram_h + (a->layout_ptrs[i].addr & 0xFFFFF);
        if (on && be32(p) == a->layout_ptrs[i].old) put32(p, CART + LAYOUT);
        if (!on && be32(p) == CART + LAYOUT) put32(p, a->layout_ptrs[i].old);
    }
    {
        uint8_t *p = m->wram_h + (a->ai_picks & 0xFFFFF);
        if (on && be32(p) == a->picks) put32(p, CART + AI_PICKS);
        if (!on && be32(p) == CART + AI_PICKS) put32(p, a->picks);
    }
    e->patched_code = on;
    rt_bump_epoch();
}

/* A graphics file that has just loaded (its list pointers still point inside it, and it stopped changing). */
static bool file_ready(saturn *m, extras_state *e, int f)
{
    const uint8_t *b = m->wram_l + (FILE_INFO[f].base & 0xFFFFF);
    uint32_t sub, h = 2166136261u;
    if (memcmp(b + 0x2C, FILE_INFO[f].name, strlen(FILE_INFO[f].name)) != 0) return false;
    sub = be32(b + 0x20) - FILE_INFO[f].base;
    if (sub > FILE_INFO[f].size - 8 || be32(b + sub) - FILE_INFO[f].base >= FILE_INFO[f].size) return false;
    for (uint32_t i = 0; i < FILE_INFO[f].size; i += 4)
        h = (h ^ be32(b + i)) * 16777619u;
    e->load[f].same = h == e->load[f].hash ? e->load[f].same + 1 : 0;
    e->load[f].hash = h;
    return e->load[f].same >= 2;
}

/* base2 has just loaded (its palette list still points inside it, and it stopped changing): its palettes can be
 * replaced. (With the extra characters on, that happens with the rest of base2, in file_ready's turn.) */
static bool palettes_ready(saturn *m, extras_state *e)
{
    const uint8_t *b = m->wram_l;
    uint32_t list = be32(b + 4), h = 2166136261u;
    if (memcmp(b + 0x2C, FILE_INFO[F_BASE2].name, 5) != 0 || list < 0x00200000u || list >= 0x00254000u) return false;
    for (uint32_t i = 0; i < 0x5000; i += 4)   /* the header and the palettes (0x4300 on) */
        h = (h ^ be32(b + i)) * 16777619u;
    e->pal_same = h == e->pal_hash ? e->pal_same + 1 : 0;
    e->pal_hash = h;
    return e->pal_same >= 2;
}

/* Locked Manto and Yuna still have select objects (the loops count 15), standing off screen, but their frames
 * aren't loaded (locked_unloaded), so drawing them would read frame entries nobody filled (junk colour modes).
 * While they're locked their animations in base2's extended list are White Bomber's, whose frames are in. */
static void hide_locked(saturn *m, extras_state *e)
{
    bool lock = !unlocked(m);
    if (!base2_extended(m, e))
        return;                                   /* base2 isn't the one extended (another mode, or reloaded) */
    for (int c = 10; c <= 11; c++)
        for (int k = 0; k < ANIM_PER_CHAR; k++) {
            uint32_t i = (uint32_t)(ANIM_FIRST + ANIM_PER_CHAR * c + k - 1);
            uint32_t from = lock ? (uint32_t)(ANIM_FIRST + k - 1) : i;
            put32(m->cart_ram + (e->base2_an - CART) + i * 4, be32(m->wram_l + (e->retail_an & 0xFFFFF) + from * 4));
        }
}

/* ---- the select screen's floor holes ------------------------------------------------------------------------
 * The stadium's floor has a hole per character, where a picked one jumps in, placed for the game's 10-character
 * layout (its table at layout_ptrs[1]): centred on the pedestal's x, 24x12, the front row's (layout row 0) at
 * y 130, the back row's at y 114. Two layers draw them: NBG2's picture (16 colours, two-word map, one plane; the
 * holes in map cell rows 14-17, columns 10-37) and, over it, a strip of floor in two sprites (4-bit, 128x24 and
 * 96x24 side by side, at y 120) with the holes' near rims and see-through middles, so a character sinks in
 * between. For our layout, both get the holes moved: lifted out to the floor (each row's commonest colour) and
 * copied under the new pedestals, each a copy of one of its row's own in turn. NBG2's strip gets new cells in
 * free VRAM; the sprites are redrawn in place. Both come back as they were when the extra characters are off. */
#define HOLE_CELL_Y 14
#define HOLE_CELL_X 10
#define HOLE_CELLS_H 4
#define HOLE_CELLS_W 28
#define HOLE_LEFT (HOLE_CELL_X * 8)   /* the floor's left edge (x 80), and its width */
#define HOLE_WIDTH (HOLE_CELLS_W * 8)
#define HOLE_W 24
#define HOLE_H 12
#define HOLE_ORIGINALS 15         /* the game's holes, as a 15-entry table (entries off screen: none) */
#define HOLE_VRAM 0x36000u         /* VDP2: the strip's new cells (112 x 32 bytes), unused while the stadium is up
                                      (USA 0x34020-0x3585F hold its cells) */
static const int HOLE_TOP[2] = {130, 114};
/* The rim sprites: 24 high at y 120 (the holes' near rims, under the characters) and 8 high at y 136 (the front
 * holes' bottom rims again, over a character in a hole). */
#define RIMS 2
#define RIM_MAX_H 24
static const int RIM_H[RIMS] = {24, 8}, RIM_TOP[RIMS] = {120, 136};

/* Moves the holes in a picture of the floor (w x h colour indices from its left edge, x 80, its top at y0) from the game's
 * 10 places (orig) to under each pedestal of our layout (lay). */
static void move_holes(uint8_t *px, int w, int h, int y0, const uint8_t *orig, const uint8_t *lay)
{
    static uint8_t tmpl[HOLE_ORIGINALS][HOLE_H][HOLE_W];
    uint8_t plain[HOLE_CELLS_H * 8];
    int row_of[HOLE_ORIGINALS], used[2] = {0, 0}, count[2] = {0, 0};
    for (int y = 0; y < h; y++) {          /* each row's commonest colour away from the holes: the floor's */
        int n[16] = {0}, best = 0;
        for (int x = 0; x < w; x++) {
            bool hole = false;
            for (int i = 0; i < HOLE_ORIGINALS && !hole; i++) {
                int cx = (int16_t)be16(orig + i * 4) - HOLE_LEFT, top = HOLE_TOP[be16(orig + i * 4 + 2) & 1] - y0;
                if (cx < 0) continue;
                hole = x >= cx - HOLE_W / 2 && x < cx + HOLE_W / 2 && y >= top && y < top + HOLE_H;
            }
            if (!hole) n[px[y * w + x] & 15]++;
        }
        for (int c = 1; c < 16; c++) if (n[c] > n[best]) best = c;
        plain[y] = (uint8_t)best;
    }
    for (int i = 0; i < HOLE_ORIGINALS; i++) {   /* lift the holes out */
        int x = (int16_t)be16(orig + i * 4) - HOLE_LEFT - HOLE_W / 2, row = row_of[i] = be16(orig + i * 4 + 2) & 1;
        if (x + HOLE_W / 2 < 0) { row_of[i] = -1; continue; }
        count[row]++;
        for (int ty = 0; ty < HOLE_H; ty++) {
            int y = HOLE_TOP[row] - y0 + ty;
            for (int tx = 0; tx < HOLE_W; tx++) {
                bool in = y >= 0 && y < h && x + tx >= 0 && x + tx < w;
                tmpl[i][ty][tx] = in ? px[y * w + x + tx] : 0xFF;
                if (in) px[y * w + x + tx] = plain[y];
            }
        }
    }
    for (int c = 0; c < 15; c++) {         /* one under each pedestal on screen */
        int x = (int16_t)be16(lay + c * 4) - HOLE_LEFT - HOLE_W / 2, row = be16(lay + c * 4 + 2) & 1, k = -1;
        if (x < 0 || x + HOLE_W > w || !count[row]) continue;
        for (int i = 0, n = used[row]++ % count[row]; i < HOLE_ORIGINALS; i++)
            if (row_of[i] == row && n-- == 0) { k = i; break; }
        for (int ty = 0; ty < HOLE_H; ty++) {
            int y = HOLE_TOP[row] - y0 + ty;
            if (y < 0 || y >= h) continue;
            for (int tx = 0; tx < HOLE_W; tx++)
                if (tmpl[k][ty][tx] != 0xFF && tmpl[k][ty][tx] != plain[y]) px[y * w + x + tx] = tmpl[k][ty][tx];
        }
    }
}

/* The game's front-row holes are all in a picture of the floor: in row 137 or 139 (the pictures have one or the
 * other), each one's middle is unlike the floor 13 pixels to its left. */
static bool holes_original(const uint8_t *px, int w, int h, int y0, const uint8_t *orig)
{
    for (int i = 0; i < HOLE_ORIGINALS; i++) {
        int x = (int16_t)be16(orig + i * 4) - HOLE_LEFT;
        bool seen = false;
        if (x < 0 || (be16(orig + i * 4 + 2) & 1)) continue;
        for (int y = HOLE_TOP[0] + 7 - y0; y <= HOLE_TOP[0] + 9 - y0; y += 2)
            seen = seen || (x >= 13 && x < w && y >= 0 && y < h && px[y * w + x] != px[y * w + x - 13]);
        if (!seen) return false;
    }
    return true;
}

static uint32_t vdp2_reg(const saturn *m, int a) { return (uint32_t)m->vdp2_regs[a] << 8 | m->vdp2_regs[a + 1]; }

/* NBG2's map in VRAM when it has the stadium's format (two-word, 16-colour 8x8 cells, one plane), else 0. */
static uint32_t stadium_map(const saturn *m)
{
    if (!(vdp2_reg(m, 0x20) & 4) || (vdp2_reg(m, 0x34) & 0x8000) || (vdp2_reg(m, 0x2A) & 3) || (vdp2_reg(m, 0x3A) & 0x30))
        return 0;
    return ((((vdp2_reg(m, 0x3C) >> 8) & 7) << 6 | (vdp2_reg(m, 0x48) & 0x3F)) * 0x4000u) & 0x7FFFFu;
}

static uint8_t *map_cell(saturn *m, uint32_t map, int r, int c)
{
    return m->vdp2_vram + map + (uint32_t)((HOLE_CELL_Y + r) * 64 + HOLE_CELL_X + c) * 4;
}

/* NBG2's strip: the pixels through map entries pn. */
static void cell_pixels(const saturn *m, const uint32_t pn[HOLE_CELLS_H][HOLE_CELLS_W], uint8_t *px)
{
    for (int y = 0; y < HOLE_CELLS_H * 8; y++)
        for (int x = 0; x < HOLE_WIDTH; x++) {
            uint32_t e = pn[y / 8][x / 8], ch = e & 0x7FFF;
            int cx = e & 0x40000000u ? 7 - x % 8 : x % 8, cy = e & 0x80000000u ? 7 - y % 8 : y % 8;
            uint8_t b = m->vdp2_vram[(ch * 32 + (uint32_t)(cy * 4 + cx / 2)) & 0x7FFFF];
            px[y * HOLE_WIDTH + x] = (uint8_t)(cx % 2 ? b & 15 : b >> 4);
        }
}

static void nbg_holes(saturn *m, extras_state *e, bool on, const uint8_t *orig, const uint8_t *lay)
{
    static uint8_t px[HOLE_CELLS_H * 8 * HOLE_WIDTH];
    uint32_t map = stadium_map(m), pn[HOLE_CELLS_H][HOLE_CELLS_W], first = HOLE_VRAM / 32;
    bool ours;
    if (!map) return;
    ours = (be32(map_cell(m, map, 0, 0)) & 0x7FFF) == first;
    if (!on || !lay) {
        if (ours)
            for (int r = 0; r < HOLE_CELLS_H; r++)
                for (int c = 0; c < HOLE_CELLS_W; c++) put32(map_cell(m, map, r, c), e->hole_pn[r][c]);
        return;
    }
    if (ours && memcmp(e->hole_layout, lay, sizeof e->hole_layout) == 0) return;
    if (!ours) {
        for (int r = 0; r < HOLE_CELLS_H; r++)
            for (int c = 0; c < HOLE_CELLS_W; c++) pn[r][c] = be32(map_cell(m, map, r, c));
        cell_pixels(m, (const uint32_t (*)[HOLE_CELLS_W])pn, px);
        if (!holes_original(px, HOLE_WIDTH, HOLE_CELLS_H * 8, HOLE_CELL_Y * 8, orig)) return;
        memcpy(e->hole_pn, pn, sizeof pn);
    }
    cell_pixels(m, (const uint32_t (*)[HOLE_CELLS_W])e->hole_pn, px);
    move_holes(px, HOLE_WIDTH, HOLE_CELLS_H * 8, HOLE_CELL_Y * 8, orig, lay);
    for (int r = 0; r < HOLE_CELLS_H; r++)
        for (int c = 0; c < HOLE_CELLS_W; c++) {
            uint32_t ch = first + (uint32_t)(r * HOLE_CELLS_W + c);
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 8; x += 2) {
                    const uint8_t *p = px + (r * 8 + y) * HOLE_WIDTH + c * 8 + x;
                    m->vdp2_vram[ch * 32 + (uint32_t)(y * 4 + x / 2)] = (uint8_t)(p[0] << 4 | p[1]);
                }
            put32(map_cell(m, map, r, c), (e->hole_pn[r][c] & 0x3FFF0000u) | ch);   /* no flips */
        }
    memcpy(e->hole_layout, lay, sizeof e->hole_layout);
}

/* A pair of rim sprites in this frame's VDP1 command list: 4-bit normal sprites side by side, rh high, together
 * the floor's width. Their pixel data addresses and widths. */
static bool find_rims(const saturn *m, int rh, uint32_t src[2], int w[2])
{
    const uint8_t *v = m->vdp1_vram;
    uint32_t a = 0, stack = 0, prev_src = 0;
    int prev_x = 0, prev_y = 0, prev_w = 0;
    for (int n = 0; n < 2000; n++) {
        const uint8_t *c = v + a;
        uint16_t ctrl = be16(c), size = be16(c + 10);
        int jp = ctrl >> 12 & 7, sw = (size >> 8) * 8, sh = size & 0xFF, x = (int16_t)be16(c + 12), y = (int16_t)be16(c + 14);
        if (ctrl & 0x8000) break;
        if (!(jp & 4) && (ctrl & 15) == 0 && (be16(c + 4) >> 3 & 7) == 0 && sh == rh) {
            if (prev_w && y == prev_y && x == prev_x + prev_w && prev_w + sw == HOLE_WIDTH) {
                src[0] = prev_src; w[0] = prev_w; src[1] = (uint32_t)be16(c + 8) * 8; w[1] = sw;
                return src[0] + (uint32_t)(prev_w * rh / 2) <= 0x80000u && src[1] + (uint32_t)(sw * rh / 2) <= 0x80000u;
            }
            prev_src = (uint32_t)be16(c + 8) * 8; prev_x = x; prev_y = y; prev_w = sw;
        }
        switch (jp & 3) {
        case 1: a = (uint32_t)be16(c + 2) * 8; break;
        case 2: stack = a + 32; a = (uint32_t)be16(c + 2) * 8; break;
        case 3: a = stack ? stack : a + 32; stack = 0; break;
        default: a += 32;
        }
        if (a + 32 > 0x80000u) break;
    }
    return false;
}

/* The rim sprites' pixels (one picture, the floor's width) out of or into VDP1 memory. */
static void rim_pixels(saturn *m, int rh, const uint32_t src[2], const int w[2], uint8_t *px, bool write)
{
    for (int s = 0, x0 = 0; s < 2; x0 += w[s], s++)
        for (int y = 0; y < rh; y++)
            for (int x = 0; x < w[s]; x += 2) {
                uint8_t *b = m->vdp1_vram + src[s] + (uint32_t)(y * w[s] + x) / 2, *p = px + y * HOLE_WIDTH + x0 + x;
                if (write) *b = (uint8_t)(p[0] << 4 | p[1]);
                else { p[0] = *b >> 4; p[1] = *b & 15; }
            }
}

static void rim_holes(saturn *m, extras_state *e, int r, bool on, const uint8_t *orig, const uint8_t *lay)
{
    static uint8_t px[RIM_MAX_H * HOLE_WIDTH];
    const int rh = RIM_H[r], n = rh * HOLE_WIDTH;
    uint32_t src[2];
    int w[2];
    bool ours;
    if (!find_rims(m, rh, src, w)) return;
    rim_pixels(m, rh, src, w, px, false);
    ours = e->rim[r].src == src[0] && memcmp(px, e->rim[r].ours, (size_t)n) == 0;
    if (!on || !lay) {
        if (ours) rim_pixels(m, rh, src, w, e->rim[r].orig, true);
        return;
    }
    if (ours && memcmp(e->rim[r].layout, lay, sizeof e->rim[r].layout) == 0) return;
    if (!ours) {
        if (!holes_original(px, HOLE_WIDTH, rh, RIM_TOP[r], orig)) return;
        memcpy(e->rim[r].orig, px, (size_t)n);
        e->rim[r].src = src[0];
    }
    memcpy(px, e->rim[r].orig, (size_t)n);
    move_holes(px, HOLE_WIDTH, rh, RIM_TOP[r], orig, lay);
    rim_pixels(m, rh, src, w, px, true);
    memcpy(e->rim[r].ours, px, (size_t)n);
    memcpy(e->rim[r].layout, lay, sizeof e->rim[r].layout);
}

/* The game draws the floor with a hole per pedestal of its own layout: 10, or 12 once Manto and Yuna are unlocked
 * (layout_ptrs[1] / [0]). With the extras on, the holes move to our layout (lay); otherwise they stay the game's. */
static void select_holes(saturn *m, extras_state *e, const uint8_t *lay)
{
    static uint8_t orig[15 * 4];
    int n = unlocked(m) ? 12 : 10;
    const uint8_t *own = m->wram_h + (e->a->layout_ptrs[n == 12 ? 0 : 1].old & 0xFFFFF);
    if (!stadium_map(m)) return;
    for (int c = 0; c < 15; c++) {   /* the game's table, as 15 entries (the rest off screen) */
        put16(orig + c * 4, c < n ? be16(own + c * 4) : (uint16_t)LAYOUT_HIDDEN);
        put16(orig + c * 4 + 2, c < n ? be16(own + c * 4 + 2) : 0);
    }
    nbg_holes(m, e, lay != NULL, orig, lay);
    for (int r = 0; r < RIMS; r++) rim_holes(m, e, r, lay != NULL, orig, lay);
}

void extras_frame(saturn *m)
{
    extras_state *e = m->extras;
    if (!e)
        return;
    if (getenv("SBPC_UNLOCK_ALL")) {   /* developer: Manto and Yuna unlocked (the game's bit), for tests and pictures */
        uint8_t *u = m->wram_h + (e->a->unlock & 0xFFFFF);
        put32(u, be32(u) | e->a->unlock_bit);
    }
    /* Switched while base2 or battle1 is in, extended for the other setting (the Battle Game's menus, the
     * select screen, a match): the screens have them, and their objects, as they are. The switch takes effect
     * once neither is (another mode, or the next time the Battle Game loads them). */
    uint32_t spl, anl;
    if (e->want != e->enabled && !cart_lists(m, FILE_INFO[F_BASE2].base, &spl, &anl) &&
        !cart_lists(m, FILE_INFO[F_BATTLE1].base, &spl, &anl)) {
        e->enabled = e->want;
        LOGI(SUB_CORE, "extra characters: %s", e->enabled ? "on" : "off");
    }
    bool on = e->enabled, kernel = true;
    for (int i = 0; i < HOOKS; i++) {      /* the kernel is in: the hooked functions are there */
        uint16_t w = be16(m->wram_h + (fn_addr(e->a, i) & 0xFFFFF));
        kernel = kernel && w != 0 && (w != MARK || e->hooked[i]);
    }
    if (kernel)
        for (int i = 0; i < COLOUR_HOOKS; i++) hook(m, e, i, true);
    {   /* the extras unlock Manto and Yuna, in memory only (the game keeps no save): off again, they lock again
           unless the game had them unlocked itself */
        uint8_t *u = m->wram_h + (e->a->unlock & 0xFFFFF);
        if (on && kernel && !(be32(u) & e->a->unlock_bit)) { put32(u, be32(u) | e->a->unlock_bit); e->forced_unlock = true; }
        if (!on && e->forced_unlock) { put32(u, be32(u) & ~e->a->unlock_bit); e->forced_unlock = false; }
    }
    if (on && !e->patched_code && kernel) patch_code(m, e, true);
    else if (on && e->patched_code) {
        /* code loaded later from the disc (the victory screen's) comes in with its words as they were. Only the
           MARKs: their overrides do what the old instruction did, so a word that is another file's is safe */
        bool changed = false;
        for (int i = 0; i < 20 && e->a->words[i].addr; i++) {
            uint8_t *p = m->wram_h + (e->a->words[i].addr & 0xFFFFF);
            if (e->a->words[i].now == MARK && be16(p) == e->a->words[i].old) { put16(p, e->a->words[i].now); changed = true; }
        }
        if (changed) {
            LOGD(SUB_CORE, "extra characters: code words re-applied (frame %u)", (unsigned)m->frame);
            rt_bump_epoch();
        }
    } else if (!on && e->patched_code) patch_code(m, e, false);
    if (!e->master_tried && m->fs) {
        e->master_tried = true;
        e->master1 = read_master1(m);
        LOGI(SUB_CORE, "colour swaps: the Master Game's Bomberman %s", e->master1 ? "found" : "not found");
    }
    if (on) {
        write_layout(m);
        hide_locked(m, e);
        for (uint32_t i = 0; i < 16; i++) {
            int c = m->wram_h[(e->a->picks & 0xFFFFF) + i], x = extra_index(c);
            m->cart_ram[AI_PICKS + i] = (uint8_t)(x >= 0 ? AI_LIKE[x] : c);
        }
    } else if (palettes_ready(m, e)) {
        build_palettes(m, e);
    }
    select_holes(m, e, on && kernel ? m->cart_ram + LAYOUT : NULL);
    master_sprites(m, e);
    if (!on && !e->master1)
        return;
    /* both battle files in and settled: move the frame-id table, then extend them */
    bool b2 = file_ready(m, e, F_BASE2), b1 = file_ready(m, e, F_BATTLE1);
    if (b2 && b1) {
        uint8_t *tp = m->wram_h + (e->a->id_table & 0xFFFFF);
        uint32_t old = be32(tp), keep = (e->a->id_keep + 1) * 10;
        bool ok = old >= 0x06000000u && old + keep <= 0x06100000u;
        if (ok && old != CART + ID_TABLE) {
            memset(m->cart_ram + ID_TABLE, 0, (ID_LAST + 1) * 10);
            memcpy(m->cart_ram + ID_TABLE, m->wram_h + (old & 0xFFFFF), keep);
            put32(tp, CART + ID_TABLE);
        }
        e->next_id = ID_FIRST;
        ok = ok && build_base2(m, e) && (!on || build_battle1(m, e)) && build_palettes(m, e);
        if (!ok && on) {
            LOGW(SUB_CORE, "extra characters: couldn't extend the battle files; switched off");
            e->enabled = e->want = false;
        } else if (!ok) {
            LOGW(SUB_CORE, "colour swaps: couldn't add the Master Game's Bomberman");
            free(e->master1);
            e->master1 = NULL;
            e->master_an = 0;
        }
        e->load[F_BASE2].same = e->load[F_BATTLE1].same = 0;
    }
}
