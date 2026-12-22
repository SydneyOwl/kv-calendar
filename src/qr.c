#include "qr.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* ISO/IEC 18004 version 10-M uses four 43-byte data blocks and one 44-byte block. */
enum {
    SIZE = KV_QR_SIZE,
    BLOCKS = 5,
    SHORT_BLOCK = 43,
    ECC_BYTES = 26,
    DATA_BYTES = BLOCKS * SHORT_BLOCK + 1,
    TOTAL_BYTES = DATA_BYTES + BLOCKS * ECC_BYTES,
};

struct layout {
    struct kv_qr modules;
    bool function[SIZE][SIZE];
};

static void append_bits(uint8_t data[DATA_BYTES], size_t *offset, unsigned value, int count)
{
    for (int bit = count - 1; bit >= 0; --bit, ++*offset)
        data[*offset / 8] |= ((value >> bit) & 1u) << (7 - *offset % 8);
}

static uint8_t gf_multiply(uint8_t left, uint8_t right)
{
    uint8_t product = 0;
    for (; right; right >>= 1) {
        if (right & 1)
            product ^= left;
        /* Reduce by the QR field polynomial x^8 + x^4 + x^3 + x^2 + 1. */
        left = (left << 1) ^ (left & 0x80 ? 0x1d : 0);
    }
    return product;
}

static void make_codewords(uint8_t out[TOTAL_BYTES], const char *payload, size_t length)
{
    uint8_t data[DATA_BYTES] = {0};
    size_t offset = 0;
    append_bits(data, &offset, 4, 4); /* Byte mode. */
    append_bits(data, &offset, length, 16);
    for (size_t i = 0; i < length; ++i)
        append_bits(data, &offset, (unsigned char)payload[i], 8);
    append_bits(data, &offset, 0, 4); /* Terminator also aligns this segment to a byte. */
    for (size_t i = offset / 8; i < DATA_BYTES; ++i)
        data[i] = (i - offset / 8) % 2 == 0 ? 0xec : 0x11;

    /* Build the Reed-Solomon generator from successive powers of two, omitting its leading 1. */
    uint8_t generator[ECC_BYTES] = {[ECC_BYTES - 1] = 1};
    uint8_t root = 1;
    for (int i = 0; i < ECC_BYTES; ++i) {
        for (int j = 0; j < ECC_BYTES; ++j) {
            generator[j] = gf_multiply(generator[j], root);
            if (j + 1 < ECC_BYTES)
                generator[j] ^= generator[j + 1];
        }
        root = gf_multiply(root, 2);
    }

    uint8_t ecc[BLOCKS][ECC_BYTES] = {0};
    for (int block = 0; block < BLOCKS; ++block) {
        int count = SHORT_BLOCK + (block == BLOCKS - 1);
        for (int i = 0; i < count; ++i) {
            uint8_t lead = data[block * SHORT_BLOCK + i] ^ ecc[block][0];
            memmove(ecc[block], ecc[block] + 1, ECC_BYTES - 1);
            ecc[block][ECC_BYTES - 1] = 0;
            for (int j = 0; j < ECC_BYTES; ++j)
                ecc[block][j] ^= gf_multiply(generator[j], lead);
        }
    }

    size_t next = 0;
    for (int i = 0; i < SHORT_BLOCK; ++i)
        for (int block = 0; block < BLOCKS; ++block)
            out[next++] = data[block * SHORT_BLOCK + i];
    out[next++] = data[DATA_BYTES - 1];
    for (int i = 0; i < ECC_BYTES; ++i)
        for (int block = 0; block < BLOCKS; ++block)
            out[next++] = ecc[block][i];
}

static void mark(struct layout *layout, int x, int y, bool dark)
{
    if (x >= 0 && y >= 0 && x < SIZE && y < SIZE) {
        layout->modules.dark[y][x] = dark;
        layout->function[y][x] = true;
    }
}

static void square_pattern(struct layout *layout, int x, int y, bool finder)
{
    int radius = finder ? 4 : 2;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            int distance = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
            bool dark = finder ? distance == 3 || distance <= 1 : distance != 1;
            mark(layout, x + dx, y + dy, dark);
        }
    }
}

static void write_format(struct kv_qr *qr, unsigned bits)
{
    for (int i = 0; i < 6; ++i)
        qr->dark[i][8] = (bits >> i) & 1;
    qr->dark[7][8] = (bits >> 6) & 1;
    qr->dark[8][8] = (bits >> 7) & 1;
    qr->dark[8][7] = (bits >> 8) & 1;
    for (int i = 9; i < 15; ++i)
        qr->dark[8][14 - i] = (bits >> i) & 1;
    for (int i = 0; i < 8; ++i)
        qr->dark[8][SIZE - 1 - i] = (bits >> i) & 1;
    for (int i = 8; i < 15; ++i)
        qr->dark[SIZE - 15 + i][8] = (bits >> i) & 1;
    qr->dark[SIZE - 8][8] = 1;
}

static void place_functions(struct layout *layout)
{
    for (int i = 0; i < SIZE; ++i) {
        mark(layout, 6, i, i % 2 == 0);
        mark(layout, i, 6, i % 2 == 0);
    }
    square_pattern(layout, 3, 3, true);
    square_pattern(layout, SIZE - 4, 3, true);
    square_pattern(layout, 3, SIZE - 4, true);
    static const int alignment[][2] = {{6, 28}, {28, 6}, {28, 28}, {28, 50}, {50, 28}, {50, 50}};
    for (size_t i = 0; i < sizeof(alignment) / sizeof(alignment[0]); ++i)
        square_pattern(layout, alignment[i][0], alignment[i][1], false);

    /* Reserve both copies of the format bits before placing data. */
    for (int i = 0; i < 9; ++i) {
        mark(layout, 8, i, i == 6);
        mark(layout, i, 8, i == 6);
    }
    for (int i = 0; i < 8; ++i) {
        mark(layout, 8, SIZE - 8 + i, false);
        mark(layout, SIZE - 8 + i, 8, false);
    }
    /* Annex D: version 10 and its BCH check bits. */
    unsigned version_bits = 0x0a4d3;
    for (int i = 0; i < 18; ++i) {
        int near = i / 3;
        int far = SIZE - 11 + i % 3;
        bool dark = (version_bits >> i) & 1;
        mark(layout, far, near, dark);
        mark(layout, near, far, dark);
    }
}

static void place_codewords(struct layout *layout, const uint8_t codewords[TOTAL_BYTES])
{
    size_t offset = 0;
    bool upward = true;
    for (int right = SIZE - 1; right > 0; right -= 2) {
        if (right == 6)
            --right;
        for (int i = 0; i < SIZE; ++i) {
            int y = upward ? SIZE - 1 - i : i;
            for (int x = right; x >= right - 1; --x) {
                if (!layout->function[y][x] && offset < TOTAL_BYTES * 8) {
                    layout->modules.dark[y][x] = (codewords[offset / 8] >> (7 - offset % 8)) & 1;
                    ++offset;
                }
            }
        }
        upward = !upward;
    }
}

static bool mask_at(int mask, int x, int y)
{
    switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (y / 2 + x / 3) % 2 == 0;
    case 5: return x * y % 2 + x * y % 3 == 0;
    case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

static int score_line(const struct kv_qr *qr, int line, bool vertical)
{
    /* Runs alternate light/dark, including the light quiet zone at each end. */
    int runs[SIZE + 2] = {4};
    int last = 0, same = 0, score = 0;
    bool dark = false;
    for (int i = 0; i < SIZE; ++i) {
        bool next = vertical ? qr->dark[i][line] : qr->dark[line][i];
        if (next != dark) {
            dark = next;
            ++last;
            same = 0;
        }
        ++runs[last];
        if (++same == 5)
            score += 3;
        else if (same > 5)
            ++score;
    }
    runs[last + (dark ? 1 : 0)] += 4;
    last += dark ? 1 : 0;

    for (int i = 1; i + 5 <= last; i += 2) {
        int n = runs[i];
        if (runs[i + 1] == n && runs[i + 2] == 3 * n && runs[i + 3] == n && runs[i + 4] == n) {
            if (runs[i - 1] >= 4 * n && runs[i + 5] >= n)
                score += 40;
            if (runs[i + 5] >= 4 * n && runs[i - 1] >= n)
                score += 40;
        }
    }
    return score;
}

static int mask_penalty(const struct kv_qr *qr)
{
    int score = 0, dark = 0;
    for (int y = 0; y < SIZE; ++y) {
        score += score_line(qr, y, false);
        score += score_line(qr, y, true);
        for (int x = 0; x < SIZE; ++x) {
            uint8_t current = qr->dark[y][x];
            dark += current;
            if (x > 0 && y > 0 && current == qr->dark[y][x - 1] &&
                current == qr->dark[y - 1][x] && current == qr->dark[y - 1][x - 1])
                score += 3;
        }
    }
    return score + abs(dark * 20 - 10 * SIZE * SIZE) / (SIZE * SIZE) * 10;
}

bool kv_qr_encode(struct kv_qr *qr, const char *data, size_t length)
{
    if (length > KV_QR_CAPACITY)
        return false;
    uint8_t codewords[TOTAL_BYTES];
    make_codewords(codewords, data, length);
    struct layout layout = {0};
    place_functions(&layout);
    place_codewords(&layout, codewords);

    /* Annex C: masked format words for medium error correction. */
    static const unsigned format[] = {0x5412, 0x5125, 0x5e7c, 0x5b4b, 0x45f9, 0x40ce, 0x4f97, 0x4aa0};
    int best = INT_MAX;
    for (int mask = 0; mask < 8; ++mask) {
        struct kv_qr candidate = layout.modules;
        for (int y = 0; y < SIZE; ++y)
            for (int x = 0; x < SIZE; ++x)
                if (!layout.function[y][x] && mask_at(mask, x, y))
                    candidate.dark[y][x] ^= 1;
        write_format(&candidate, format[mask]);
        int penalty = mask_penalty(&candidate);
        if (penalty < best) {
            *qr = candidate;
            best = penalty;
        }
    }
    return true;
}
