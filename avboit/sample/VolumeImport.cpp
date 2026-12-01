// SPDX-License-Identifier: MIT
#include "VolumeAsset.h"
#include <openvdb/openvdb.h>
#include <openvdb/io/File.h>
#include <openvdb/tools/Interpolation.h>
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

std::vector<uint32_t> EncodeQ4Bricks(const Dense &src, unsigned n)
{
    using namespace DirectX::PackedVector;
    const unsigned grid = n / 4, cells = grid * grid * grid, payload = 8 + (cells + 1) / 2;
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
        unsigned index = unsigned((record - payload) / 17) + 1;
        out[8 + cell / 2] |= index << ((cell % 2) * 16);
        out.resize(record + 17);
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
void BakeLighting(Dense d, unsigned size, Dense &ambient, Dense &columns)
{
    while (size > 8)
    {
        d = DownsampleDensity(d, size);
        size /= 2;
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

static Dense SampleDensity(const openvdb::FloatGrid &grid, const openvdb::Vec3d &center, double side, unsigned size,
                           bool zUp)
{
    Dense density(size * size * size);
    const double voxel = side / size;
    auto toIndex = [&](openvdb::Vec3d v)
    {
        if (zUp)
            v = openvdb::Vec3d(v.x(), -v.z(), v.y());
        return grid.worldToIndex(center + v * voxel);
    };
    const openvdb::Vec3d origin = toIndex(openvdb::Vec3d(.25 - .5 * size));
    const auto zero = toIndex(openvdb::Vec3d(0));
    const auto dx = toIndex({1, 0, 0}) - zero, dy = toIndex({0, 1, 0}) - zero, dz = toIndex({0, 0, 1}) - zero;
    std::array<openvdb::Vec3d, 8> offsets;
    for (unsigned k = 0; k < 8; ++k)
        offsets[k] = .5 * (double(k & 1) * dx + double((k >> 1) & 1) * dy + double((k >> 2) & 1) * dz);
    tbb::parallel_for(
        0u, size,
        [&](unsigned z)
        {
            auto acc = grid.getConstAccessor();
            openvdb::tools::GridSampler<decltype(acc), openvdb::tools::BoxSampler> sampler(acc, grid.transform());
            for (unsigned y = 0; y < size; ++y)
                for (unsigned x = 0; x < size; ++x)
                {
                    float sum = 0;
                    for (unsigned k = 0; k < 8; ++k)
                    {
                        float v =
                            sampler.isSample(origin + double(x) * dx + double(y) * dy + double(z) * dz + offsets[k]);
                        if (!std::isfinite(v) || v > 65504.f)
                            throw std::runtime_error("Density outside supported range");
                        sum += std::max(0.f, v);
                    }
                    density[(z * size + y) * size + x] = sum * .125f;
                }
        });
    return density;
}

static void BakeSequence(const fs::path &first, const fs::path &output, unsigned size, unsigned lods, float fps,
                         bool zUp)
{
    if (_wcsicmp(first.extension().c_str(), L".vdb") || size < 16 || size > 128 || (size & (size - 1)) || lods < 1 ||
        lods > 4 || (size >> (lods - 1)) < 8 || !std::isfinite(fps) || fps <= 0 || !fs::is_regular_file(first) ||
        _wcsicmp(output.extension().c_str(), L".avol"))
        throw std::runtime_error("Expected a VDB frame, an .avol output, and valid volume settings");
    openvdb::initialize();
    auto frames = FindSequenceFrames(first);
    if (frames.empty() || frames.size() > 1024)
        throw std::runtime_error("Expected 1 to 1024 VDB frames");
    openvdb::Vec3d lo(std::numeric_limits<double>::max()), hi(-std::numeric_limits<double>::max());
    for (const auto &path : frames)
    {
        openvdb::io::File file(path.string());
        file.open();
        auto grid = file.readGridMetadata("density");
        if (!grid->isType<openvdb::FloatGrid>() || !grid->transform().isLinear())
            throw std::runtime_error("Expected a float density grid with an affine transform");
        openvdb::CoordBBox box;
        auto mn = grid->getMetadata<openvdb::Vec3IMetadata>("file_bbox_min");
        auto mx = grid->getMetadata<openvdb::Vec3IMetadata>("file_bbox_max");
        if (mn && mx)
            box = openvdb::CoordBBox(openvdb::Coord(mn->value()), openvdb::Coord(mx->value()));
        else
            box = file.readGrid("density")->evalActiveVoxelBoundingBox();
        if (box.empty())
            continue;
        for (unsigned c = 0; c < 8; ++c)
        {
            openvdb::Vec3d p;
            for (unsigned a = 0; a < 3; ++a)
                p[a] = c & (1u << a) ? double(box.max()[a]) + .5 : double(box.min()[a]) - .5;
            p = grid->indexToWorld(p);
            for (unsigned a = 0; a < 3; ++a)
            {
                lo[a] = std::min(lo[a], p[a]);
                hi[a] = std::max(hi[a], p[a]);
            }
        }
    }
    const double side = std::max({hi.x() - lo.x(), hi.y() - lo.y(), hi.z() - lo.z()});
    if (!std::isfinite(side) || side <= 0)
        throw std::runtime_error("Empty or invalid VDB domain");
    const auto center = (lo + hi) * .5;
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
            auto d = SampleDensity(*grid, center, side, size, zUp);
            BakeLighting(d, size, ambient, columns);
            for (unsigned l = 0, n = size; l < lods; ++l, n /= 2)
            {
                auto encoded = EncodeQ4Bricks(d, n);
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
extern "C" __declspec(dllexport) int ConvertVolume(const wchar_t *input, const wchar_t *output, unsigned size,
                                                   unsigned lods, float fps, bool zUp, char *error, size_t capacity)
{
    try
    {
        BakeSequence(input, output, size, lods, fps, zUp);
        return 1;
    }
    catch (const std::exception &e)
    {
        snprintf(error, capacity, "%s", e.what());
        return 0;
    }
}
} // namespace avboit
