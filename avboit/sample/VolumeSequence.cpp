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
        const unsigned payload = BrickTableEnd(cells);
        if (data[4] != 8 || data[5] != payload || (data.size() - payload) % Q4BrickWords)
            throw std::runtime_error("Invalid density brick table");
        avboit::VdbRayHull hull;
        auto densityLo = hull.axisLo, densityHi = hull.axisHi;
        std::vector<uint32_t> activeIds;
        for (uint64_t j = 0; j < cells; ++j)
        {
            uint32_t index = cells > 65535 ? data[8 + j] : (data[8 + j / 2] >> ((j & 1) * 16)) & 65535;
            if (uint64_t(data[5]) + uint64_t(index) * Q4BrickWords > data.size())
                throw std::runtime_error("Invalid smoke brick index");
            if (index)
            {
                if (includeBrickIds)
                    activeIds.push_back(uint32_t(j));
                hull.IncludeBrick(j, data.data() + 1);

                hull.IncludeDensity(j, data.data() + 1, data.data() + data[5] + (index - 1) * Q4BrickWords, densityLo,
                                    densityHi);
            }
        }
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
