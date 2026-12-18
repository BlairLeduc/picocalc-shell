/* bininfo.c — a program's binary info (bininfo.h).
 *
 * Near the start of the image, after the vector table, the SDK puts a
 * header of five words: BINARY_INFO_MARKER_START, the start and end of
 * an array of pointers to entries, the address mapping table, and
 * BINARY_INFO_MARKER_END. A string entry is { u16 type, u16 tag, u32 id,
 * u32 pointer }. The mapping table is { source, dest start, dest end }
 * rows ending with a zero source: data the program copies to RAM, which
 * in the image is still at its source. Every pointer is checked to lie
 * in the image, so a damaged one gives NULL, never a stray read. */

#include "bininfo.h"

#include <stddef.h>
#include <string.h>

#define MARKER_START 0x7188ebf2u
#define MARKER_END   0xe71aa390u
#define TYPE_ID_AND_STRING 6u
#define TAG_RP ((uint16_t)('R' | ('P' << 8)))

/* How far into the image the header is looked for: past the RP2350's
 * vector table, as picotool looks. */
#define HEADER_SEARCH 1024u
#define MAP_ROWS_MAX  16u
#define ENTRIES_MAX   256u
#define STRING_MAX    256u

typedef struct {
    bininfo_read_fn read;
    void *ctx;
    uint32_t len, addr, map;
} image_t;

/* The word at `off` in the image: false if it cannot be read. */
static bool rd32(const image_t *im, int64_t off, uint32_t *v) {
    uint8_t p[4];
    if (off < 0 || off + 4 > im->len || !im->read(im->ctx, (uint32_t)off, p, 4)) return false;
    *v = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    return true;
}

/* The image offset of `n` bytes the program sees at `a`, or -1:
 * directly, or through the mapping table. */
static int64_t direct(const image_t *im, uint32_t a, uint32_t n) {
    if (a < im->addr || a - im->addr > im->len || im->len - (a - im->addr) < n) return -1;
    return a - im->addr;
}

static int64_t locate(const image_t *im, uint32_t a, uint32_t n) {
    int64_t at = direct(im, a, n);
    if (at >= 0 || !im->map) return at;
    for (uint32_t row = 0; row < MAP_ROWS_MAX; row++) {
        int64_t r = direct(im, im->map + row * 12u, 12u);
        uint32_t src, lo, hi;
        if (r < 0 || !rd32(im, r, &src) || !rd32(im, r + 4, &lo) || !rd32(im, r + 8, &hi)) return -1;
        if (src == 0) return -1;
        if (a >= lo && a < hi && hi - a >= n) return direct(im, src + (a - lo), n);
    }
    return -1;
}

/* The offset of the string with `id`, or -1. */
static int64_t find(image_t *im, uint32_t id) {
    uint32_t search = im->len < HEADER_SEARCH ? im->len : HEADER_SEARCH;
    uint32_t w;
    for (uint32_t h = 0; h + 20u <= search; h += 4) {
        if (!rd32(im, h, &w) || w != MARKER_START || !rd32(im, h + 16, &w) || w != MARKER_END) continue;
        uint32_t first, last;
        if (!rd32(im, h + 4, &first) || !rd32(im, h + 8, &last) || !rd32(im, h + 12, &im->map)) return -1;
        if (last < first || (last - first) / 4u > ENTRIES_MAX) return -1;
        for (uint32_t p = first; p < last; p += 4) {
            uint32_t ptr, type, eid, str;
            if (!rd32(im, locate(im, p, 4), &ptr)) return -1;
            int64_t e = locate(im, ptr, 12);
            if (!rd32(im, e, &type) || type != (TYPE_ID_AND_STRING | (uint32_t)TAG_RP << 16) ||
                !rd32(im, e + 4, &eid) || eid != id)
                continue;
            return rd32(im, e + 8, &str) ? locate(im, str, 1) : -1;
        }
        return -1;
    }
    return -1;
}

bool bininfo_read(bininfo_read_fn read, void *ctx, uint32_t len, uint32_t addr, uint32_t id,
                  char *out, uint32_t size) {
    image_t im = { read, ctx, len, addr, 0 };
    int64_t s = find(&im, id);
    if (s < 0) return false;
    /* The string must end inside the image; a longer one than `out` is cut. */
    for (uint32_t i = 0; i < STRING_MAX && (uint64_t)s + i < len; i++) {
        char c;
        if (!read(ctx, (uint32_t)s + i, &c, 1)) return false;
        if (i + 1u < size) out[i] = c;
        else if (i + 1u == size) out[i] = '\0';
        if (c == '\0') return true;
    }
    return false;
}

static bool from_memory(void *ctx, uint32_t off, void *buf, uint32_t n) {
    memcpy(buf, (const uint8_t *)ctx + off, n);
    return true;
}

const char *bininfo_string(const uint8_t *img, uint32_t len, uint32_t addr, uint32_t id) {
    image_t im = { from_memory, (void *)(uintptr_t)img, len, addr, 0 };
    int64_t s = find(&im, id);
    if (s < 0) return NULL;
    uint32_t max = len - (uint32_t)s < STRING_MAX ? len - (uint32_t)s : STRING_MAX;
    return memchr(img + s, '\0', max) ? (const char *)img + s : NULL;
}
