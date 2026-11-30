// SPDX-License-Identifier: MIT
#pragma once
#include <nvrhi/nvrhi.h>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace avboit
{
// Each optional sidecar has one fixed texture footprint across all frames.
struct DirectionalColumns
{
    nvrhi::TextureHandle texture;
    std::vector<uint8_t> frames;
    static constexpr unsigned Size = 8, Depth = 6 * Size;
    static constexpr size_t FrameBytes = Size * Size * Depth;
    float scale = 0.f;
    int uploaded = -1;

    bool Available() const { return !frames.empty(); }

    void Load(const std::filesystem::path &path, unsigned frameCount)
    {
        *this = {};
        if (!std::filesystem::exists(path))
            return;
        struct Header
        {
            char magic[4];
            uint32_t count;
            std::array<uint32_t, 3> size;
            float scale;
        } h{};
        static_assert(sizeof(Header) == 24);
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        auto bytes = in.tellg();
        in.seekg(0);
        if (!in.read(reinterpret_cast<char *>(&h), sizeof(h)) || std::memcmp(h.magic, "VOC2", 4) ||
            h.count != frameCount || h.size != std::array<uint32_t, 3>{Size, Size, Depth} ||
            !std::isfinite(h.scale) || h.scale <= 0.f || bytes != std::streamoff(sizeof(h) + frameCount * FrameBytes))
            throw std::runtime_error("Invalid directional occlusion sequence: " + path.string());
        scale = h.scale;
        frames.resize(frameCount * FrameBytes);
        if (!in.read(reinterpret_cast<char *>(frames.data()), frames.size()))
            throw std::runtime_error("Incomplete directional occlusion sequence: " + path.string());
    }

    void SetResident(nvrhi::IDevice *device, bool enabled)
    {
        if (!enabled)
        {
            texture = nullptr;
            uploaded = -1;
            return;
        }
        if (texture) return;
        texture = device->createTexture(nvrhi::TextureDesc().setDimension(nvrhi::TextureDimension::Texture3D)
            .setWidth(Size).setHeight(Size).setDepth(Depth)
            .setFormat(nvrhi::Format::R8_UNORM)
            .setDebugName("VDB six directional columns")
            .setKeepInitialState(true).setInitialState(nvrhi::ResourceStates::ShaderResource));
        if (!texture)
            throw std::runtime_error("Cannot create VDB texture");
    }

    void Upload(nvrhi::ICommandList *commands, int frame)
    {
        if (texture && frame != uploaded)
        {
            commands->writeTexture(texture, 0, 0, frames.data() + size_t(frame) * FrameBytes,
                                   Size, Size * Size);
            uploaded = frame;
        }
    }
};
} // namespace avboit
