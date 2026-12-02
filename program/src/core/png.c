#include "core/png.h"
#include "core/fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t crc_table[256];

static void crc_init(void)
{
    if (crc_table[1]) return;
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
}

static uint32_t crc_upd(uint32_t crc, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) crc = crc_table[(crc ^ b[i]) & 255] ^ (crc >> 8);
    return crc;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

static bool chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len)
{
    uint8_t hdr[8], tail[4];
    uint32_t crc;
    put32(hdr, len);
    for (int i = 0; i < 4; i++) hdr[4 + i] = (uint8_t)type[i];
    crc = crc_upd(0xFFFFFFFFu, hdr + 4, 4);
    crc = crc_upd(crc, data, len) ^ 0xFFFFFFFFu;
    put32(tail, crc);
    return fwrite(hdr, 1, 8, f) == 8 && (len == 0 || fwrite(data, 1, len, f) == len) && fwrite(tail, 1, 4, f) == 4;
}

static bool write_png(const char *path, const uint32_t *argb, int w, int h, bool alpha)
{
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    size_t rowbytes = (size_t)w * (alpha ? 4 : 3) + 1, raw = rowbytes * (size_t)h;
    size_t nblocks = (raw + 65534) / 65535, zlen = 2 + raw + nblocks * 5 + 4;
    uint8_t *img = malloc(raw), *z = malloc(zlen);
    FILE *f;
    bool ok = false;
    if (!img || !z) goto done;
    for (int y = 0; y < h; y++) {
        uint8_t *r = img + (size_t)y * rowbytes;
        *r++ = 0;
        for (int x = 0; x < w; x++) {
            uint32_t c = argb[y * w + x];
            *r++ = (uint8_t)(c >> 16); *r++ = (uint8_t)(c >> 8); *r++ = (uint8_t)c;
            if (alpha) *r++ = (uint8_t)(c >> 24);
        }
    }
    {
        size_t zp = 0, pos = 0;
        uint32_t a = 1, b = 0;
        z[zp++] = 0x78; z[zp++] = 0x01;
        while (pos < raw) {
            size_t n = raw - pos > 65535 ? 65535 : raw - pos;
            z[zp++] = (pos + n == raw) ? 1 : 0;
            z[zp++] = (uint8_t)n; z[zp++] = (uint8_t)(n >> 8);
            z[zp++] = (uint8_t)~n; z[zp++] = (uint8_t)(~n >> 8);
            for (size_t i = 0; i < n; i++) { z[zp++] = img[pos + i]; a = (a + img[pos + i]) % 65521u; b = (b + a) % 65521u; }
            pos += n;
        }
        put32(z + zp, (b << 16) | a); zp += 4;
        crc_init();
        f = fs_open(path, "wb");
        if (!f) goto done;
        {
            uint8_t ihdr[13];
            put32(ihdr, (uint32_t)w); put32(ihdr + 4, (uint32_t)h);
            ihdr[8] = 8; ihdr[9] = alpha ? 6 : 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
            ok = fwrite(sig, 1, 8, f) == 8 && chunk(f, "IHDR", ihdr, 13) && chunk(f, "IDAT", z, (uint32_t)zp) &&
                 chunk(f, "IEND", NULL, 0);
        }
        fclose(f);
    }
done:
    free(img); free(z);
    return ok;
}

bool png_write(const char *path, const uint32_t *argb, int w, int h) { return write_png(path, argb, w, h, false); }
bool png_write_alpha(const char *path, const uint32_t *argb, int w, int h) { return write_png(path, argb, w, h, true); }

/* ---- reading: zlib inflate (after Mark Adler's puff), then the scanline filters ---------------------------- */

typedef struct {
    const uint8_t *p, *end;
    uint32_t bits;
    int nbits;
    bool bad;
    uint8_t *out;
    size_t n, cap;
} inflater;

typedef struct { uint16_t count[16], sym[288]; } huffman;

static uint32_t getbits(inflater *s, int need)
{
    uint32_t v;
    while (s->nbits < need) {
        if (s->p >= s->end) { s->bad = true; return 0; }
        s->bits |= (uint32_t)*s->p++ << s->nbits;
        s->nbits += 8;
    }
    v = s->bits & ((1u << need) - 1);
    s->bits >>= need;
    s->nbits -= need;
    return v;
}

static bool huff_build(huffman *h, const uint8_t *len, int n)
{
    uint16_t offs[16];
    int left = 1;
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    if (h->count[0] == n) return true;
    for (int l = 1; l < 16; l++) {
        left = left * 2 - h->count[l];
        if (left < 0) return false;
    }
    offs[1] = 0;
    for (int l = 1; l < 15; l++) offs[l + 1] = (uint16_t)(offs[l] + h->count[l]);
    for (int i = 0; i < n; i++)
        if (len[i]) h->sym[offs[len[i]]++] = (uint16_t)i;
    return true;
}

static int huff_decode(inflater *s, const huffman *h)
{
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; l++) {
        code |= (int)getbits(s, 1);
        if (code - h->count[l] < first) return h->sym[index + (code - first)];
        index += h->count[l];
        first = (first + h->count[l]) << 1;
        code <<= 1;
    }
    s->bad = true;
    return 0;
}

static bool inflate_codes(inflater *s, const huffman *lens, const huffman *dists)
{
    static const uint16_t lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99,
                                       115, 131, 163, 195, 227, 258};
    static const uint8_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025,
                                       1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint8_t dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12,
                                     13, 13};
    for (;;) {
        int sym = huff_decode(s, lens);
        if (s->bad) return false;
        if (sym < 256) {
            if (s->n >= s->cap) return false;
            s->out[s->n++] = (uint8_t)sym;
        } else if (sym == 256) {
            return true;
        } else {
            size_t len, dist;
            if ((sym -= 257) >= 29) return false;
            len = lbase[sym] + getbits(s, lext[sym]);
            if ((sym = huff_decode(s, dists)) >= 30 || s->bad) return false;
            dist = dbase[sym] + getbits(s, dext[sym]);
            if (s->bad || dist > s->n || s->n + len > s->cap) return false;
            for (; len; len--, s->n++) s->out[s->n] = s->out[s->n - dist];
        }
    }
}

static bool inflate_block(inflater *s, int type)
{
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    huffman lens, dists;
    uint8_t len[320];
    int nlen = 288, ndist = 30;
    if (type == 1) {                                    /* fixed codes */
        for (int i = 0; i < 288; i++) len[i] = (uint8_t)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
        for (int i = 0; i < 30; i++) len[288 + i] = 5;
    } else {                                            /* dynamic codes */
        huffman lencode;
        int ncode, i = 0;
        nlen = (int)getbits(s, 5) + 257; ndist = (int)getbits(s, 5) + 1; ncode = (int)getbits(s, 4) + 4;
        if (nlen > 286 || ndist > 30) return false;
        memset(len, 0, sizeof len);
        for (int k = 0; k < ncode; k++) len[order[k]] = (uint8_t)getbits(s, 3);
        if (!huff_build(&lencode, len, 19)) return false;
        while (i < nlen + ndist) {
            int sym = huff_decode(s, &lencode), rep, val = 0;
            if (s->bad) return false;
            if (sym < 16) { len[i++] = (uint8_t)sym; continue; }
            if (sym == 16) { if (!i) return false; val = len[i - 1]; rep = 3 + (int)getbits(s, 2); }
            else if (sym == 17) rep = 3 + (int)getbits(s, 3);
            else rep = 11 + (int)getbits(s, 7);
            if (i + rep > nlen + ndist) return false;
            while (rep--) len[i++] = (uint8_t)val;
        }
        if (s->bad || len[256] == 0) return false;
    }
    if (!huff_build(&lens, len, nlen) || !huff_build(&dists, len + (type == 1 ? 288 : nlen), ndist)) return false;
    return inflate_codes(s, &lens, &dists);
}

static bool zlib_inflate(const uint8_t *z, size_t zlen, uint8_t *out, size_t cap)
{
    inflater s;
    int last;
    if (zlen < 2 || (z[0] & 15) != 8 || ((z[0] << 8) | z[1]) % 31 || (z[1] & 0x20)) return false;
    memset(&s, 0, sizeof s);
    s.p = z + 2; s.end = z + zlen; s.out = out; s.cap = cap;
    do {
        int type;
        last = (int)getbits(&s, 1);
        type = (int)getbits(&s, 2);
        if (s.bad || type == 3) return false;
        if (type == 0) {                                /* stored */
            size_t n;
            s.bits = 0; s.nbits = 0;
            if (s.end - s.p < 4) return false;
            n = (size_t)(s.p[0] | s.p[1] << 8);
            if ((n ^ 0xFFFF) != (size_t)(s.p[2] | s.p[3] << 8)) return false;
            s.p += 4;
            if ((size_t)(s.end - s.p) < n || s.n + n > s.cap) return false;
            memcpy(s.out + s.n, s.p, n);
            s.p += n; s.n += n;
        } else if (!inflate_block(&s, type)) {
            return false;
        }
    } while (!last);
    return s.n == cap;
}

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

bool png_read(const char *path, uint32_t **argb, int *w, int *h)
{
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    uint8_t *f = NULL, *z = NULL, *raw = NULL, pal[256][4];
    size_t size = 0, zlen = 0, rowbytes, at;
    uint32_t width = 0, height = 0, npal = 0;
    int depth = 0, type = -1, chans, bpp;
    bool ok = false;
    FILE *fp = fs_open(path, "rb");
    *argb = NULL;
    if (!fp) return false;
    if (fseek(fp, 0, SEEK_END) == 0) { long l = ftell(fp); size = l > 0 && l < (1L << 26) ? (size_t)l : 0; }
    if (size && fseek(fp, 0, SEEK_SET) == 0 && (f = malloc(size)) && fread(f, 1, size, fp) != size) size = 0;
    fclose(fp);
    if (!f || size < 8 || memcmp(f, sig, 8) != 0 || !(z = malloc(size))) goto done;
    memset(pal, 255, sizeof pal);
    for (at = 8; at + 12 <= size;) {
        uint32_t len = rd32(f + at);
        const uint8_t *t = f + at + 4, *d = f + at + 8;
        if (len > size - at - 12) goto done;
        if (!memcmp(t, "IHDR", 4) && len >= 13) {
            width = rd32(d); height = rd32(d + 4); depth = d[8]; type = d[9];
            if (d[10] || d[11] || d[12]) goto done;   /* deflate, adaptive filters, not interlaced */
        } else if (!memcmp(t, "PLTE", 4)) {
            npal = len / 3 > 256 ? 256 : len / 3;
            for (uint32_t i = 0; i < npal; i++) { pal[i][0] = d[i * 3]; pal[i][1] = d[i * 3 + 1]; pal[i][2] = d[i * 3 + 2]; }
        } else if (!memcmp(t, "tRNS", 4) && type == 3) {
            for (uint32_t i = 0; i < len && i < 256; i++) pal[i][3] = d[i];
        } else if (!memcmp(t, "IDAT", 4)) {
            memcpy(z + zlen, d, len); zlen += len;
        } else if (!memcmp(t, "IEND", 4)) {
            break;
        }
        at += 12 + len;
    }
    chans = type == 0 ? 1 : type == 2 ? 3 : type == 3 ? 1 : type == 4 ? 2 : type == 6 ? 4 : 0;
    if (!chans || width == 0 || height == 0 || width > 4096 || height > 4096 ||
        !(depth == 8 || (type == 3 && (depth == 1 || depth == 2 || depth == 4)) || (type == 0 && depth < 8 && depth > 0)))
        goto done;
    bpp = depth < 8 ? 1 : chans;
    rowbytes = (width * (uint32_t)chans * (uint32_t)depth + 7) / 8;
    if (!(raw = malloc((rowbytes + 1) * height)) || !zlib_inflate(z, zlen, raw, (rowbytes + 1) * height) ||
        !(*argb = malloc(sizeof **argb * width * height)))
        goto done;
    for (uint32_t y = 0; y < height; y++) {   /* unfilter in place (each row after its filter byte) */
        uint8_t *r = raw + y * (rowbytes + 1) + 1, *up = y ? r - rowbytes - 1 : NULL, ft = r[-1];
        for (size_t x = 0; x < rowbytes; x++) {
            int a = x >= (size_t)bpp ? r[x - (size_t)bpp] : 0, b = up ? up[x] : 0, c = up && x >= (size_t)bpp ? up[x - (size_t)bpp] : 0;
            int pr = a + b - c, pa = abs(pr - a), pb = abs(pr - b), pc = abs(pr - c);
            if (ft == 1) r[x] = (uint8_t)(r[x] + a);
            else if (ft == 2) r[x] = (uint8_t)(r[x] + b);
            else if (ft == 3) r[x] = (uint8_t)(r[x] + (a + b) / 2);
            else if (ft == 4) r[x] = (uint8_t)(r[x] + (pa <= pb && pa <= pc ? a : pb <= pc ? b : c));
            else if (ft) goto done;
        }
        for (uint32_t x = 0; x < width; x++) {
            uint32_t v, al = 255;
            if (depth < 8) {
                int per = 8 / depth, sh = (per - 1 - (int)(x % (uint32_t)per)) * depth;
                v = (uint32_t)(r[x / (uint32_t)per] >> sh) & ((1u << depth) - 1);
                if (type == 0) v = v * 255 / ((1u << depth) - 1);
            } else {
                v = r[x * (uint32_t)chans];
            }
            if (type == 3) {
                (*argb)[y * width + x] = (uint32_t)pal[v][3] << 24 | (uint32_t)pal[v][0] << 16 | (uint32_t)pal[v][1] << 8 | pal[v][2];
                continue;
            }
            if (type == 2 || type == 6) v = v << 16 | (uint32_t)r[x * (uint32_t)chans + 1] << 8 | r[x * (uint32_t)chans + 2];
            else v = v << 16 | v << 8 | v;
            if (type == 4) al = r[x * 2 + 1];
            if (type == 6) al = r[x * 4 + 3];
            (*argb)[y * width + x] = al << 24 | v;
        }
    }
    *w = (int)width; *h = (int)height;
    ok = true;
done:
    if (!ok) { free(*argb); *argb = NULL; }
    free(f); free(z); free(raw);
    return ok;
}

