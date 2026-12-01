// SPDX-License-Identifier: MIT
#pragma once
#include "DirectionalColumns.h"
#include "VdbRayHull.h"

namespace avboit
{
struct VolumeSequence
{
    std::vector<std::vector<uint32_t>> frames;
    std::vector<VdbRayHull> hulls;
    std::vector<uint8_t> ambient;
    DirectionalColumns columns;
    float fps = 24.f, ambientScale = 0.f;
    unsigned ambientSize = 0, lod = 0, lodCount = 1;

    static VolumeSequence Load(const std::filesystem::path &directory, unsigned requestedLod, bool includeBrickIds);

  private:
    void Read(const std::filesystem::path &directory, unsigned requestedVolumeLod, bool includeBrickIds);
};
} // namespace avboit
