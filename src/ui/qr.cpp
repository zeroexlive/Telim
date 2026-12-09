// Fresh QR Code encoder (versions 1-10, byte mode) for Telim.
// Written from the QR Code specification (ISO/IEC 18004) as known to the
// author: no decoder, no image I/O, no external dependencies.
// The matrix returned excludes the quiet zone; the caller adds it.

#include "qr.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>

namespace telim::qr {

bool Matrix::at(int x, int y) const {
    if (x < 0 || y < 0 || x >= size || y >= size)
        return false;
    return cells[static_cast<std::size_t>(y) * static_cast<std::size_t>(size) +
                 static_cast<std::size_t>(x)] != 0;
}

namespace {

// ---- Version tables (versions 1..10, index = version - 1) -----------------
// Total codewords per version.
const int kTotalCodewords[10] = {26, 44, 70, 100, 134, 172, 196, 242, 292, 346};
// Error-correction codewords per block, by level (L, M, Q, H).
const int kEcPerBlock[4][10] = {
    {7, 10, 15, 20, 26, 18, 20, 24, 30, 18},  // L
    {10, 16, 26, 18, 24, 16, 18, 22, 22, 26}, // M
    {13, 22, 18, 26, 18, 24, 18, 22, 20, 24}, // Q
    {17, 28, 22, 16, 22, 28, 26, 26, 24, 28}, // H
};
// Number of error-correction blocks, by level.
const int kNumBlocks[4][10] = {
    {1, 1, 1, 1, 1, 2, 2, 2, 2, 4}, // L
    {1, 1, 1, 2, 2, 4, 4, 4, 5, 5}, // M
    {1, 1, 2, 2, 4, 4, 6, 6, 8, 8}, // Q
    {1, 1, 2, 4, 4, 4, 5, 6, 8, 8}, // H
};
// Alignment-pattern centres (excluding the leading 6), by version.
const int kAlignCentres[10][5] = {
    {},            // 1: none
    {18},          // 2
    {22},          // 3
    {26},          // 4
    {30},          // 5
    {34},          // 6
    {22, 38},      // 7
    {24, 42},      // 8
    {26, 46},      // 9
    {28, 50},      // 10
};
const int kAlignCount[10] = {0, 1, 1, 1, 1, 1, 2, 2, 2, 2};

int levelIndex(Level level) {
    switch (level) {
    case Level::L: return 0;
    case Level::M: return 1;
    case Level::Q: return 2;
    case Level::H: return 3;
    }
    return 1;
}

// Format-information error-correction-level bits (first two bits).
int levelFormatBits(Level level) {
    switch (level) {
    case Level::L: return 1; // 01
    case Level::M: return 0; // 00
    case Level::Q: return 3; // 11
    case Level::H: return 2; // 10
    }
    return 0;
}

// ---- GF(256) arithmetic, primitive polynomial x^8+x^4+x^3+x^2+1 (0x11D) --
int gfMul(int a, int b) {
    int result = 0;
    while (b != 0) {
        if ((b & 1) != 0)
            result ^= a;
        a <<= 1;
        if ((a & 0x100) != 0)
            a ^= 0x11D;
        b >>= 1;
    }
    return result;
}

int gfPow(int a, int e) {
    int result = 1;
    while (e > 0) {
        if ((e & 1) != 0)
            result = gfMul(result, a);
        a = gfMul(a, a);
        e >>= 1;
    }
    return result;
}

// Generator polynomial of degree `deg`: product over i of (x + alpha^i),
// coefficients highest-degree first, gen[0] == 1.
std::vector<int> rsGenerator(int deg) {
    std::vector<int> gen{1};
    for (int i = 0; i < deg; ++i) {
        const int a = gfPow(2, i); // alpha^i
        std::vector<int> next(gen.size() + 1, 0);
        for (std::size_t j = 0; j < gen.size(); ++j) {
            next[j] ^= gen[j];                 // * x
            next[j + 1] ^= gfMul(gen[j], a);   // * alpha^i
        }
        gen = next;
    }
    return gen;
}

// Reed-Solomon error-correction bytes for one block: the remainder of
// data(x) * x^deg divided by the generator polynomial.
std::vector<unsigned char> rsRemainder(const std::vector<unsigned char> &data,
                                       const std::vector<int> &gen) {
    const int deg = static_cast<int>(gen.size()) - 1;
    std::vector<int> rem(data.size() + static_cast<std::size_t>(deg), 0);
    for (std::size_t i = 0; i < data.size(); ++i)
        rem[i] = data[i];
    for (std::size_t i = 0; i < data.size(); ++i) {
        const int coef = rem[i];
        if (coef == 0)
            continue;
        for (int j = 1; j <= deg; ++j)
            rem[i + static_cast<std::size_t>(j)] ^= gfMul(gen[static_cast<std::size_t>(j)], coef);
    }
    std::vector<unsigned char> ecc(static_cast<std::size_t>(deg));
    for (int j = 0; j < deg; ++j)
        ecc[static_cast<std::size_t>(j)] =
            static_cast<unsigned char>(rem[data.size() + static_cast<std::size_t>(j)]);
    return ecc;
}

// ---- Bit writer ------------------------------------------------------------
struct BitWriter {
    std::vector<unsigned char> bytes;
    int bitLen = 0; // number of valid bits

    void appendBits(unsigned int value, int count) {
        for (int i = count - 1; i >= 0; --i) {
            const int bit = (value >> i) & 1;
            if (bitLen % 8 == 0)
                bytes.push_back(0);
            if (bit != 0)
                bytes.back() |= static_cast<unsigned char>(1 << (7 - (bitLen % 8)));
            ++bitLen;
        }
    }
};

// ---- Mask patterns ---------------------------------------------------------
bool maskBit(int mask, int x, int y) {
    switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (y / 2 + x / 3) % 2 == 0;
    case 5: return (x * y) % 2 + (x * y) % 3 == 0;
    case 6: return ((x * y) % 2 + (x * y) % 3) % 2 == 0;
    case 7: return ((x + y) % 2 + (x * y) % 3) % 2 == 0;
    }
    return false;
}

// ---- Penalty evaluation (N1=3, N2=3, N3=40, N4=10) -------------------------
int penaltyScore(const std::vector<unsigned char> &cells, int size) {
    int score = 0;
    // N1: runs of >= 5 same-colour modules in each row and column.
    for (int y = 0; y < size; ++y) {
        int run = 1;
        int prev = cells[static_cast<std::size_t>(y) * size];
        for (int x = 1; x < size; ++x) {
            const int cur = cells[static_cast<std::size_t>(y) * size + x];
            if (cur == prev) {
                ++run;
            } else {
                if (run >= 5)
                    score += 3 + (run - 5);
                run = 1;
                prev = cur;
            }
        }
        if (run >= 5)
            score += 3 + (run - 5);
    }
    for (int x = 0; x < size; ++x) {
        int run = 1;
        int prev = cells[static_cast<std::size_t>(x)];
        for (int y = 1; y < size; ++y) {
            const int cur = cells[static_cast<std::size_t>(y) * size + x];
            if (cur == prev) {
                ++run;
            } else {
                if (run >= 5)
                    score += 3 + (run - 5);
                run = 1;
                prev = cur;
            }
        }
        if (run >= 5)
            score += 3 + (run - 5);
    }
    // N2: each 2x2 block of the same colour.
    for (int y = 0; y + 1 < size; ++y) {
        for (int x = 0; x + 1 < size; ++x) {
            const unsigned char c = cells[static_cast<std::size_t>(y) * size + x];
            if (c == cells[static_cast<std::size_t>(y) * size + x + 1] &&
                c == cells[static_cast<std::size_t>(y + 1) * size + x] &&
                c == cells[static_cast<std::size_t>(y + 1) * size + x + 1])
                score += 3;
        }
    }
    // N3: finder-like patterns 10111010000 / 00001011101 in rows and columns.
    auto matchesN3 = [](const unsigned char *p) {
        // p[0..10]; pattern A = 1,0,1,1,1,0,1,0,0,0,0 ; pattern B is its reverse.
        static const int kA[11] = {1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0};
        static const int kB[11] = {0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1};
        bool a = true, b = true;
        for (int i = 0; i < 11; ++i) {
            if (p[i] != kA[i])
                a = false;
            if (p[i] != kB[i])
                b = false;
        }
        return a || b;
    };
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x + 11 <= size; ++x) {
            if (matchesN3(&cells[static_cast<std::size_t>(y) * size + x]))
                score += 40;
        }
    }
    for (int x = 0; x < size; ++x) {
        for (int y = 0; y + 11 <= size; ++y) {
            unsigned char col[11];
            for (int i = 0; i < 11; ++i)
                col[i] = cells[static_cast<std::size_t>(y + i) * size + x];
            if (matchesN3(col))
                score += 40;
        }
    }
    // N4: proportion of dark modules. Total is always odd, so the dark
    // count can never be exactly half; k is >= 0. Bands are 5% wide:
    // within 5% of 50% scores 0, the next 5% scores 10, and so on.
    int dark = 0;
    for (unsigned char c : cells)
        dark += c;
    const int total = size * size;
    const long long diff = std::llabs(static_cast<long long>(dark) * 20 -
                                      static_cast<long long>(total) * 10);
    long long k = (diff + total - 1) / total - 1; // ceil(diff/total) - 1
    if (k < 0)
        k = 0;
    score += static_cast<int>(k) * 10;
    return score;
}

// ---- Format / version information ------------------------------------------
// 15-bit format string: 2 EC-level bits + 3 mask bits, BCH(15,5) with
// generator 10100110111, XOR mask 101010000010010.
int formatBits(Level level, int mask) {
    const int data = (levelFormatBits(level) << 3) | mask;
    int rem = data;
    for (int i = 0; i < 10; ++i)
        rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    return ((data << 10) | rem) ^ 0x5412;
}

// 18-bit version string for versions >= 7: BCH(18,6) with generator
// 1111100100101.
int versionBits(int version) {
    int rem = version;
    for (int i = 0; i < 12; ++i)
        rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
    return (version << 12) | rem;
}

} // namespace

bool encode(const std::string &text, Level level, Matrix &out) {
    const int li = levelIndex(level);

    // Choose the smallest version that fits.
    int version = -1;
    int dataCodewords = 0;
    for (int v = 1; v <= 10; ++v) {
        const int dc = kTotalCodewords[v - 1] -
                       kNumBlocks[li][v - 1] * kEcPerBlock[li][v - 1];
        const int ccBits = (v <= 9) ? 8 : 16;
        const int needed = 4 + ccBits + 8 * static_cast<int>(text.size());
        if (needed <= dc * 8) {
            version = v;
            dataCodewords = dc;
            break;
        }
    }
    if (version < 0)
        return false;

    const int ecLen = kEcPerBlock[li][version - 1];
    const int numBlocks = kNumBlocks[li][version - 1];
    const int totalCodewords = kTotalCodewords[version - 1];

    // --- Build the data bit stream (byte mode) ------------------------------
    BitWriter bw;
    bw.appendBits(0x4, 4); // byte mode indicator 0100
    bw.appendBits(static_cast<unsigned int>(text.size()),
                  (version <= 9) ? 8 : 16); // character count
    for (unsigned char ch : text)
        bw.appendBits(ch, 8);
    const int capacityBits = dataCodewords * 8;
    const int terminator = std::min(4, capacityBits - bw.bitLen);
    bw.appendBits(0, terminator);
    while (bw.bitLen % 8 != 0)
        bw.appendBits(0, 1);
    unsigned char pad = 0xEC;
    while (static_cast<int>(bw.bytes.size()) < dataCodewords) {
        bw.bytes.push_back(pad);
        pad = (pad == 0xEC) ? 0x11 : 0xEC;
    }

    // --- Split into blocks, compute Reed-Solomon ECC, interleave ------------
    // Short blocks have length floor(total/numBlocks); the remaining blocks
    // are one codeword longer. This is the two-block-group layout.
    const int shortBlockLen = totalCodewords / numBlocks;
    const int numShortBlocks = numBlocks - totalCodewords % numBlocks;
    const std::vector<int> gen = rsGenerator(ecLen);
    struct Block {
        std::vector<unsigned char> data;
        std::vector<unsigned char> ecc;
    };
    std::vector<Block> blocks;
    blocks.reserve(static_cast<std::size_t>(numBlocks));
    std::size_t dataOffset = 0;
    for (int i = 0; i < numBlocks; ++i) {
        const int blockLen = shortBlockLen + (i < numShortBlocks ? 0 : 1);
        const int dataLen = blockLen - ecLen;
        Block b;
        b.data.assign(bw.bytes.begin() + static_cast<std::ptrdiff_t>(dataOffset),
                      bw.bytes.begin() + static_cast<std::ptrdiff_t>(dataOffset + dataLen));
        dataOffset += static_cast<std::size_t>(dataLen);
        b.ecc = rsRemainder(b.data, gen);
        blocks.push_back(std::move(b));
    }
    std::vector<unsigned char> codewords;
    codewords.reserve(static_cast<std::size_t>(totalCodewords));
    int maxDataLen = 0;
    for (const Block &b : blocks)
        maxDataLen = std::max(maxDataLen, static_cast<int>(b.data.size()));
    for (int i = 0; i < maxDataLen; ++i) {
        for (const Block &b : blocks) {
            if (i < static_cast<int>(b.data.size()))
                codewords.push_back(b.data[static_cast<std::size_t>(i)]);
        }
    }
    for (int i = 0; i < ecLen; ++i) {
        for (const Block &b : blocks)
            codewords.push_back(b.ecc[static_cast<std::size_t>(i)]);
    }

    // --- Draw the matrix ------------------------------------------------------
    const int size = version * 4 + 17;
    std::vector<unsigned char> cells(static_cast<std::size_t>(size) * size, 0);
    std::vector<unsigned char> isFunction(static_cast<std::size_t>(size) * size, 0);
    auto set = [&](int x, int y, int value, bool function = true) {
        if (x < 0 || y < 0 || x >= size || y >= size)
            return;
        cells[static_cast<std::size_t>(y) * size + x] = static_cast<unsigned char>(value);
        if (function)
            isFunction[static_cast<std::size_t>(y) * size + x] = 1;
    };

    // Finder patterns with separators, at the three corners.
    auto drawFinder = [&](int fx, int fy) {
        for (int dy = -1; dy <= 7; ++dy) {
            for (int dx = -1; dx <= 7; ++dx) {
                const int x = fx + dx, y = fy + dy;
                if (x < 0 || y < 0 || x >= size || y >= size)
                    continue;
                if (dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6) {
                    const bool dark = (dx == 0 || dx == 6 || dy == 0 || dy == 6) ||
                                      (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4);
                    set(x, y, dark ? 1 : 0);
                } else {
                    set(x, y, 0); // separator (white)
                }
            }
        }
    };
    drawFinder(0, 0);
    drawFinder(size - 7, 0);
    drawFinder(0, size - 7);

    // Timing patterns (row 6 and column 6).
    for (int i = 8; i <= size - 9; ++i) {
        const int v = (i % 2 == 0) ? 1 : 0;
        set(i, 6, v);
        set(6, i, v);
    }

    // Alignment patterns.
    {
        std::vector<int> centres{6};
        for (int i = 0; i < kAlignCount[version - 1]; ++i)
            centres.push_back(kAlignCentres[version - 1][i]);
        for (int cy : centres) {
            for (int cx : centres) {
                // Skip the three positions that coincide with finders.
                if ((cx == 6 && cy == 6) ||
                    (cx == size - 7 && cy == 6) ||
                    (cx == 6 && cy == size - 7))
                    continue;
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        const bool dark = (dx == -2 || dx == 2 || dy == -2 || dy == 2) ||
                                          (dx == 0 && dy == 0);
                        set(cx + dx, cy + dy, dark ? 1 : 0);
                    }
                }
            }
        }
    }

    // Dark module.
    set(8, version * 4 + 9, 1);

    // Reserve the format-information areas (values filled in after masking).
    for (int i = 0; i <= 5; ++i) {
        set(8, i, 0);
        set(i, 8, 0);
    }
    set(8, 7, 0);
    set(8, 8, 0);
    set(7, 8, 0);
    for (int i = 9; i < 15; ++i)
        set(14 - i, 8, 0);
    for (int i = 0; i < 8; ++i)
        set(size - 1 - i, 8, 0);
    for (int i = 8; i < 15; ++i)
        set(8, size - 15 + i, 0);
    // Reserve the version-information areas (versions >= 7).
    if (version >= 7) {
        for (int i = 0; i < 18; ++i) {
            const int a = size - 11 + i % 3;
            const int b = i / 3;
            set(a, b, 0);
            set(b, a, 0);
        }
    }

    // --- Place data bits (zigzag, two columns at a time, upwards/downwards) --
    {
        std::size_t bitIndex = 0;
        const std::size_t totalBits = codewords.size() * 8;
        for (int right = size - 1; right >= 1; right -= 2) {
            if (right == 6)
                right = 5;
            const bool upward = ((right + 1) & 2) == 0;
            for (int vert = 0; vert < size; ++vert) {
                for (int j = 0; j < 2; ++j) {
                    const int x = right - j;
                    const int y = upward ? size - 1 - vert : vert;
                    if (isFunction[static_cast<std::size_t>(y) * size + x] == 0 &&
                        bitIndex < totalBits) {
                        const int bit = (codewords[bitIndex / 8] >>
                                         (7 - static_cast<int>(bitIndex % 8))) &
                                        1;
                        cells[static_cast<std::size_t>(y) * size + x] =
                            static_cast<unsigned char>(bit);
                        ++bitIndex;
                    }
                }
            }
        }
    }

    // --- Try all 8 masks, keep the lowest penalty ----------------------------
    const int versionInfo = (version >= 7) ? versionBits(version) : 0;
    auto drawFormatAndVersion = [&](std::vector<unsigned char> &m, int mask) {
        const int bits = formatBits(level, mask);
        auto bit = [&](int i) { return (bits >> i) & 1; };
        auto put = [&](int x, int y, int v) {
            m[static_cast<std::size_t>(y) * size + x] = static_cast<unsigned char>(v);
        };
        for (int i = 0; i <= 5; ++i)
            put(8, i, bit(i));
        put(8, 7, bit(6));
        put(8, 8, bit(7));
        put(7, 8, bit(8));
        for (int i = 9; i < 15; ++i)
            put(14 - i, 8, bit(i));
        for (int i = 0; i < 8; ++i)
            put(size - 1 - i, 8, bit(i));
        for (int i = 8; i < 15; ++i)
            put(8, size - 15 + i, bit(i));
        put(8, size - 8, 1); // dark module: (x=8, y=4*version+9 == size-8)
        if (version >= 7) {
            for (int i = 0; i < 18; ++i) {
                const int v = (versionInfo >> i) & 1;
                const int a = size - 11 + i % 3;
                const int b = i / 3;
                put(a, b, v);
                put(b, a, v);
            }
        }
    };

    int bestMask = 0;
    int bestScore = -1;
    std::vector<unsigned char> bestCells;
    for (int mask = 0; mask < 8; ++mask) {
        std::vector<unsigned char> candidate = cells;
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                if (isFunction[static_cast<std::size_t>(y) * size + x] == 0 &&
                    maskBit(mask, x, y))
                    candidate[static_cast<std::size_t>(y) * size + x] ^= 1;
            }
        }
        drawFormatAndVersion(candidate, mask);
        const int score = penaltyScore(candidate, size);
        if (bestScore < 0 || score < bestScore) {
            bestScore = score;
            bestMask = mask;
            bestCells = candidate;
        }
    }
    (void)bestMask;

    out.size = size;
    out.cells = bestCells;
    return true;
}

} // namespace telim::qr
