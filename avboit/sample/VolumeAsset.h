// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace avboit
{
// Little-endian header, followed by frame-major sparse density records (word count then payload) for each LOD.
struct VolumeAssetHeader
{
    char magic[4] = {'A', 'V', 'O', 'L'};
    uint32_t version = 2, frames = 0, size = 128, lods = 2;
    float fps = 60.f;
};
static_assert(sizeof(VolumeAssetHeader) == 24);

inline constexpr unsigned Q4BrickWords = 17;
inline unsigned BrickTableEnd(unsigned cells)
{
    return 8 + (cells > 65535 ? cells : (cells + 1) / 2);
}

class VolumeAssetReader
{
    std::ifstream input;
    unsigned frame = 0;

  public:
    VolumeAssetHeader header;
    explicit VolumeAssetReader(const std::filesystem::path &path) : input(path, std::ios::binary)
    {
        if (!input.read(reinterpret_cast<char *>(&header), sizeof(header)) || std::string(header.magic, 4) != "AVOL" ||
            (header.version != 1 && header.version != 2) || !header.frames || header.frames > 1024 ||
            !std::isfinite(header.fps) || header.fps <= 0 || header.size < 16 || header.size > 512 || !header.lods ||
            header.lods > 4 || header.size % (4u << (header.lods - 1)) || (header.size >> (header.lods - 1)) < 8)
            throw std::runtime_error("Invalid volume asset header: " + path.string());
    }
    void ReadFrame(unsigned lod, std::vector<uint32_t> &words)
    {
        if (frame >= header.frames || lod >= header.lods)
            throw std::runtime_error("Invalid volume frame or LOD");
        for (unsigned i = 0; i < header.lods; ++i)
        {
            const unsigned n = header.size >> i, grid = n / 4, cells = grid * grid * grid;
            uint32_t count = 0;
            if (!input.read(reinterpret_cast<char *>(&count), 4) ||
                count < BrickTableEnd(cells) ||
                count > BrickTableEnd(cells) + Q4BrickWords * cells)
                throw std::runtime_error("Invalid density frame length");
            if (i == lod)
            {
                words.resize(count);
                if (!input.read(reinterpret_cast<char *>(words.data()), count * 4))
                    throw std::runtime_error("Truncated density frame");
                if (words[0] != 1 || words[1] != n || words[2] != n || words[3] != n ||
                    words[6] != 0)
                    throw std::runtime_error("Invalid density frame layout");
            }
            else
                input.seekg(count * 4, std::ios::cur);
            if (!input)
                throw std::runtime_error("Incomplete volume asset");
        }
        ++frame;
    }

    void ReadLighting(unsigned &ambientSize, float &ambientScale, std::vector<uint8_t> &ambient, float &columnScale,
                      std::vector<uint8_t> &columns)
    {
        if (frame != header.frames || !input.read(reinterpret_cast<char *>(&ambientSize), 4) ||
            !input.read(reinterpret_cast<char *>(&ambientScale), 4) ||
            !input.read(reinterpret_cast<char *>(&columnScale), 4) || ambientSize > 16 ||
            !std::isfinite(ambientScale) || ambientScale < 0 || !std::isfinite(columnScale) || columnScale < 0)
            throw std::runtime_error("Invalid baked volume lighting");
        ambient.resize(size_t(header.frames) * ambientSize * ambientSize * ambientSize);
        columns.resize(columnScale > 0 ? size_t(header.frames) * 6 * 512 : 0);
        for (auto *bytes : {&ambient, &columns})
            if (!bytes->empty() && !input.read(reinterpret_cast<char *>(bytes->data()), bytes->size()))
                throw std::runtime_error("Incomplete baked volume lighting");
        if (input.peek() != std::char_traits<char>::eof())
            throw std::runtime_error("Unexpected data after volume asset");
    }
};

// A C ABI isolates OpenVDB's DLL runtime from the statically linked viewer CRT.
#ifdef AVBOIT_VOLUME_IMPORT_EXPORTS
#define AVBOIT_IMPORT_API __declspec(dllexport)
#else
#define AVBOIT_IMPORT_API __declspec(dllimport)
#endif
struct VolumeImportOptions
{
    int origin[3]{}, extent[3]{};
    int downsample = 1;
    unsigned lods = 2;
    float fps = 60;
    bool zUp = false;
};
// Returns zero for settings outside the supported grid range.
inline unsigned ImportGridSize(const VolumeImportOptions &options)
{
    if (options.lods < 1 || options.lods > 4 ||
        (options.downsample != 1 && options.downsample != 2 && options.downsample != 4))
        return 0;
    for (int axis = 0; axis < 3; ++axis)
        if (options.extent[axis] <= 0 || options.extent[axis] > 512 * options.downsample ||
            int64_t(options.origin[axis]) + options.extent[axis] - 1 > INT32_MAX)
            return 0;
    const unsigned longest = std::max({options.extent[0], options.extent[1], options.extent[2]});
    const unsigned align = std::max(8u, 4u << (options.lods - 1));
    const unsigned sourceAlign = align * options.downsample;
    return std::max({16u, 8u << (options.lods - 1), ((longest + sourceAlign - 1) / sourceAlign) * align});
}

inline uint64_t MaxImportBytes(unsigned size, unsigned lods, unsigned frames)
{
    uint64_t perFrame = 7 * 512; // One ambient field and six directional columns.
    for (unsigned lod = 0; lod < lods; ++lod, size /= 2)
    {
        const unsigned grid = size / 4, cells = grid * grid * grid;
        perFrame += sizeof(uint32_t) * uint64_t(1 + BrickTableEnd(cells) + Q4BrickWords * cells);
    }
    return sizeof(VolumeAssetHeader) + 12 + perFrame * frames;
}

struct VolumeSourceInfo
{
    uint32_t frames = 0;
    uint64_t bytes = 0;
};
extern "C" AVBOIT_IMPORT_API int InspectVolumeSource(const wchar_t *input, VolumeSourceInfo *info, char *error,
                                                     size_t capacity);
extern "C" AVBOIT_IMPORT_API int ConvertVolume(const wchar_t *input, const wchar_t *output,
                                               const VolumeImportOptions *options, char *error, size_t capacity);
inline void ImportVdb(const std::filesystem::path &input, const std::filesystem::path &output,
                      const VolumeImportOptions &options)
{
    char error[1024]{};
    if (!ConvertVolume(input.c_str(), output.c_str(), &options, error, sizeof(error)))
        throw std::runtime_error(error);
}
}
