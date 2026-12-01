// SPDX-License-Identifier: MIT
#include "VolumeAsset.h"
#include <openvdb/openvdb.h>
#include <openvdb/io/File.h>
#include <optional>
#include <cstring>
#include <DirectXPackedVector.h>
#include <windows.h>
#include <tbb/parallel_for.h>
#include <map>
#include <limits>
#include <chrono>
#include <cctype>

namespace avboit
{
namespace fs = std::filesystem;
namespace
{
using Dense = std::vector<float>;

std::vector<fs::path> FindSequenceFrames(const fs::path &first)
{
    auto split = [](const fs::path &p)
    {
        const auto s = p.stem().wstring();
        return s.find_last_not_of(L"0123456789") + 1;
    };
    const auto stem = first.stem().wstring();
    const size_t end = split(first);
    if (end == stem.size())
        return {first};
    std::map<unsigned long long, fs::path> frames;
    for (const auto &file : fs::directory_iterator(fs::absolute(first).parent_path()))
    {
        const auto p = file.path();
        if (!file.is_regular_file() || _wcsicmp(p.extension().c_str(), L".vdb"))
            continue;
        const auto name = p.stem().wstring();
        if (split(p) != end || name.size() == end || name.compare(0, end, stem, 0, end))
            continue;
        if (!frames.emplace(std::stoull(name.substr(end)), p).second)
            throw std::runtime_error("Duplicate VDB frame number");
    }
    std::vector<fs::path> result;
    for (const auto &f : frames)
        result.push_back(f.second);
    return result;
}

Dense DownsampleDensity(const Dense &src, unsigned n)
{
    const unsigned m = n / 2;
    Dense dst(m * m * m);
    for (unsigned z = 0; z < n; ++z)
        for (unsigned y = 0; y < n; ++y)
            for (unsigned x = 0; x < n; ++x)
                dst[(z / 2 * m + y / 2) * m + x / 2] += src[(z * n + y) * n + x] * .125f;
    return dst;
}

std::vector<uint32_t> EncodeBricks(const Dense &src, unsigned n)
{
    using namespace DirectX::PackedVector;
    const unsigned grid = n / 4, cells = grid * grid * grid, payload = BrickTableEnd(cells);
    std::vector<uint32_t> out(payload);
    out[0] = 1;
    out[1] = out[2] = out[3] = n;
    out[4] = 8;
    out[5] = payload;
    for (unsigned cell = 0; cell < cells; ++cell)
    {
        unsigned bx = 4 * (cell % grid), by = 4 * (cell / grid % grid), bz = 4 * (cell / grid / grid);
        std::array<float, 125> values;
        for (unsigned i = 0; i < 125; ++i)
            values[i] = src[(std::min(bz + i / 25, n - 1) * n + std::min(by + i / 5 % 5, n - 1)) * n +
                            std::min(bx + i % 5, n - 1)];
        auto range = std::minmax_element(values.begin(), values.end());
        if (*range.second <= 0)
            continue;
        const size_t record = out.size();
        unsigned index = unsigned((record - payload) / Q4BrickWords) + 1;
        if (cells > 65535)
            out[8 + cell] = index;
        else
            out[8 + cell / 2] |= index << ((cell % 2) * 16);
        out.resize(record + Q4BrickWords);
        if (*range.second > 65504.f)
            throw std::runtime_error("Density exceeds Q4 range");
        auto lo = XMConvertFloatToHalf(*range.first), hi = XMConvertFloatToHalf(*range.second);
        if (XMConvertHalfToFloat(lo) > *range.first)
            --lo;
        if (XMConvertHalfToFloat(hi) < *range.second)
            ++hi;
        out[record] = uint32_t(lo) | (uint32_t(hi) << 16);
        float low = XMConvertHalfToFloat(lo), span = XMConvertHalfToFloat(hi) - low;
        for (unsigned i = 0; i < 125 && span > 0; ++i)
            out[record + 1 + i / 8] |= uint32_t(std::clamp(std::lround((values[i] - low) * 15 / span), 0L, 15L))
                                       << ((i % 8) * 4);
    }
    return out;
}
// Six integrated density columns and the effective ambient optical depth share an 8 cubed field.
void BakeLighting(const Dense &density, unsigned size, Dense &ambient, Dense &columns)
{
    Dense d(512);
    const unsigned width = size / 8;
    const double weight = 1. / (width * width * width);
    for (unsigned z = 0; z < 8; ++z)
        for (unsigned y = 0; y < 8; ++y)
            for (unsigned x = 0; x < 8; ++x)
            {
                double sum = 0;
                for (unsigned k = 0; k < width; ++k)
                    for (unsigned j = 0; j < width; ++j)
                    {
                        auto row = density.data() + ((z * width + k) * size + y * width + j) * size + x * width;
                        for (unsigned i = 0; i < width; ++i)
                            sum += row[i];
                    }
                d[(z * 8 + y) * 8 + x] = float(sum * weight);
            }
    const size_t start = columns.size();
    columns.resize(start + 6 * 512);
    for (int z = 0; z < 8; ++z)
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x)
            {
                const int p = x + 8 * y + 64 * z;
                double visibility = 0;
                for (int dir = 0; dir < 6; ++dir)
                {
                    const int axis = dir / 2, sign = (dir % 2 == 0 ? 1 : -1), stride = 1 << (3 * axis);
                    const int coord = axis == 0 ? x : axis == 1 ? y : z;
                    float column = .5f * d[p];
                    for (int j = 1; j <= (sign > 0 ? 7 - coord : coord); ++j)
                        column += d[p + j * stride * sign];
                    column /= 8.f;
                    columns[start + 512 * dir + p] = column;
                    visibility += std::exp(-20.4 * column);
                }
                ambient.push_back(float(-std::log(std::max(visibility / 6., 1e-30)) / 20.4));
            }
}

float FieldScale(const Dense &field)
{
    return std::max(1e-8f, *std::max_element(field.begin(), field.end()));
}
void WriteField(std::ostream &out, const Dense &values, float scale)
{
    std::vector<uint8_t> bytes(values.size());
    std::transform(values.begin(), values.end(), bytes.begin(),
                   [scale](float x) { return uint8_t(std::lround(x / scale * 255.f)); });
    out.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
}

} // namespace

static Dense SampleDensity(const openvdb::FloatGrid &grid, const VolumeImportOptions &options, unsigned size,
                           unsigned nativeSide)
{
    Dense result(size_t(size) * size * size);
    const int factor = options.downsample;
    const int padding[3] = {int(nativeSide - options.extent[0]) / 2, int(nativeSide - options.extent[1]) / 2,
                            int(nativeSide - options.extent[2]) / 2};
    tbb::parallel_for(0u, size,
                      [&](unsigned z)
                      {
                          auto acc = grid.getConstAccessor();
                          for (unsigned y = 0; y < size; ++y)
                              for (unsigned x = 0; x < size; ++x)
                              {
                                  double sum = 0;
                                  for (int k = 0; k < factor; ++k)
                                      for (int j = 0; j < factor; ++j)
                                          for (int i = 0; i < factor; ++i)
                                          {
                                              int a = int(x) * factor + i, b = int(y) * factor + j,
                                                  c = int(z) * factor + k;
                                              if (options.zUp)
                                              {
                                                  std::swap(b, c);
                                                  b = int(nativeSide) - 1 - b;
                                              }
                                              openvdb::Coord q(a - padding[0], b - padding[1], c - padding[2]);
                                              if (q.x() < 0 || q.y() < 0 || q.z() < 0 || q.x() >= options.extent[0] ||
                                                  q.y() >= options.extent[1] || q.z() >= options.extent[2])
                                                  continue;
                                              for (int axis = 0; axis < 3; ++axis)
                                                  q[axis] += options.origin[axis];
                                              float v = acc.getValue(q);
                                              if (!std::isfinite(v) || v < 0)
                                                  throw std::runtime_error("Expected finite nonnegative density");
                                              sum += v;
                                          }
                                  result[(z * size + y) * size + x] = float(sum / (factor * factor * factor));
                              }
                      });
    return result;
}

static void BakeSequence(const fs::path &first, const fs::path &output, const VolumeImportOptions &options)
{
    const auto lods = options.lods;
    const auto fps = options.fps;
    if (_wcsicmp(first.extension().c_str(), L".vdb") || !fs::is_regular_file(first) ||
        _wcsicmp(output.extension().c_str(), L".avol") || !std::isfinite(fps) || fps <= 0)
        throw std::runtime_error("Invalid volume import settings");
    const unsigned size = ImportGridSize(options);
    if (!size)
        throw std::runtime_error("Invalid source domain, downsampling or LOD count. Maximum output dimension is 512.");
    const unsigned nativeSide = size * options.downsample;
    openvdb::initialize();
    auto frames = FindSequenceFrames(first);
    if (frames.empty() || frames.size() > 1024)
        throw std::runtime_error("Expected 1 to 1024 VDB frames");
    openvdb::math::Transform::Ptr reference;
    for (const auto &path : frames)
    {
        openvdb::io::File file(path.string());
        file.open();
        auto grid = file.readGridMetadata("density");
        if (!grid->isType<openvdb::FloatGrid>() || !grid->transform().isLinear())
            throw std::runtime_error("Expected a float density grid with an affine transform");
        if (!reference)
            reference = grid->transform().copy();
        if (!(grid->transform() == *reference))
            throw std::runtime_error("Sequence must use a common source transform");
        if (!grid->hasUniformVoxels())
            throw std::runtime_error("Expected uniformly sized source voxels");
        openvdb::CoordBBox box;
        auto mn = grid->getMetadata<openvdb::Vec3IMetadata>("file_bbox_min");
        auto mx = grid->getMetadata<openvdb::Vec3IMetadata>("file_bbox_max");
        if (mn && mx)
            box = openvdb::CoordBBox(openvdb::Coord(mn->value()), openvdb::Coord(mx->value()));
        else
            box = file.readGrid("density")->evalActiveVoxelBoundingBox();
        if (box.empty())
            continue;
        for (unsigned axis = 0; axis < 3; ++axis)
            if (box.min()[axis] < options.origin[axis] ||
                box.max()[axis] >= int64_t(options.origin[axis]) + options.extent[axis])
                throw std::runtime_error("Source domain excludes active density in " + path.filename().string());
    }
    auto tmp = output;
    tmp += L"." + std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count()) + L".tmp";
    try
    {
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open(tmp, std::ios::binary);
        VolumeAssetHeader header;
        header.frames = uint32_t(frames.size());
        header.size = size;
        header.fps = fps;
        header.lods = lods;
        out.write(reinterpret_cast<const char *>(&header), sizeof(header));
        Dense ambient, columns;
        for (const auto &path : frames)
        {
            openvdb::io::File file(path.string());
            file.open();
            auto grid = openvdb::gridPtrCast<openvdb::FloatGrid>(file.readGrid("density"));
            auto d = SampleDensity(*grid, options, size, nativeSide);
            BakeLighting(d, size, ambient, columns);
            for (unsigned l = 0, n = size; l < lods; ++l, n /= 2)
            {
                auto encoded = EncodeBricks(d, n);
                uint32_t count = uint32_t(encoded.size());
                out.write(reinterpret_cast<const char *>(&count), 4);
                out.write(reinterpret_cast<const char *>(encoded.data()), count * 4);
                if (l + 1 < lods)
                    d = DownsampleDensity(d, n);
            }
        }
        const uint32_t aoSize = 8;
        const float aoScale = FieldScale(ambient), columnScale = FieldScale(columns);
        out.write(reinterpret_cast<const char *>(&aoSize), 4);
        out.write(reinterpret_cast<const char *>(&aoScale), 4);
        out.write(reinterpret_cast<const char *>(&columnScale), 4);
        WriteField(out, ambient, aoScale);
        WriteField(out, columns, columnScale);
        out.close();
        if (!MoveFileExW(tmp.c_str(), output.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::system_error(GetLastError(), std::system_category(), "Saving volume asset");
    }
    catch (...)
    {
        std::error_code ec;
        fs::remove(tmp, ec);
        throw;
    }
}
extern "C" __declspec(dllexport) int InspectVolumeSource(const wchar_t *input, VolumeSourceInfo *info, char *error,
                                                        size_t capacity)
{
    try
    {
        const auto frames = FindSequenceFrames(input);
        if (frames.empty() || frames.size() > 1024)
            throw std::runtime_error("Expected 1 to 1024 VDB frames");
        VolumeSourceInfo result;
        result.frames = uint32_t(frames.size());
        for (const auto &path : frames)
            result.bytes += fs::file_size(path);
        *info = result;
        return 1;
    }
    catch (const std::exception &e)
    {
        snprintf(error, capacity, "%s", e.what());
        return 0;
    }
}
extern "C" __declspec(dllexport) int ConvertVolume(const wchar_t *input, const wchar_t *output,
                                                   const VolumeImportOptions *options, char *error, size_t capacity)
{
    try
    {
        BakeSequence(input, output, *options);
        return 1;
    }
    catch (const std::exception &e)
    {
        snprintf(error, capacity, "%s", e.what());
        return 0;
    }
}
} // namespace avboit
