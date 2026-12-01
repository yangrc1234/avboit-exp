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
            openvdb::io::File file("frames/probe_" + std::to_string(number) + ".vdb");
            file.write(openvdb::GridPtrVec{grid});
            file.close();
        }
        avboit::ImportVdb("frames/probe_10.vdb", "result.avol", 16, 2, 24.f, false);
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
                // A uniform interior reaches exactly 1 then 2 at both resolutions.
                unsigned hi = frame[frame[5] + (first - 1) * 17] >> 16;
                if (hi != (i == 0 ? 0x3c00u : 0x4000u))
                    return 1;
            }
            unsigned n;
            float a, c;
            std::vector<uint8_t> ao, columns;
            r.ReadLighting(n, a, ao, c, columns);
            if (n != 8 || ao.size() != 1024 || columns.size() != 6144 || a <= 0 || c <= 0)
                return 1;
        }
        return 0;
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
