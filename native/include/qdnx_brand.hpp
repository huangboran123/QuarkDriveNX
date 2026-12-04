#pragma once

#include <cstdint>

namespace qdnx {

inline constexpr char BrandName[] = "夸克网盘";
inline constexpr std::uint32_t BrandTile = 0xf5faff;

struct MarkCurve {
    float ax, ay, bx, by, cx, cy, dx, dy;
    std::uint32_t start, end;
};

inline constexpr std::uint32_t QuarkCyan = 0x08b5f8, QuarkBlue = 0x1452ff, QuarkGreen = 0x17dba7;
// The original nine curves from the login page. Keep one mark for both backends.
inline constexpr MarkCurve QuarkMark[] = {
    {16, 29, 10, 29, 3, 30, 3, 22, QuarkBlue, QuarkBlue},
    {3, 22, 3, 16, 8, 13, 11, 12, QuarkBlue, QuarkCyan},
    {11, 12, 11, 4, 19, 1, 25, 5, QuarkCyan, QuarkCyan},
    {25, 5, 28, 7, 29, 10, 29, 13, QuarkCyan, QuarkBlue},
    {29, 13, 39, 16, 38, 29, 28, 29, QuarkBlue, QuarkBlue},
    {28, 29, 25, 29, 23, 29, 22, 29, QuarkBlue, QuarkBlue},
    {11, 13, 14, 11, 18, 13, 20, 17, QuarkGreen, QuarkCyan},
    {20, 17, 24, 25, 12, 28, 10, 21, QuarkCyan, QuarkGreen},
    {10, 21, 9, 19, 10, 16, 11, 13, QuarkGreen, QuarkGreen},
};

}
