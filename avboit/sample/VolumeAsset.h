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
// Little-endian header, followed by frame-major Q4 records (word count then payload) for each LOD.
struct VolumeAssetHeader
{
    char magic[4] = {'A', 'V', 'O', 'L'};
    uint32_t version = 1, frames = 0, size = 128, lods = 2;
    float fps = 60.f;
};
static_assert(sizeof(VolumeAssetHeader) == 24);

class VolumeAssetReader
{
    std::ifstream input;
    unsigned frame = 0;

  public:
    VolumeAssetHeader header;
    explicit VolumeAssetReader(const std::filesystem::path &path) : input(path, std::ios::binary)
    {
        if (!input.read(reinterpret_cast<char *>(&header), sizeof(header)) || std::string(header.magic, 4) != "AVOL" ||
            header.version != 1 || !header.frames || header.frames > 1024 || !std::isfinite(header.fps) ||
            header.fps <= 0 || header.size < 16 || header.size > 128 || !header.lods || header.lods > 4 ||
            header.size % (4u << (header.lods - 1)) || (header.size >> (header.lods - 1)) < 8)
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
            if (!input.read(reinterpret_cast<char *>(&count), 4) || count < 8 + (cells + 1) / 2 ||
                count > 8 + (cells + 1) / 2 + 17 * cells)
                throw std::runtime_error("Invalid Q4 frame length");
            if (i == lod)
            {
                words.resize(count);
                if (!input.read(reinterpret_cast<char *>(words.data()), count * 4))
                    throw std::runtime_error("Truncated Q4 frame");
                if (words[0] != 1 || words[1] != n || words[2] != n || words[3] != n)
                    throw std::runtime_error("Invalid Q4 dimensions");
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
extern "C" AVBOIT_IMPORT_API int ConvertVolume(const wchar_t *input, const wchar_t *output, unsigned size,
                                               unsigned lods, float fps, bool zUp, char *error, size_t capacity);
inline void ImportVdb(const std::filesystem::path &input, const std::filesystem::path &output, unsigned size,
                      unsigned lods, float fps, bool zUp)
{
    char error[1024]{};
    if (!ConvertVolume(input.c_str(), output.c_str(), size, lods, fps, zUp, error, sizeof(error)))
        throw std::runtime_error(error);
}
} // namespace avboit
