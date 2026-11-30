// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

namespace avboit
{
// The seven slab pairs in UV space are stored in four HLSL constant registers.
struct VdbRayHull
{
    using Planes = std::array<float, 4>;
    Planes axisLo{1, 1, 1}, axisHi{}, diagonalLo{4, 4, 4, 4}, diagonalHi{-4, -4, -4, -4};

    // Each nonzero texel contributes one texel pitch to either side of its centre.
    static void IncludeDensity(uint64_t index, const uint32_t *size, const uint32_t *record, bool fp16,
                               Planes &minimum, Planes &maximum)
    {
        unsigned first[3];
        for (unsigned a = 0; a < 3; ++a)
        {
            unsigned grid = (size[a] + 3) / 4;
            first[a] = 4 * unsigned(index % grid);
            index /= grid;
        }
        unsigned lo[3] = {5, 5, 5}, hi[3] = {};
        for (unsigned n = 0; n < 125; ++n)
        {
            bool present = fp16 ? ((record[n / 2] >> (16 * (n % 2))) & 0x7fffu) != 0 :
                (record[0] & 0x7fffu) || ((record[0] >> 16) && ((record[1 + n / 8] >> (4 * (n % 8))) & 15u));
            if (!present) continue;
            unsigned xyz[3] = {n % 5, n / 5 % 5, n / 25};
            for (unsigned a = 0; a < 3; ++a)
            {
                lo[a] = std::min(lo[a], xyz[a]);
                hi[a] = std::max(hi[a], xyz[a]);
            }
        }
        if (lo[0] == 5) return;
        for (unsigned a = 0; a < 3; ++a)
        {
            minimum[a] = std::min(minimum[a], std::max(0.f, (first[a] + lo[a] - .5f) / size[a]));
            maximum[a] = std::max(maximum[a], std::min(1.f, (first[a] + hi[a] + 1.5f) / size[a]));
        }
    }

    void IncludeBrick(uint64_t index, const uint32_t *size)
    {
        std::array<float, 3> low, high;
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            const unsigned grid = (size[axis] + 3) / 4;
            const unsigned brick = unsigned(index % grid);
            index /= grid;
            // Brick ownership uses clamp(uv * size - 0.5) before floor.
            low[axis] = brick ? (4 * brick + .5f) / size[axis] : 0.f;
            high[axis] = std::min(1.f, (4 * brick + 4.5f) / size[axis]);
            axisLo[axis] = std::min(axisLo[axis], low[axis]);
            axisHi[axis] = std::max(axisHi[axis], high[axis]);
        }
        for (unsigned lane = 0; lane < 4; ++lane)
        {
            const float lo = low[0] + ((lane & 1) ? -high[1] : low[1]) + ((lane & 2) ? -high[2] : low[2]);
            const float hi = high[0] + ((lane & 1) ? -low[1] : high[1]) + ((lane & 2) ? -low[2] : high[2]);
            diagonalLo[lane] = std::min(diagonalLo[lane], lo);
            diagonalHi[lane] = std::max(diagonalHi[lane], hi);
        }
    }
};
} // namespace avboit
