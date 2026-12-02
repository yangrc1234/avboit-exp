// SPDX-License-Identifier: MIT
#include "VolumeSequence.h"
#include "VolumeAsset.h"

namespace avboit
{
VolumeSequence VolumeSequence::Load(const std::filesystem::path &directory, unsigned requestedLod, bool includeBrickIds)
{
    VolumeSequence result;
    result.Read(directory, requestedLod, includeBrickIds);
    return result;
}

void VolumeSequence::Read(const std::filesystem::path &directory, unsigned requestedVolumeLod, bool includeBrickIds)
{
    std::vector<uint32_t> data;
    VolumeAssetReader reader(directory);
    lodCount = reader.header.lods;
    lod = std::min(requestedVolumeLod, lodCount - 1);
    fps = reader.header.fps;
    for (unsigned frame = 0; frame < reader.header.frames; ++frame)
    {
        reader.ReadFrame(lod, data);
        const unsigned grid = data[1] / 4;
        const unsigned cells = grid * grid * grid;
        const unsigned payload = data[5];
        unsigned records = 0;
        for (unsigned g = Q4HeaderWords; g < payload; g += 3)
        {
            if (data[g] != records)
                throw std::runtime_error("Invalid density group offset");
            records += unsigned(std::bitset<32>(data[g + 1]).count() + std::bitset<32>(data[g + 2]).count());
        }
        if (records != (data.size() - payload) / Q4BrickWords)
            throw std::runtime_error("Invalid density group masks");
        avboit::VdbRayHull hull;
        auto densityLo = hull.axisLo, densityHi = hull.axisHi;
        std::vector<uint32_t> activeIds;
        unsigned validBricks = 0;
        for (unsigned j = 0; j < cells; ++j)
        {
            unsigned index = BrickEntry(data.data(), grid, j % grid, j / grid % grid, j / grid / grid);
            if (index)
            {
                ++validBricks;
                if (includeBrickIds)
                    activeIds.push_back(uint32_t(j));
                hull.IncludeBrick(j, data.data() + 1);

                hull.IncludeDensity(j, data.data() + 1, data.data() + data[5] + (index - 1) * Q4BrickWords, densityLo,
                                    densityHi);
            }
        }
        if (validBricks != records)
            throw std::runtime_error("Density group marks bricks outside the grid");
        hull.axisLo = densityLo;
        hull.axisHi = densityHi;
        // The optional VS path reads active IDs from the tail of the uploaded frame.
        data.insert(data.end(), activeIds.begin(), activeIds.end());
        data.push_back(uint32_t(activeIds.size()));
        frames.push_back(data);
        hulls.push_back(hull);
    }
    reader.ReadLighting(ambientSize, ambientScale, ambient, columns.scale, columns.frames);
}
} // namespace avboit
