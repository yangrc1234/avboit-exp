// SPDX-License-Identifier: MIT
// Native DX12 raster baseline. All pass transitions are visible in Render().
#include <donut/app/ApplicationBase.h>
#include <donut/app/DeviceManager.h>
#include <donut/core/log.h>
#include <donut/core/vfs/VFS.h>
#include <donut/engine/ShaderFactory.h>
#include <nvrhi/utils.h>
#include <nvrhi/d3d12.h>
#include <d3d12sdklayers.h>
#include <array>
#include <fstream>
#include <limits>
#include <cstring>
#include <vector>
#include <stdexcept>
#include <cmath>
#include <GLFW/glfw3.h>
#include <donut/engine/TextureCache.h>
#include <donut/engine/CommonRenderPasses.h>
#include "sample/SceneLoader.h"
#include "sample/DonutSceneHost.h"
#include "sample/SampleCamera.h"
#include "sample/SmokeTrails.h"
#include "sample/SmokeTrailLut.h"
#include "debug/GpuProfiler.h"
#include "debug/StablePowerState.h"
#include "sample/FixtureGeometry.h"
#include "sample/StressFixtures.h"
#include "sample/ViewerUi.h"
#include "sample/ViewerOptions.h"
#include "sample/SmokeCoverage.h"
#include "sample/SmokeGpuBricks.h"
#include "sample/VdbRayHull.h"
#include "sample/DirectionalColumns.h"
#include "shaders/VdbSlabGrid.h"
#include "sample/TemporalAA.h"
#include "sample/TransformGizmo.h"
#include "sample/SceneActor.h"
#include "sample/MaterialTable.h"
#include "sample/GeometrySubmission.h"
#include "sample/SubmissionOrder.h"
#include "render/TransparencyPipeline.h"
#include <imgui.h>
#include <atomic>
#include <chrono>
#include <thread>

using namespace donut;
using F4 = std::array<float, 4>;
using F3 = std::array<float, 3>;

class NativeViewer : public app::IRenderPass
{
    unsigned Width = 640, Height = 384;
    unsigned windowWidth = 0, windowHeight = 0;
    bool followWindow = false;
    int fpsLimit = 120;
    std::chrono::steady_clock::time_point lastFrameStart{};
    struct Pass
    {
        nvrhi::BindingLayoutHandle layout;
        nvrhi::BindingSetHandle bindings;
        nvrhi::GraphicsPipelineHandle graphics;
    };
    avboit::TransparencyPipeline transparency;
    avboit::GpuProfiler profiler;
    bool detailedProfiling = true, profilingEnabled = false, profilerDirty = false, rebuildRequested = false;
    ImVec2 uiCubic, uiSmoke, uiProfile, uiGlassPanes;
    std::array<ImVec2, 4> uiTabs;
    bool showProfilerWindow = false;
    ImVec2 uiVdbMode, uiDetailedCheapT;
    std::array<ImVec2, 3> uiQualityPresets;
    ImVec2 uiHalfVoxel;
    std::array<ImVec2, 3> uiVdbModeChoices;
    ImVec2 uiMipLow, uiMipHigh, uiBackground, uiDemoCase;
    ImVec2 uiFrostTiling, uiSharedMaterials;
    ImVec2 uiOccupancy;
    std::array<ImVec2, 8> uiOccupancyChoices;
    int occupancyOverlay = 0, occupancySlice = 0;
    float occupancyOpacity = .5f;
    bool occupancyGrid = true;
    nvrhi::BufferHandle occupancySettings;
    std::array<ImVec2, 3> uiBackgroundChoices;
    static constexpr unsigned GrenadeDemo = avboit::StressPresetCount + 3;
    static constexpr unsigned JangaFxDemo = GrenadeDemo + 1;
    std::string demoAssetError;
    // Public demos are deliberately separate from the CLI regression fixture IDs.
    static constexpr std::array<unsigned, 12> DemoChoices = {0,
                                                             1,
                                                             18,
                                                             avboit::StressPresetCount,
                                                             avboit::StressPresetCount + 1,
                                                             avboit::StressPresetCount + 2,
                                                             22,
                                                             24,
                                                             JangaFxDemo,
                                                             GrenadeDemo,
                                                             32,
                                                             34};
    std::array<ImVec2, JangaFxDemo + 1> uiDemoChoices;
    float uiScrollRequest = 0; // UI interaction tests can request normal scrolling.
    std::unique_ptr<engine::ShaderFactory> shaders;
    avboit::SceneData scene;
    bool useDonutScene = false;
    std::unique_ptr<avboit::DonutSceneHost> donutScene;
    avboit::VolumeLighting volumeLighting;
    avboit::SceneLightingSettings sceneLighting;
    avboit::VolumeScatteringSettings volumeScattering;
    bool lowResolutionVolumes = true, temporalVolumeDithering = false;
    bool stochasticSmokeFilter = false, quadVolumeT = true, eightVolumeT = false;
    unsigned accumulationAudit = 0;
    bool vdbProxyStencil = false, vdbCompute = false, vdbNearRayLod = false, vdbQuarterReference = false, vdbSharedLighting = false, marchHeatmap = false;
    bool showSkippedSteps = false, volumeEarlyOut = true;
    bool volumeLutSkip = false, volumeMarchStats = false, volumeReferenceSampling = false;
    unsigned volumeSampleFrame = 0;
    bool taaEnabled = true;
    std::unique_ptr<avboit::TemporalAA> temporalAA;
    float initialVolumeExtinction = -1.f, initialShellOffset = 0;
    int vdbStack = 1;
    bool flattenShell = true;
    unsigned magazineOrdering = 2;
    bool magazineNeighbours = false;
    float groupWeightStrength = 4.f, groupDepthRange = 2.f;
    bool hasCameraOffsets = false;
    using VdbMode = avboit::VdbMode;
    avboit::VdbBudget vdbBudget = avboit::VdbBudget::Standard;
    VdbMode vdbMode = VdbMode::Smooth;
    float detailedCheapMaxT = avboit::SamplingFor(vdbBudget).detailedMaxT;
    float slabMinOcclusion = .30f;
    bool useDefaultVolumeStep = true;
    bool cubicBrickLighting = false;
    float volumeStepSize = .5f, volumeLowT = .1f, volumeStepScale = 1.f;
    int volumeMaxSteps = 256;
    std::vector<avboit::StressVolume> localVolumes;
    std::vector<unsigned> localVolumeRecords;
    bool halfAccumulation = false, halfComposition = false, fullVfx = true, allInterface = false, animateOrder = false;
    unsigned submissionOrder = 0, orderSeed = 1, orderFrame = 0, uploadedOrder = 0, uploadedOrderSeed = 1;
    unsigned depthBudget = 128;
    bool fixedDepth = false, calibrationBoard = false, sceneGlassPanes = true;
    float emissiveGain = 1;
    std::vector<std::array<unsigned, 2>> viewVertexRanges;
    std::vector<unsigned> viewObjects;
    bool qBound = true, protectBackground = false, zeroTShortcut = false, zeroDepth = true, mirrorBlur = true;
    float backgroundThreshold = .001f;
    unsigned volumeScale = 8, volumeWidth = 320, volumeHeight = 180, rays = 320 * 180, occupancyTiles = 920;
    unsigned stressPreset = 0, cameraPreset = 0;
    int customRenderSize[2] = {2560, 1440};
    int pendingSceneMode = 0;
    bool sceneSourceRequested = false;
    std::array<char, 2048> scenePathUi{};
    std::array<char, 1024> csvPathUi{};
    std::string runtimeError;
    int interactiveBenchmarkFrames = 180;
    bool benchmarkRequested = false;
    struct FixtureMotion
    {
        unsigned firstRecord, object;
        F3 amplitude;
        float frequency;
    };
    std::vector<FixtureMotion> fixtureMotions;
    float uploadedFixtureTime = 0;
    std::filesystem::path sponzaPath;
    bool useSponza = false, emissiveBalls = false, emissiveFront = false, showSmoke = true, glassSphere = false,
         rgbGlass = false;
    float sphereRoughness = 0;
    nvrhi::BufferHandle sceneVertices;
    std::vector<Pass> scenePasses, shadowPasses;
    nvrhi::TextureHandle shadowDepth;
    bool shadowDirty = true, redrawShadows = false, hardwareDepth = false;
    nvrhi::FramebufferHandle shadowFb;
    std::vector<nvrhi::TextureHandle> sceneTextures;
    std::unique_ptr<engine::TextureCache> textureCache;
    std::shared_ptr<engine::CommonRenderPasses> commonPasses;
    nvrhi::CommandListHandle commands;
    nvrhi::BufferHandle vertexBuffer, boundsBuffer, cameraBuffer, interfaceIndexBuffer, geometryIndexBuffer,
        opaqueIndexBuffer;
    std::vector<F4> submittedVertices;
    std::vector<unsigned> interfaceIndices, geometryIndices, opaqueFirstRecords;
    std::vector<avboit::GeometryDraw> interfaceDraws, geometryDraws, opaqueDraws;
    bool interfaceSelectionDirty = true, interfaceFrostEnabled = false;
    // Borrowed outputs, refreshed after volume recreation.
    nvrhi::IBuffer *masks = nullptr, *warp = nullptr, *extinction = nullptr, *physicalMasks = nullptr;
    nvrhi::ITexture *lut = nullptr;
    nvrhi::TextureHandle opaque, depth;
    nvrhi::TextureHandle frostNormal, volumeDensity, gameplaySmokeMask;
    bool volumeDensityGameplay = false;
    nvrhi::BufferHandle smokeBricks, smokeTrailBuffer, smokeSampling;
    avboit::SmokeTrails smokeTrails;
    avboit::SmokeTrailLut smokeTrailLut;
    bool smokeTrailReference = false, smokeTrailRebuild = false;
    bool autoSmokeShots = false;
    float smokeShotRadius = .45f, smokeShotLifetime = 2.f, smokeShotsPerSecond = 5.f, smokeShotTimer = 0.f;
    unsigned smokeShotSequence = 0;
    bool vdbRayHull = false;
    std::vector<std::vector<uint32_t>> smokeFrames;
    std::vector<avboit::VdbRayHull> smokeFrameHulls;
    std::filesystem::path smokeSequencePath;
    std::vector<uint8_t> visibilityFrames;
    nvrhi::TextureHandle smokeVisibility;
    unsigned visibilitySize = 0;
    float maxAmbientColumn = 0.f;
    bool smokeAo = true, uploadedSmokeAo = false;
    avboit::VdbPlayback initialSmokePlayback;
    float smokeFps = 24.f;
    bool smokeDistanceTable = false;
    int uploadedSmokeFrame = -1;
    bool uploadedActiveBrickList = false;
    avboit::DirectionalColumns directionalColumns;
    bool requestColumns = false, directionalGi = true;
    bool UseTextureVdb() const { return CachedBrickLod() && SupportsVdbPixelBounds(false); }
    bool UseColumns() const { return requestColumns && directionalColumns.Available() && UseTextureVdb(); }
    bool UseDirectionalGi() const { return directionalGi && smokeAo && directionalColumns.Available() && UseTextureVdb(); }
    bool NeedColumns() const { return UseColumns() || UseDirectionalGi(); }
    void UploadSmokeFrame()
    {
        if (smokeFrames.empty())
            return;
        float f = std::clamp(SmokePlayback().frame, 0.f, float(smokeFrames.size() - 1));
        const int frameIndex = int(f);
        const auto &frame = smokeFrames[frameIndex];
        const bool needsList = UseVsClassification();
        const bool upload = frameIndex != uploadedSmokeFrame || (needsList && !uploadedActiveBrickList);
        if (NeedColumns()) directionalColumns.Upload(commands, frameIndex);
        if (!upload && smokeAo == uploadedSmokeAo)
            return;
        // Q4 CPU frames end with [active IDs, count]. Only the direct draws consume the IDs.
        size_t payloadWords = frame[0] == 1 ? frame.size() - 1 - frame.back() : frame.size();
        if (upload)
        {
            size_t words = needsList ? payloadWords + frame.back() : payloadWords;
            commands->writeBuffer(smokeBricks, frame.data(), words * sizeof(uint32_t));
            uploadedActiveBrickList = needsList;
        }
        if (frameIndex != uploadedSmokeFrame && visibilitySize)
        {
            const size_t frameBytes = size_t(visibilitySize) * visibilitySize * visibilitySize;
            commands->writeTexture(smokeVisibility, 0, 0, visibilityFrames.data() + frameIndex * frameBytes,
                                   visibilitySize, visibilitySize * visibilitySize);
        }
        uploadedSmokeAo = smokeAo;
        uploadedSmokeFrame = frameIndex;

        // Matches VdbSamplingConstants.
        struct SamplingConstants
        {
            uint32_t size[3], payloadOffset;
            uint32_t grid[3], activeListOffset;
            uint32_t footprintSize[3];
            float ambientColumnScale;
            avboit::VdbRayHull rayHull;
            float columnScale;
            uint32_t directionalGi, directionalDirect;
        } constants{};
        const auto &mask = gameplaySmokeMask->getDesc();
        const uint32_t maskSize[] = {mask.width, mask.height, mask.depth};
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            constants.size[axis] = frame[axis + 1];
            constants.grid[axis] = (constants.size[axis] + 3) / 4;
            constants.footprintSize[axis] = std::max(constants.size[axis], maskSize[axis]);
        }
        constants.ambientColumnScale = smokeAo ? maxAmbientColumn : 0.f;
        constants.directionalGi = UseDirectionalGi();
        constants.directionalDirect = UseColumns();
        constants.columnScale = directionalColumns.scale;
        constants.payloadOffset = frame[5];
        constants.activeListOffset = unsigned(payloadWords);
        constants.rayHull = smokeFrameHulls[frameIndex];
        static_assert(offsetof(SamplingConstants, rayHull) == 48 && offsetof(SamplingConstants, columnScale) == 112);
        commands->writeBuffer(smokeSampling, &constants, sizeof(constants));
    }

    bool gameplayGrenade = false;
    float grenadeRadius = 40.f;
    float smokeFlowTime = 0.f, smokeFlowSpeed = 1.f;
    bool smokeFlowPlaying = true;
    int grenadeStorage = 0;
    bool grenadeSkip = false;
    size_t grenadePacketBytes = 0;
    avboit::SmokeCoverage grenadeAuthority, grenadeReplica;
    bool bakedSmoke = false, smokeMask = true, smokeDoorOpen = true;
    nvrhi::SamplerHandle frostSampler;
    nvrhi::ITexture *numerator = nullptr, *denominator = nullptr, *totalTau = nullptr;
    nvrhi::ITexture *backNumerator = nullptr;
    nvrhi::ITexture *blurPyramid = nullptr;
    Pass displayPass;
    nvrhi::IBuffer *blurRectangles = nullptr;
    bool fullBlur = false, sparseBlur = true;
    unsigned frostMipCount = 3;
    float maxFrostSigma = 24.f;
    float frostDetailRadius = 24.f;
    float frostNormalTiling = 1.f;
    unsigned maxBlurMip = 0;
    float planarIor = 1.3f, sphereIor = 1.5f, refractionStrength = 1.f;
    bool normalSphere = false;
    avboit::MaterialTable materials;
    nvrhi::BufferHandle materialBuffer;
    std::vector<unsigned> objectFirstRecords, objectMaterials;
    std::vector<F4> uploadedMaterials;
    int selectedMaterial = 0, selectedActor = -1;
#include "sample/ActorEditor.inl"
    avboit::MaterialDefaults MaterialDefaults() const
    {
        return {planarIor, sphereIor, refractionStrength, normalSphere};
    }
    nvrhi::ITexture *composedHdr = nullptr;
    bool poisonResolve = false, tileResolve = true;
    unsigned vfxMode = 0, vfxLayers = 3, vfxVertices = 6;
    bool HasVfxDraws() const
    {
        for (const auto &a : actors)
            if (a.type == avboit::ActorType::Distortion && a.enabled)
                return true;
        return false;
    }
    float vfxStrength = 20;
    nvrhi::FramebufferHandle opaqueFb;
    nvrhi::SamplerHandle linear;
    bool denseExtinction = false, poisonExtinction = false, slopeSplat = true;
    bool lutMinFilter = true;
    float lutMinRetain = .5f;
    bool lutIgn = false;
    bool lutPlane = false;
    float lutJitterStrength = 1.f;
    Pass opaquePass;
    std::vector<nvrhi::GraphicsPipelineHandle> opaqueMaterialPipelines;
    unsigned opaqueVertices = 0, transparentVertices = 0, objectCount = 0;
    std::vector<F4> vertices, bounds;
    avboit::SampleCamera navigation;
    bool cubic = true, frost = true, vfx = false, vfxBehind = false, animate = false;
    bool cubicTrilinear = false;
    float time = 0;
    std::array<F4, 15> camera;
    void UpdateCamera()
    {
        float theta = 0;
        for (unsigned index : objectMaterials)
            theta = std::max(theta, materials.Resolve(index, MaterialDefaults()).FrostTheta());
        auto flatDepth = [&](unsigned materialIndex)
        {
            auto m = materials.Resolve(materialIndex, MaterialDefaults());
            int anchor = m.value.flatAnchorActor;
            if (!m.SupportsCameraOffset() || anchor < 0 || unsigned(anchor) >= actors.size())
                return 0.f;
            auto eye = navigation.Eye(), forward = navigation.Forward();
            F3 center = ActorCenter(unsigned(anchor)), motion = ActorAnimation(unsigned(anchor));
            float z = 0;
            for (unsigned c = 0; c < 3; ++c)
                z += (center[c] + motion[c] - eye[c]) * forward[c];
            return std::clamp(z, .05f, 80.f);
        };
        float towardBins = 0, awayBins = 0;
        for (unsigned object = 0; object < objectCount; ++object)
            if (actors[object].enabled)
            {
                const float offset =
                    flatDepth(objectMaterials[object]) > 0
                        ? 1.f
                        : materials.Resolve(objectMaterials[object], MaterialDefaults()).OitCameraOffsetBins();
                towardBins = std::max(towardBins, std::ceil(offset));
                awayBins = std::max(awayBins, std::ceil(-offset));
            }
        hasCameraOffsets = towardBins > 0 || awayBins > 0;
        auto gpuMaterials = materials.GpuRecords(MaterialDefaults());
        for (unsigned m = 0; m < materials.entries.size(); ++m)
            gpuMaterials[m * avboit::MaterialTable::GpuRecordCount + 4][1] = flatDepth(m);
        if (gpuMaterials != uploadedMaterials)
        {
            // View-dependent anchor updates must not invalidate TAA on every camera move.
            bool authoredChange = gpuMaterials.size() != uploadedMaterials.size();
            if (!authoredChange)
                for (unsigned row = 0; row < gpuMaterials.size(); ++row)
                    for (unsigned c = 0; c < 4; ++c)
                        if (!(row % avboit::MaterialTable::GpuRecordCount == 4 && c == 1))
                            authoredChange |= gpuMaterials[row][c] != uploadedMaterials[row][c];
            if (temporalAA && authoredChange)
                temporalAA->Invalidate();
            interfaceSelectionDirty |= authoredChange;
            commands->writeBuffer(materialBuffer, gpuMaterials.data(), gpuMaterials.size() * 16);
            uploadedMaterials = std::move(gpuMaterials);
        }
        const auto chain = avboit::FrostChain::Make(Width, Height, frostMipCount);
        // Material sigma uses fixed reference units. All allocated levels are
        // available; B cache coverage imposes no filter-radius restriction.
        const float sigmaCeiling = std::min(maxFrostSigma, std::sqrt(chain.VarianceAt(chain.mipCount - 1)));
        float sigma = frost ? std::min(sigmaCeiling, .5f * (1440.f / 1.15470054f) * theta) : 0.f;
        float variance = std::pow(sigma * 1.001f, 2.f);
        maxBlurMip = 0;
        while (sigma > 0 && maxBlurMip + 1 < chain.mipCount && chain.VarianceAt(maxBlurMip) < variance)
            ++maxBlurMip;
        if (fullBlur)
            maxBlurMip = chain.mipCount - 1;
        const auto eye = navigation.Eye(), right = navigation.Right(), up = navigation.Up(),
                   forward = navigation.Forward();
        constexpr float opaqueGrayTau = 4.6051702f; // -ln(0.01)
        const float marchCutoff = volumeEarlyOut && !volumeReferenceSampling && !accumulationAudit
                                      ? opaqueGrayTau
                                      : std::numeric_limits<float>::max();
        const auto sampling = avboit::SamplingFor(vdbBudget);
        camera = {{{eye[0], eye[1], eye[2], cubic ? (cubicTrilinear ? 2.f : 1.f) : 0.f},
                   {right[0], right[1], right[2], float(frost)},
                   {up[0], up[1], up[2], gameplayGrenade ? smokeFlowTime : time},
                   {forward[0], forward[1], forward[2], 1.f},
                   {sigmaCeiling, float(maxBlurMip), float(sparseBlur), float(hardwareDepth)},
                   {-.05f / 79.95f, 4.f / 79.95f, .05f, 80.f},
                   {float(Width), float(Height), float(volumeWidth), float(volumeHeight)},
                   {float(qBound), float(protectBackground), backgroundThreshold,
                    float((zeroTShortcut ? 1 : 0) | (EffectiveZeroDepth() ? 2 : 0) | (mirrorBlur ? 4 : 0) |
                          (fullVfx ? 8 : 0) | (lutMinFilter ? 32 : 0))},
                   {float(chain.width), float(chain.height), float(chain.mipCount), tileResolve ? 0.f : 1.f},
                   {float(slopeSplat), frostDetailRadius, frostNormalTiling,
                    (temporalVolumeDithering || taaEnabled) ? float(1 + (volumeSampleFrame++ % 4096)) : 0.f},
                   {volumeStepSize, volumeLowT, volumeStepScale, float(volumeMaxSteps)},
                   {0, 0, 0, lutMinRetain},
                   {towardBins, awayBins, float(unsigned(volumeLutSkip) | (unsigned(volumeReferenceSampling) << 1)), 0.f},
                   {lutIgn && !lutPlane ? lutJitterStrength : 0.f, 0, float(lutPlane), marchCutoff},
                   {vdbMode == VdbMode::Slab ? 1.f - slabMinOcclusion :
                        vdbMode == VdbMode::Detailed ? detailedCheapMaxT : sampling.smoothMaxT, sampling.slabCoarseMaxT,
                        float(SmoothClassifiedLighting() && cubicBrickLighting), 0}}};
        camera[13][1] = taaEnabled ? std::fmod(std::max(camera[9][3] - 1.f, 0.f), 64.f) : 0.f;
        if (temporalAA)
        {
            const auto jitter = temporalAA->Jitter();
            camera[11] = {jitter.x, jitter.y, 0.f, lutMinRetain};
        }
        auto projected = bounds;
        auto animatedBounds = bounds;
        {
            unsigned seed = orderSeed + (animateOrder ? orderFrame++ : 0);
            bool updateVertices = actorGeometryDirty || (!fixtureMotions.empty() && time != uploadedFixtureTime) ||
                                  submissionOrder != uploadedOrder ||
                                  (submissionOrder == 2 && seed != uploadedOrderSeed);
            std::vector<F4> movingVertices;
            if (updateVertices)
                movingVertices = vertices;
            for (const auto &motion : fixtureMotions)
            {
                for (unsigned axis = 0; axis < 3; ++axis)
                {
                    float offset = motion.amplitude[axis] * std::sin(time * motion.frequency);
                    if (updateVertices)
                        for (unsigned vertex = 0; vertex < 6; ++vertex)
                            movingVertices[motion.firstRecord + vertex * 4][axis] += offset;
                    animatedBounds[3 + motion.object * 2][axis] += offset;
                    animatedBounds[4 + motion.object * 2][axis] += offset;
                }
            }
            if (updateVertices)
            {
                avboit::ReorderTransparentTriangles(movingVertices, opaqueVertices, transparentVertices,
                                                    submissionOrder, seed);
                commands->writeBuffer(vertexBuffer, movingVertices.data(), movingVertices.size() * 16);
                submittedVertices = std::move(movingVertices);
                interfaceSelectionDirty = true;
                uploadedOrder = submissionOrder;
                uploadedOrderSeed = seed;
                actorGeometryDirty = false;
            }
            uploadedFixtureTime = time;
        }
        const bool useFrost = frost && sigmaCeiling > 0;
        if (interfaceSelectionDirty || interfaceFrostEnabled != useFrost)
        {
            auto geometry = avboit::BuildGeometrySubmission(submittedVertices, opaqueVertices, transparentVertices,
                                                            materials, MaterialDefaults(), useFrost);
            if (geometry.indices != geometryIndices && !geometry.indices.empty())
                commands->writeBuffer(geometryIndexBuffer, geometry.indices.data(), geometry.indices.size() * 4);
            geometryIndices = std::move(geometry.indices);
            geometryDraws = std::move(geometry.draws);
            for (auto &draw : geometryDraws)
                draw.firstVertex = geometryIndices.at(draw.firstIndex);
            auto selected = avboit::BuildGeometrySubmission(submittedVertices, opaqueVertices, transparentVertices,
                                                            materials, MaterialDefaults(), useFrost, !allInterface);
            if (selected.indices != interfaceIndices && !selected.indices.empty())
                commands->writeBuffer(interfaceIndexBuffer, selected.indices.data(), selected.indices.size() * 4);
            interfaceIndices = std::move(selected.indices);
            interfaceDraws = std::move(selected.draws);
            auto disabled = [&](const avboit::GeometryDraw &draw) { return !actors[draw.actor].enabled; };
            geometryDraws.erase(std::remove_if(geometryDraws.begin(), geometryDraws.end(), disabled),
                                geometryDraws.end());
            interfaceDraws.erase(std::remove_if(interfaceDraws.begin(), interfaceDraws.end(), disabled),
                                 interfaceDraws.end());
            interfaceSelectionDirty = false;
            interfaceFrostEnabled = useFrost;
        }
        projected[2][2] = float(fullBlur && useFrost ? 1u : 0u);
        projected[2][3] = float(maxBlurMip);
        UploadSmokeFrame();
        for (unsigned object = 0; object < objectCount; ++object)
        {
            const auto &actor = actors[object];
            const auto *support = actor.vdb && uploadedSmokeFrame >= 0 && !smokeFrameHulls.empty()
                ? &smokeFrameHulls.at(uploadedSmokeFrame) : nullptr;
            if (!actor.enabled || (support && support->axisLo[0] > support->axisHi[0]))
            {
                // Empty behind-camera bounds are rejected by occupancy rasterization.
                projected[3 + object * 2] = {0, 0, -2, 0};
                projected[4 + object * 2] = {0, 0, -1, 0};
                continue;
            }
            auto lower = animatedBounds[3 + object * 2], upper = animatedBounds[4 + object * 2];
            auto material = materials.Resolve(objectMaterials[object], MaterialDefaults());
            // UVs clamp to screen edges. Unbounded analytic sphere refraction
            // therefore schedules full-screen Gaussian outputs, not a clipped effect.
            float displacement = std::min(material.MaximumDisplacement(), float(std::max(Width, Height)));
            const bool hasFrost = useFrost && material.FrostTheta() > 0;
            float objectSigma = std::min(sigmaCeiling, .5f * (1440.f / 1.15470054f) * material.FrostTheta());
            unsigned objectMip = 0;
            while (hasFrost && objectMip < maxBlurMip &&
                   chain.VarianceAt(objectMip) < std::pow(objectSigma * 1.001f, 2.f))
                ++objectMip;
            // Mark special-surface kinds without expanding their screen bounds.
            projected[3 + object * 2][3] = float(((support || material.value.ScalarExtinction()) ? 0u : 1u) | (hasFrost ? 2u : 0u) |
                                                 ((!hasFrost && displacement > 0) ? 4u : 0u) | (objectMip << 3));
            projected[4 + object * 2][3] = flatDepth(objectMaterials[object]);
            F3 low = {1e30f, 1e30f, 1e30f}, high = {-1e30f, -1e30f, -1e30f};
            if (std::find(viewObjects.begin(), viewObjects.end(), object) != viewObjects.end())
            {
                low = {lower[0], lower[1], lower[2]};
                high = {upper[0], upper[1], upper[2]};
            }
            else
                for (unsigned c = 0; c < 8; ++c)
                {
                    F3 d;
                    for (unsigned j = 0; j < 3; ++j)
                        d[j] = ((c & (1u << j)) ? upper[j] : lower[j]) - eye[j];
                    if (support)
                    {
                        d = VdbWorldCorner(object, *support, c);
                        for (unsigned j = 0; j < 3; ++j)
                            d[j] -= eye[j];
                    }
                    for (unsigned axis = 0; axis < 3; ++axis)
                    {
                        float v = 0;
                        for (unsigned j = 0; j < 3; ++j)
                            v += d[j] * camera[axis + 1][j];
                        low[axis] = std::min(low[axis], v);
                        high[axis] = std::max(high[axis], v);
                    }
                }
            for (unsigned j = 0; j < 3; ++j)
            {
                projected[3 + object * 2][j] = low[j];
                projected[4 + object * 2][j] = high[j];
            }
        }
        commands->writeBuffer(cameraBuffer, camera.data(), sizeof(camera));
        commands->writeBuffer(boundsBuffer, projected.data(), projected.size() * 16);
    }

    nvrhi::BufferHandle Buffer(unsigned bytes, nvrhi::Format format, bool uav, const char *name)
    {
        return GetDevice()->createBuffer(
            nvrhi::BufferDesc()
                .setByteSize(bytes)
                .setCanHaveTypedViews(true)
                .setCanHaveUAVs(uav)
                .setFormat(format)
                .setDebugName(name)
                .setInitialState(uav ? nvrhi::ResourceStates::UnorderedAccess : nvrhi::ResourceStates::CopyDest)
                .setKeepInitialState(true));
    }
    nvrhi::TextureHandle Texture(unsigned w, unsigned h, nvrhi::Format format, const char *name)
    {
        return GetDevice()->createTexture(nvrhi::TextureDesc()
                                              .setWidth(w)
                                              .setHeight(h)
                                              .setFormat(format)
                                              .setIsRenderTarget(true)
                                              .setClearValue(nvrhi::Color(0))
                                              .setUseClearValue(format == nvrhi::Format::D32)
                                              .setDebugName(name)
                                              .setInitialState(format == nvrhi::Format::D32
                                                                   ? nvrhi::ResourceStates::DepthWrite
                                                                   : nvrhi::ResourceStates::RenderTarget)
                                              .setKeepInitialState(true));
    }
    unsigned SmokeShaderMode() const
    {
        // Must match BakedSmoke.hlsli. The asset format is invariant for the draw;
        // do not retain unrelated providers in its PSO.
        if (gameplayGrenade)
            return 6u + unsigned(grenadeStorage);
        if (smokeFrames.empty())
            return 1; // Static DDS.
        return smokeFrames.front()[0] == 3 ? 2u : 4u;
    }
    bool ClassifiedBricks() const
    {
        return vdbMode == VdbMode::Smooth || vdbMode == VdbMode::Detailed || vdbMode == VdbMode::Slab;
    }
    bool SmoothClassifiedLighting() const { return vdbMode == VdbMode::Smooth; }
    bool CachedBrickLod() const { return SmoothClassifiedLighting() || vdbMode == VdbMode::Slab; }
    bool PhysicalBrickSelected() const { return vdbMode != VdbMode::Actor; }
    bool SupportsVdbPixelBounds(bool requireQuad = true) const
    {
        return SmokeShaderMode() == 4 && (!requireQuad || lowResolutionVolumes) && !vdbCompute && (!requireQuad || quadVolumeT) &&
               (!stochasticSmokeFilter || !requireQuad) && !volumeReferenceSampling && !volumeLutSkip &&
               !accumulationAudit && !volumeMarchStats && !marchHeatmap;
    }
    bool UseVsClassification() const
    {
        return SupportsVdbPixelBounds(false) && vdbMode == VdbMode::VertexLow;
    }
    nvrhi::ShaderHandle VsClassifiedShader(nvrhi::ShaderType type)
    {
        std::vector<engine::ShaderMacro> defs = {{"VOLUME_SCALE", std::to_string(volumeScale)},
            {"SLICE_COUNT", std::to_string(depthBudget)}, {"BRICK_PIXEL_STRIDE", lowResolutionVolumes ? "2" : "1"}};
        bool pixel = type == nvrhi::ShaderType::Pixel;
        auto shader = shaders->CreateShader("shaders/VdbVsClassified.hlsl", pixel ? "brickPixel" : "brickVertex", &defs, type);
        if (!shader) throw std::runtime_error("VDB vertex classification shader");
        return shader;
    }
    nvrhi::ShaderHandle ClassifiedPixel(bool low)
    {
        std::vector<engine::ShaderMacro> defs = {{"VOLUME_SCALE", std::to_string(volumeScale)},
            {"SLICE_COUNT", std::to_string(depthBudget)}, {"BRICK_PIXEL_STRIDE", lowResolutionVolumes ? "2" : "1"}};
        bool smooth = SmoothClassifiedLighting();
        const char *file = smooth ? "shaders/VdbSmoothBrick.hlsl" : "shaders/VdbClassifiedBrick.hlsl";
        if (vdbMode == VdbMode::Slab)
            file = "shaders/VdbSlabBoundary.hlsl";
        else
            defs.push_back({"CLASSIFIED_LOW", low ? "1" : "0"});
        auto shader = shaders->CreateShader(file, "brickPixel", &defs, nvrhi::ShaderType::Pixel);
        if (!shader)
            throw std::runtime_error("Classified VDB brick pixel shader");
        return shader;
    }
    nvrhi::ShaderHandle Shader(const char *entry, nvrhi::ShaderType type, const char *file = "")
    {
        const bool audit =
            accumulationAudit != 0 && std::string(file) == "shaders/LocalVolumeAccumulation.hlsl" &&
            (std::string(entry) == "texturedAccumulation" || std::string(entry) == "texturedAccumulationHalf");
        if (audit)
            file = "shaders/AccumulationAudit.hlsl";
        const bool transparency = !*file;
        if (transparency)
        {
            file = "shaders/TransparencyGeometry.hlsl";
            if (std::string(entry) == "splatPixel")
                file = "shaders/ExtinctionVolume.hlsl";
            if (std::string(entry) == "integrateLut")
                file = "shaders/ExtinctionVolume.hlsl";
            if (std::string(entry) == "integrateMinLut" || std::string(entry) == "integrateDenseMinLut")
                file = "shaders/ExtinctionVolume.hlsl";
            if (std::string(entry) == "integrateDenseLut")
                file = "shaders/ExtinctionVolume.hlsl";
            if (std::string(entry) == "clearOccupiedExtinction")
                file = "shaders/ExtinctionVolume.hlsl";
            if (std::string(entry) == "accumulationPixel")
                file = "shaders/OitResolve.hlsl";
            if (std::string(entry) == "interfacePixel")
                file = "shaders/Interface.hlsl";
            if (std::string(entry) == "composePixel")
                file = "shaders/FrostComposition.hlsl";
            if (std::string(entry) == "vfxPixel")
                file = "shaders/Distortion.hlsl";
            if (std::string(entry) == "displayPixel" || std::string(entry) == "marchStepsPixel")
                file = "shaders/Display.hlsl";
        }
        std::vector<engine::ShaderMacro> defines = {{"VOLUME_SCALE", std::to_string(volumeScale)},
                                                    {"SLICE_COUNT", std::to_string(depthBudget)}};
        if ((PhysicalBrickSelected() || vdbRayHull) && SupportsVdbPixelBounds(!PhysicalBrickSelected()) &&
            ((lowResolutionVolumes && std::string(entry) == "texturedAccumulationHalf") ||
             (!lowResolutionVolumes && PhysicalBrickSelected() && std::string(entry) == "texturedAccumulation")))
        {
            if (UseVsClassification()) return VsClassifiedShader(type);
            if (ClassifiedBricks())
                return ClassifiedPixel(false);
            if (PhysicalBrickSelected())
            {
                defines.push_back({"BRICK_PIXEL_STRIDE", lowResolutionVolumes ? "2" : "1"});
                auto shader = shaders->CreateShader("shaders/VdbBrick.hlsl", "brickPixel", &defines, type);
                if (!shader)
                    throw std::runtime_error("Missing VDB brick pixel shader");
                return shader;
            }
            defines.push_back({"QUAD_T", eightVolumeT ? "2" : smokeDistanceTable ? "3" : "1"});
            const char *source = "shaders/VdbHullAccumulation.hlsl";
            auto shader = shaders->CreateShader(source, entry, &defines, type);
            if (!shader)
                throw std::runtime_error(source);
            return shader;
        }
        const bool computeMarch = std::string(file) == "shaders/VdbMarchCompute.hlsl";
        const bool productionMarch = !volumeMarchStats && !marchHeatmap && !volumeReferenceSampling && !volumeLutSkip;
        if (computeMarch)
        {
            defines.push_back({"QUAD_T", vdbQuarterReference ? "1" : eightVolumeT ? "2" : smokeDistanceTable ? "3" : "1"});
            defines.push_back({"VDB_TRILINEAR_PRODUCTION", productionMarch ? "1" : "0"});
            if (vdbQuarterReference)
                defines.push_back({"VDB_QUARTER_REFERENCE", "1"});
            else if (vdbNearRayLod && !eightVolumeT && !smokeDistanceTable && !vdbSharedLighting &&
                !volumeReferenceSampling && !volumeLutSkip)
                defines.push_back({"VDB_NEAR_RAY_LOD", "1"});
            defines.push_back({"VDB_SHARED_LIGHTING", vdbSharedLighting && !vdbQuarterReference ? "1" : "0"});
        }
        if (!audit && std::string(file) == "shaders/LocalVolumeAccumulation.hlsl" &&
            std::string(entry).rfind("texturedAccumulation", 0) == 0)
        {
            defines.push_back({"SMOKE_MODE", std::to_string(SmokeShaderMode())});
            const char *quadMode = eightVolumeT ? "2" : smokeDistanceTable ? "3" : "1";
            defines.push_back({"QUAD_T", quadVolumeT ? quadMode : "0"});
            defines.push_back({"SMOKE_STOCHASTIC", stochasticSmokeFilter ? "1" : "0"});
            if (SmokeShaderMode() == 4 && !stochasticSmokeFilter && productionMarch)
                defines.push_back({"VDB_TRILINEAR_PRODUCTION", "1"});
        }
        const bool volumeShadow = std::string(file) == "shaders/VolumeShadow.hlsl";
        if (volumeShadow)
            defines.clear(); // Light-space integration has no camera volume dimensions.
        if (volumeShadow || std::string(entry) == "texturedExtinction")
            defines.push_back({"SMOKE_MODE", std::to_string(SmokeShaderMode())});
        if (std::string(entry) == "vdbSplatVertex")
            defines.push_back({"SMOKE_MODE", std::to_string(SmokeShaderMode())});
        const bool countsVolumeSteps = computeMarch || audit || std::string(entry) == "accumulationPixel" ||
                                       (std::string(file) == "shaders/LocalVolumeAccumulation.hlsl" &&
                                        type == nvrhi::ShaderType::Pixel);
        if ((marchHeatmap || volumeMarchStats) && countsVolumeSteps)
            defines.push_back({"MARCH_COUNTERS", "1"});
        if (audit)
            defines.push_back({"ACCUMULATION_AUDIT", std::to_string(accumulationAudit)});
        auto *permutations =
            (audit || computeMarch || volumeShadow || transparency || std::string(file) == "shaders/ZeroTransmittance.hlsl" ||
             std::string(file) == "shaders/OitResolve.hlsl" || std::string(file) == "shaders/FrostComposition.hlsl" ||
             std::string(file) == "shaders/ResolveTiles.hlsl" ||
             std::string(file) == "shaders/LocalVolumeExtinction.hlsl" ||
             std::string(file) == "shaders/LocalVolumeAccumulation.hlsl")
                ? &defines
                : nullptr;
        if (std::string(file) == "shaders/VdbSlabMesh.hlsl")
        {
            if (type == nvrhi::ShaderType::Pixel)
                defines.clear();
            defines.push_back({"BRICK_PIXEL_STRIDE", lowResolutionVolumes ? "2" : "1"});
            permutations = &defines;
        }
        if (std::string(file) == "shaders/VdbClassify.hlsl" || std::string(file) == "shaders/VdbSlabClassify.hlsl")
            permutations = &defines;
        if (std::string(file) == "shaders/VdbClassifiedBrick.hlsl" || std::string(file) == "shaders/VdbSlabBoundary.hlsl")
        {
            defines = {{"BRICK_PIXEL_STRIDE", lowResolutionVolumes ? "2" : "1"}};
            permutations = &defines;
        }
        if (NeedColumns() && std::string(file) == "shaders/VdbCornerCache.hlsl")
            file = "shaders/DirectionalCornerCache.hlsl";
        auto shader = shaders->CreateShader(file, entry, permutations, type);
        if (!shader)
            throw std::runtime_error(entry);
        return shader;
    }
    Pass Bind(nvrhi::BindingSetDesc desc, nvrhi::ShaderType visibility)
    {
        if (visibility == nvrhi::ShaderType::AllGraphics)
        {
            desc.addItem(nvrhi::BindingSetItem::TypedBuffer_SRV(15, cameraBuffer));
            desc.addItem(nvrhi::BindingSetItem::TypedBuffer_SRV(23, materialBuffer));
        }
        Pass p;
        if (!nvrhi::utils::CreateBindingSetAndLayout(GetDevice(), visibility, 0, desc, p.layout, p.bindings))
            throw std::runtime_error("Binding creation");
        return p;
    }
    void Graphics(Pass &p, const char *vs, const char *ps, nvrhi::IFramebuffer *fb, bool depthTest = false,
                  bool additive = false, const char *file = "")
    {
        nvrhi::GraphicsPipelineDesc d;
        d.VS = Shader(vs, nvrhi::ShaderType::Vertex, file);
        d.PS = Shader(ps, nvrhi::ShaderType::Pixel, file);
        d.bindingLayouts = {p.layout};
        d.renderState.depthStencilState.depthTestEnable = depthTest;
        d.renderState.depthStencilState.depthWriteEnable = depthTest;
        d.renderState.depthStencilState.depthFunc = nvrhi::ComparisonFunc::Greater;
        d.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
        for (unsigned i = 0; i < 4; ++i)
            if (additive)
                d.renderState.blendState.targets[i]
                    .setBlendEnable(true)
                    .setSrcBlend(nvrhi::BlendFactor::One)
                    .setDestBlend(nvrhi::BlendFactor::One);
        p.graphics = GetDevice()->createGraphicsPipeline(d, fb->getFramebufferInfo());
    }
    void Quad(F3 center, F3 x, F3 y, F4 color, F3 transmission, unsigned kind, bool transparent, float roughness = 0,
              float distortion = 0, float shape = 0, bool viewSpace = false)
    {
        unsigned firstRecord = unsigned(vertices.size());
        if (!transparent && kind == 0)
            opaqueFirstRecords.push_back(firstRecord);
        if (useSponza && !viewSpace)
            center[1] += 1.75f;
        const float corners[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
        F3 low = {1e30f, 1e30f, 1e30f}, high = {-1e30f, -1e30f, -1e30f};
        for (auto &c : corners)
        {
            F4 position = {0, 0, 0, float(kind)};
            for (unsigned j = 0; j < 3; ++j)
            {
                position[j] = center[j] + x[j] * c[0] + y[j] * c[1];
                low[j] = std::min(low[j], position[j]);
                high[j] = std::max(high[j], position[j]);
            }
            vertices.push_back(position);
            vertices.push_back(color);
            vertices.push_back({transmission[0], transmission[1], transmission[2], roughness});
            vertices.push_back({c[0], c[1], distortion, shape});
        }
        if (transparent)
        {
            bounds.push_back({low[0], low[1], low[2], float((kind == 1 ? 0 : 1) | (roughness > 0 ? 2 : 0))});
            bounds.push_back(
                {high[0], high[1], high[2], roughness > 0 ? std::ceil(std::abs(distortion) + 2.f * 32.f + 1.f) : 0.f});
            objectFirstRecords.push_back(firstRecord);
            ++objectCount;
        }
    }
    void Draw(Pass &p, nvrhi::IFramebuffer *fb, unsigned count, unsigned first = 0)
    {
        nvrhi::GraphicsState s;
        s.pipeline = p.graphics;
        s.framebuffer = fb;
        s.bindings = {p.bindings};
        s.viewport.addViewportAndScissorRect(fb->getFramebufferInfo().getViewport());
        commands->setGraphicsState(s);
        commands->draw(nvrhi::DrawArguments().setVertexCount(count).setStartVertexLocation(first));
    }

  public:
    using IRenderPass::IRenderPass;
    bool EffectiveZeroDepth() const
    {
        return zeroDepth && !hasCameraOffsets && !lutPlane && !(lutIgn && lutJitterStrength > 0.f);
    }
    void SetLutPlane(bool enabled)
    {
        lutPlane = enabled;
        if (temporalAA)
            temporalAA->Invalidate();
    }
    void SetLutIgn(bool enabled, float strength)
    {
        lutIgn = enabled;
        lutJitterStrength = std::clamp(strength, 0.f, 2.f);
        if (temporalAA)
            temporalAA->Invalidate();
    }
    void SetFrostChain(unsigned levels) { frostMipCount = levels; }
    void SetFrostDetailRadius(float radius) { frostDetailRadius = std::clamp(radius, 0.f, 64.f); }
    void SetFrostNormalTiling(float tiling) { frostNormalTiling = std::clamp(tiling, .25f, 64.f); }
    void SetLutMinFilter(bool enabled)
    {
        lutMinFilter = enabled;
        if (temporalAA)
            temporalAA->Invalidate();
    }
    void SetLutMinRetain(float value)
    {
        lutMinRetain = std::clamp(value, 0.f, 1.f);
        if (temporalAA)
            temporalAA->Invalidate();
    }
    void SetPrecisionAndOrder(bool accumHalf, unsigned order, unsigned seed)
    {
        halfAccumulation = accumHalf;
        submissionOrder = order;
        orderSeed = seed;
    }
    void SetSparseBlur(bool enabled) { sparseBlur = enabled; }
    void SetCubicTrilinear(bool enabled) { cubicTrilinear = enabled; }
    void SetPoisonResolve(bool poison) { poisonResolve = poison; }
    void SetVfxMaterial(unsigned mode, float strength, unsigned layers)
    {
        vfxMode = mode;
        vfxStrength = strength;
        vfxLayers = layers;
    }
    void SetVolumeScale(unsigned scale)
    {
        if (scale != 2 && scale != 8)
            throw std::runtime_error("Invalid volume scale");
        volumeScale = scale;
    }
    void SetRedrawShadows(bool enabled) { redrawShadows = enabled; }
    void SetRefraction(float plane, float sphere, float strength, bool normal)
    {
        if (!std::isfinite(plane) || !std::isfinite(sphere) || !std::isfinite(strength))
            throw std::runtime_error("Refraction parameters must be finite");
        planarIor = std::clamp(plane, 1.f, 2.5f);
        sphereIor = std::clamp(sphere, 1.f, 2.5f);
        refractionStrength = std::clamp(strength, 0.f, 4.f);
        normalSphere = normal;
    }
    void SetSponzaPath(const std::filesystem::path &path)
    {
        sponzaPath = path;
        snprintf(scenePathUi.data(), scenePathUi.size(), "%s", path.string().c_str());
    }
    void SetCsvPath(const std::string &path) { snprintf(csvPathUi.data(), csvPathUi.size(), "%s", path.c_str()); }
    void ApplyCameraPreset(unsigned preset)
    {
        if (temporalAA)
            temporalAA->Invalidate();
        cameraPreset = preset;
        float heading = 0;
        F3 eye = useSponza ? F3{-.6f, 1.75f, 0} : F3{0, 0, 0};
        if (preset == 1)
            eye[0] += 2.f;
        if (preset == 2)
        {
            eye[0] -= 3.f;
            heading = .4f;
        }
        if (preset == 3)
        {
            eye[2] += 3.8f;
            heading = -.8f;
        }
        if (preset == 4)
            eye[2] -= 14.f;
        if (preset == 5)
            heading = 3.14159265f;
        if (preset == 10)
            eye = {0.f, 1.75f, 2.65f}; // Immediately before the smoke bounds.
        if (preset == 11)
            eye = {0.f, 1.75f, 4.f}; // Inside the smoke, facing forward.
        if (preset >= 7 && preset <= 9)
        {
            // Orbit the crossing at z=4.5 without changing its projected center.
            heading = (preset == 7 ? 30.f : preset == 8 ? 40.f : -30.f) * 3.14159265f / 180.f;
            eye = {-4.5f * std::sin(heading), useSponza ? 1.75f : 0.f, 4.5f * (1.f - std::cos(heading))};
        }
        navigation.SetPose(eye, heading, preset == 6 ? 1.57079632679f : 0.f);
    }
    void SetStress(unsigned preset, float fixtureTime)
    {
        if (preset >= avboit::StressPresetCount || !std::isfinite(fixtureTime))
            throw std::runtime_error("Expected a valid stress preset and finite --time");
        stressPreset = preset;
        time = fixtureTime;
    }
    void SetFixtureOptions(bool emissive, bool smoke, bool sphere, bool rgb, float roughness)
    {
        emissiveBalls = emissive;
        showSmoke = smoke;
        glassSphere = sphere;
        sceneGlassPanes = !sphere;
        rgbGlass = rgb;
        sphereRoughness = std::clamp(roughness, 0.f, 1.f);
    }
    void SetProfilingOptions(bool detailed, bool enabled)
    {
        detailedProfiling = detailed;
        profilingEnabled = enabled;
    }
    void SetCalibration(bool board, float gain)
    {
        calibrationBoard = board;
        emissiveGain = gain;
    }
    void SetEmissiveFront(bool front) { emissiveFront = front; }
    void SetSmokeAnimation(float frame, const std::string &path, bool play)
    {
        initialSmokePlayback.frame = frame;
        smokeSequencePath = path;
        initialSmokePlayback.playing = play;
    }
    void SetGameplayGrenade(bool value, int storage, bool skip)
    {
        gameplayGrenade = value;
        smokeFlowTime = time;
        grenadeStorage = storage;
        grenadeSkip = skip;
    }
    void SetBakedSmoke(bool enabled, bool mask, bool door, bool ao)
    {
        bakedSmoke = enabled;
        smokeAo = ao;
        smokeMask = mask;
        smokeDoorOpen = door;
    }
    void CreateBakedSmokeResources()
    {
        auto device = GetDevice();
        smokeFrames.clear();
        visibilityFrames.clear();
        directionalColumns = {};
        smokeVisibility = nullptr;
        visibilitySize = 0;
        maxAmbientColumn = 0.f;
        smokeFrameHulls.clear();
        smokeDistanceTable = false;
        uploadedSmokeFrame = -1;
        std::vector<uint32_t> data(8, 0);
        if (!gameplayGrenade && bakedSmoke && (stressPreset == 24 || stressPreset == 25))
        {
            auto directory = smokeSequencePath.empty() ? app::GetDirectoryWithExecutable() / "textures/smoke-sequence"
                                                       : smokeSequencePath;
            std::ifstream manifest(directory / "sequence.txt");
            unsigned count = 0;
            if (!(manifest >> count >> smokeFps) || count == 0 || count > 1024 || !std::isfinite(smokeFps) ||
                smokeFps <= 0)
                throw std::runtime_error("Invalid smoke sequence manifest");
            directionalColumns.Load(directory / "columns.r8", count);
            auto visibilityPath = directory / "ambient-visibility.bin";
            if (std::filesystem::exists(visibilityPath))
            {
                std::ifstream in(visibilityPath, std::ios::binary | std::ios::ate);
                const auto length = in.tellg();
                in.seekg(0);
                uint32_t header[4]{};
                if (!in.read(reinterpret_cast<char *>(header), sizeof(header)) ||
                    std::memcmp(header, "VAO2", 4) || !header[1] || header[1] > 64 ||
                    header[2] != count)
                    throw std::runtime_error("Invalid smoke ambient visibility header: " + visibilityPath.string());
                std::memcpy(&maxAmbientColumn, header + 3, sizeof(float));
                if (!std::isfinite(maxAmbientColumn) || maxAmbientColumn < 0.f)
                    throw std::runtime_error("Invalid smoke ambient optical depth scale");
                visibilitySize = header[1];
                const size_t bytes = size_t(count) * visibilitySize * visibilitySize * visibilitySize;
                if (length != std::streamoff(sizeof(header) + bytes))
                    throw std::runtime_error("Invalid smoke ambient visibility size: " + visibilityPath.string());
                visibilityFrames.resize(bytes);
                if (!in.read(reinterpret_cast<char *>(visibilityFrames.data()), bytes))
                    throw std::runtime_error("Incomplete smoke ambient visibility: " + visibilityPath.string());
                smokeVisibility = device->createTexture(nvrhi::TextureDesc()
                    .setDimension(nvrhi::TextureDimension::Texture3D).setWidth(visibilitySize)
                    .setHeight(visibilitySize).setDepth(visibilitySize).setFormat(nvrhi::Format::R8_UNORM)
                    .setDebugName("Baked smoke ambient visibility").setKeepInitialState(true)
                    .setInitialState(nvrhi::ResourceStates::ShaderResource));
            }
            for (unsigned frame = 1; frame <= count; ++frame)
            {
                auto path = directory / (std::to_string(frame) + ".bin");
                std::ifstream file(path, std::ios::binary | std::ios::ate);
                if (!file)
                    throw std::runtime_error("Cannot load baked smoke: " + path.string());
                auto bytes = file.tellg();
                if (bytes < 32 || bytes % 4)
                    throw std::runtime_error("Invalid smoke brick file");
                data.resize(size_t(bytes) / 4);
                file.seekg(0);
                if (!file.read(reinterpret_cast<char *>(data.data()), bytes))
                    throw std::runtime_error("Incomplete smoke brick file");
                uint64_t cells = 1;
                for (unsigned k = 1; k <= 3; ++k)
                {
                    if (!data[k] || data[k] > 2048)
                        throw std::runtime_error("Invalid smoke dimensions");
                    cells *= (data[k] + 3) / 4;
                }
                const uint64_t tableEnd = 8 + (cells + 1) / 2;
                const bool hasDistances = data[5] == tableEnd + (cells + 3) / 4;
                if ((data[0] != 1 && data[0] != 3) || data[4] != 8 || (!hasDistances && data[5] != tableEnd) ||
                    data[5] > data.size())
                    throw std::runtime_error("Invalid smoke table");
                avboit::VdbRayHull hull;
                auto densityLo = hull.axisLo, densityHi = hull.axisHi;
                std::vector<uint32_t> activeIds;
                for (uint64_t j = 0; j < cells; ++j)
                {
                    uint32_t index = (data[8 + j / 2] >> ((j & 1) * 16)) & 65535;
                    if (uint64_t(data[5]) + uint64_t(index) * (data[0] == 3 ? 64 : 17) > data.size())
                        throw std::runtime_error("Invalid smoke brick index");
                    if (index)
                    {
                        if (vdbMode == VdbMode::VertexLow && data[0] == 1)
                            activeIds.push_back(uint32_t(j));
                        hull.IncludeBrick(j, data.data() + 1);
                        const bool fp16 = data[0] == 3;
                        hull.IncludeDensity(j, data.data() + 1, data.data() + data[5] + (index - 1) * (fp16 ? 64 : 17),
                                            fp16, densityLo, densityHi);
                    }
                }
                hull.axisLo = densityLo;
                hull.axisHi = densityHi;
                if (!smokeFrames.empty() && !std::equal(data.begin(), data.begin() + 4, smokeFrames.front().begin()))
                    throw std::runtime_error("Smoke sequence frames must share format and fixed dimensions");
                if (!smokeFrames.empty() && hasDistances != smokeDistanceTable)
                    throw std::runtime_error("Smoke sequence frames must share distance-table layout");
                smokeDistanceTable = hasDistances;
                if (data[0] == 1)
                {
                    // Only the CLI vertex path needs a per-frame list. Other Q4 frames end with a zero count.
                    data.insert(data.end(), activeIds.begin(), activeIds.end());
                    data.push_back(uint32_t(activeIds.size()));
                }
                smokeFrames.push_back(data);
                smokeFrameHulls.push_back(hull);
            }
            initialSmokePlayback.frame = std::clamp(initialSmokePlayback.frame, 0.f, float(smokeFrames.size() - 1));
        }
        size_t maxWords = 8;
        for (const auto &frame : smokeFrames)
            maxWords = std::max(maxWords, frame.size());
        unsigned size = gameplayGrenade ? 80 : 32;
        std::vector<uint8_t> mask(size * size * size, 255);
        // CPU stand-in for gameplay coverage: a dividing wall with a doorway.
        // UVs match this single smoke actor; production supplies its own coverage transform.
        if (smokeMask && !gameplayGrenade)
            for (unsigned z = 0; z < size; ++z)
                for (unsigned y = 0; y < size; ++y)
                    for (unsigned x = 0; x < size; ++x)
                    {
                        bool wall = x >= 14 && x <= 17;
                        bool doorway = y < 22 && z >= 11 && z <= 20;
                        if ((wall && !(smokeDoorOpen && doorway)) || (!smokeDoorOpen && x > 17))
                            mask[x + size * (y + size * z)] = 0;
                    }
        if (gameplayGrenade)
        {
            // No invisible test wall in the visual demo; production provides scene collision coverage.
            auto next = avboit::MakeGrenadeCoverage(true, grenadeRadius, grenadeAuthority.revision + 1, 80, false);
            next.cellMm = 100;
            next.originMm = {-4000, useSponza ? -2000 : -4000, 7000};
            auto packet =
                next.Encode(grenadeAuthority.revision && next.SameGrid(grenadeAuthority) ? &grenadeAuthority : nullptr);
            if (!grenadeReplica.Apply(packet))
                throw std::runtime_error("Smoke replica rejected authority update");
            grenadePacketBytes = packet.size();
            grenadeAuthority = std::move(next);
            mask = grenadeReplica.Expand();
            avboit::FeatherSmokeCoverage(mask, size, 2);
            avboit::SmokeGpuBricks gpu(mask, size, unsigned(grenadeStorage), grenadeSkip, grenadeRadius);
            data = std::move(gpu.words);
            mask = std::move(gpu.texture);
            size = gpu.textureSize;
            printf("Gameplay GPU mode %d skip %d: %u mixed, %zu buffer B, %zu texture B\n", grenadeStorage, grenadeSkip,
                   gpu.mixed, data.size() * 4, mask.size());
            printf("Gameplay smoke revision %u: %zu bricks, %zu packet bytes\n", grenadeReplica.revision,
                   grenadeReplica.bricks.size(), grenadePacketBytes);
        }
        smokeSampling = nullptr;
        if (!smokeFrames.empty())
            smokeSampling = device->createBuffer(nvrhi::BufferDesc()
                                                   .setByteSize(256)
                                                   .setIsConstantBuffer(true)
                                                   .setDebugName("VDB sampling constants")
                                                   .setInitialState(nvrhi::ResourceStates::ConstantBuffer)
                                                   .setKeepInitialState(true));
        maxWords = std::max(maxWords, data.size());
        smokeBricks = Buffer(unsigned(maxWords * 4), nvrhi::Format::R32_UINT, false, "Smoke hierarchy");
        gameplaySmokeMask = device->createTexture(nvrhi::TextureDesc()
                                                      .setWidth(size)
                                                      .setHeight(size)
                                                      .setDepth(size)
                                                      .setDimension(nvrhi::TextureDimension::Texture3D)
                                                      .setFormat(nvrhi::Format::R8_UNORM)
                                                      .setInitialState(nvrhi::ResourceStates::ShaderResource)
                                                      .setKeepInitialState(true)
                                                      .setDebugName("Gameplay smoke coverage"));
        commands->open();
        commands->writeBuffer(smokeBricks, data.data(), data.size() * 4);
        commands->writeTexture(gameplaySmokeMask, 0, 0, mask.data(), size, size * size);
        commands->close();
        device->executeCommandList(commands);
        device->waitForIdle();
    }
    void SetVolumeMarch(bool explicitStep, float step, float threshold, float scale, int budget, bool earlyOut)
    {
        useDefaultVolumeStep = !explicitStep;
        volumeStepSize = step;
        volumeEarlyOut = earlyOut;
        volumeLowT = threshold;
        volumeStepScale = scale;
        volumeMaxSteps = budget;
    }
    void SetVolumeResolution(bool half, bool temporalDithering)
    {
        lowResolutionVolumes = half;
        temporalVolumeDithering = temporalDithering;
    }
    void SetSceneLighting(float sun, float spot, bool shadows)
    {
        sceneLighting.sunIntensity = sun;
        sceneLighting.spotIntensity = spot;
        sceneLighting.volumeShadows = shadows;
    }
    void SetDonutScene(bool enabled) { useDonutScene = enabled; }
    void SetCompactOptions(bool half, bool full, bool all)
    {
        halfComposition = half;
        fullVfx = full;
        allInterface = all;
    }
    void SetZeroOptions(bool depth, bool mirror)
    {
        zeroDepth = depth;
        mirrorBlur = mirror;
    }
    void SetBackgroundOptions(bool bound, bool protect, float threshold, bool shortcut)
    {
        qBound = bound;
        protectBackground = protect;
        backgroundThreshold = threshold;
        zeroTShortcut = shortcut;
    }
    void SetDepthBudget(unsigned budget, bool fixed = false)
    {
        depthBudget = budget;
        fixedDepth = fixed;
    }
    void SetRenderSize(unsigned width, unsigned height)
    {
        Width = avboit::AlignRenderDimension(width);
        Height = avboit::AlignRenderDimension(height);
    }
    void SetTileResolve(bool enabled) { tileResolve = enabled; }
    void SetFpsLimit(unsigned value) { fpsLimit = int(value); }
    void SetOccupancyOverlay(unsigned mode, unsigned slice)
    {
        occupancyOverlay = int(mode);
        occupancySlice = int(slice);
    }
    void SetFollowWindow(bool enabled)
    {
        followWindow = enabled;
        SyncWindowSize();
    }
    void SyncWindowSize()
    {
        if (!followWindow || !windowWidth || !windowHeight)
            return;
        // Bound allocation size, then align the internal extent to four pixels.
        const double scale = std::min(1., 2048. / std::max(windowWidth, windowHeight));
        const unsigned width = avboit::AlignRenderDimension(std::max(32u, unsigned(std::round(windowWidth * scale))));
        const unsigned height = avboit::AlignRenderDimension(std::max(32u, unsigned(std::round(windowHeight * scale))));
        if (width == Width && height == Height)
            return;
        Width = width;
        Height = height;
        rebuildRequested = true;
        preserveMaterialsOnRebuild = true;
    }
    struct QualityPreset
    {
        const char *name;
        unsigned zSlices, frostMips;
        bool cubicFrost;
        VdbMode mode;
        avboit::VdbBudget sampling;
        bool directionalShadow;
    };
    static constexpr QualityPreset qualityPresets[] = {
        {"Low",     64, 3, false, VdbMode::Slab,     avboit::VdbBudget::Low,      true},
        {"Medium", 128, 3, true,  VdbMode::Smooth,   avboit::VdbBudget::Standard, false},
        {"High",   128, 5, true,  VdbMode::Detailed, avboit::VdbBudget::Standard, false},
    };

    float PresetRayStep(const QualityPreset &preset) const
    {
        return SmokeShaderMode() == 4 ? avboit::SamplingFor(preset.sampling).stepMeters : .5f;
    }

    bool MatchesQualityPreset(const QualityPreset &p) const
    {
        return depthBudget == p.zSlices && frostMipCount == p.frostMips && cubic == p.cubicFrost &&
               lowResolutionVolumes && vdbMode == p.mode && vdbBudget == p.sampling &&
               (p.mode != VdbMode::Smooth || !cubicBrickLighting) && requestColumns == p.directionalShadow &&
               sceneLighting.volumeShadows && std::abs(volumeStepSize - PresetRayStep(p)) < .0001f &&
               (p.mode != VdbMode::Detailed || std::abs(detailedCheapMaxT - avboit::SamplingFor(p.sampling).detailedMaxT) < .0001f) &&
               (p.mode != VdbMode::Slab || std::abs(slabMinOcclusion - (1.f - avboit::SamplingFor(p.sampling).smoothMaxT)) < .0001f);
    }

    void ApplyQualityPreset(const QualityPreset &p)
    {
        depthBudget = p.zSlices;
        frostMipCount = p.frostMips;
        cubic = p.cubicFrost;
        lowResolutionVolumes = true;
        vdbMode = p.mode;
        vdbBudget = p.sampling;
        cubicBrickLighting = false;
        requestColumns = p.directionalShadow;
        sceneLighting.volumeShadows = true;
        useDefaultVolumeStep = true;
        volumeStepSize = PresetRayStep(p);
        detailedCheapMaxT = avboit::SamplingFor(p.sampling).detailedMaxT;
        slabMinOcclusion = 1.f - avboit::SamplingFor(p.sampling).smoothMaxT;
        rebuildRequested = preserveMaterialsOnRebuild = true;
        if (temporalAA) temporalAA->Invalidate();
    }

    void SetVdbMode(const avboit::ViewerOptions &options)
    {
        vdbBudget = options.vdbBudget;
        detailedCheapMaxT = avboit::SamplingFor(vdbBudget).detailedMaxT;
        vdbMode = options.vdbMode;
        // Actor-march diagnostics use their own shader variants.
        if (options.vdbProxyStencil || options.vdbRayHull || options.stochasticSmokeFilter || options.eightVolumeT)
            vdbMode = VdbMode::Actor;
        slabMinOcclusion = options.slabMinOcclusion;
        cubicBrickLighting = options.cubicBrickLighting;
    }
    void SetVolumeViews(bool proxyStencil, bool rayHull, bool compute, bool nearRayLod, bool quarterReference, bool sharedLighting, bool heatmap, bool skipped)
    {
        vdbProxyStencil = proxyStencil;
        vdbRayHull = rayHull;
        vdbCompute = compute;
        vdbNearRayLod = nearRayLod;
        vdbQuarterReference = quarterReference;
        vdbSharedLighting = sharedLighting;
        marchHeatmap = heatmap || skipped;
        showSkippedSteps = skipped;
    }
    void SetAccumulationAudit(unsigned mode) { accumulationAudit = mode; }
    void SetQuadVolumeT(bool enabled, bool eightAnchors)
    {
        quadVolumeT = enabled;
        eightVolumeT = eightAnchors;
    }
    void SetStochasticSmokeFilter(bool enabled) { stochasticSmokeFilter = enabled; }
    void SetVolumeLutSkip(bool enabled, bool stats, bool reference)
    {
        volumeLutSkip = enabled;
        volumeMarchStats = stats;
        volumeReferenceSampling = reference;
    }
    void SetInitialShellOffset(float value) { initialShellOffset = value; }
    void SetFlattenShell(bool value) { flattenShell = value; }
    void SetMagazineOrdering(unsigned mode, float strength, float range)
    {
        magazineOrdering = std::min(mode, 2u);
        groupWeightStrength = std::clamp(strength, 0.f, 8.f);
        groupDepthRange = std::clamp(range, .05f, 10.f);
    }
    void SetMagazineNeighbours(bool enabled) { magazineNeighbours = enabled; }
    void ApplyMagazineOrdering()
    {
        if (stressPreset != 34 || actors.size() < 6)
            return;
        for (unsigned index = 0; index < 6; ++index)
        {
            auto &m = materials.entries[actors[index].material];
            m.flatAnchorActor = magazineOrdering > 0 ? int(index & ~1u) : -1;
            m.flatLayer = 0;
            m.cameraOffsetBins = 0;
            m.flatWeightStrength = magazineOrdering == 2 ? groupWeightStrength : 0.f;
            m.flatDepthRange = groupDepthRange;
        }
    }
    void SetVolumeScattering(int octaves) { volumeScattering.octaves = octaves; }
    void FireSmokeShot(bool aimAtSmoke = false)
    {
        if (!gameplayGrenade)
            return;
        auto start = navigation.Eye(), direction = navigation.Forward();
        F3 end;
        for (unsigned c = 0; c < 3; ++c)
            end[c] = start[c] + direction[c] * 30.f;
        if (aimAtSmoke)
        {
            auto volume =
                std::find_if(localVolumes.begin(), localVolumes.end(), [](const auto &v) { return v.textured; });
            if (volume == localVolumes.end())
                return;
            // Deterministic spread across the cloud; the first bullet crosses its centre.
            float angle = float(smokeShotSequence) * 2.39996323f;
            float spread = smokeShotSequence % 15 == 0 ? 0.f : 1.5f;
            auto right = navigation.Right(), up = navigation.Up();
            F3 target = volume->center;
            for (unsigned c = 0; c < 3; ++c)
                target[c] += spread * (std::cos(angle) * right[c] + std::sin(angle) * up[c]);
            // Extend through the cloud. This demo has no bullet collision query.
            for (unsigned c = 0; c < 3; ++c)
                end[c] = start[c] + 2.f * (target[c] - start[c]);
        }
        smokeTrails.Add(start, end, smokeShotRadius, smokeShotLifetime);
        ++smokeShotSequence;
    }
    void SetSmokeTrailComparison(bool reference, bool rebuild)
    {
        smokeTrailReference = reference;
        smokeTrailRebuild = rebuild;
    }
    void SetSmokeShotPreview(unsigned count, float radius = -1.f)
    {
        if (radius > 0.f)
            smokeShotRadius = radius;
        smokeTrails.Clear();
        smokeShotSequence = 0;
        for (unsigned i = 0; i < std::min(count, avboit::SmokeTrails::Capacity); ++i)
            FireSmokeShot(true);
    }
    void SetInitialVolumeExtinction(float value) { initialVolumeExtinction = value; }
    void SetDirectionalLighting(bool direct, bool gi, float intensity)
    {
        requestColumns = direct;
        directionalGi = gi;
        sceneLighting.volumeGiIntensity = intensity;
    }
    void SetVdbStack(int layers) { vdbStack = layers; }
    void SetTaa(bool enabled) { taaEnabled = enabled; }
    void SetHardwareDepth(bool enabled) { hardwareDepth = enabled; }
    void SetExtinctionOptions(bool dense, bool poison, bool slope)
    {
        denseExtinction = dense;
        poisonExtinction = poison;
        slopeSplat = slope;
    }
    void Configure(bool useCubic, bool useFrost, bool sponza, bool vfxEnabled, bool behind, bool fullBlurReference,
                   unsigned preset, float sigmaLimit)
    {
        maxFrostSigma = std::clamp(sigmaLimit, 0.f, 24.f);
        fullBlur = fullBlurReference;
        vfx = vfxEnabled;
        vfxBehind = behind;
        cubic = useCubic;
        frost = useFrost;
        useSponza = sponza;
        pendingSceneMode = sponza ? (useDonutScene ? 1 : 2) : 0;
        ApplyCameraPreset(preset);
    }
    unsigned CurrentDemoCase() const
    {
        if (bakedSmoke && stressPreset == 24 && smokeSequencePath.filename().string().rfind("sequence", 0) == 0 &&
            smokeSequencePath.parent_path().filename() == "jangafx-smoke")
            return JangaFxDemo;
        if (gameplayGrenade && (stressPreset == 24 || stressPreset == 25))
            return GrenadeDemo;
        if (stressPreset == 0 && glassSphere)
            return avboit::StressPresetCount + (sphereRoughness > 0 ? 1u : 0u);
        if (stressPreset == 10 && vfx && vfxMode == 2)
            return avboit::StressPresetCount + 2;
        return stressPreset;
    }
    const char *DemoCaseName(unsigned index) const
    {
        switch (index)
        {
        case JangaFxDemo:
            return "JangaFX / animated VDB smoke";
        case GrenadeDemo:
            return "Gameplay smoke grenade";
        case 0:
            return "Glass and smoke";
        case 1:
            return "Colored glass layers";
        case 18:
            return "Frosted glass / surface detail";
        case 22:
            return "Volume and frosted glass";
        case 24:
            return "VDB smoke";
        case 32:
            return "Nested shells / OIT ordering";
        default:
            break;
        }
        if (index < avboit::StressPresetCount)
            return avboit::StressPresetName(index);
        static const char *names[] = {"Solid RGB glass sphere (inversion)", "Frosted RGB glass sphere",
                                      "Shock wave + frost / refraction"};
        return names[index - avboit::StressPresetCount];
    }
    std::filesystem::path JangaFxSequence() const
    {
        const auto executableDir = app::GetDirectoryWithExecutable();
        const auto bundled = executableDir / "textures/jangafx-smoke/sequence128-4bit";
        if (std::filesystem::exists(bundled / "sequence.txt"))
            return bundled;
        const auto root = executableDir.parent_path() / "build/jangafx-smoke";
        const auto quantized = root / "sequence128-4bit";
        if (std::filesystem::exists(quantized / "sequence.txt") || !std::filesystem::exists(root / "sequence128/sequence.txt"))
            return quantized;
        return root / "sequence128";
    }
    void SelectDemoCase(unsigned index)
    {
        demoAssetError.clear();
        if (index == JangaFxDemo && !std::filesystem::exists(JangaFxSequence() / "sequence.txt"))
        {
            demoAssetError = "JangaFX asset not installed: " + JangaFxSequence().string();
            return;
        }
        smokeTrails.Clear();
        autoSmokeShots = false;
        smokeShotSequence = 0;
        useDefaultVolumeStep = true;
        gameplayGrenade = index == GrenadeDemo;
        smokeFlowTime = 0.f;
        stressPreset = gameplayGrenade || index == JangaFxDemo ? 24 : (index < avboit::StressPresetCount ? index : 0);
        // Scene content must not leak from the previous demo.
        bakedSmoke = index == 24 || index == JangaFxDemo;
        smokeSequencePath = index == JangaFxDemo ? JangaFxSequence() : std::filesystem::path{};
        initialSmokePlayback = {};
        initialSmokePlayback.frame = index == JangaFxDemo ? 40.f : 0.f;
        initialSmokePlayback.loop = true;
        if (index == JangaFxDemo)
        {
            smokeMask = false;
            sceneGlassPanes = false;
        }
        initialVolumeExtinction = gameplayGrenade || index == JangaFxDemo ? 6.f : -1.f;
        const unsigned sphereCase = avboit::StressPresetCount, shockCase = sphereCase + 2;
        glassSphere = index == sphereCase || index == sphereCase + 1;
        rgbGlass = glassSphere;
        if (index == 0)
            sceneGlassPanes = true;
        if (glassSphere)
            sceneGlassPanes = false; // Sphere presets remain isolated; UI toggles are independent.
        sphereRoughness = index == sphereCase + 1 ? .55f : 0.f;
        calibrationBoard = glassSphere;
        emissiveBalls = index != 17 && index != 34 && index != JangaFxDemo && !gameplayGrenade;
        emissiveFront = false;
        showSmoke = true;
        vfx = index == shockCase;
        vfxMode = index == shockCase ? 2 : 0;
        vfxLayers = 3;
        vfxBehind = false;
        if (index == shockCase)
            stressPreset = 10;
        time = 0;
        animate = index == shockCase;
        ApplyCameraPreset(index == 17 ? 8 : 0);
        rebuildRequested = true;
        preserveMaterialsOnRebuild = false;
    }
    void DrawUi()
    {
        ImGui::SetNextWindowPos(ImVec2(12, 12), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(410, std::max(300.f, ImGui::GetIO().DisplaySize.y - 36.f)),
                                 ImGuiCond_FirstUseEver);
        if (!ImGui::Begin("AVBOIT"))
        {
            ImGui::End();
            DrawActorGizmo();
            return;
        }
        if (uiScrollRequest != 0)
        {
            ImGui::SetScrollY(ImGui::GetScrollY() + uiScrollRequest);
            uiScrollRequest = 0;
        }
        ImGui::PushItemWidth(150);
        ImGui::TextUnformatted("WASD / QE move; RMB look; Home reset");
        auto itemCenter = []()
        {
            auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            return ImVec2((a.x + b.x) * .5f, (a.y + b.y) * .5f);
        };
        const char *backgrounds[] = {"Calibration", "Sponza"};
        ImGui::TextUnformatted("Background");
        ImGui::SetNextItemWidth(-1);
        bool backgroundOpen = ImGui::BeginCombo("##Background", backgrounds[std::min(pendingSceneMode, 1)]);
        uiBackground = itemCenter();
        if (backgroundOpen)
        {
            for (int choice = 0; choice < 2; ++choice)
            {
                if (ImGui::Selectable(backgrounds[choice], pendingSceneMode == choice))
                {
                    pendingSceneMode = choice;
                    sceneSourceRequested = true;
                }
                uiBackgroundChoices[choice] = itemCenter();
            }
            ImGui::EndCombo();
        }
        const unsigned demo = CurrentDemoCase();
        if (!demoAssetError.empty())
            ImGui::TextWrapped("%s", demoAssetError.c_str());
        ImGui::TextUnformatted("Scene preset");
        ImGui::SetNextItemWidth(-1);
        bool demoOpen = ImGui::BeginCombo("##TestCase", DemoCaseName(demo), ImGuiComboFlags_HeightLargest);
        uiDemoCase = itemCenter();
        if (demoOpen)
        {
            for (unsigned choice : DemoChoices)
            {
                if (ImGui::Selectable(DemoCaseName(choice), demo == choice))
                    SelectDemoCase(choice);
                uiDemoChoices[choice] = itemCenter();
            }
            ImGui::EndCombo();
        }
        if (ImGui::Button("Reset view"))
            ApplyCameraPreset(0);
        ImGui::SameLine();
        ImGui::Checkbox("Animate", &animate);
        if (stressPreset == 27 || stressPreset == 28)
            ImGui::TextWrapped(
                "Front glass edges over rear glass: diagonal / curved cutout / thin strips. Enable Animate for a slow "
                "XY coverage sweep. Frost and distortion start disabled to isolate LUT aliasing.");
        if (stressPreset == 33)
            ImGui::TextWrapped(
                "Three depth layers: broad dark front glass, small middle silhouettes, bright rear glass. Inspect the "
                "dark outline just outside the middle layer. Toggle T-LUT XY min-filter under Quality / OIT sampling.");
        if (stressPreset == 34)
        {
            ImGui::TextWrapped(
                "Corrugated magazine shells at 15 / 45 / 75 degrees, with separate inner models and back-face culling. "
                "Each inner/shell pair can share one OIT bin. Geometry remains unchanged; no frost or refraction.");
            int mode = int(magazineOrdering);
            bool changed = ImGui::Combo("Magazine OIT", &mode,
                                        "Geometric AVBOIT\0Flat group / uniform\0Flat group / depth weighted\0");
            magazineOrdering = unsigned(mode);
            ImGui::BeginDisabled(magazineOrdering != 2);
            changed |= ImGui::SliderFloat("Group depth weight", &groupWeightStrength, 0.f, 8.f, "%.2f stops",
                                          ImGuiSliderFlags_AlwaysClamp);
            changed |= ImGui::SliderFloat("Group depth span", &groupDepthRange, .05f, 10.f, "%.2f m",
                                          ImGuiSliderFlags_AlwaysClamp);
            ImGui::EndDisabled();
            if (changed)
                ApplyMagazineOrdering();
            if (ImGui::Checkbox("External RGB panes", &magazineNeighbours))
                rebuildRequested = true;
            ImGui::TextWrapped("Depth weight uses real depth relative to the group anchor; shared foreground T "
                               "comes from the LUT before that bin. External intersections remain approximate.");
        }
        if (stressPreset == 32)
        {
            if (ImGui::Checkbox("Flatten nested cube OIT ordering", &flattenShell))
                for (unsigned index = 0; index < 6; ++index)
                {
                    auto &m = materials.entries[actors[index].material];
                    m.flatAnchorActor = flattenShell ? int(index & ~1u) : -1;
                    m.flatLayer = index & 1u;
                }
            ImGui::TextWrapped("0 / 30 / 60 degree cubes, 1 cm shell gap. Off: outer +1 bin camera offset. On: shared "
                               "anchor, adjacent integer bins. Geometry is unchanged.");
        }
        if (stressPreset == 26)
            ImGui::TextWrapped(
                "Left to right: coincident / 1 cm / 5 cm shell gap. Cyan noise shell over orange inner "
                "mesh. Select a Noise shell actor and edit OIT offset (bins). Geometry stays unchanged.");

        ImGui::Separator();
        if (ImGui::BeginTabBar("Viewer tabs"))
        {
            bool tab0 = ImGui::BeginTabItem("Actors");
            uiTabs[0] = itemCenter();
            if (tab0)
            {
                DrawActorEditor();
                bool sharedMaterialsOpen = ImGui::TreeNode("Shared material defaults");
                uiSharedMaterials = itemCenter();
                if (sharedMaterialsOpen)
                {
                    ImGui::TextWrapped(
                        "These settings apply to all actors that inherit scene optics and to all frost detail.");

                    ImGui::SliderFloat("Planar IOR", &planarIor, 1, 2.5f, "%.2f");
                    ImGui::SliderFloat("Sphere IOR", &sphereIor, 1, 2.5f, "%.2f");
                    ImGui::SliderFloat("Self-refraction gain", &refractionStrength, 0, 4, "%.2f");

                    ImGui::SliderFloat("Post-blur offset (1440p px)", &frostDetailRadius, 0.f, 64.f, "%.1f");
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Fine distortion after frost filtering. Larger offsets remain "
                                          "in the background refraction.");

                    ImGui::SetNextItemWidth(135);
                    ImGui::SliderFloat("Frost normal tiling", &frostNormalTiling, .25f, 64.f, "%.2f",
                                       ImGuiSliderFlags_Logarithmic);
                    uiFrostTiling = ImGui::GetItemRectMin();
                    uiFrostTiling.x += 100;
                    uiFrostTiling.y = (uiFrostTiling.y + ImGui::GetItemRectMax().y) * .5f;
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip(
                            "Normal-map repeats across a pane. Larger values make finer detail. Changes live.");
                    ImGui::TreePop();
                }
                ImGui::EndTabItem();
            }
            bool tab1 = ImGui::BeginTabItem("Scene");
            uiTabs[1] = itemCenter();
            if (tab1)
            {
                if (gameplayGrenade && ImGui::CollapsingHeader("Smoke grenade", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    bool changed = false;
                    if (gameplayGrenade)
                    {
                        ImGui::Checkbox("Flow animation", &smokeFlowPlaying);
                        ImGui::SliderFloat("Flow speed", &smokeFlowSpeed, 0.f, 3.f, "%.2fx");
                        if (ImGui::Button("Reset flow"))
                        {
                            smokeFlowTime = 0.f;
                            if (temporalAA)
                                temporalAA->Invalidate();
                        }
                        float radiusMetres = grenadeRadius * .1f;
                        if (ImGui::SliderFloat("Spread radius", &radiusMetres, .4f, 4.f, "%.1f m"))
                        {
                            grenadeRadius = radiusMetres * 10.f;
                            changed = true;
                        }
                        ImGui::TextWrapped("Unobstructed gameplay coverage. Scene collision is not simulated.");
                        ImGui::Separator();
                        ImGui::TextUnformatted("Bullet smoke interaction");
                        ImGui::Checkbox("Auto fire through smoke", &autoSmokeShots);
                        ImGui::SliderFloat("Shots per second", &smokeShotsPerSecond, 1.f, 15.f, "%.1f");
                        ImGui::SliderFloat("Capsule radius (m)", &smokeShotRadius, .05f, 1.f, "%.2f");
                        ImGui::SliderFloat("Recovery time (s)", &smokeShotLifetime, .2f, 5.f, "%.1f");
                        if (ImGui::Button("Shoot through centre"))
                            FireSmokeShot(false);
                        ImGui::SameLine();
                        if (ImGui::Button("15 shot burst"))
                            SetSmokeShotPreview(15);
                        if (ImGui::Button("Clear bullet trails"))
                            smokeTrails.Clear();
                        ImGui::Text("Active capsules: %u / 15. F: shoot along camera forward.", smokeTrails.Count());
                        ImGui::TextWrapped("World-space visual clearing; demo bullets are not collision-clipped.");
                    }
                    if (changed)
                        rebuildRequested = preserveMaterialsOnRebuild = true;
                    ImGui::TextWrapped("Select the volume in Actors to edit extinction and scattering color.");
                }
                if (ImGui::CollapsingHeader("Scene objects", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    bool changed = false;
                    if (animate || HasVfxDraws())
                        ImGui::SliderFloat("Animation time", &time, 0, 8, "%.2f s");
                    ImGui::BeginDisabled(stressPreset != 0);
                    changed |= ImGui::Checkbox("Scene glass panes", &sceneGlassPanes);
                    uiGlassPanes = itemCenter();
                    ImGui::EndDisabled();
                    ImGui::BeginDisabled(stressPreset != 0);
                    changed |= ImGui::Checkbox("Glass sphere", &glassSphere);
                    ImGui::EndDisabled();
                    changed |= ImGui::Checkbox("Inversion calibration board", &calibrationBoard);
                    changed |= ImGui::Checkbox("Emissive balls", &emissiveBalls);
                    ImGui::SameLine();
                    ImGui::BeginDisabled(stressPreset != 0);
                    changed |= ImGui::Checkbox("Front smoke", &showSmoke);
                    uiSmoke = itemCenter();
                    ImGui::EndDisabled();
                    if (ImGui::Checkbox("Emissive balls in front", &emissiveFront))
                    {
                        emissiveBalls = true;
                        changed = true;
                    }
                    changed |= ImGui::Checkbox("Place VFX behind glass", &vfxBehind);
                    if (changed)
                    {
                        rebuildRequested = true;
                        preserveMaterialsOnRebuild = false;
                    }
                }
                if (!localVolumes.empty() && ImGui::CollapsingHeader("Volume lighting", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    bool changed = ImGui::SliderInt("Additional scattering octaves", &volumeScattering.octaves, 0, 3);
                    changed |=
                        ImGui::SliderFloat("Octave contribution", &volumeScattering.contribution, 0.f, .9f, "%.2f");
                    changed |=
                        ImGui::SliderFloat("Octave extinction scale", &volumeScattering.attenuation, .1f, 1.f, "%.2f");
                    ImGui::TextWrapped(
                        "0 octaves: single scattering. Lower extinction scale lets indirect light penetrate deeper.");
                    if (changed && temporalAA)
                        temporalAA->Invalidate();
                }
                if (donutScene)
                    ImGui::Checkbox("Volumetric moment shadows", &sceneLighting.volumeShadows);
                    if (ImGui::SliderFloat("Volume GI intensity", &sceneLighting.volumeGiIntensity, 0.f, .5f, "%.3f") && temporalAA)
                        temporalAA->Invalidate();
                    if (ImGui::SliderAngle("Volume GI probe tilt", &sceneLighting.volumeGiTilt, -180.f, 180.f) && temporalAA)
                        temporalAA->Invalidate();
                ImGui::TextWrapped("Select lights, emissive meshes and VFX in Actors to edit their properties. Scene "
                                   "fixture toggles rebuild the preset.");
                if (ImGui::CollapsingHeader("Camera presets"))
                {
                    int pose = int(cameraPreset);
                    if (ImGui::Combo("Camera preset", &pose,
                                     "Default\0Right\0Left oblique\0Close oblique\0Far\0Reverse\0Sky\0"
                                     "Crossing +30 deg\0Crossing +40 deg\0Crossing -30 deg\0"))
                        ApplyCameraPreset(unsigned(pose));
                    if (ImGui::Button("Reset camera preset"))
                        ApplyCameraPreset(cameraPreset);
                }
                if (ImGui::CollapsingHeader("Scene asset"))
                {
                    ImGui::InputText("Sponza glTF path", scenePathUi.data(), scenePathUi.size());
                    ImGui::TextUnformatted("Empty path uses the bundled Sponza asset.");
                    if (ImGui::Button("Reload selected background"))
                        sceneSourceRequested = true;
                    ImGui::TextWrapped(
                        "Loading a scene resets fixture material edits; quality switches preserve them.");
                }
                ImGui::EndTabItem();
            }
            bool tab2 = ImGui::BeginTabItem("Quality");
            uiTabs[2] = itemCenter();
            if (tab2)
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("Preset");
                bool custom = true;
                for (unsigned i = 0; i < uiQualityPresets.size(); ++i)
                {
                    const auto &p = qualityPresets[i];
                    const bool active = MatchesQualityPreset(p);
                    custom &= !active;
                    ImGui::SameLine();
                    if (ImGui::RadioButton(p.name, active) && !active) ApplyQualityPreset(p);
                    uiQualityPresets[i] = itemCenter();
                }
                if (custom)
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("Custom");
                }
                if (ImGui::CollapsingHeader("Display", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    if (ImGui::Checkbox("Temporal anti-aliasing (TAA)", &taaEnabled))
                    {
                        rebuildRequested = true;
                        preserveMaterialsOnRebuild = true;
                    }
                    if (ImGui::Checkbox("Follow window size", &followWindow))
                        SyncWindowSize();
                    const unsigned widths[] = {1280, 1920, 2560, 3840};
                    const unsigned heights[] = {720, 1080, 1440, 2160};
                    char current[32];
                    snprintf(current, sizeof(current), "%u x %u", Width, Height);
                    if (ImGui::BeginCombo("Resolution", current))
                    {
                        for (unsigned i = 0; i < 4; ++i)
                        {
                            char label[32];
                            snprintf(label, sizeof(label), "%u x %u", widths[i], heights[i]);
                            if (ImGui::Selectable(label, Width == widths[i] && Height == heights[i]))
                            {
                                followWindow = false;
                                SetRenderSize(widths[i], heights[i]);
                                rebuildRequested = preserveMaterialsOnRebuild = true;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SliderInt("FPS limit", &fpsLimit, 0, 240);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("0 = unlimited; default 120.");
                    if (ImGui::TreeNode("Custom resolution"))
                    {
                        ImGui::InputInt2("Internal width / height", customRenderSize);
                        ImGui::TextDisabled("Internal dimensions round up to multiples of 4.");
                        if (ImGui::Button("Apply custom resolution"))
                        {
                            followWindow = false;
                            SetRenderSize(std::clamp(customRenderSize[0], 256, 4096),
                                          std::clamp(customRenderSize[1], 256, 4096));
                            customRenderSize[0] = int(Width);
                            customRenderSize[1] = int(Height);
                            rebuildRequested = true;
                            preserveMaterialsOnRebuild = true;
                        }
                        ImGui::TreePop();
                    }
                }
                if (ImGui::CollapsingHeader("Frost", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    ImGui::Checkbox("Bicubic frost filtering", &cubic);
                    uiCubic = itemCenter();
                    ImGui::SetNextItemWidth(135);
                    int levels = int(frostMipCount);
                    if (ImGui::SliderInt("Frost mip count", &levels, 3, 5))
                    {
                        frostMipCount = unsigned(levels);
                        rebuildRequested = true;
                        preserveMaterialsOnRebuild = true;
                    }
                    {
                        auto p = ImGui::GetItemRectMin();
                        auto q = ImGui::GetItemRectMax();
                        uiMipLow = ImVec2(p.x + 7, (p.y + q.y) * .5f);
                        uiMipHigh = ImVec2(p.x + 128, (p.y + q.y) * .5f);
                    }
                    ImGui::SetNextItemWidth(135);
                    ImGui::SliderFloat("Maximum frost sigma", &maxFrostSigma, 0.f, 24.f, "%.1f px");
                }
                if (ImGui::CollapsingHeader("Volumes", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    if (gameplayGrenade)
                    {
                        bool changed = ImGui::Combo("GPU coverage storage", &grenadeStorage,
                                                    "Dense R8\0Brick R8 buffer\0Brick R8 atlas\0");
                        changed |= ImGui::Checkbox("Gameplay brick skipping", &grenadeSkip);
                        if (changed)
                            rebuildRequested = preserveMaterialsOnRebuild = true;
                    }
                    if (ImGui::Checkbox("Half-resolution local volumes", &lowResolutionVolumes))
                    {
                        rebuildRequested = true;
                        preserveMaterialsOnRebuild = true;
                    }
                    if (SmokeShaderMode() == 4)
                    {
                        static constexpr const char *modeLabels[] = {
                            "Smooth", "Detailed", "View-plane slab (experimental)",
                            "Vertex Low (CLI)", "Per-step reference (CLI)", "Actor march (CLI)"};
                        ImGui::BeginDisabled(!SupportsVdbPixelBounds(false));
                        const bool modeOpen = ImGui::BeginCombo("Rendering mode", modeLabels[int(vdbMode)]);
                        uiVdbMode = itemCenter();
                        if (modeOpen)
                        {
                            for (auto mode : {VdbMode::Smooth, VdbMode::Detailed, VdbMode::Slab})
                            {
                                if (ImGui::Selectable(modeLabels[int(mode)], mode == vdbMode) && mode != vdbMode)
                                {
                                    vdbMode = mode;
                                    rebuildRequested = preserveMaterialsOnRebuild = true;
                                }
                                uiVdbModeChoices[int(mode)] = itemCenter();
                            }
                            ImGui::EndCombo();
                        }
                        if (ClassifiedBricks())
                        {
                            int budget = int(vdbBudget);
                            if (ImGui::Combo("Sampling budget", &budget, "Standard\0Low\0Minimum\0"))
                            {
                                vdbBudget = avboit::VdbBudget(budget);
                                const auto sampling = avboit::SamplingFor(vdbBudget);
                                volumeStepSize = sampling.stepMeters;
                                detailedCheapMaxT = sampling.detailedMaxT;
                                slabMinOcclusion = 1.f - sampling.smoothMaxT;
                                useDefaultVolumeStep = true;
                                if (temporalAA) temporalAA->Invalidate();
                            }
                        }
                        if (vdbMode == VdbMode::Detailed)
                        {
                            if (ImGui::SliderFloat("Cheap lighting max T", &detailedCheapMaxT, 0.f, 1.f, "%.2f",
                                                   ImGuiSliderFlags_AlwaysClamp) && temporalAA)
                                temporalAA->Invalidate();
                            uiDetailedCheapT = ImVec2(ImGui::GetItemRectMin().x + ImGui::CalcItemWidth() * .75f, itemCenter().y);
                            if (ImGui::IsItemHovered())
                                ImGui::SetTooltip("Bricks with front transmittance at or below this value use one lighting sample. "
                                                  "Raise it to send more bricks to the cheap draw.");
                        }
                        if (vdbMode == VdbMode::Slab)
                            ImGui::SliderFloat("Min occlusion for cheap shading", &slabMinOcclusion, 0.f, 1.f, "%.2f");
                        if (SmoothClassifiedLighting() && ImGui::TreeNode("Advanced lighting"))
                        {
                            if (ImGui::Checkbox("View-space bicubic lighting", &cubicBrickLighting) && temporalAA)
                                temporalAA->Invalidate();
                            ImGui::TreePop();
                        }
                        ImGui::EndDisabled();
                    }
                    if (ImGui::SliderFloat("Ray step", &volumeStepSize, .005f, 2.f, "%.3f m", ImGuiSliderFlags_Logarithmic))
                        useDefaultVolumeStep = false;
                }
                if (ImGui::CollapsingHeader("OIT sampling"))
                {
                    if (ImGui::Checkbox("T-LUT receiver-plane sampling", &lutPlane))
                        SetLutPlane(lutPlane);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Four LUT columns, each queried at the current triangle plane depth. "
                                          "No guide RT. Keeps the existing self-exclusion bias; flattened actors "
                                          "keep their authored bins. Compare with XY min-filter off.");
                    if (lutPlane)
                        ImGui::TextWrapped("Receiver-plane test: IGN and hardware Zero-T depth culling suspended.");
                    ImGui::BeginDisabled(lutPlane);
                    if (ImGui::Checkbox("T-LUT XY IGN jitter", &lutIgn))
                        SetLutIgn(lutIgn, lutJitterStrength);
                    ImGui::BeginDisabled(!lutIgn);
                    if (ImGui::SliderFloat("LUT jitter width", &lutJitterStrength, 0.f, 2.f, "%.2f texels",
                                           ImGuiSliderFlags_AlwaysClamp))
                        SetLutIgn(lutIgn, lutJitterStrength);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("1 = +/- half a LUT texel. Pixel-scale IGN, animated with TAA. Surface "
                                          "accumulation only; Z and splatting unchanged. No noise texture.");
                    ImGui::EndDisabled();
                    ImGui::EndDisabled();
                    if (!lutPlane && lutIgn && lutJitterStrength > 0.f)
                        ImGui::TextWrapped("Hardware Zero-T depth culling suspended: jittered LUT footprint.");
                    if (hasCameraOffsets)
                        ImGui::TextWrapped("Hardware Zero-T depth culling suspended: virtual OIT ordering.");
                    if (ImGui::Checkbox("T-LUT XY min-filter", &lutMinFilter))
                        SetLutMinFilter(lutMinFilter);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("3x3 XY minimum of independently integrated transmittance. Fused with "
                                          "integration; no new RT. Test with ordinary splat and linear sampling.");
                    ImGui::BeginDisabled(!lutMinFilter);
                    if (ImGui::SliderFloat("Min-filter retain", &lutMinRetain, 0.f, 1.f, "%.2f",
                                           ImGuiSliderFlags_AlwaysClamp))
                        SetLutMinRetain(lutMinRetain);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Minimum fraction of each centre channel preserved. 0: previous min filter; "
                                          "0.5: neighbours can at most halve T; 1: unchanged centre T. The existing "
                                          "16/255 neighbour floor also remains. No resource rebuild.");
                    ImGui::EndDisabled();
                    int choice = depthBudget == 16 ? 0 : depthBudget == 32 ? 1 : depthBudget == 64 ? 2 : 3;
                    if (ImGui::Combo("Z budget", &choice, "16\00032\00064\000128\000"))
                    {
                        depthBudget = 16u << choice;
                        rebuildRequested = true;
                        preserveMaterialsOnRebuild = true;
                    }
                    ImGui::TextDisabled("%s Z, 1/%u XY resolution.", fixedDepth ? "Fixed" : "Adaptive", volumeScale);
                }
                ImGui::EndTabItem();
            }
            bool tab3 = ImGui::BeginTabItem("Debug");
            uiTabs[3] = itemCenter();
            if (tab3)
            {
                ImGui::Checkbox("GPU profiler", &showProfilerWindow);
                if (ImGui::Checkbox("Actor raymarch step heatmap", &marchHeatmap))
                    rebuildRequested = preserveMaterialsOnRebuild = true;
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Shows the actor marcher. Brick rendering resumes when disabled.");
                if (marchHeatmap)
                    ImGui::Checkbox("Show skipped steps", &showSkippedSteps);
                const char *overlayLabels[] = {"Off",
                                               "Screen requests (RGB)",
                                               "Transparent / main resolve",
                                               "Frost requests",
                                               "Sharp B requests",
                                               "B prime cache tiles",
                                               "Extinction XY (any Z)",
                                               "Extinction physical Z slice"};
                ImGui::TextUnformatted("Occupancy overlay");
                ImGui::SetNextItemWidth(-1);
                bool overlayOpen = ImGui::BeginCombo("##OccupancyOverlay", overlayLabels[occupancyOverlay]);
                uiOccupancy = itemCenter();
                if (overlayOpen)
                {
                    for (int choice = 0; choice < 8; ++choice)
                    {
                        if (ImGui::Selectable(overlayLabels[choice], occupancyOverlay == choice))
                            occupancyOverlay = choice;
                        uiOccupancyChoices[choice] = itemCenter();
                    }
                    ImGui::EndCombo();
                }
                if (occupancyOverlay)
                {
                    ImGui::SetNextItemWidth(140);
                    ImGui::SliderFloat("Overlay opacity", &occupancyOpacity, 0, 1, "%.2f");
                    ImGui::SameLine();
                    ImGui::Checkbox("Grid", &occupancyGrid);
                    if (occupancyOverlay == 7)
                    {
                        occupancySlice = std::min(occupancySlice, int(depthBudget) - 1);
                        ImGui::SliderInt("Physical Z", &occupancySlice, 0, int(depthBudget) - 1);
                    }
                    if (occupancyOverlay == 1)
                        ImGui::TextWrapped("R: transparent; G: frost; B: sharp source. White = all three.");
                    else if (occupancyOverlay >= 6)
                        ImGui::TextWrapped("Red: scalar extinction; cyan: RGB extinction; white: both.");
                    else
                        ImGui::TextWrapped("Colored = requested work; dimmed = inactive.");
                    ImGui::TextWrapped("Conservative bounds, not exact fragment coverage. Debug cost is in display.");
                }
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        if (!runtimeError.empty())
            ImGui::TextWrapped("%s", runtimeError.c_str());
        ImGui::PopItemWidth();
        ImGui::End();
        if (showProfilerWindow)
        {
            ImGui::SetNextWindowPos(ImVec2(820, 12), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize(ImVec2(450, 730), ImGuiCond_FirstUseEver);
            if (ImGui::Begin("GPU pass timings", &showProfilerWindow))
            {
                if (ImGui::Checkbox("Enable profiling", &profilingEnabled))
                    profilerDirty = true;
                uiProfile = itemCenter();
                ImGui::SameLine();
                if (ImGui::Checkbox("Detailed", &detailedProfiling))
                    profilerDirty = true;
                if (ImGui::TreeNode("Benchmark / export"))
                {
                    ImGui::InputText("CSV path", csvPathUi.data(), csvPathUi.size());
                    if (ImGui::Button("Export timing CSV") && profiler.ActiveStages() > 0)
                    {
                        try
                        {
                            profiler.ExportCsv(csvPathUi[0] ? csvPathUi.data() : "native-benchmark-ui.csv",
                                               "interactive; internal=" + std::to_string(Width) + "x" +
                                                   std::to_string(Height));
                        }
                        catch (const std::exception &e)
                        {
                            donut::log::warning("%s", e.what());
                        }
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Reset stats"))
                        profilerDirty = true;
                    ImGui::InputInt("Benchmark frames", &interactiveBenchmarkFrames);
                    if (ImGui::Button("Run fixed-camera benchmark"))
                        benchmarkRequested = true;
                    ImGui::TreePop();
                }
                avboit::DrawGpuProfiler(profiler);
            }
            ImGui::End();
        }
        DrawActorGizmo();
    }
    void TestUiInteractions(avboit::ViewerUi &ui, nvrhi::IFramebuffer *framebuffer);
    void TestMaterialEdits(nvrhi::IFramebuffer *framebuffer);
    void TestTemporalAA(nvrhi::IFramebuffer *framebuffer, bool captureUpscaleSequence);
    void TestActorEditing(nvrhi::IFramebuffer *framebuffer);
    void ApplyPendingUiChanges()
    {
        if (sceneSourceRequested)
        {
            sceneSourceRequested = false;
            runtimeError.clear();
            // Validate/load the candidate before discarding the active scene.
            try
            {
                const auto path = scenePathUi[0] ? std::filesystem::absolute(std::filesystem::path(scenePathUi.data()))
                                                 : app::GetDirectoryWithExecutable().parent_path() /
                                                       "assets/gltf-sample-assets/Models/Sponza/glTF/Sponza.gltf";
                std::unique_ptr<avboit::DonutSceneHost> candidate;
                if (pendingSceneMode != 0)
                {
                    if (!std::filesystem::is_regular_file(path))
                        throw std::runtime_error("Scene file not found: " + path.string());
                    if (pendingSceneMode == 1)
                    {
                        candidate = std::make_unique<avboit::DonutSceneHost>();
                        candidate->Load(GetDevice(), path,
                                        app::GetDirectoryWithExecutable() / "shaders/framework" /
                                            app::GetShaderTypeName(GetDevice()->getGraphicsAPI()));
                    }
                    else
                        (void)avboit::LoadSponza(path);
                }
                GetDevice()->waitForIdle();
                donutScene = std::move(candidate);
                scene = avboit::SceneData{};
                sceneVertices = nullptr;
                scenePasses.clear();
                shadowPasses.clear();
                sceneTextures.clear();
                shadowFb = nullptr;
                shadowDepth = nullptr;
                textureCache.reset();
                commonPasses.reset();
                useSponza = pendingSceneMode != 0;
                useDonutScene = pendingSceneMode == 1;
                hardwareDepth = useDonutScene;
                sponzaPath = scenePathUi.data();
                ApplyCameraPreset(cameraPreset);
                rebuildRequested = true;
                preserveMaterialsOnRebuild = false;
            }
            catch (const std::exception &e)
            {
                runtimeError = e.what();
                pendingSceneMode = useSponza ? (useDonutScene ? 1 : 2) : 0;
            }
        }
        if (!rebuildRequested && transparency.DistortionApply().Enabled() != HasVfxDraws())
        {
            rebuildRequested = true;
            preserveMaterialsOnRebuild = true;
        }
        if (!rebuildRequested && !profilerDirty)
            return;
        GetDevice()->waitForIdle();
        profiler = avboit::GpuProfiler{};
        // Completed command-list instances retain query handles until collection.
        // Reclaim them before allocating another profiler ring during a rebuild.
        GetDevice()->runGarbageCollection();
        if (rebuildRequested)
        {
            if (preserveMaterialsOnRebuild)
            {
                // Geometry, material edits, animation/order state and host scene stay live.
                if (!smokeFrames.empty() && !smokeSequencePath.empty() && SmokePlayback().asset != smokeSequencePath.string())
                {
                    const auto previous = smokeSequencePath;
                    smokeSequencePath = SmokePlayback().asset;
                    try
                    {
                        CreateBakedSmokeResources();
                    }
                    catch (const std::runtime_error &error)
                    {
                        runtimeError = error.what();
                        smokeSequencePath = previous;
                        SmokePlayback().asset = previous.string();
                        CreateBakedSmokeResources();
                    }
                    shadowDirty = true;
                    if (temporalAA) temporalAA->Invalidate();
                }
                profiler.Initialize(GetDevice(), detailedProfiling, profilingEnabled);
                CreateRenderResources();
            }
            else
            {
                vertices.clear();
                bounds.clear();
                objectFirstRecords.clear();
                objectMaterials.clear();
                uploadedMaterials.clear();
                fixtureMotions.clear();
                objectCount = opaqueVertices = transparentVertices = 0;
                scenePasses.clear();
                shadowPasses.clear();
                sceneTextures.clear();
                Init();
            }
            GetDevice()->runGarbageCollection();
            preserveMaterialsOnRebuild = false;
        }
        else
            profiler.Initialize(GetDevice(), detailedProfiling, profilingEnabled);
        rebuildRequested = profilerDirty = false;
    }
    bool Init()
    {
        opaqueFirstRecords.clear();
        opaqueDraws.clear();
        geometryDraws.clear();
        geometryIndices.clear();
        uploadedFixtureTime = 0;
        uploadedOrder = 0;
        uploadedOrderSeed = orderSeed;
        orderFrame = 0;
        shadowDirty = true;
        volumeWidth = (Width + volumeScale - 1) / volumeScale;
        volumeHeight = (Height + volumeScale - 1) / volumeScale;
        rays = volumeWidth * volumeHeight;
        occupancyTiles = ((volumeWidth + 7) / 8) * ((volumeHeight + 7) / 8);
        auto *device = GetDevice();
        auto fs = std::make_shared<vfs::NativeFileSystem>();
        shaders = std::make_unique<engine::ShaderFactory>(device, fs,
                                                          app::GetDirectoryWithExecutable() / "shaders/avboit" /
                                                              app::GetShaderTypeName(device->getGraphicsAPI()));
        commands = device->createCommandList();
        if (!frostNormal)
        {
            // Precomputed linear RG8 mips also work without Donut's scene passes.
            engine::TextureCache cache(device, fs, nullptr);
            auto path = app::GetDirectoryWithExecutable() / "textures/frost-normal.dds";
            commands->open();
            auto loaded = cache.LoadTextureFromFile(path, false, nullptr, commands);
            if (!loaded || !loaded->texture)
                throw std::runtime_error("Cannot load frost normal: " + path.string());
            frostNormal = loaded->texture;
            commands->close();
            device->executeCommandList(commands);
            device->waitForIdle();
            frostSampler = device->createSampler(
                nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Wrap));
        }
        if (volumeDensityGameplay != gameplayGrenade)
            volumeDensity = nullptr;
        if ((stressPreset == 24 || stressPreset == 25) && !volumeDensity)
        {
            engine::TextureCache cache(device, fs, nullptr);
            auto path = app::GetDirectoryWithExecutable() /
                        (gameplayGrenade ? "textures/smoke-noise.dds" : "textures/smoke-volume.dds");
            commands->open();
            auto loaded = cache.LoadTextureFromFile(path, false, nullptr, commands);
            if (!loaded || !loaded->texture)
                throw std::runtime_error("Cannot load volume density: " + path.string());
            volumeDensity = loaded->texture;
            volumeDensityGameplay = gameplayGrenade;
            commands->close();
            device->executeCommandList(commands);
            device->waitForIdle();
        }
        if (stressPreset != 24 && stressPreset != 25)
            volumeDensity = nullptr;
        CreateBakedSmokeResources();
        if (useDefaultVolumeStep)
            volumeStepSize = SmokeShaderMode() == 4 ? avboit::SamplingFor(vdbBudget).stepMeters : .5f;
        profiler.Initialize(device, detailedProfiling, profilingEnabled);
        cameraBuffer = Buffer(sizeof(camera), nvrhi::Format::RGBA32_FLOAT, false, "Camera and material controls");
        smokeTrailLut.Create(device, Shader("main", nvrhi::ShaderType::Compute, "shaders/SmokeTrailLut.hlsl"));
        smokeTrailBuffer = smokeTrailLut.capsules;
        bounds = {{{float(Width), float(Height), float(volumeScale * 8), 64}},
                  {{1.f / (float(Width) / Height * .57735027f), 1.f / .57735027f, .05f, 80}},
                  {{1, 0, 0, 0}}};
        // Opaque calibration wall made of real quads, then transparent RGB glass and smoke meshes.
        if (!useSponza)
            for (int y = -4; y < 5; ++y)
                for (int x = -7; x < 8; ++x)
                    Quad({x * .65f, y * .65f, 8}, {.32f, 0, 0}, {0, .32f, 0},
                         (x + y) & 1 ? F4{.08f, .12f, .17f, 1} : F4{.65f, .58f, .42f, 1}, {0, 0, 0}, 0, false);
        const unsigned emissiveFirst = unsigned(vertices.size());
        if (emissiveBalls)
        {
            struct Sphere
            {
                F3 center;
                float radius;
                F3 radiance;
            };
            std::vector<Sphere> spheres = {{{-1.f, .63f, 5.f}, .12f, {18, 9, 2}},
                                           {{-.48f, .05f, 5.3f}, .09f, {12, 12, 12}},
                                           {{-.92f, -.5f, 5.7f}, .18f, {2, 8, 20}},
                                           {{.15f, .43f, 6.4f}, .15f, {15, 2, 6}},
                                           {{1.25f, -.25f, 5.6f}, .22f, {2, 12, 5}}};
            if (stressPreset == 18)
                spheres = {{{-1.42f, .18f, 6.f}, .19f, {5, 6, 6}}, {{1.42f, .18f, 6.f}, .19f, {5, 6, 6}}};
            for (auto sphere : spheres)
            {
                if (emissiveFront)
                {
                    sphere.center[0] *= .45f;
                    sphere.center[1] *= .45f;
                    sphere.center[2] = 2.8f;
                }
                if (useSponza)
                    sphere.center[1] += 1.75f;
                opaqueFirstRecords.push_back(unsigned(vertices.size()));
                avboit::AppendEmissiveSphere(vertices, sphere.center, sphere.radius, sphere.radiance);
            }
        }
        else if (stressPreset < 26)
            Quad({-.9f, .55f, 7}, {.15f, 0, 0}, {0, .15f, 0}, {15, 8, 2, 1}, {0, 0, 0}, 0, false);
        const unsigned emissiveEnd = unsigned(vertices.size());
        if (calibrationBoard)
            for (const auto &q : avboit::BuildInversionBoard().opaque)
                Quad(q.center, q.x, q.y, q.color, q.transmission, q.kind, false);
        auto fixture = avboit::BuildStressFixture(stressPreset);
        for (int layer = 1; stressPreset == 24 && layer < vdbStack; ++layer)
        {
            auto smoke = fixture.volumes.front();
            smoke.center[2] += 3.5f * layer;
            fixture.volumes.push_back(smoke);
        }
        viewVertexRanges.clear();
        viewObjects.clear();
        for (const auto &q : fixture.opaque)
            Quad(q.center, q.x, q.y, q.color, q.transmission, q.kind, false);
        opaqueVertices = unsigned(vertices.size() / 4);
        if (stressPreset == 26 || stressPreset == 32 || stressPreset == 34)
        {
            // Each pair has separate inner and outer actors/materials/draws.
            // The magazine and cube cases vary yaw; the noise shell varies its gap.
            const float gaps[] = {0.f, .01f, .05f};
            for (unsigned pair = 0; pair < 3; ++pair)
                for (unsigned layer = 0; layer < 2; ++layer)
                {
                    F3 center = {(float(pair) - 1.f) * 1.9f, useSponza ? 1.75f : 0.f, 4.5f};
                    unsigned first = unsigned(vertices.size());
                    objectFirstRecords.push_back(first);
                    if (stressPreset == 34)
                        avboit::AppendFoldedMagazine(vertices, center, 15.f + float(pair) * 30.f, layer == 1);
                    else if (stressPreset == 32)
                        avboit::AppendLayeredCube(vertices, center, float(pair) * 30.f, layer == 1);
                    else
                        avboit::AppendLayeredModel(vertices, center, gaps[pair], layer == 1);
                    F3 lower = {1e30f, 1e30f, 1e30f}, upper = {-1e30f, -1e30f, -1e30f};
                    for (unsigned v = first; v < vertices.size(); v += 4)
                        for (unsigned c = 0; c < 3; ++c)
                        {
                            lower[c] = std::min(lower[c], vertices[v][c]);
                            upper[c] = std::max(upper[c], vertices[v][c]);
                        }
                    bounds.push_back({lower[0], lower[1], lower[2], 1});
                    bounds.push_back({upper[0], upper[1], upper[2], 0});
                    ++objectCount;
                }
        }
        if (stressPreset == 34 && magazineNeighbours)
        {
            const float y = useSponza ? 1.75f : 0.f;
            Quad({-.4f, y, 3.f}, {-.22f, 0, 0}, {0, 1.1f, 0}, {.05f, .12f, .3f, 1}, {.1f, .65f, .9f}, 2, true);
            Quad({.5f, y, 6.f}, {-.5f, 0, 0}, {0, 1.8f, 0}, {.75f, .06f, .025f, 1}, {.9f, .15f, .08f}, 2, true);
        }
        if ((stressPreset == 0 && glassSphere) || fixture.sphere)
        {
            F3 center = {0, useSponza ? 1.8f : .05f, 4.5f};
            const float radius = 1.05f;
            objectFirstRecords.push_back(unsigned(vertices.size()));
            avboit::AppendGlassSphere(vertices, center, radius,
                                      rgbGlass ? F3{.04f, .65f, .94f} : F3{.7728f, .8648f, .8832f}, sphereRoughness);
            bounds.push_back({center[0] - radius, center[1] - radius, center[2] - radius,
                              float(1u | (sphereRoughness > 0 ? 2u : 0u))});
            bounds.push_back({center[0] + radius, center[1] + radius, center[2] + radius, 8192});
            // Analytic screen-space refraction clamps to +/-8192 pixels; use
            // the same conservative bound if this sphere also has frost.
            ++objectCount;
        }
        if (stressPreset == 0 && sceneGlassPanes)
        {
            Quad({-.55f, 0, 4}, {.85f, 0, .25f}, {0, 1, 0}, {.04f, .06f, .07f, 1}, {.25f, .8f, .95f}, 2, true, .75f, 0);
            Quad({.6f, .1f, 4.6f}, {.8f, 0, -.25f}, {0, 1, 0}, {.06f, .04f, .02f, 1}, {.95f, .35f, .2f}, 2, true, 0,
                 12);
        }
        if (stressPreset == 0 && showSmoke)
            for (int i = 0; i < 8; ++i)
                Quad({-.8f + i * .22f, -.15f, (glassSphere ? 2.4f + i * .08f : 2.9f + i * .12f)}, {.55f, 0, 0},
                     {0, .6f, 0}, {.55f, .62f, .7f, .45f}, {0, 0, 0}, 1, true);
        for (const auto &q : fixture.transparent)
        {
            unsigned first = unsigned(vertices.size()), object = objectCount;
            Quad(q.center, q.x, q.y, q.color, q.transmission, q.kind, true, q.roughness, q.distortion, q.shape);
            for (unsigned vertex = 0; vertex < 6; ++vertex)
            {
                auto &local = vertices[first + vertex * 4 + 3];
                local[0] = q.localX[0] + local[0] * q.localX[1];
            }
            if (q.motion != F3{})
                fixtureMotions.push_back({first, object, q.motion, q.frequency});
        }
        localVolumes.clear();
        localVolumeRecords.clear();
        for (auto volume : fixture.volumes)
        {
            if (gameplayGrenade && volume.textured)
            {
                volume.extent = {4.f, 4.f, 4.f};
                volume.center = {0.f, useSponza ? .25f : 0.f, 11.f};
            }
            if (!gameplayGrenade && bakedSmoke && volume.textured)
            {
                // The baked sequence has a fixed cubic simulation domain. The
                // legacy smoke DDS is a tall plume; do not reuse its 1:2:1 scale.
                // Retain the floor and centre instead of cropping each frame's
                // active density (which would move/stretch the animation).
                volume.extent = {1.7f, 1.7f, 1.7f};
            }
            if (useSponza)
                volume.center[1] += 1.75f;
            localVolumes.push_back(volume);
            localVolumeRecords.push_back(unsigned(vertices.size()));
            objectFirstRecords.push_back(unsigned(vertices.size()));
            for (unsigned corner = 0; corner < 6; ++corner)
            {
                vertices.push_back({volume.center[0], volume.center[1], volume.center[2], volume.textured ? 6.f : 5.f});
                vertices.push_back({volume.source[0], volume.source[1], volume.source[2], 1});
                vertices.push_back({volume.extinction[0], volume.extinction[1], volume.extinction[2], 0});
                vertices.push_back({volume.extent[0], volume.extent[1], volume.extent[2], float(corner)});
            }
            bounds.push_back({volume.center[0] - volume.extent[0], volume.center[1] - volume.extent[1],
                              volume.center[2] - volume.extent[2], 1});
            bounds.push_back({volume.center[0] + volume.extent[0], volume.center[1] + volume.extent[1],
                              volume.center[2] + volume.extent[2], 0});
            ++objectCount;
        }
        transparentVertices = unsigned(vertices.size() / 4) - opaqueVertices;
        bounds[2][1] = float(objectCount);
        float pattern = float(vfxMode == 3 ? 2 : vfxMode);
        Quad({0, 0, (vfxBehind || stressPreset == 8) ? 6.4f : 2.7f}, {1.2f, 0, 0}, {0, 1.2f, 0}, {0, 0, 0, 0},
             {1, 1, 1}, 3, false, 0, 0, pattern);
        vfxVertices = 6;
        if (vfxMode == 3)
        {
            Quad({.5f, .15f, 5.f}, {1.25f, 0, 0}, {0, 1.25f, 0}, {0, 0, 0, 0}, {1, 1, 1}, 3, false, 0, .35f, 2);
            vfxVertices = 12;
        }
        materials.Build(vertices, MaterialDefaults());
        if (initialVolumeExtinction >= 0)
            for (auto &material : materials.entries)
                if (material.kind == 5 || material.kind == 6)
                    for (unsigned c = 0; c < 3; ++c)
                        material.transmission[c] = initialVolumeExtinction;
        // Material construction consumes the original kind. Afterwards position.w
        // is free to mark view-space geometry; the shader reads kind from materials.
        for (const auto &range : viewVertexRanges)
            for (unsigned v = range[0]; v < range[1]; v += 4)
                vertices[v][3] = -1;
        for (unsigned actor = 0; actor < opaqueFirstRecords.size(); ++actor)
        {
            const unsigned end =
                actor + 1 < opaqueFirstRecords.size() ? opaqueFirstRecords[actor + 1] : opaqueVertices * 4;
            for (unsigned v = opaqueFirstRecords[actor]; v < end; v += 4)
                vertices[v + 2][3] = float(actor);
        }
        for (unsigned object = 0; object < objectFirstRecords.size(); ++object)
        {
            unsigned first = objectFirstRecords[object];
            unsigned end = object + 1 < objectFirstRecords.size() ? objectFirstRecords[object + 1]
                                                                  : (opaqueVertices + transparentVertices) * 4;
            objectMaterials.push_back(unsigned(vertices[first + 1][3]));
            // Material import has consumed record 2.w (roughness). Reuse the
            // otherwise unread vertex lane for actor identity, including shuffles.
            for (unsigned vertex = first; vertex < end; vertex += 4)
                vertices[vertex + 2][3] = float(object);
        }
        BuildSceneActors(emissiveFirst, emissiveEnd);
        if (stressPreset == 27 || stressPreset == 28)
        {
            const char *names[] = {"Rear glass",
                                   "Front glass / diagonal",
                                   "Front glass / curved cutout",
                                   "Front glass / thin strip 1",
                                   "Front glass / thin strip 2",
                                   "Front glass / thin strip 3"};
            for (unsigned i = 0; i < 6; ++i)
                actors[i].name = names[i];
            if (stressPreset == 28)
                actors[6].name = "Third glass / behind rear";
        }
        if (stressPreset == 33)
        {
            const char *names[] = {"Front glass / broad dark layer", "Middle glass / diagonal edge",
                                   "Middle glass / cutout edge", "Third glass / bright background"};
            for (unsigned i = 0; i < 4; ++i)
                actors[i].name = names[i];
        }
        if (stressPreset == 34)
        {
            for (unsigned index = 0; index < 6; ++index)
                actors[index].name = std::string(index & 1u ? "Folded shell / " : "Magazine inner / ") +
                                     std::to_string(15 + index / 2 * 30) + " deg";
            ApplyMagazineOrdering();
            if (magazineNeighbours)
            {
                actors[6].name = "External foreground / blue RGB glass";
                actors[7].name = "External background / red RGB glass";
            }
        }
        if (stressPreset == 26 || stressPreset == 32)
        {
            const char *gaps[] = {"0 cm", "1 cm", "5 cm"};
            for (unsigned index = 0; index < 6; ++index)
            {
                auto &actor = actors[index];
                auto &material = materials.entries[actor.material];
                bool outer = (index & 1u) != 0;
                actor.name = std::string(outer ? "Noise shell / " : "Inner model / ") + gaps[index / 2];
                if (stressPreset == 32)
                    actor.name = std::string(outer ? "Noise cube shell / " : "Inner cube / ") +
                                 std::to_string(index / 2 * 30) + " deg";
                material.surfacePattern = outer ? 1 : (stressPreset == 32 ? 3 : 2);
                material.flatAnchorActor = stressPreset == 32 && flattenShell ? int(index & ~1u) : -1;
                material.flatLayer = outer ? 1u : 0u;
                material.cameraOffsetBins = outer ? (stressPreset == 32 ? 1.f : initialShellOffset) : 0;
                for (unsigned v = actor.firstRecord; v < actor.endRecord; v += 4)
                    for (unsigned c = 0; c < 3; ++c)
                    {
                        // Keep the material coordinates in the rest geometry;
                        // translation/rotation edits must not slide the noise.
                        float local = vertices[v][c] - actor.position[c];
                        vertices[v + 1][c] = actorRestVertices[v + 1][c] = local;
                    }
            }
        }
        materialBuffer = Buffer(unsigned(materials.entries.size() * avboit::MaterialTable::GpuRecordCount * 16),
                                nvrhi::Format::RGBA32_FLOAT, false, "Actor material table");
        actorGeometryDirty = false;
        actorGizmo.Reset();
        selectedActor = -1;
        selectedMaterial = 0;
        for (unsigned i = 0; i < materials.entries.size(); ++i)
            if (materials.entries[i].kind != 0)
            {
                selectedMaterial = int(i);
                break;
            }
        if (!objectMaterials.empty())
        {
            unsigned initialActor = stressPreset == 26 || stressPreset == 32 ? 1u : 0u;
            for (unsigned actor = 0; actor < objectMaterials.size(); ++actor)
                if (materials.entries[objectMaterials[actor]].kind >= 5)
                {
                    initialActor = actor;
                    break;
                }
            SelectActor(initialActor);
        }
        vertexBuffer = Buffer(unsigned(vertices.size() * 16), nvrhi::Format::RGBA32_FLOAT, false, "Scene vertices");
        boundsBuffer = Buffer(unsigned(bounds.size() * 16), nvrhi::Format::RGBA32_FLOAT, false, "Scene bounds");
        interfaceIndexBuffer = device->createBuffer(nvrhi::BufferDesc()
                                                        .setByteSize(std::max(4u, transparentVertices * 4))
                                                        .setIsIndexBuffer(true)
                                                        .setInitialState(nvrhi::ResourceStates::CopyDest)
                                                        .setKeepInitialState(true)
                                                        .setDebugName("Special interface indices"));
        geometryIndexBuffer = device->createBuffer(nvrhi::BufferDesc()
                                                       .setByteSize((size_t(transparentVertices) + 6 + VDB_SLAB_INDEX_COUNT) * sizeof(unsigned))
                                                       .setIsIndexBuffer(true)
                                                       .setInitialState(nvrhi::ResourceStates::CopyDest)
                                                       .setKeepInitialState(true)
                                                       .setDebugName("Actor/material transparency indices"));
        opaqueIndexBuffer = device->createBuffer(nvrhi::BufferDesc()
                                                     .setByteSize(std::max(4u, opaqueVertices * 4))
                                                     .setIsIndexBuffer(true)
                                                     .setInitialState(nvrhi::ResourceStates::CopyDest)
                                                     .setKeepInitialState(true)
                                                     .setDebugName("Actor/material opaque indices"));
        auto opaqueSubmission =
            avboit::BuildGeometrySubmission(vertices, 0, opaqueVertices, materials, MaterialDefaults(), false);
        opaqueDraws = std::move(opaqueSubmission.draws);
        submittedVertices = vertices;
        interfaceIndices.clear();
        interfaceSelectionDirty = true;
        if (useSponza)
        {
            if (useDonutScene && !donutScene)
            {
                donutScene = std::make_unique<avboit::DonutSceneHost>();
                donutScene->Load(device,
                                 sponzaPath.empty() ? app::GetDirectoryWithExecutable().parent_path() /
                                                          "assets/gltf-sample-assets/Models/Sponza/glTF/Sponza.gltf"
                                                    : std::filesystem::absolute(sponzaPath),
                                 app::GetDirectoryWithExecutable() / "shaders/framework" /
                                     app::GetShaderTypeName(device->getGraphicsAPI()));
            }
        }
        CreateRenderResources();
        commands->open();
        // Both proxy triangles share the leading vertex that carries the eight corner lights.
        constexpr unsigned brickQuadIndices[] = {0, 1, 2, 0, 1, 5};
        commands->writeBuffer(geometryIndexBuffer, brickQuadIndices, sizeof(brickQuadIndices),
                              size_t(transparentVertices) * sizeof(unsigned));
        std::array<unsigned, VDB_SLAB_INDEX_COUNT> slabIndices{};
        constexpr unsigned row = VDB_SLAB_QUADS + 1;
        unsigned next = 0;
        for (unsigned y = 0; y < VDB_SLAB_QUADS; ++y)
            for (unsigned x = 0; x < VDB_SLAB_QUADS; ++x)
            {
                const unsigned a = y * row + x;
                for (unsigned index : {a, a + 1, a + row, a + row, a + 1, a + row + 1})
                    slabIndices[next++] = index;
            }
        commands->writeBuffer(geometryIndexBuffer, slabIndices.data(), sizeof(slabIndices),
                              (size_t(transparentVertices) + 6) * sizeof(unsigned));
        commands->writeBuffer(vertexBuffer, vertices.data(), vertices.size() * 16);
        commands->writeBuffer(boundsBuffer, bounds.data(), bounds.size() * 16);
        if (!opaqueSubmission.indices.empty())
            commands->writeBuffer(opaqueIndexBuffer, opaqueSubmission.indices.data(),
                                  opaqueSubmission.indices.size() * 4);
        commands->close();
        device->executeCommandList(commands);
        if (useSponza)
        {
            if (!useDonutScene)
                LoadScene();
        }
        return true;
    }
    // Reconnect size/quality-dependent targets without rebuilding scene content.
    void CreateRenderResources()
    {
        auto *device = GetDevice();
        directionalColumns.SetResident(device, NeedColumns());
        uploadedSmokeFrame = -1; // Refresh lighting choices even when playback is paused.
        volumeWidth = (Width + volumeScale - 1) / volumeScale;
        volumeHeight = (Height + volumeScale - 1) / volumeScale;
        rays = volumeWidth * volumeHeight;
        occupancyTiles = ((volumeWidth + 7) / 8) * ((volumeHeight + 7) / 8);
        bounds[0] = {float(Width), float(Height), float(volumeScale * 8), 64};
        bounds[1][0] = 1.f / (float(Width) / Height * .57735027f);
        auto sceneFormat =
            (!hardwareDepth || halfComposition) ? nvrhi::Format::RGBA16_FLOAT : nvrhi::Format::R11G11B10_FLOAT;
        if (!opaque || opaque->getDesc().width != Width || opaque->getDesc().height != Height ||
            opaque->getDesc().format != sceneFormat)
        {
            opaque = Texture(Width, Height, sceneFormat, "SceneColor: opaque then OM transparency");
            depth = Texture(Width, Height, nvrhi::Format::D32, "Opaque depth");
        }
        if (!linear)
            linear = device->createSampler(
                nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp));
        opaqueFb =
            device->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(opaque).setDepthAttachment(depth));
        using B = nvrhi::BindingSetItem;
        using D = nvrhi::BindingSetDesc;
        volumeLighting.Create(device, Shader("main", nvrhi::ShaderType::Compute, "shaders/VolumeShadow.hlsl"),
                              volumeDensity, linear, unsigned(localVolumes.size()), donutScene != nullptr && !UseColumns(), smokeBricks,
                              gameplaySmokeMask, smokeTrailBuffer, smokeTrailLut.candidates, smokeSampling);
        if (donutScene)
            donutScene->SetVolumeLighting(volumeLighting);
        avboit::TransparencyInputs inputs;
        inputs.applyVfx = HasVfxDraws();
        inputs.hardwareDepth = hardwareDepth;
        inputs.fixedDepth = fixedDepth;
        inputs.depthBudget = depthBudget;
        inputs.width = Width;
        inputs.height = Height;
        inputs.volumeWidth = volumeWidth;
        inputs.volumeHeight = volumeHeight;
        inputs.objectCount = objectCount;
        inputs.marchHeatmap = marchHeatmap;
        if (vdbCompute && SmokeShaderMode() == 4 && !stochasticSmokeFilter && quadVolumeT && !accumulationAudit)
        {
            inputs.vdbMarchCompute = Shader("main", nvrhi::ShaderType::Compute, "shaders/VdbMarchCompute.hlsl");
            inputs.vdbRaySpacing = vdbQuarterReference ? 2u : 1u;
        }
        const bool brickMarch = PhysicalBrickSelected() && SupportsVdbPixelBounds(false);
        if (brickMarch || (vdbProxyStencil && lowResolutionVolumes && !vdbCompute && !gameplayGrenade && !smokeFrames.empty()))
        {
            const bool singleBrick = brickMarch;
            if (singleBrick)
            {
                printf("Physical Q4 bricks: %s resolution, %s lighting\n", lowResolutionVolumes ? "half" : "full",
                       vdbMode == VdbMode::VertexLow ? "vertex Low / single draw" :
                       vdbMode == VdbMode::Smooth ? "Smooth" : vdbMode == VdbMode::Detailed ? "Detailed" :
                       vdbMode == VdbMode::Slab ? "View-plane slab" : "per-step reference");
                inputs.vdbBrickVertex = UseVsClassification() ? VsClassifiedShader(nvrhi::ShaderType::Vertex) : Shader("brickVertex", nvrhi::ShaderType::Vertex,
                    ClassifiedBricks() ? (vdbMode == VdbMode::Slab ? "shaders/VdbSlabBoundary.hlsl" : "shaders/VdbClassifiedBrick.hlsl")
                                       : "shaders/VdbBrick.hlsl");
                if (ClassifiedBricks())
                {
                    const bool slab = vdbMode == VdbMode::Slab;
                    inputs.brickClassify = Shader("main", nvrhi::ShaderType::Compute,
                        slab ? "shaders/VdbSlabClassify.hlsl" : "shaders/VdbClassify.hlsl");
                    if (slab)
                        inputs.slabVertex = Shader("slabVertex", nvrhi::ShaderType::Vertex, "shaders/VdbSlabMesh.hlsl");
                    inputs.brickLowPixel = slab ? Shader("slabPixel", nvrhi::ShaderType::Pixel, "shaders/VdbSlabMesh.hlsl") : ClassifiedPixel(true);
                }
                inputs.brickQuadFirstIndex = transparentVertices;
            }
            else
                inputs.vdbProxyVertex = Shader("main", nvrhi::ShaderType::Vertex, "shaders/VdbProxy.hlsl");
            const auto &frame = smokeFrames.front();
            if (singleBrick && CachedBrickLod())
            {
                inputs.vdbCornerCache = Shader("main", nvrhi::ShaderType::Compute, "shaders/VdbCornerCache.hlsl");
                for (unsigned axis = 0; axis < 3; ++axis)
                    inputs.cornerGrid[axis] = (frame[axis + 1] + 3) / 4 + 1;
            }
            const unsigned size = singleBrick ? 4 : 8;
            inputs.vdbProxyCells = ((frame[1] + size - 1) / size) * ((frame[2] + size - 1) / size) *
                                   ((frame[3] + size - 1) / size);
        }
        inputs.halfAccumulation = halfAccumulation;
        inputs.lowResolutionVolumes = lowResolutionVolumes;
        inputs.frostMipCount = frostMipCount;
        inputs.fullVfx = fullVfx;
        inputs.interfaceIndices = interfaceIndexBuffer;
        inputs.geometryIndices = geometryIndexBuffer;
        inputs.vertices = vertexBuffer;
        inputs.bounds = boundsBuffer;
        inputs.camera = cameraBuffer;
        inputs.materials = materialBuffer;
        inputs.transparentRange = nvrhi::BufferRange(opaqueVertices * 64, transparentVertices * 64);
        inputs.opaqueColorDepth = opaque;
        inputs.opaqueHardwareDepth = depth;
        inputs.linear = linear;
        inputs.frostNormal = frostNormal;
        inputs.volumeDensity = volumeDensity;
        inputs.smokeBricks = smokeBricks;
        inputs.smokeSampling = smokeSampling;
        inputs.smokeTrails = smokeTrailBuffer;
        inputs.smokeTrailCandidates = smokeTrailLut.candidates;
        inputs.gameplaySmokeMask = gameplaySmokeMask;
        inputs.directionalColumns = NeedColumns() ? directionalColumns.texture.Get() : nullptr;
        inputs.smokeVisibility = smokeVisibility ? smokeVisibility : gameplaySmokeMask;
        inputs.volumeLights = volumeLighting.lights;
        inputs.regularLightDepth = donutScene ? donutScene->ShadowTexture() : volumeLighting.fallbackDepth.Get();
        inputs.lightMoments = volumeLighting.moments;
        inputs.lightOpticalDepth = volumeLighting.opticalDepth;
        inputs.frostSampler = frostSampler;
        // The sample currently shares compiled shader programs. The renderer
        // receives a separate shader set per material, so an actor can replace
        // any pass shader without changing draw grouping or other actors.
        avboit::MaterialShaders commonShaders;
        commonShaders.vertex = Shader("meshVertex", nvrhi::ShaderType::Vertex);
        commonShaders.opaquePixel = Shader("opaquePixel", nvrhi::ShaderType::Pixel);
        commonShaders.extinctionPixel = Shader("splatPixel", nvrhi::ShaderType::Pixel);
        commonShaders.interfacePixel = Shader("interfacePixel", nvrhi::ShaderType::Pixel);
        commonShaders.accumulationPixel = Shader("accumulationPixel", nvrhi::ShaderType::Pixel);
        commonShaders.distortionPixel = Shader("vfxPixel", nvrhi::ShaderType::Pixel);
        for (const auto &material : materials.entries)
        {
            auto shaders = commonShaders;
            shaders.cullMode =
                material.kind == 4 || material.surfacePattern != 0 || (stressPreset == 34 && material.kind == 2)
                    ? nvrhi::RasterCullMode::Back
                    : nvrhi::RasterCullMode::None;
            if (material.kind == 5 || material.kind == 6)
            {
                shaders.extinctionVertex =
                    Shader("volumeVertex", nvrhi::ShaderType::Vertex, "shaders/LocalVolumeExtinction.hlsl");
                shaders.accumulationVertex = shaders.extinctionVertex;
                if (material.kind == 6 && (SmokeShaderMode() == 2 || SmokeShaderMode() == 4))
                    shaders.extinctionVertex = Shader("vdbSplatVertex", nvrhi::ShaderType::Vertex, "shaders/LocalVolumeExtinction.hlsl");
                shaders.computeVolume = material.kind == 6;
                shaders.halfResolutionPixel =
                    Shader(material.kind == 6 ? "texturedAccumulationHalf" : "volumeAccumulationHalf",
                           nvrhi::ShaderType::Pixel, "shaders/LocalVolumeAccumulation.hlsl");
                shaders.extinctionPixel = Shader(material.kind == 6 ? "texturedExtinction" : "volumeExtinction",
                                                 nvrhi::ShaderType::Pixel, "shaders/LocalVolumeExtinction.hlsl");
                shaders.accumulationPixel =
                    Shader(material.kind == 6 ? "texturedAccumulation" : "volumeAccumulation",
                           nvrhi::ShaderType::Pixel, "shaders/LocalVolumeAccumulation.hlsl");
            }
            inputs.materialShaders.push_back(std::move(shaders));
        }
        const unsigned vfxByteOffset = (opaqueVertices + transparentVertices) * 64;
        for (unsigned first = 0; first < vfxVertices; first += 6)
        {
            unsigned material = unsigned(vertices[(opaqueVertices + transparentVertices + first) * 4 + 1][3]);
            inputs.distortionBatches.push_back({nvrhi::BufferRange(vfxByteOffset + first * 64, 6 * 64), 6, material});
        }
        transparency.Create(device, inputs, [&](const char *entry, nvrhi::ShaderType type, const char *file)
                            { return Shader(entry, type, file); });
        masks = transparency.Volume().Occupancy();
        warp = transparency.Volume().Warp();
        physicalMasks = transparency.Volume().PhysicalMask();
        extinction = transparency.Volume().PackedExtinction();
        lut = transparency.Volume().Transmittance();
        numerator = transparency.Resolve().Numerator();
        denominator = transparency.Resolve().Denominator();
        totalTau = transparency.Resolve().TotalTau();
        backNumerator = transparency.Resolve().BackNumerator();
        blurPyramid = transparency.Gaussian().Output();
        blurRectangles = transparency.Gaussian().Rectangles();
        composedHdr = transparency.Composition().Output();
        opaquePass = Bind(D().addItem(B::TypedBuffer_SRV(0, vertexBuffer)), nvrhi::ShaderType::AllGraphics);
        opaqueMaterialPipelines.clear();
        for (const auto &material : inputs.materialShaders)
        {
            nvrhi::GraphicsPipelineDesc desc;
            desc.VS = material.vertex;
            desc.PS = material.opaquePixel;
            desc.bindingLayouts = {opaquePass.layout};
            desc.renderState.depthStencilState.depthTestEnable = true;
            desc.renderState.depthStencilState.depthWriteEnable = true;
            desc.renderState.depthStencilState.depthFunc = nvrhi::ComparisonFunc::Greater;
            desc.renderState.rasterState.cullMode = material.cullMode;
            opaqueMaterialPipelines.push_back(device->createGraphicsPipeline(desc, opaqueFb->getFramebufferInfo()));
        }
        if (!occupancySettings)
            occupancySettings = Buffer(32, nvrhi::Format::RGBA32_FLOAT, false, "Occupancy overlay settings");
        temporalAA.reset();
        if (taaEnabled)
            temporalAA = std::make_unique<avboit::TemporalAA>(device, transparency.DistortionApply().Output(), depth);
        displayPass = Bind(
            D().addItem(B::Texture_SRV(21, marchHeatmap ? transparency.Resolve().MarchCounters() :
                                           temporalAA ? temporalAA->Output() : transparency.DistortionApply().Output()))
                .addItem(B::TypedBuffer_SRV(22, physicalMasks))
                .addItem(B::Texture_SRV(30, transparency.Volume().ScreenTiles()))
                .addItem(B::TypedBuffer_SRV(32, occupancySettings))
                .addItem(B::Sampler(0, linear)),
            nvrhi::ShaderType::AllGraphics);
    }
    void LoadScene()
    {
        auto *device = GetDevice();
        auto fs = std::make_shared<vfs::NativeFileSystem>();
        auto assetPath = sponzaPath.empty() ? app::GetDirectoryWithExecutable().parent_path() /
                                                  "assets/gltf-sample-assets/Models/Sponza/glTF/Sponza.gltf"
                                            : std::filesystem::absolute(sponzaPath);
        if (!std::filesystem::is_regular_file(assetPath))
            throw std::runtime_error("Sponza not found: " + assetPath.string() +
                                     ". Run python tools/fetch_sponza.py, or pass --sponza-path <Sponza.gltf>.");
        scene = avboit::LoadSponza(assetPath);
        shadowDepth = Texture(2048, 2048, nvrhi::Format::D32, "Scene shadow depth");
        shadowFb = device->createFramebuffer(nvrhi::FramebufferDesc().setDepthAttachment(shadowDepth));
        sceneVertices =
            Buffer(unsigned(scene.vertices.size() * 16), nvrhi::Format::RGBA32_FLOAT, false, "Sponza vertex records");
        auto shaderFS = std::make_shared<vfs::RootFileSystem>();
        shaderFS->mount("/shaders/donut", app::GetDirectoryWithExecutable() / "shaders/framework" /
                                              app::GetShaderTypeName(device->getGraphicsAPI()));
        auto frameworkShaders = std::make_shared<engine::ShaderFactory>(device, shaderFS, "/shaders");
        commonPasses = std::make_shared<engine::CommonRenderPasses>(device, frameworkShaders);
        textureCache = std::make_unique<engine::TextureCache>(device, fs, nullptr);
        commands->open();
        commands->writeBuffer(sceneVertices, scene.vertices.data(), scene.vertices.size() * 16);
        auto fallback = [&](std::array<unsigned char, 4> pixel)
        {
            auto texture = device->createTexture(nvrhi::TextureDesc()
                                                     .setWidth(1)
                                                     .setHeight(1)
                                                     .setFormat(nvrhi::Format::RGBA8_UNORM)
                                                     .setInitialState(nvrhi::ResourceStates::ShaderResource)
                                                     .setKeepInitialState(true));
            commands->writeTexture(texture, 0, 0, pixel.data(), 4);
            sceneTextures.push_back(texture);
            return texture;
        };
        auto white = fallback({255, 255, 255, 255}), normal = fallback({128, 128, 255, 255}),
             mr = fallback({255, 255, 0, 255});
        auto materialSampler = device->createSampler(
            nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Wrap));
        auto load = [&](const std::filesystem::path &path, bool srgb, nvrhi::TextureHandle fallbackTexture)
        {
            if (path.empty())
                return fallbackTexture;
            auto loaded = textureCache->LoadTextureFromFile(path, srgb, commonPasses.get(), commands);
            if (!loaded || !loaded->texture)
                throw std::runtime_error("Cannot load scene texture: " + path.string());
            sceneTextures.push_back(loaded->texture);
            return loaded->texture;
        };
        using B = nvrhi::BindingSetItem;
        using D = nvrhi::BindingSetDesc;
        for (const auto &mesh : scene.primitives)
        {
            auto pass =
                Bind(D().addItem(B::TypedBuffer_SRV(0, sceneVertices, nvrhi::Format::UNKNOWN,
                                                    nvrhi::BufferRange(mesh.firstVertex * 80, mesh.vertexCount * 80)))
                         .addItem(B::Texture_SRV(16, load(mesh.albedo, true, white)))
                         .addItem(B::Texture_SRV(17, load(mesh.normal, false, normal)))
                         .addItem(B::Texture_SRV(18, load(mesh.metallicRoughness, false, mr)))
                         .addItem(B::Texture_SRV(19, shadowDepth))
                         .addItem(B::Sampler(0, materialSampler)),
                     nvrhi::ShaderType::AllGraphics);
            Graphics(pass, "sceneVertex", "scenePixel", opaqueFb, true, false, "shaders/Scene.hlsl");
            scenePasses.push_back(pass);
            auto shadowPass =
                Bind(D().addItem(B::TypedBuffer_SRV(0, sceneVertices, nvrhi::Format::UNKNOWN,
                                                    nvrhi::BufferRange(mesh.firstVertex * 80, mesh.vertexCount * 80)))
                         .addItem(B::Texture_SRV(16, load(mesh.albedo, true, white)))
                         .addItem(B::Sampler(0, materialSampler)),
                     nvrhi::ShaderType::AllGraphics);
            Graphics(shadowPass, "shadowVertex", "shadowPixel", shadowFb, true, false, "shaders/Scene.hlsl");
            shadowPasses.push_back(shadowPass);
        }
        commands->close();
        device->executeCommandList(commands);
        device->waitForIdle();
        printf("Sponza loaded: %zu triangles, %zu primitives\n", scene.vertices.size() / 15, scene.primitives.size());
    }
    bool KeyboardUpdate(int key, int scancode, int action, int mods) override
    {
        navigation.Key(key, scancode, action, mods);
        if (action == GLFW_PRESS)
        {
            if (key == GLFW_KEY_F && (!ImGui::GetCurrentContext() || !ImGui::GetIO().WantCaptureKeyboard))
                FireSmokeShot();
            if (key == GLFW_KEY_B)
                cubic = !cubic;
            if (key == GLFW_KEY_G)
                frost = !frost;
            if (key == GLFW_KEY_V)
            {
                const bool enabled = !HasVfxDraws();
                for (auto &a : actors)
                    if (a.type == avboit::ActorType::Distortion)
                        a.enabled = enabled;
                if (temporalAA)
                    temporalAA->Invalidate();
            }
            if (key == GLFW_KEY_SPACE)
                animate = !animate;
            if (key == GLFW_KEY_HOME)
                navigation.SetPose(useSponza ? F3{-.6f, 1.75f, 0} : F3{0, 0, 0});
        }
        return false;
    }
    bool MouseButtonUpdate(int button, int action, int mods) override
    {
        if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS)
            PickActor();
        navigation.Button(button, action, mods);
        return false;
    }
    bool MousePosUpdate(double x, double y) override
    {
        pointerX = x;
        pointerY = y;
        navigation.Mouse(x, y);
        return false;
    }
    void Animate(float elapsed) override
    {
        bool keyboardCaptured = false, mouseCaptured = false;
        if (ImGui::GetCurrentContext())
        {
            keyboardCaptured = ImGui::GetIO().WantCaptureKeyboard;
            mouseCaptured = ImGui::GetIO().WantCaptureMouse;
        }
        if (bakedSmoke && SmokePlayback().playing && !smokeFrames.empty())
        {
            float lastFrame = float(smokeFrames.size() - 1);
            SmokePlayback().frame = std::min(SmokePlayback().frame + std::min(elapsed, .1f) * smokeFps, lastFrame);
            if (SmokePlayback().frame >= lastFrame)
            {
                if (SmokePlayback().loop)
                    SmokePlayback().frame = 0.f;
                else
                    SmokePlayback().playing = false;
            }
        }
        if (gameplayGrenade && smokeFlowPlaying)
            smokeFlowTime += std::min(elapsed, .1f) * smokeFlowSpeed;
        smokeTrails.Tick(elapsed);
        if (gameplayGrenade && autoSmokeShots)
        {
            smokeShotTimer += std::min(elapsed, .1f);
            while (smokeShotTimer >= 1.f / smokeShotsPerSecond)
            {
                smokeShotTimer -= 1.f / smokeShotsPerSecond;
                FireSmokeShot(true);
            }
        }
        else
            smokeShotTimer = 0;
        if (animate)
            time += std::min(elapsed, .1f);
        navigation.Tick(elapsed, keyboardCaptured || actorGizmo.Active(), mouseCaptured || actorGizmo.Active());
    }
    void BackBufferResizing() override { displayPass.graphics = nullptr; }
    void BackBufferResized(uint32_t width, uint32_t height, uint32_t) override
    {
        // Defer allocation until Render; zero-size minimize events retain resources.
        if (!width || !height)
            return;
        windowWidth = width;
        windowHeight = height;
        SyncWindowSize();
    }
    void Render(nvrhi::IFramebuffer *framebuffer) override
    {
        // CPU pacing is outside the measured GPU interval; never busy-spin.
        if (fpsLimit > 0 && lastFrameStart.time_since_epoch().count())
        {
            auto interval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::duration<double>(1.0 / fpsLimit));
            std::this_thread::sleep_until(lastFrameStart + interval);
        }
        lastFrameStart = std::chrono::steady_clock::now();
        ApplyPendingUiChanges();
        if (benchmarkRequested)
        {
            benchmarkRequested = false;
            const bool oldAnimate = animate, oldOrder = animateOrder;
            animate = false;
            animateOrder = false;
            profilingEnabled = true;
            profilerDirty = true;
            ApplyPendingUiChanges();
            try
            {
                Benchmark(framebuffer, unsigned(std::clamp(interactiveBenchmarkFrames, 1, 600)),
                          csvPathUi[0] ? csvPathUi.data() : "native-benchmark-ui.csv",
                          "interactive fixed-camera; internal=" + std::to_string(Width) + "x" + std::to_string(Height));
                runtimeError.clear();
            }
            catch (const std::exception &e)
            {
                runtimeError = e.what();
            }
            animate = oldAnimate;
            animateOrder = oldOrder;
        }
        if (!displayPass.graphics)
            Graphics(displayPass, "fullscreenVertex", marchHeatmap ? "marchStepsPixel" : "displayPixel", framebuffer);
        commands->open();
        {
            using Stage = avboit::GpuProfiler;
            AVBOIT_GPU_SCOPE(commands, "AVBOIT Frame", profiler.Route(commands, Stage::Frame));
            {
                AVBOIT_GPU_SCOPE(commands, "Frame uploads");
                UpdateCamera();
            }
            {
                AVBOIT_GPU_SCOPE(commands, "Smoke capsule candidate LUT",
                                 profiler.Route(commands, Stage::SmokeTrailIndex));
                F3 low = {1e30f, 1e30f, 1e30f}, high = {-1e30f, -1e30f, -1e30f};
                bool anyVolume = false;
                for (const auto &volume : localVolumes)
                {
                    if (!volume.textured)
                        continue;
                    anyVolume = true;
                    auto basis = avboit::RotationBasis(volume.rotation);
                    for (unsigned axis = 0; axis < 3; ++axis)
                    {
                        float extent = 0;
                        for (unsigned j = 0; j < 3; ++j)
                            extent += std::abs(basis[j][axis]) * volume.extent[j];
                        low[axis] = std::min(low[axis], volume.center[axis] - extent);
                        high[axis] = std::max(high[axis], volume.center[axis] + extent);
                    }
                }
                if (!anyVolume)
                {
                    low = {0, 0, 0};
                    high = {1, 1, 1};
                }
                auto trails = gameplayGrenade ? smokeTrails.Pack() : avboit::SmokeTrails::GpuData{};
                smokeTrailLut.Record(commands, trails, low, high, smokeTrailReference, smokeTrailRebuild);
            }
            {
                AVBOIT_GPU_SCOPE(commands, "Shadow", profiler.Route(commands, Stage::Shadow));
                if (donutScene)
                {
                    donutScene->UpdateLights(time, navigation.Eye(), ActorLighting());
                    donutScene->RecordShadow(commands, redrawShadows);
                }
                for (unsigned actor = 0; actor < localVolumes.size(); ++actor)
                {
                    const auto &material = materials.entries[unsigned(vertices[localVolumeRecords[actor] + 1][3])];
                    for (unsigned c = 0; c < 3; ++c)
                        localVolumes[actor].extinction[c] = material.transmission[c];
                }
                std::vector<avboit::StressVolume> shadowVolumes;
                for (unsigned i = 0; i < localVolumes.size(); ++i)
                {
                    auto object =
                        std::find(objectFirstRecords.begin(), objectFirstRecords.end(), localVolumeRecords[i]);
                    if (object != objectFirstRecords.end() &&
                        actors[size_t(object - objectFirstRecords.begin())].enabled)
                        shadowVolumes.push_back(localVolumes[i]);
                }
                volumeLighting.Record(commands, donutScene ? donutScene->LightingData() : avboit::VolumeLightData{},
                                      shadowVolumes, smokeFlowTime, volumeScattering);
                // The current shadow casters, alpha masks and directional-light matrix
                // are static. Camera motion and transparent fixtures do not invalidate
                // this map. Init/scene rebuilding always resets shadowDirty.
                if (useSponza && !useDonutScene && (shadowDirty || redrawShadows))
                {
                    commands->clearDepthStencilTexture(shadowDepth, nvrhi::AllSubresources, true, 0, false, 0);
                    for (unsigned mesh = 0; mesh < shadowPasses.size(); ++mesh)
                        Draw(shadowPasses[mesh], shadowFb, scene.primitives[mesh].vertexCount);
                    shadowDirty = false;
                }
            }
            {
                AVBOIT_GPU_SCOPE(commands, "Opaque", profiler.Route(commands, Stage::Opaque));
                commands->clearTextureFloat(opaque, nvrhi::AllSubresources, nvrhi::Color(.025f, .04f, .06f, 80));
                commands->clearDepthStencilTexture(depth, nvrhi::AllSubresources, true, 0, false, 0);
                if (donutScene)
                    donutScene->Record(commands, opaqueFb, camera);
                for (unsigned mesh = 0; mesh < scenePasses.size(); ++mesh)
                    Draw(scenePasses[mesh], opaqueFb, scene.primitives[mesh].vertexCount);
                nvrhi::GraphicsState state;
                state.framebuffer = opaqueFb;
                state.bindings = {opaquePass.bindings};
                state.viewport.addViewportAndScissorRect(opaqueFb->getFramebufferInfo().getViewport());
                state.indexBuffer =
                    nvrhi::IndexBufferBinding().setBuffer(opaqueIndexBuffer).setFormat(nvrhi::Format::R32_UINT);
                for (const auto &draw : opaqueDraws)
                {
                    if (!actors[opaqueActors[draw.actor]].enabled)
                        continue;
                    char label[96];
                    snprintf(label, sizeof(label), "Opaque actor %u / material %u", draw.actor, draw.material);
                    AVBOIT_GPU_SCOPE(commands, label);
                    state.pipeline = opaqueMaterialPipelines.at(draw.material);
                    commands->setGraphicsState(state);
                    commands->drawIndexed(
                        nvrhi::DrawArguments().setStartIndexLocation(draw.firstIndex).setVertexCount(draw.indexCount));
                }
            }
            avboit::TransparencyFrame frame;
            frame.sparseBlur = sparseBlur;
            frame.cubic = cubic;
            frame.denseExtinction = denseExtinction;
            frame.lutMinFilter = lutMinFilter;
            frame.poisonExtinction = poisonExtinction;
            frame.interfaceDraws = interfaceDraws;
            frame.geometryDraws = geometryDraws;
            if (UseVsClassification() && uploadedSmokeFrame >= 0)
                frame.activeBrickCount = smokeFrames.at(uploadedSmokeFrame).back();
            frame.poisonResolve = poisonResolve;
            frame.zeroDepth = EffectiveZeroDepth();
            frame.lastBlurMip = maxBlurMip;
            if (HasVfxDraws())
            {
                for (const auto &actor : actors)
                    if (actor.type == avboit::ActorType::Distortion && actor.enabled)
                        frame.distortionBatches.push_back(actor.renderIndex);
            }
            transparency.Record(commands, frame,
                                [&](avboit::TransparencyPipeline::Stage stage, bool begin)
                                {
                                    static constexpr avboit::GpuProfiler::Stage profileStages[] = {
                                        Stage::Interface,
                                        Stage::Bounds,
                                        Stage::AdaptiveZ,
                                        Stage::PhysicalMask,
                                        Stage::ExtinctionClear,
                                        Stage::ExtinctionSplat,
                                        Stage::Integration,
                                        Stage::ZeroDepth,
                                        Stage::AccumulationClear,
                                        Stage::VolumeAccumulation,
                                        Stage::VolumeUpsample,
                                        Stage::BrickClassify,
                                        Stage::SlabDraw,
                                        Stage::Accumulation,
                                        Stage::Resolve,
                                        Stage::BlurBase,
                                        Stage::Blur,
                                        Stage::Composition,
                                        Stage::Vfx,
                                        Stage::VfxApply};
                                    profiler.Event(commands, profileStages[unsigned(stage)], begin);
                                });
            {
                AVBOIT_GPU_SCOPE(commands, "Temporal AA", profiler.Route(commands, Stage::TemporalAA));
                if (temporalAA)
                    temporalAA->Record(commands, camera);
            }
            {
                AVBOIT_GPU_SCOPE(commands, "Display / tone map", profiler.Route(commands, Stage::Display));
                F4 overlayData = {float(occupancyOverlay), occupancyOpacity,
                                        float(std::min(occupancySlice, int(depthBudget) - 1)),
                                        occupancyGrid ? 1.f : 0.f};
                if (marchHeatmap)
                {
                    overlayData = {-1, -1, 1, 1};
                    if (ImGui::GetCurrentContext())
                    {
                        const auto &io = ImGui::GetIO();
                        if (io.DisplaySize.x > 0 && io.DisplaySize.y > 0)
                            overlayData = {io.MousePos.x / io.DisplaySize.x, io.MousePos.y / io.DisplaySize.y,
                                           io.DisplaySize.x, io.DisplaySize.y};
                    }
                }
                if (marchHeatmap)
                {
                    const F4 settings[] = {overlayData, {float(showSkippedSteps), 0, 0, 0}};
                    commands->writeBuffer(occupancySettings, settings, sizeof(settings));
                }
                else
                    commands->writeBuffer(occupancySettings, overlayData.data(), sizeof(overlayData));
                Draw(displayPass, framebuffer, 3);
            }
        } // End every GPU scope while the command list is still open.
        commands->close();
        GetDevice()->executeCommandList(commands);
    }
    void Benchmark(nvrhi::IFramebuffer *framebuffer, unsigned frames, const std::string &path,
                   const std::string &metadata)
    {
        GetDevice()->waitForIdle();
        avboit::StablePowerState stablePower(GetDevice());
        auto drain = [&]()
        {
            GetDevice()->waitForIdle();
            profiler.Collect();
            GetDevice()->runGarbageCollection();
        };
        for (unsigned frame = 0; frame < 30; ++frame)
        {
            Render(framebuffer);
            if ((frame + 1) % avboit::GpuProfiler::RingSize == 0)
                drain();
        }
        drain();
        profiler.ResetSamples();
        for (unsigned frame = 0; frame < frames; ++frame)
        {
            Render(framebuffer);
            if ((frame + 1) % avboit::GpuProfiler::RingSize == 0)
                drain();
        }
        drain();
        profiler.ExportCsv(path, metadata + "; stable_power_state=1");
    }
    static void WriteRgb(const std::filesystem::path &path, const unsigned char *rgba, size_t pitch,
                         unsigned width, unsigned height)
    {
        std::ofstream file(path, std::ios::binary);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file << "P6\n" << width << " " << height << "\n255\n";
        std::vector<unsigned char> row(size_t(width) * 3);
        for (unsigned y = 0; y < height; ++y)
        {
            for (unsigned x = 0; x < width; ++x)
                std::copy_n(rgba + y * pitch + 4 * x, 3, row.data() + 3 * x);
            file.write(reinterpret_cast<const char *>(row.data()), row.size());
        }
    }
    void CaptureVdbMotion(nvrhi::IFramebuffer *framebuffer)
    {
        if (SmokeShaderMode() != 4 || smokeFrames.size() < 2)
            throw std::runtime_error("VDB motion preview requires an animated Q4 sequence");
        const auto eye = navigation.Eye();
        const auto forward = navigation.Forward();
        const float heading = std::atan2(forward[0], forward[2]);
        const float pitchAngle = std::asin(std::clamp(forward[1], -1.f, 1.f));
        auto *color = framebuffer->getDesc().colorAttachments[0].texture;
        const auto &desc = color->getDesc();
        auto staging = GetDevice()->createStagingTexture(desc, nvrhi::CpuAccessMode::Read);
        std::filesystem::create_directories("motion-preview");
        SmokePlayback().playing = SmokePlayback().loop = true;
        // Two seconds of continuous 60 Hz history, exported at 24 fps.
        unsigned written = 0;
        for (unsigned frame = 0; frame < 120; ++frame)
        {
            const float phase = float(frame) * (6.2831853f / 120.f);
            Animate(1.f / 60.f);
            navigation.SetPose({eye[0] + .28f * std::sin(phase), eye[1], eye[2] + .32f * (1.f - std::cos(phase))},
                               heading, pitchAngle);
            Render(framebuffer);
            if (frame != (written * 60u) / 24u)
                continue;
            commands->open();
            commands->copyTexture(staging, {}, color, {});
            commands->close();
            GetDevice()->executeCommandList(commands);
            GetDevice()->waitForIdle();
            size_t pitch = 0;
            auto pixels = static_cast<const unsigned char *>(
                GetDevice()->mapStagingTexture(staging, {}, nvrhi::CpuAccessMode::Read, &pitch));
            if (!pixels) throw std::runtime_error("Motion preview readback failed");
            WriteRgb(std::filesystem::path("motion-preview") / (std::to_string(written++) + ".ppm"),
                     pixels, pitch, desc.width, desc.height);
            GetDevice()->unmapStagingTexture(staging);
        }
    }
    void Capture(nvrhi::ITexture *texture, const char *path)
    {
        auto desc = texture->getDesc();
        auto staging = GetDevice()->createStagingTexture(desc, nvrhi::CpuAccessMode::Read);
        auto lutReadback = GetDevice()->createStagingTexture(lut->getDesc(), nvrhi::CpuAccessMode::Read);
        auto scheduleReadback = GetDevice()->createBuffer(nvrhi::BufferDesc()
                                                              .setByteSize(8)
                                                              .setCpuAccess(nvrhi::CpuAccessMode::Read)
                                                              .setInitialState(nvrhi::ResourceStates::CopyDest)
                                                              .setKeepInitialState(true));
        commands->open();
        commands->copyBuffer(scheduleReadback, 0, warp, 0, 8);
        commands->copyTexture(lutReadback, {}, lut, {});
        commands->copyTexture(staging, {}, texture, {});
        commands->close();
        GetDevice()->executeCommandList(commands);
        GetDevice()->waitForIdle();
        size_t pitch = 0;
        auto pixels = static_cast<const unsigned char *>(
            GetDevice()->mapStagingTexture(staging, {}, nvrhi::CpuAccessMode::Read, &pitch));
        if (!pixels)
            throw std::runtime_error("Readback failed");
        printf("Capture to %s, cwd %s\n", path, std::filesystem::current_path().string().c_str());
        printf("Interface submission: %u / %u vertices\n",
               allInterface ? transparentVertices : unsigned(interfaceIndices.size()), transparentVertices);
        printf("Interface actor draws: %u\n", unsigned(interfaceDraws.size()));
        WriteRgb(path, pixels, pitch, desc.width, desc.height);
        GetDevice()->unmapStagingTexture(staging);
        auto schedule =
            static_cast<const unsigned *>(GetDevice()->mapBuffer(scheduleReadback, nvrhi::CpuAccessMode::Read));
        if (!schedule)
            throw std::runtime_error("Blur schedule readback failed");
        printf("Gaussian: masked base, full-screen reductions; maximum active mip %u\n", maxBlurMip);
        printf("B prime: transparency tiles (64x64), zero-cleared; opaque fallback outside cache\n");
        unsigned validSlices = std::min(depthBudget, schedule[1] + 2);
        GetDevice()->unmapBuffer(scheduleReadback);
        size_t lutPitch = 0;
        auto lutBytes = static_cast<const char *>(
            GetDevice()->mapStagingTexture(lutReadback, {}, nvrhi::CpuAccessMode::Read, &lutPitch));
        if (!lutBytes)
            throw std::runtime_error("LUT readback failed");
        std::ofstream lutFile("native-lut.rgba8", std::ios::binary);
        if (!lutFile)
            throw std::runtime_error("LUT capture file open failed");
        unsigned header[3] = {volumeWidth, volumeHeight, validSlices};
        lutFile.write(reinterpret_cast<const char *>(header), sizeof(header));
        for (unsigned z = 0; z < validSlices; ++z)
            for (unsigned y = 0; y < volumeHeight; ++y)
                lutFile.write(lutBytes + (z * volumeHeight + y) * lutPitch, volumeWidth * 4);
        GetDevice()->unmapStagingTexture(lutReadback);
        printf("Captured %u valid transmittance LUT slices\n", validSlices);
        // Diagnostic capture only, outside GPU timing. Preserve signed half values
        // so additive VFX and depth rejection can be tested without tone mapping.
        auto vfxReadback = GetDevice()->createStagingTexture(transparency.Distortion().Output()->getDesc(),
                                                             nvrhi::CpuAccessMode::Read);
        commands->open();
        commands->copyTexture(vfxReadback, {}, transparency.Distortion().Output(), {});
        commands->close();
        GetDevice()->executeCommandList(commands);
        GetDevice()->waitForIdle();
        size_t vfxPitch = 0;
        auto vfxBytes = static_cast<const char *>(
            GetDevice()->mapStagingTexture(vfxReadback, {}, nvrhi::CpuAccessMode::Read, &vfxPitch));
        if (!vfxBytes)
            throw std::runtime_error("VFX readback failed");
        std::ofstream vfxFile("native-vfx.rg16f", std::ios::binary);
        if (!vfxFile)
            throw std::runtime_error("VFX capture file open failed");
        unsigned vfxSize[2] = {transparency.Distortion().Output()->getDesc().width,
                               transparency.Distortion().Output()->getDesc().height};
        vfxFile.write(reinterpret_cast<const char *>(vfxSize), sizeof(vfxSize));
        for (unsigned y = 0; y < vfxSize[1]; ++y)
            vfxFile.write(vfxBytes + y * vfxPitch, vfxSize[0] * 4);
        GetDevice()->unmapStagingTexture(vfxReadback);
        {
            // Diagnostic captures are outside rendering/timing.
            auto captureRaw =
                [&](nvrhi::ITexture *source, const char *filename, unsigned bytesPerPixel, unsigned slice = 0)
            {
                if (!source)
                    return;
                auto readback = GetDevice()->createStagingTexture(source->getDesc(), nvrhi::CpuAccessMode::Read);
                commands->open();
                nvrhi::TextureSlice subresource;
                subresource.arraySlice = slice;
                commands->copyTexture(readback, subresource, source, subresource);
                commands->close();
                GetDevice()->executeCommandList(commands);
                GetDevice()->waitForIdle();
                size_t rowPitch = 0;
                auto bytes = static_cast<const char *>(
                    GetDevice()->mapStagingTexture(readback, subresource, nvrhi::CpuAccessMode::Read, &rowPitch));
                if (!bytes)
                    throw std::runtime_error("Depth ABI readback failed");
                std::ofstream file(filename, std::ios::binary);
                if (!file)
                    throw std::runtime_error("Depth ABI capture open failed");
                unsigned size[2] = {source->getDesc().width, source->getDesc().height};
                file.write(reinterpret_cast<const char *>(size), sizeof(size));
                for (unsigned y = 0; y < size[1]; ++y)
                {
                    if (source->getDesc().format == nvrhi::Format::D32 && bytesPerPixel == 16)
                    {
                        const auto row = reinterpret_cast<const float *>(bytes + y * rowPitch);
                        for (unsigned x = 0; x < size[0]; ++x)
                        {
                            const float d = row[x];
                            F4 hit = d > 0.f ? F4{camera[5][1] / (d - camera[5][0]), 0, 0, 1} : F4{};
                            file.write(reinterpret_cast<const char *>(hit.data()), 16);
                        }
                    }
                    else
                        file.write(bytes + y * rowPitch, size[0] * bytesPerPixel);
                }
                GetDevice()->unmapStagingTexture(readback);
            };
            // Capture the source/mip producer rectangles for domain-aware checks.
            auto regionReadback = GetDevice()->createBuffer(nvrhi::BufferDesc()
                                                                .setByteSize(11 * 16)
                                                                .setCpuAccess(nvrhi::CpuAccessMode::Read)
                                                                .setInitialState(nvrhi::ResourceStates::CopyDest)
                                                                .setKeepInitialState(true));
            commands->open();
            commands->copyBuffer(regionReadback, 0, blurRectangles, 0, 11 * 16);
            commands->close();
            GetDevice()->executeCommandList(commands);
            GetDevice()->waitForIdle();
            const void *regionBytes = GetDevice()->mapBuffer(regionReadback, nvrhi::CpuAccessMode::Read);
            if (!regionBytes)
                throw std::runtime_error("Region capture mapping failed");
            {
                std::array<std::array<unsigned, 4>, 11> regions{};
                std::memcpy(regions.data(), regionBytes, sizeof(regions));
                for (auto &r : regions)
                    if (r[2] <= r[0] || r[3] <= r[1])
                        r = {};
                std::ofstream file("native-regions.u32", std::ios::binary);
                file.write(reinterpret_cast<const char *>(regions.data()), sizeof(regions));
            }
            GetDevice()->unmapBuffer(regionReadback);
            auto workMask = transparency.Gaussian().WorkMask();
            auto workReadback = GetDevice()->createBuffer(nvrhi::BufferDesc()
                                                              .setByteSize(workMask->getDesc().byteSize)
                                                              .setCpuAccess(nvrhi::CpuAccessMode::Read)
                                                              .setInitialState(nvrhi::ResourceStates::CopyDest)
                                                              .setKeepInitialState(true));
            commands->open();
            commands->copyBuffer(workReadback, 0, workMask, 0, workMask->getDesc().byteSize);
            commands->close();
            GetDevice()->executeCommandList(commands);
            GetDevice()->waitForIdle();
            const void *workBytes = GetDevice()->mapBuffer(workReadback, nvrhi::CpuAccessMode::Read);
            if (!workBytes)
                throw std::runtime_error("Tile mask capture mapping failed");
            {
                std::ofstream file("native-work-masks.u32", std::ios::binary);
                file.write(static_cast<const char *>(workBytes), workMask->getDesc().byteSize);
            }
            GetDevice()->unmapBuffer(workReadback);
            {
                std::ofstream file("native-work-layout.u32", std::ios::binary);
                const auto &layout = transparency.Gaussian().ScheduleLayout();
                for (unsigned stage = 0; stage < 11; ++stage)
                {
                    unsigned info[] = {layout.width[stage], layout.height[stage], layout.offset[stage],
                                       layout.capacity[stage]};
                    file.write(reinterpret_cast<char *>(info), sizeof(info));
                }
            }
            if (temporalAA)
                captureRaw(temporalAA->Output(), "native-taa.rgba16f", 8);
            captureRaw(transparency.Volume().ScreenTiles(), "native-screen-tiles.r32u", 4);
            captureRaw(composedHdr,
                       composedHdr->getDesc().format == nvrhi::Format::RGBA16_FLOAT ? "native-composition.rgba16f"
                                                                                    : "native-composition.r11g11b10",
                       composedHdr->getDesc().format == nvrhi::Format::RGBA16_FLOAT ? 8 : 4);
            auto captureBuffer = [&](nvrhi::IBuffer *source, const char *path)
            {
                auto readback = GetDevice()->createBuffer(nvrhi::BufferDesc()
                                                              .setByteSize(source->getDesc().byteSize)
                                                              .setCpuAccess(nvrhi::CpuAccessMode::Read)
                                                              .setInitialState(nvrhi::ResourceStates::CopyDest)
                                                              .setKeepInitialState(true));
                commands->open();
                commands->copyBuffer(readback, 0, source, 0, source->getDesc().byteSize);
                commands->close();
                GetDevice()->executeCommandList(commands);
                GetDevice()->waitForIdle();
                auto bytes = GetDevice()->mapBuffer(readback, nvrhi::CpuAccessMode::Read);
                if (!bytes)
                    throw std::runtime_error("Buffer capture mapping failed");
                std::ofstream file(path, std::ios::binary);
                file.write(static_cast<const char *>(bytes), source->getDesc().byteSize);
                GetDevice()->unmapBuffer(readback);
            };
            captureBuffer(volumeLighting.lights, "native-volume-lights.f32");
            if (donutScene && !localVolumes.empty() && sceneLighting.volumeShadows && !UseColumns())
                for (unsigned slice = 0; slice < 3; ++slice)
                {
                    const std::string suffix = std::to_string(slice);
                    captureRaw(volumeLighting.moments, ("native-light-moments-" + suffix + ".unorm16").c_str(), 8,
                               slice);
                    captureRaw(volumeLighting.opticalDepth, ("native-light-tau-" + suffix + ".f16").c_str(), 2, slice);
                }
            if (auto *args = transparency.Resolve().BrickDrawArgs())
                captureBuffer(args, "native-brick-draw-args.u32");
            if (auto *instances = transparency.Resolve().SlabInstances())
                captureBuffer(instances, "native-slab-list.u32");
            captureBuffer(warp, "native-warp.u32");
            captureBuffer(transparency.Volume().ZeroDrawArgs(), "native-zero-draw-args.u32");
            captureBuffer(transparency.Volume().ZeroCandidates(), "native-zero-candidates.u32");
            // Existing integration metadata, also consumed directly by the depth VS.
            captureRaw(transparency.Volume().ZeroSlice(), "native-zero-slice.r32u", 4);
            captureRaw(transparency.Interface().HardwareDepth(), "native-interface.rgba32f", 16);
            captureRaw(transparency.Interface().HardwareDepth(), "native-interface-depth.r32f", 4);
            captureRaw(transparency.Interface().TransmissionSigma(), "native-interface-surface.rgba16f", 8);
            captureRaw(transparency.Interface().Offset(), "native-interface-offset.rg16f", 4);
            captureRaw(transparency.Resolve().Background(), "native-background.rgba16f", 8);
            captureRaw(transparency.Gaussian().Output(), "native-frost-base.rgba16f", 8);
            captureRaw(transparency.Resolve().Numerator(), "native-numerator.raw", marchHeatmap ? 16 : halfAccumulation ? 8 : 4);
            if (marchHeatmap)
                captureRaw(transparency.Resolve().MarchCounters(), "native-march-counters.rgba32f", 16);
            captureRaw(transparency.Resolve().Denominator(), "native-denominator.raw", halfAccumulation ? 8 : 4);
            captureRaw(transparency.Resolve().TotalTau(), "native-total-tau.raw", halfAccumulation ? 8 : 4);
            captureRaw(transparency.Resolve().BackNumerator(), "native-back-numerator.raw", halfAccumulation ? 8 : 4);
            if (hardwareDepth)
            {
                captureRaw(depth, "native-depth.r32f", 4);
                captureRaw(opaque,
                           opaque->getDesc().format == nvrhi::Format::RGBA16_FLOAT ? "native-scene-color.rgba16f"
                                                                                   : "native-scene-color.r11g11b10",
                           opaque->getDesc().format == nvrhi::Format::RGBA16_FLOAT ? 8 : 4);
            }
        }
    }
};

// Test-only driver compiled in this translation unit to access the sample host.
#include "tests/ViewerSelfTests.inl"

static void CALLBACK ReportD3D12Message(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity,
                                        D3D12_MESSAGE_ID id, LPCSTR text, void *context)
{
    if (severity <= D3D12_MESSAGE_SEVERITY_WARNING)
        fprintf(stderr, "D3D12 %s #%u: %s\n", severity <= D3D12_MESSAGE_SEVERITY_ERROR ? "error" : "warning",
                static_cast<unsigned>(id), text);
    if (severity <= D3D12_MESSAGE_SEVERITY_ERROR)
        ++*static_cast<std::atomic<unsigned> *>(context);
}

int main(int argc, const char **argv)
{
    avboit::ViewerOptions options;
    try
    {
        options = avboit::ParseViewerOptions(argc, argv);
    }
    catch (const std::exception &error)
    {
        fprintf(stderr, "%s\nUse --help for available options.\n", error.what());
        return 2;
    }
    if (options.help)
    {
        printf("%s", avboit::ViewerHelp());
        return 0;
    }
    const auto &o = options;
    if (o.gpuValidation)
        std::setvbuf(stdout, nullptr, _IONBF, 0);

    log::ConsoleApplicationMode();
    std::atomic<unsigned> validationErrors{0};
    auto previousLogger = log::GetCallback();
    log::SetCallback(
        [&](log::Severity severity, const char *message)
        {
            if (severity >= log::Severity::Error)
                ++validationErrors;
            previousLogger(severity, message);
        });
    glfwSetErrorCallback([](int code, const char *message) { fprintf(stderr, "GLFW %d: %s\n", code, message); });

    auto manager = std::unique_ptr<app::DeviceManager>(app::DeviceManager::Create(nvrhi::GraphicsAPI::D3D12));
    app::DeviceCreationParameters params;
    params.backBufferWidth = 1280;
    params.backBufferHeight = 768;
    // displayPixel already applies the transfer curve; avoid a second sRGB encode.
    params.swapChainFormat = nvrhi::Format::RGBA8_UNORM;
    params.enableNvrhiValidationLayer = true;
    params.enableDebugRuntime = o.gpuValidation;
    params.enableGPUValidation = o.gpuValidation;
    bool created = o.headless ? manager->CreateHeadlessDevice(params)
                              : manager->CreateWindowDeviceAndSwapChain(params, "AVBOIT experiment - DX12");
    if (!created)
    {
        log::ResetCallback();
        return 1;
    }

    int result = 0;
    nvrhi::RefCountPtr<ID3D12InfoQueue1> infoQueue;
    DWORD callbackCookie = 0;
    bool callbackRegistered = false;
    auto *native = static_cast<ID3D12Device *>(manager->GetDevice()->getNativeObject(nvrhi::ObjectTypes::D3D12_Device));
    try
    {
        if (o.gpuValidation)
        {
            if (FAILED(native->QueryInterface(IID_PPV_ARGS(&infoQueue))) ||
                FAILED(infoQueue->RegisterMessageCallback(ReportD3D12Message, D3D12_MESSAGE_CALLBACK_FLAG_NONE,
                                                          &validationErrors, &callbackCookie)))
                throw std::runtime_error("D3D12 validation diagnostics unavailable. Install Windows Graphics Tools.");
            callbackRegistered = true;
            fprintf(stderr, "D3D12 GPU validation on %s\n", manager->GetRendererString());
        }
        printf("Device ready, headless=%d\n", o.headless);
        NativeViewer viewer(manager.get());
        viewer.SetFpsLimit(o.fpsLimit);
        viewer.SetTileResolve(o.tileResolve);
        viewer.SetRefraction(o.planarIor, o.sphereIor, o.refractionStrength, o.normalSphere);
        viewer.SetStress(o.stressPreset, o.fixtureTime);
        viewer.SetSponzaPath(o.sponzaAssetPath);
        viewer.SetCsvPath(o.benchmarkPath);
        viewer.SetFrostChain(o.frostMipCount);
        viewer.SetFrostDetailRadius(o.frostDetailRadius);
        viewer.SetFrostNormalTiling(o.frostNormalTiling);
        viewer.SetLutMinFilter(o.lutMinFilter);
        viewer.SetLutMinRetain(o.lutMinRetain);
        viewer.SetLutIgn(o.lutIgn, o.lutJitterStrength);
        viewer.SetLutPlane(o.lutPlane);
        viewer.SetSparseBlur(o.sparseBlur);
        viewer.SetCubicTrilinear(o.cubicTrilinear);
        viewer.SetPoisonResolve(o.poisonResolve);
        viewer.SetVfxMaterial(o.vfxMode, o.vfxStrength, o.vfxLayers);
        viewer.SetVolumeScale(o.volumeScale);
        viewer.SetDepthBudget(o.depthBudget, o.fixedDepth);
        viewer.SetCompactOptions(o.halfComposition, o.fullVfx, o.allInterface);
        viewer.SetZeroOptions(o.zeroDepth, o.mirrorBlur);
        viewer.SetBackgroundOptions(o.qBound, o.protectBackground, o.backgroundThreshold, o.zeroTShortcut);
        viewer.SetPrecisionAndOrder(o.halfAccumulation, o.submissionOrder, o.orderSeed);
        viewer.SetRedrawShadows(o.redrawShadows);
        viewer.SetFixtureOptions(o.emissiveBalls, o.showSmoke, o.glassSphere, o.rgbGlass, o.sphereRoughness);
        viewer.SetProfilingOptions(o.detailedProfiling, o.benchmarkFrames > 0 || !o.headless || o.uiCapture);
        viewer.SetExtinctionOptions(o.denseExtinction, o.poisonExtinction, o.slopeSplat);
        viewer.SetRenderSize(o.renderWidth, o.renderHeight);
        viewer.SetFollowWindow(o.followWindow);
        viewer.SetHardwareDepth(o.hardwareDepth);
        viewer.SetDonutScene(o.donutScene);
        viewer.SetSceneLighting(o.sunIntensity, o.spotIntensity, o.volumeShadows);
        viewer.SetVolumeResolution(o.lowResolutionVolumes, o.temporalVolumeDithering);
        viewer.SetTaa(o.taa);
        viewer.SetStochasticSmokeFilter(o.stochasticSmokeFilter);
        viewer.SetQuadVolumeT(o.quadVolumeT, o.eightVolumeT);
        viewer.SetVdbMode(o);
        viewer.SetVolumeViews(o.vdbProxyStencil, o.vdbRayHull, o.vdbCompute, o.vdbNearRayLod, o.vdbQuarterReference, o.vdbSharedLighting, o.marchHeatmap, o.showSkippedSteps);
        viewer.SetAccumulationAudit(o.accumulationAudit);
        viewer.SetVolumeLutSkip(o.volumeLutSkip, o.volumeMarchStats, o.volumeReferenceSampling);
        viewer.SetInitialVolumeExtinction(o.initialVolumeExtinction);
        viewer.SetDirectionalLighting(o.vdbColumns, o.directionalGi, o.volumeGiIntensity);
        viewer.SetVdbStack(o.vdbStack);
        viewer.SetVolumeScattering(o.volumeScatteringOctaves);
        viewer.SetInitialShellOffset(o.shellOffsetBins);
        viewer.SetFlattenShell(o.flattenShell);
        viewer.SetMagazineOrdering(o.magazineOrdering, o.groupWeightStrength, o.groupDepthRange);
        viewer.SetMagazineNeighbours(o.magazineNeighbours);
        viewer.SetGameplayGrenade(o.gameplayGrenade, o.grenadeStorage, o.grenadeSkip);
        viewer.SetBakedSmoke(o.bakedSmoke, o.smokeMask, o.smokeDoorOpen, o.smokeAo);
        viewer.SetSmokeAnimation(o.smokeFrame, o.smokeSequencePath, o.playSmoke);
        viewer.SetVolumeMarch(o.volumeStepSpecified, o.volumeStepSize, o.volumeLowT, o.volumeStepScale, o.volumeMaxSteps, o.volumeEarlyOut);
        viewer.SetCalibration(o.calibrationBoard, o.emissiveGain);
        viewer.SetEmissiveFront(o.emissiveFront);
        viewer.SetOccupancyOverlay(o.occupancyOverlay, o.occupancySlice);
        auto configureCamera = [&](unsigned preset)
        { viewer.Configure(o.cubic, o.frost, o.sponza, o.vfx, o.behind, o.fullBlur, preset, o.sigmaLimit); };
        configureCamera(o.cameraPreset);
        viewer.Init();
        viewer.SetSmokeTrailComparison(o.smokeTrailReference, o.smokeTrailRebuild);
        viewer.SetSmokeShotPreview(o.smokeShots, o.smokeShotRadius);
        printf("Renderer initialized\n");

        std::unique_ptr<avboit::ViewerUi> gui;
        if (!o.headless || o.uiCapture)
            gui = std::make_unique<avboit::ViewerUi>(manager.get(), [&viewer]() { viewer.DrawUi(); });

        if (o.headless)
        {
            auto device = manager->GetDevice();
            auto texture = device->createTexture(nvrhi::TextureDesc()
                                                     .setWidth(o.uiCapture ? 1280 : o.renderWidth)
                                                     .setHeight(o.uiCapture ? 768 : o.renderHeight)
                                                     .setFormat(nvrhi::Format::RGBA8_UNORM)
                                                     .setIsRenderTarget(true)
                                                     .setInitialState(nvrhi::ResourceStates::RenderTarget)
                                                     .setKeepInitialState(true));
            auto framebuffer = device->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(texture));
            viewer.BackBufferResized(texture->getDesc().width, texture->getDesc().height, 1);
            if (o.actorEditorTest)
                viewer.TestActorEditing(framebuffer);
            if (o.taa)
                viewer.TestTemporalAA(framebuffer, o.volumeUpsampleTest);
            // Warm a different view first, exposing stale sparse resources after camera changes.
            configureCamera(o.cameraPreset == 6 ? 0 : (o.cameraPreset + 2) % 6);
            viewer.Render(framebuffer);
            configureCamera(o.cameraPreset);
            for (int frame = 0; frame < (o.taa ? 32 : 3); ++frame)
            {
                viewer.Render(framebuffer);
                printf("Rendered %d\n", frame);
            }

            if (o.benchmarkFrames)
            {
                std::string metadata = "adapter=" + std::string(manager->GetRendererString()) +
                                       "; internal=" + std::to_string(o.renderWidth) + "x" +
                                       std::to_string(o.renderHeight) + "; command=";
                for (int arg = 1; arg < argc; ++arg)
                    metadata += std::string(argv[arg]) + " ";
                viewer.Benchmark(framebuffer, o.benchmarkFrames, o.benchmarkPath, metadata);
            }
            if (o.uiCapture)
            {
                for (unsigned frame = 0; frame < 60; ++frame)
                {
                    viewer.Render(framebuffer);
                    device->waitForIdle();
                    gui->Animate(1.f / 60.f);
                    gui->Render(framebuffer);
                    if (gui->ErrorCount())
                        throw std::runtime_error("ImGui reported errors during UI capture");
                }
            }
            if (o.uiSelfTest)
                viewer.TestUiInteractions(*gui, framebuffer);
            viewer.Capture(texture, "native-raster.ppm");
            if (o.vdbMotionPreview) viewer.CaptureVdbMotion(framebuffer);
        }
        else
        {
            manager->AddRenderPassToBack(&viewer);
            manager->AddRenderPassToBack(gui.get());
            if (o.gpuValidation)
                manager->m_callbacks.afterPresent = [reported = false](app::DeviceManager &, uint32_t) mutable
                {
                    if (!reported)
                        fprintf(stderr, "D3D12 validation: first Present returned\n");
                    reported = true;
                };
            manager->RunMessageLoop();
            manager->RemoveRenderPass(gui.get());
            manager->RemoveRenderPass(&viewer);
        }
        manager->GetDevice()->waitForIdle();
    }
    catch (const std::exception &error)
    {
        fprintf(stderr, "%s\n", error.what());
        result = 1;
    }
    const HRESULT removed = native->GetDeviceRemovedReason();
    if (FAILED(removed))
    {
        fprintf(stderr, "D3D12 device removed on %s: 0x%08lX\n", manager->GetRendererString(),
                static_cast<unsigned long>(removed));
        result = 1;
    }
    if (callbackRegistered)
        infoQueue->UnregisterMessageCallback(callbackCookie);
    infoQueue = nullptr;
    manager->Shutdown();
    if (validationErrors)
        result = 1;
    log::ResetCallback();
    return result;
}
