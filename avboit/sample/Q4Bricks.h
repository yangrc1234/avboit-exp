// SPDX-License-Identifier: MIT
#pragma once
#include <bitset>
#include <cstdint>
#include <vector>

namespace avboit
{
inline constexpr unsigned Q4BrickWords = 17;
inline constexpr unsigned Q4HeaderWords = 8;
inline unsigned BrickTableEnd(unsigned grid)
{
    const unsigned groups = (grid + 3) / 4;
    return Q4HeaderWords + 3 * groups * groups * groups;
}

// Each aligned group stores a zero-based record offset and two occupancy masks.
// Records follow the set bits in x-fastest order. Entry zero denotes an empty brick.
inline unsigned BrickEntry(const uint32_t *frame, unsigned grid, unsigned x, unsigned y, unsigned z)
{
    const unsigned groups = (grid + 3) / 4;
    const auto *group = frame + Q4HeaderWords + 3 * (x / 4 + groups * (y / 4 + groups * (z / 4)));
    const unsigned slot = x % 4 + 4 * (y % 4) + 16 * (z % 4);
    const uint32_t bit = 1u << (slot % 32), mask = group[1 + slot / 32];
    if (!(mask & bit))
        return 0;
    return group[0] + 1 + unsigned(std::bitset<32>(mask & (bit - 1)).count()) +
           (slot >= 32 ? unsigned(std::bitset<32>(group[1]).count()) : 0);
}

template <typename AppendBrick>
std::vector<uint32_t> BuildBrickFrame(unsigned n, AppendBrick append)
{
    const unsigned grid = n / 4, groups = (grid + 3) / 4, payload = BrickTableEnd(grid);
    std::vector<uint32_t> out(payload);
    out[0] = 1;
    out[1] = out[2] = out[3] = n;
    out[4] = Q4HeaderWords;
    out[5] = payload;
    for (unsigned g = 0; g < groups * groups * groups; ++g)
    {
        const unsigned header = Q4HeaderWords + 3 * g;
        out[header] = unsigned((out.size() - payload) / Q4BrickWords);
        for (unsigned slot = 0; slot < 64; ++slot)
        {
            const unsigned x = 4 * (g % groups) + slot % 4;
            const unsigned y = 4 * (g / groups % groups) + slot / 4 % 4;
            const unsigned z = 4 * (g / groups / groups) + slot / 16;
            if (x < grid && y < grid && z < grid && append(x, y, z, out))
                out[header + 1 + slot / 32] |= 1u << (slot % 32);
        }
    }
    return out;
}

}
