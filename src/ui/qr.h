#pragma once
#include <string>
#include <vector>
namespace telim::qr {
enum class Level { L, M, Q, H };
struct Matrix {
    int size = 0;                 // modules per side, excluding quiet zone
    std::vector<unsigned char> cells;  // size*size, row-major, 1 = dark
    bool at(int x, int y) const;
};
// Encodes UTF-8 text in byte mode, smallest version 1..10 that fits at
// the given error-correction level, mask chosen by spec penalty scoring.
// Returns false when the text does not fit in version 10 at that level.
bool encode(const std::string &text, Level level, Matrix &out);
}
