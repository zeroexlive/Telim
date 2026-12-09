// Headless tests for telim::qr (src/ui/qr.h, src/ui/qr.cpp).
// No CUI dependency. Compile by hand:
//   g++ -std=c++17 -Wall -Wextra -I src tests/test_qr.cpp src/ui/qr.cpp
//       -o /tmp/test_qr && /tmp/test_qr

#include "ui/qr.h"

#include <cstdio>
#include <string>

namespace {

int failures = 0;
int checks = 0;

void check(bool ok, const char *what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}

bool rowsEqual(const telim::qr::Matrix &m, const char *const *rows, int n) {
    if (m.size != n)
        return false;
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            if (m.at(x, y) != (rows[y][x] == '1'))
                return false;
        }
    }
    return true;
}

// Finder pattern, 7x7, as rows of '1' (dark) / '0' (light).
const char *kFinder[7] = {
    "1111111",
    "1000001",
    "1011101",
    "1011101",
    "1011101",
    "1000001",
    "1111111",
};

void checkFinder(const telim::qr::Matrix &m, int fx, int fy, const char *where) {
    for (int dy = 0; dy < 7; ++dy) {
        for (int dx = 0; dx < 7; ++dx) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%s finder cell (%d,%d)", where, fx + dx, fy + dy);
            check(m.at(fx + dx, fy + dy) == (kFinder[dy][dx] == '1'), buf);
        }
    }
    // Separator: the white border around the finder.
    for (int i = 0; i < 7; ++i) {
        check(!m.at(fx - 1, fy + i) || fx == 0, "left separator is light");
        check(!m.at(fx + 7, fy + i) || fx + 7 >= m.size, "right separator is light");
        check(!m.at(fx + i, fy - 1) || fy == 0, "top separator is light");
        check(!m.at(fx + i, fy + 7) || fy + 7 >= m.size, "bottom separator is light");
    }
}

} // namespace

// Golden matrix 1: "HELLO WORLD" at level L (version 1, 21x21, mask 3).
// Generated from the reference `qrcode` library in byte mode; the library's
// default output for this input is identical (same version and mask).
const char *kGoldenHelloL[21] = {
    "111111101011101111111",
    "100000100011001000001",
    "101110101101001011101",
    "101110101100101011101",
    "101110101001001011101",
    "100000100111101000001",
    "111111101010101111111",
    "000000000001100000000",
    "111100101111110011101",
    "010111010011111101100",
    "111100101001010100011",
    "111111010001000101010",
    "111000110100110000101",
    "000000001101001100101",
    "111111100011111110000",
    "100000100000010101111",
    "101110100010101001000",
    "101110101010001001110",
    "101110101110100100100",
    "100000101101011110001",
    "111111101001010100000",
};

// Golden matrix 2: a Telegram login link at level M (version 4, 33x33,
// mask 0). Generated from the reference `qrcode` library in byte mode with
// the mask forced to 0, the mask the spec penalty evaluation selects
// (lowest total penalty). Note: the installed library's default
// auto-selection does not minimise its own published penalty score for
// this input (it picks mask 5), so the golden is pinned to the
// spec-minimum mask; with the same mask forced, the library's matrix is
// bit-identical to this one.
const char *kGoldenTgM[33] = {
    "111111100010011000100011001111111",
    "100000101010001111011111101000001",
    "101110100011111010011001001011101",
    "101110100011011001110110101011101",
    "101110101001101010110110001011101",
    "100000100101100101011001101000001",
    "111111101010101010101010101111111",
    "000000000001111101100111100000000",
    "101010100101000111011101100010010",
    "100101000001111111111100111000010",
    "101011111010101001000100100101011",
    "001111010001011001111101110011010",
    "001010110000001001001000111101010",
    "100110011011101001101111110000011",
    "110110111111011011001000111010111",
    "111000000001111101100111001000010",
    "010011100011010110001101011000111",
    "110111001000100010111100111001110",
    "101001110001001000100110001010011",
    "111000000010100011010100100011001",
    "101100100001011011001001111010010",
    "001101011100100011111010100001001",
    "101110101000011010100100000101111",
    "011000001001010101101101100011010",
    "101000111101111110001110111111010",
    "000000001011000011011010100010111",
    "111111100100001011000011101011011",
    "100000100010011001110111100011000",
    "101110101110000011001000111110001",
    "101110100010011111011011100111001",
    "101110101110001011001001000110101",
    "100000100111011111010111010010010",
    "111111101001101010011001100100111",
};

int main() {
    using namespace telim::qr;

    // --- "HELLO WORLD" at L: structural checks + golden matrix ----------
    Matrix helloL;
    check(encode("HELLO WORLD", Level::L, helloL), "HELLO WORLD L encodes");
    check(helloL.size == 21, "HELLO WORLD L is version 1 (21x21)");
    checkFinder(helloL, 0, 0, "top-left");
    checkFinder(helloL, helloL.size - 7, 0, "top-right");
    checkFinder(helloL, 0, helloL.size - 7, "bottom-left");
    // Timing patterns: row 6 and column 6 alternate, starting dark at 8.
    for (int i = 8; i <= helloL.size - 9; ++i) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "timing row 6 col %d", i);
        check(helloL.at(i, 6) == (i % 2 == 0), buf);
        std::snprintf(buf, sizeof(buf), "timing col 6 row %d", i);
        check(helloL.at(6, i) == (i % 2 == 0), buf);
    }
    // Dark module for version 1 is at (8, 4*1+9) = (8, 13).
    check(helloL.at(8, 13), "dark module (8,13) is dark");
    check(rowsEqual(helloL, kGoldenHelloL, 21), "HELLO WORLD L golden matrix");

    // --- Telegram login link at M: golden matrix -------------------------
    Matrix tg;
    check(encode("tg://login?token=AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8",
                 Level::M, tg),
          "tg login link M encodes");
    check(tg.size == 33, "tg login link M is version 4 (33x33)");
    checkFinder(tg, 0, 0, "top-left");
    checkFinder(tg, tg.size - 7, 0, "top-right");
    checkFinder(tg, 0, tg.size - 7, "bottom-left");
    check(tg.at(8, 4 * 4 + 9), "dark module (8,25) is dark");
    check(rowsEqual(tg, kGoldenTgM, 33), "tg login link M golden matrix");

    // --- Version selection, alignment and version info -------------------
    Matrix v7;
    check(encode(std::string(110, 'A'), Level::M, v7), "110 chars M encodes");
    check(v7.size == 45, "110 chars M is version 7 (45x45)");
    // Alignment pattern centred at (38, 38) for version 7: 5x5, dark
    // border and dark centre, light ring in between.
    check(v7.at(38, 38), "V7 alignment centre (38,38) is dark");
    check(v7.at(36, 36) && v7.at(40, 36) && v7.at(36, 40) && v7.at(40, 40),
          "V7 alignment corners are dark");
    check(!v7.at(37, 37) && !v7.at(39, 37) && !v7.at(37, 39) && !v7.at(39, 39),
          "V7 alignment inner ring is light");
    // Version info exists for version >= 7: the 3x6 block at the top
    // right (x = size-11..size-9, y = 0..5) is not all light.
    {
        bool anyDark = false;
        for (int y = 0; y < 6; ++y)
            for (int x = v7.size - 11; x <= v7.size - 9; ++x)
                anyDark = anyDark || v7.at(x, y);
        check(anyDark, "V7 version info block present");
    }
    Matrix v10;
    check(encode(std::string(200, 'C'), Level::M, v10), "200 chars M encodes");
    check(v10.size == 57, "200 chars M is version 10 (57x57)");

    // --- Levels, UTF-8, empty input, overflow ----------------------------
    Matrix helloQ;
    check(encode("HELLO WORLD", Level::Q, helloQ), "HELLO WORLD Q encodes");
    check(helloQ.size == 21, "HELLO WORLD Q is version 1 (21x21)");
    Matrix helloH;
    check(encode("HELLO WORLD", Level::H, helloH), "HELLO WORLD H encodes");
    check(helloH.size == 25, "HELLO WORLD H is version 2 (25x25)");
    Matrix utf8;
    check(encode("caf\xc3\xa9", Level::M, utf8), "UTF-8 cafe M encodes");
    check(utf8.size == 21, "UTF-8 cafe M is version 1 (21x21)");
    Matrix empty;
    check(encode("", Level::M, empty), "empty string encodes");
    check(empty.size == 21, "empty string is version 1 (21x21)");
    Matrix tooLong;
    check(!encode(std::string(272, 'Z'), Level::L, tooLong),
          "272 chars at L does not fit version 10");
    check(!encode(std::string(120, 'E'), Level::H, tooLong),
          "120 chars at H does not fit version 10");
    check(!encode(std::string(271, 'Z'), Level::H, tooLong),
          "271 chars at H does not fit version 10");
    Matrix maxL;
    check(encode(std::string(271, 'Z'), Level::L, maxL),
          "271 chars at L fits version 10");
    check(maxL.size == 57, "271 chars at L is version 10 (57x57)");

    // --- Matrix::at bounds ------------------------------------------------
    check(!helloL.at(-1, 0) && !helloL.at(0, -1), "at() out of bounds (low) is light");
    check(!helloL.at(helloL.size, 0) && !helloL.at(0, helloL.size),
          "at() out of bounds (high) is light");

    std::printf("%d checks, %d failures\n", checks, failures);
    if (failures == 0)
        std::printf("All QR tests passed\n");
    return failures == 0 ? 0 : 1;
}
