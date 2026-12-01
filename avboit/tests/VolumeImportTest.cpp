// SPDX-License-Identifier: MIT
#include "../sample/VolumeAsset.h"
#include <openvdb/io/File.h>
#include <openvdb/openvdb.h>
#include <cstdio>


int main()
{
    namespace fs = std::filesystem;
    try
    {
        openvdb::initialize();
        fs::create_directories("frames");
        for (int number : {10, 2})
        {
            auto grid = openvdb::FloatGrid::create();
            grid->setName("density");
            grid->fill(openvdb::CoordBBox(openvdb::Coord(0), openvdb::Coord(7)), number == 2 ? 1.f : 2.f);
            grid->getAccessor().setValue(openvdb::Coord(2), 0.1234567f);
            openvdb::io::File file("frames/probe_" + std::to_string(number) + ".vdb");
            file.write(openvdb::GridPtrVec{grid});
            file.close();
        }
        avboit::VolumeImportOptions options;
        std::fill_n(options.extent, 3, 16);
        options.fps = 24;
        avboit::ImportVdb("frames/probe_10.vdb", "result.avol", options);
        avboit::VolumeSourceInfo info;
        char error[256]{};
        if (!avboit::InspectVolumeSource(L"frames/probe_10.vdb", &info, error, sizeof(error)) || info.frames != 2 ||
            info.bytes != fs::file_size("frames/probe_10.vdb") + fs::file_size("frames/probe_2.vdb") ||
            fs::file_size("result.avol") > avboit::MaxImportBytes(avboit::ImportGridSize(options), options.lods, info.frames))
            return 1;
        for (unsigned lod = 0; lod < 2; ++lod)
        {
            avboit::VolumeAssetReader r("result.avol");
            if (r.header.frames != 2 || r.header.fps != 24 || r.header.lods != 2)
                return 1;
            std::vector<uint32_t> frame;
            for (unsigned i = 0; i < 2; ++i)
            {
                r.ReadFrame(lod, frame);
                unsigned first = frame[8] & 65535;
                if (!first || frame[1] != (16u >> lod))
                    return 1;
                // The maximum density distinguishes the two frames and is encoded as half.
                unsigned hi = frame[frame[5] + (first - 1) * avboit::Q4BrickWords] >> 16;
                if (frame[6] != 0 || hi != (i == 0 ? 0x3c00u : 0x4000u))
                    return 1;
            }
            unsigned n;
            float a, c;
            std::vector<uint8_t> ao, columns;
            r.ReadLighting(n, a, ao, c, columns);
            if (n != 8 || ao.size() != 1024 || columns.size() != 6144 || a <= 0 || c <= 0)
                return 1;
        }
        // Preserve the empty margin and source alignment at each reduction.
        for (int factor : {2, 4})
        {
            options.downsample = factor;
            options.lods = 1;
            std::fill_n(options.origin, 3, -4 * factor);
            std::fill_n(options.extent, 3, 32 * factor / 2);
            avboit::ImportVdb("frames/probe_2.vdb", "reduced.avol", options);
            avboit::VolumeAssetReader reader("reduced.avol");
            std::vector<uint32_t> words;
            reader.ReadFrame(0, words);
            if (reader.header.size != 16 || words[6] != 0)
                return 1;
            const unsigned entry = (words[8 + (1 + 4 + 16) / 2] >> 16) & 65535;
            if (!entry)
                return 1;
            const auto record = words[5] + (entry - 1) * avboit::Q4BrickWords;
            if ((words[record] >> 16) != 0x3c00)
                return 1;
        }
        options.origin[0] = 1;
        try
        {
            avboit::ImportVdb("frames/probe_2.vdb", "reduced.avol", options);
            return 1;
        }
        catch (const std::runtime_error &e)
        {
            if (std::string(e.what()).find("excludes active density") == std::string::npos)
                throw;
        }
        return 0;
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
