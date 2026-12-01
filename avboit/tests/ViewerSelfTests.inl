// SPDX-License-Identifier: MIT
// UI/resource integration tests; deliberately separate from frame rendering.
// Included after the NativeViewer definition in sample/NativeViewer.cpp.
void NativeViewer::TestUiInteractions(avboit::ViewerUi &ui, nvrhi::IFramebuffer *framebuffer)
{
    auto pump = [&]()
    {
        Render(framebuffer);
        GetDevice()->waitForIdle();
        ui.Animate(1.f / 60.f);
        ui.Render(framebuffer);
        if (ui.ErrorCount())
            throw std::runtime_error("ImGui reported errors during UI interaction test");
    };
    auto click = [&](const ImVec2 &position)
    {
        // Controls can move below the viewport as quality options grow.
        if (position.y > ImGui::GetIO().DisplaySize.y - 70 || position.y < 65)
        {
            uiScrollRequest = position.y - ImGui::GetIO().DisplaySize.y * .5f;
            pump();
            pump();
        }
        auto &io = ImGui::GetIO();
        io.AddMousePosEvent(position.x, position.y);
        pump();
        io.AddMouseButtonEvent(0, true);
        pump();
        io.AddMouseButtonEvent(0, false);
        pump();
        pump();
    };
    auto chooseTab = [&](unsigned index)
    {
        uiScrollRequest = -100000;
        pump();
        pump();
        click(uiTabs[index]);
    };
    if (stressPreset == 24 && bakedSmoke)
    {
        for (unsigned choice : {24u, JangaFxDemo})
        {
            if (choice == JangaFxDemo && !std::filesystem::exists(JangaFxSequence()))
                continue;
            click(uiDemoCase);
            click(uiDemoChoices[choice]);
            if (CurrentDemoCase() != choice || selectedActor < 0 || !actors[selectedActor].vdb)
                throw std::runtime_error("VDB preset did not create and select its actor");
            auto &state = *actors[selectedActor].vdb;
            if (!state.playing || volumeSequence.frames.empty())
                throw std::runtime_error("VDB preset did not start playback");
            state.frame = 40.f;
            Animate(1.f / 60.f);
            if (state.frame <= 40.f && volumeSequence.frames.size() > 42)
                throw std::runtime_error("VDB actor did not advance");
            state.playing = false;
            const float paused = state.frame;
            Animate(1.f / 60.f);
            if (state.frame != paused)
                throw std::runtime_error("Paused VDB actor advanced");
            state.frame = std::min(80.f, float(volumeSequence.frames.size() - 1));
            if (choice == JangaFxDemo && SmokeShaderMode() == 4)
            {
                const auto original = std::filesystem::path(state.asset);
                if (volumeSequence.lodCount == 2)
                {
                    chooseTab(2);
                    const float frame = state.frame;
                    const int selection = selectedActor;
                    for (unsigned grid : {64u, 128u})
                    {
                        click(uiHalfVoxel);
                        click(uiVolumeLods[grid == 64 ? 1 : 0]);
                        if (selectedActor != selection || SmokePlayback().frame != frame || SmokePlayback().playing ||
                            volumeSequence.frames.front()[1] != grid || uploadedSmokeFrame != int(frame))
                            throw std::runtime_error("Actor voxel switch lost its grid, selection or playback position");
                    }
                }
                chooseTab(2);
                for (auto mode : {VdbMode::Detailed, VdbMode::Smooth})
                {
                    click(uiVdbMode);
                    click(uiVdbModeChoices[int(mode)]);
                    if (vdbMode != mode || volumeStepSize != avboit::SamplingFor(vdbBudget).stepMeters ||
                        SmokePlayback().playing)
                        throw std::runtime_error("VDB mode switch lost its selection, ray step or playback state");
                }
                for (unsigned index : {0u, 2u, 1u})
                {
                    chooseTab(2);
                    const float frame = SmokePlayback().frame;
                    click(uiQualityPresets[index]);
                    if (!MatchesQualityPreset(qualityPresets[index]) || SmokePlayback().frame != frame ||
                        SmokePlayback().playing ||
                        transparency.Gaussian().Output()->getDesc().mipLevels != frostMipCount ||
                        bool(volumeSequence.columns.texture) != NeedColumns())
                        throw std::runtime_error("Quality preset failed to apply or changed VDB playback");
                    if (index == 2)
                    {
                        if (!lowResolutionVolumes || vdbMode != VdbMode::Detailed || detailedCheapMaxT != .50f)
                            throw std::runtime_error("High must use half-resolution Detailed with a 0.50 cheap threshold");
                        click(uiDetailedCheapT);
                        if (detailedCheapMaxT <= .50f || camera[14][0] != detailedCheapMaxT ||
                            MatchesQualityPreset(qualityPresets[index]))
                            throw std::runtime_error("Detailed threshold did not update brick classification");
                        click(uiQualityPresets[index]);
                        if (detailedCheapMaxT != .50f)
                            throw std::runtime_error("High did not restore the Detailed threshold");
                    }
                }
                click(uiCubic);
                for (const auto &p : qualityPresets)
                    if (MatchesQualityPreset(p))
                        throw std::runtime_error("Manual frost override still matches a preset");
                chooseTab(2);
                click(uiQualityPresets[1]);
                printf("Low, High, Medium and Custom quality controls passed\n");
            }
            chooseTab(0);
            pump();
        }
        Capture(framebuffer->getDesc().colorAttachments[0].texture, "jangafx-actor.ppm");
        printf("VDB preset and actor playback tests passed\n");
        return;
    }
    auto checkCompactResources = [&]()
    {
        if (transparency.Zero().Depth() != depth.Get())
            throw std::runtime_error("Zero-T allocated separate scene depth");
        const auto &apply = transparency.DistortionApply();
        if (apply.Enabled() != HasVfxDraws() ||
            (!HasVfxDraws() && apply.Output() != transparency.Composition().Output()) ||
            apply.Output()->getDesc().format != transparency.Composition().Output()->getDesc().format)
            throw std::runtime_error("VFX HDR composition allocation mismatch");
        const auto chain = avboit::FrostChain::Make(Width, Height, frostMipCount);
        const auto &pyramid = transparency.Gaussian().Output()->getDesc();
        if (transparency.Resolve().Background() == transparency.Gaussian().Output() ||
            transparency.Resolve().Background()->getDesc().mipLevels != 1 || pyramid.mipLevels != frostMipCount ||
            pyramid.width != chain.width || pyramid.height != chain.height)
            throw std::runtime_error("Fixed-screen frost/sharp source allocation mismatch");
        const auto &vfxDesc = transparency.Distortion().Output()->getDesc();
        if (vfxDesc.width != (fullVfx ? Width : (Width + 1) / 2) ||
            vfxDesc.height != (fullVfx ? Height : (Height + 1) / 2))
            throw std::runtime_error("VFX resolution mismatch");
        if (transparency.Composition().Output()->getDesc().format !=
            ((halfComposition || !hardwareDepth) ? nvrhi::Format::RGBA16_FLOAT : nvrhi::Format::R11G11B10_FLOAT))
            throw std::runtime_error("Composition precision mismatch");
    };
    bool initialCubic = cubic, initialFrost = frost, initialSmoke = showSmoke;
    unsigned initialObjects = objectCount;
    unsigned initialScale = volumeScale;
    Render(framebuffer);
    Capture(framebuffer->getDesc().colorAttachments[0].texture, "quality-before.ppm");
    const unsigned initialWidth = Width, initialHeight = Height;
    const nvrhi::BufferHandle initialVertices = vertexBuffer, initialMaterials = materialBuffer,
                              initialBounds = boundsBuffer, initialCamera = cameraBuffer;
    const auto initialMaterialEntries = materials.entries.size();
    const bool initialFollow = followWindow;
    const unsigned originalWindowWidth = windowWidth, originalWindowHeight = windowHeight;
    followWindow = true;
    for (const auto size : std::array<std::array<unsigned, 2>, 3>{{{777, 433}, {319, 257}, {1001, 563}}})
    {
        BackBufferResizing();
        BackBufferResized(size[0], size[1], 1);
        pump();
        checkCompactResources();
        const auto &target = transparency.Composition().Output()->getDesc();
        if (target.width != avboit::AlignRenderDimension(size[0]) ||
            target.height != avboit::AlignRenderDimension(size[1]))
            throw std::runtime_error("Window-follow resource size mismatch");
    }
    BackBufferResized(0, 0, 1);
    pump();
    if (Width != 1004 || Height != 564)
        throw std::runtime_error("Minimize changed render size");
    BackBufferResized(4096, 2304, 1);
    pump();
    if (Width != 2048 || Height != 1152)
        throw std::runtime_error("Window-follow cap changed aspect ratio");
    followWindow = false;
    BackBufferResized(701, 401, 1);
    pump();
    if (Width != 2048 || Height != 1152)
        throw std::runtime_error("Fixed resolution followed window");
    windowWidth = originalWindowWidth;
    windowHeight = originalWindowHeight;
    followWindow = initialFollow;
    for (const auto size :
         std::array<std::array<unsigned, 2>, 3>{{{513, 321}, {959, 575}, {initialWidth, initialHeight}}})
    {
        SetRenderSize(size[0], size[1]);
        rebuildRequested = true;
        preserveMaterialsOnRebuild = true;
        pump();
        const auto &image = transparency.Composition().Output()->getDesc();
        const auto &pyramid = transparency.Gaussian().Output()->getDesc();
        unsigned tiles =
            ((Width + volumeScale * 8 - 1) / (volumeScale * 8)) * ((Height + volumeScale * 8 - 1) / (volumeScale * 8));
        if (image.width != Width || image.height != Height ||
            pyramid.width != avboit::FrostChain::Make(Width, Height, frostMipCount).width ||
            pyramid.height != avboit::FrostChain::Make(Width, Height, frostMipCount).height ||
            masks->getDesc().byteSize != (2048 + tiles * 128) * 4)
            throw std::runtime_error("Live internal resolution rebuild failed");
    }

    const bool originalFullVfx = fullVfx, originalHalfComposition = halfComposition;
    std::vector<bool> originalActorEnabled;
    for (const auto &a : actors)
        originalActorEnabled.push_back(a.enabled);
    for (bool enabled : {false, true})
        for (unsigned layers : {0u, 1u, 2u, 3u})
        {
            for (auto &a : actors)
                if (a.type == avboit::ActorType::Distortion)
                    a.enabled = enabled && (layers & (1u << a.renderIndex));
            pump();
            checkCompactResources();
        }
    for (unsigned i = 0; i < actors.size(); ++i)
        actors[i].enabled = originalActorEnabled[i];
    pump();
    checkCompactResources();
    for (bool value : {true, false})
    {
        fullVfx = value;
        halfComposition = value;
        rebuildRequested = true;
        preserveMaterialsOnRebuild = true;
        pump();
        checkCompactResources();
    }
    fullVfx = originalFullVfx;
    halfComposition = originalHalfComposition;
    rebuildRequested = true;
    preserveMaterialsOnRebuild = true;
    pump();
    checkCompactResources();
    const unsigned originalMipCount = frostMipCount;
    const float originalSigma = maxFrostSigma;
    for (float sigma : {0.f, 6.f, 12.f, 24.f, originalSigma})
    {
        maxFrostSigma = sigma;
        pump();
        const auto chain = avboit::FrostChain::Make(Width, Height, frostMipCount);
        if (maxBlurMip >= chain.mipCount || camera[4][0] > sigma || (sigma == 0 && camera[4][0] != 0))
            throw std::runtime_error("Live frost sigma/mip selection mismatch");
    }
    maxFrostSigma = originalSigma;
    pump();
    chooseTab(2);
    click(uiMipHigh);
    if (frostMipCount != 5)
        throw std::runtime_error("ImGui mip slider high endpoint failed");
    click(uiMipLow);
    if (frostMipCount != 3)
        throw std::runtime_error("ImGui mip slider low endpoint failed");
    for (unsigned count : {5u, 4u, 3u, originalMipCount})
    {
        frostMipCount = count;
        rebuildRequested = true;
        preserveMaterialsOnRebuild = true;
        pump();
        checkCompactResources();
    }
    auto stableTargets = [&]()
    {
        return std::vector<nvrhi::TextureHandle>{transparency.Interface().TransmissionSigma(),
                                                 transparency.Interface().Offset(),
                                                 transparency.Interface().HardwareDepth(),
                                                 transparency.Gaussian().Output(),
                                                 transparency.Composition().Output(),
                                                 transparency.Composition().Temporary(),
                                                 transparency.Distortion().Output()};
    };
    const auto targetsBeforeVolumeChange = stableTargets();
    const bool originalFixed = fixedDepth;
    for (bool fixed : {true, false, originalFixed})
    {
        fixedDepth = fixed;
        rebuildRequested = true;
        preserveMaterialsOnRebuild = true;
        pump();
    }
    const unsigned originalBudget = depthBudget;
    for (unsigned budget : {16u, 32u, 64u, 128u, originalBudget})
    {
        depthBudget = budget;
        rebuildRequested = true;
        preserveMaterialsOnRebuild = true;
        pump();
        const auto &volume = transparency.Volume();
        if (volume.Transmittance()->getDesc().depth != budget ||
            volume.PackedExtinction()->getDesc().byteSize !=
                uint64_t(volumeWidth) * volumeHeight * (budget / 4 + budget) * 4)
            throw std::runtime_error("Depth budget resource allocation mismatch");
    }
    for (unsigned scale : {2u, 8u, initialScale})
    {
        // Reference resolutions remain available to automated tests, not the UI.
        volumeScale = scale;
        rebuildRequested = preserveMaterialsOnRebuild = true;
        pump();
        if (volumeScale != scale || lut->getDesc().width != (Width + scale - 1) / scale ||
            physicalMasks->getDesc().byteSize !=
                ((Width + scale * 8 - 1) / (scale * 8)) * ((Height + scale * 8 - 1) / (scale * 8)) * 8 * 4)
            throw std::runtime_error("Extinction reference resolution rebuild failed");
    }
    const auto targetsAfterVolumeChange = stableTargets();
    for (size_t i = 0; i < targetsBeforeVolumeChange.size(); ++i)
        if (targetsBeforeVolumeChange[i].Get() != targetsAfterVolumeChange[i].Get())
            throw std::runtime_error("Volume quality reallocated unrelated full-resolution targets");
    if (vertexBuffer.Get() != initialVertices.Get() || materialBuffer.Get() != initialMaterials.Get() ||
        boundsBuffer.Get() != initialBounds.Get() || cameraBuffer.Get() != initialCamera.Get() ||
        materials.entries.size() != initialMaterialEntries)
        throw std::runtime_error("Quality changes rebuilt scene buffers");
    Render(framebuffer);
    Capture(framebuffer->getDesc().colorAttachments[0].texture, "quality-after.ppm");
    {
        std::ifstream before("quality-before.ppm", std::ios::binary), after("quality-after.ppm", std::ios::binary);
        const std::string a((std::istreambuf_iterator<char>(before)), std::istreambuf_iterator<char>());
        const std::string b((std::istreambuf_iterator<char>(after)), std::istreambuf_iterator<char>());
        if (a.empty() || a != b)
            throw std::runtime_error("Quality round trip changed the restored image");
    }
    const bool initialSlope = slopeSplat;
    for (bool expected : {!initialSlope, initialSlope})
    {
        slopeSplat = expected;
        pump();
        if (slopeSplat != expected || camera[9][0] != float(expected) || vertexBuffer != initialVertices ||
            boundsBuffer != initialBounds)
            throw std::runtime_error("Slope splat reference changed scene data");
    }
    chooseTab(2);
    click(uiCubic);
    if (cubic == initialCubic)
        throw std::runtime_error("ImGui cubic toggle failed");
    chooseTab(0);
    click(uiSharedMaterials);
    const float initialTiling = frostNormalTiling;
    click(uiFrostTiling);
    if (frostNormalTiling == initialTiling || camera[9][2] != frostNormalTiling || vertexBuffer != initialVertices ||
        materialBuffer != initialMaterials)
        throw std::runtime_error("ImGui normal tiling did not update live or rebuilt scene data");
    frostNormalTiling = initialTiling;
    click(uiSharedMaterials);
    bool initialSparse = sparseBlur;
    sparseBlur = !sparseBlur;
    pump();
    if (sparseBlur == initialSparse)
        throw std::runtime_error("Sparse blur reference toggle failed");
    sparseBlur = !sparseBlur;
    pump();
    if (sparseBlur != initialSparse)
        throw std::runtime_error("Dense blur reference restore failed");
    frost = !frost;
    pump();
    if (frost == initialFrost)
        throw std::runtime_error("ImGui frost toggle failed");
    chooseTab(0);
    click(uiFixtureControls);
    click(uiSmoke);
    if (showSmoke == initialSmoke || int(objectCount) != int(initialObjects) + (initialSmoke ? -8 : 8))
        throw std::runtime_error("ImGui fixture change did not apply immediately");
    showProfilerWindow = true;
    pump();
    click(uiProfile);
    if (profiler.ActiveStages() != 0)
        throw std::runtime_error("ImGui profiling disable failed");
    click(uiProfile);
    if (profiler.ActiveStages() == 0)
        throw std::runtime_error("ImGui profiling enable failed");
    frost = !frost;
    pump();
    if (frost != initialFrost)
        throw std::runtime_error("ImGui frost restore failed");
    showProfilerWindow = false;
    chooseTab(3);
    const int originalOverlay = occupancyOverlay, originalSlice = occupancySlice;
    const auto overlayTargets = stableTargets();
    uiScrollRequest = -100000;
    pump();
    pump();
    for (int mode : {1, 2, 3, 4, 5, 6, 7, 0, originalOverlay})
    {
        click(uiOccupancy);
        click(uiOccupancyChoices[mode]);
        if (occupancyOverlay != mode || rebuildRequested)
            throw std::runtime_error("Live occupancy overlay switch failed");
        const auto currentTargets = stableTargets();
        for (size_t i = 0; i < overlayTargets.size(); ++i)
            if (overlayTargets[i].Get() != currentTargets[i].Get())
                throw std::runtime_error("Debug overlay recreated rendering targets");
        if (mode == 7)
        {
            occupancySlice = int(depthBudget) - 1;
            pump();
            occupancySlice = originalSlice;
        }
    }
    chooseTab(0);
    TestMaterialEdits(framebuffer);
    SelectActor(0);
    pump();
    if (selectedActor != 0 || selectedMaterial != int(objectMaterials[0]))
        throw std::runtime_error("Actor selection did not open its material");
    // Exercise the overlay with real ImGui input events, including an Escape
    // rollback. Render updates run between every event, as during an actual drag.
    const bool oldGizmo = showActorGizmo, oldRotate = rotateActorGizmo;
    const auto oldRotation = actors[0].rotation;
    showActorGizmo = rotateActorGizmo = true;
    actorGizmo.Reset();
    pump();
    auto center = ActorCenter(0);
    auto eye = navigation.Eye(), right = navigation.Right(), up = navigation.Up(), forward = navigation.Forward();
    auto dot = [](F3 a, F3 b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    F3 delta;
    for (unsigned c = 0; c < 3; ++c)
        delta[c] = center[c] - eye[c];
    const auto display = ImGui::GetIO().DisplaySize;
    float radius = dot(delta, forward) * (2.f * .57735027f) * 80.f / display.y;
    auto point = [&](float angle)
    {
        F3 d = delta;
        d[0] += radius * std::cos(angle);
        d[1] += radius * std::sin(angle);
        float z = dot(d, forward);
        return ImVec2((dot(d, right) / (z * (float(Width) / Height) * .57735027f) * .5f + .5f) * display.x,
                      (.5f - dot(d, up) / (z * .57735027f) * .5f) * display.y);
    };
    auto &gizmoIo = ImGui::GetIO();
    auto start = point(.7f), finish = point(1.2f);
    gizmoIo.AddMousePosEvent(start.x, start.y);
    pump();
    gizmoIo.AddMouseButtonEvent(0, true);
    pump();
    if (!actorGizmo.Active())
        throw std::runtime_error("Rotation ring did not capture mouse drag");
    gizmoIo.AddMousePosEvent(finish.x, finish.y);
    pump();
    if (actors[0].rotation == oldRotation)
        throw std::runtime_error("Rotation ring did not rotate actor");
    gizmoIo.AddKeyEvent(ImGuiKey_Escape, true);
    pump();
    gizmoIo.AddKeyEvent(ImGuiKey_Escape, false);
    gizmoIo.AddMouseButtonEvent(0, false);
    pump();
    if (actors[0].rotation != oldRotation)
        throw std::runtime_error("Escape did not cancel actor rotation");
    showActorGizmo = oldGizmo;
    rotateActorGizmo = oldRotate;
    actorGizmo.Reset();
    pump();
    bool originalAccum = halfAccumulation;
    auto materialIndex = objectMaterials.front();
    auto originalMaterial = materials.entries[materialIndex];
    materials.entries[materialIndex].gain = .37f;
    materials.entries[materialIndex].inheritOptics = false;
    const auto targetsBeforePrecision = stableTargets();
    const nvrhi::TextureHandle lutBeforePrecision = transparency.Volume().Transmittance();
    const nvrhi::BufferHandle extinctionBeforePrecision = transparency.Volume().PackedExtinction();
    for (bool half : {true, false})
    {
        halfAccumulation = half;
        rebuildRequested = true;
        preserveMaterialsOnRebuild = true;
        pump();
        const auto targetsAfterPrecision = stableTargets();
        for (size_t i = 0; i < targetsBeforePrecision.size(); ++i)
            if (targetsBeforePrecision[i].Get() != targetsAfterPrecision[i].Get())
                throw std::runtime_error("RT format change reallocated unrelated targets");
        if (lutBeforePrecision.Get() != transparency.Volume().Transmittance() ||
            extinctionBeforePrecision.Get() != transparency.Volume().PackedExtinction())
            throw std::runtime_error("RT format change reallocated extinction volume");
        auto format = half ? nvrhi::Format::RGBA16_FLOAT : nvrhi::Format::R11G11B10_FLOAT;
        if (numerator->getDesc().format != format || backNumerator->getDesc().format != format)
            throw std::runtime_error("Precision reference rebuild selected incorrect RT formats");
        if (materials.entries[materialIndex].gain != .37f || materials.entries[materialIndex].inheritOptics)
            throw std::runtime_error("Precision reference rebuild lost material edits");
    }
    materials.entries[materialIndex] = originalMaterial;
    halfAccumulation = originalAccum;
    rebuildRequested = true;
    preserveMaterialsOnRebuild = true;
    pump();
    // Exercise newly exposed runtime controls without restarting the device.
    const unsigned savedPreset = cameraPreset;
    for (unsigned preset = 0; preset < 7; ++preset)
    {
        ApplyCameraPreset(preset);
        pump();
    }
    ApplyCameraPreset(savedPreset);
    const bool savedDepth = hardwareDepth;
    if (!useDonutScene)
        for (bool value : {true, false, savedDepth})
        {
            hardwareDepth = value;
            rebuildRequested = true;
            preserveMaterialsOnRebuild = true;
            pump();
            if (bool(camera[4][3]) != value)
                throw std::runtime_error("Live depth source mismatch");
        }
    // Scene changes intentionally rebuild geometry; test them after the resource
    // identity and image round-trip checks for quality-only changes.
    const auto savedStress = stressPreset;
    const bool savedGrenade = gameplayGrenade, savedBaked = bakedSmoke;
    const auto savedSequencePath = smokeSequencePath;
    const auto savedPlayback = SmokePlayback();
    const bool savedSmokeMask = smokeMask;
    const float savedStepSize = volumeStepSize;
    const float savedExtinction = initialVolumeExtinction;
    const bool savedSphere = glassSphere, savedRgb = rgbGlass, savedBalls = emissiveBalls, savedSmoke = showSmoke;
    const bool savedBoard = calibrationBoard, savedPanes = sceneGlassPanes, savedVfx = vfx, savedAnimate = animate,
               savedBehind = vfxBehind, savedFront = emissiveFront;
    const auto savedVfxMode = vfxMode, savedVfxLayers = vfxLayers;
    const float savedRough = sphereRoughness, savedTime = time;
    uiScrollRequest = -100000;
    pump();
    pump();
    for (unsigned choice : {0u, 1u, 18u, avboit::StressPresetCount, avboit::StressPresetCount + 1,
                            avboit::StressPresetCount + 2, GrenadeDemo, 24u, JangaFxDemo})
    {
        if (choice == JangaFxDemo && !std::filesystem::exists(JangaFxSequence()))
            continue;
        click(uiDemoCase);
        click(uiDemoChoices[choice]);
        if (CurrentDemoCase() != choice || rebuildRequested)
            throw std::runtime_error("ImGui scene preset did not apply immediately");
        if (choice == GrenadeDemo && (!gameplayGrenade || bakedSmoke || stressPreset != 24 || localVolumes.empty()))
            throw std::runtime_error("Gameplay grenade must load directly from its scene entry");
        if (choice == 24 && gameplayGrenade)
            throw std::runtime_error("Gameplay grenade leaked into VDB scene");
    }
    if (CurrentDemoCase() == JangaFxDemo)
    {
        if (volumeSequence.frames.size() != 166 || !SmokePlayback().playing || !SmokePlayback().loop ||
            selectedActor < 0 || !actors[selectedActor].vdb)
            throw std::runtime_error("JangaFX preset must create a playing VDB actor");
        auto &playback = SmokePlayback();
        playback.frame = 40.f;
        Animate(1.f / 60.f);
        if (playback.frame <= 40.f)
            throw std::runtime_error("VDB actor animation did not advance");
        playback.playing = false;
        const float pausedFrame = playback.frame;
        Animate(1.f / 60.f);
        if (playback.frame != pausedFrame)
            throw std::runtime_error("Paused VDB actor advanced");
        chooseTab(0);
        pump();
    }
    smokeSequencePath = savedSequencePath;
    initialSmokePlayback = savedPlayback;
    smokeMask = savedSmokeMask;
    volumeStepSize = savedStepSize;
    gameplayGrenade = savedGrenade;
    bakedSmoke = savedBaked;
    initialVolumeExtinction = savedExtinction;
    stressPreset = savedStress;
    glassSphere = savedSphere;
    rgbGlass = savedRgb;
    emissiveBalls = savedBalls;
    showSmoke = savedSmoke;
    calibrationBoard = savedBoard;
    sceneGlassPanes = savedPanes;
    vfx = savedVfx;
    animate = savedAnimate;
    vfxBehind = savedBehind;
    emissiveFront = savedFront;
    vfxMode = savedVfxMode;
    vfxLayers = savedVfxLayers;
    sphereRoughness = savedRough;
    time = savedTime;
    ApplyCameraPreset(savedPreset);
    rebuildRequested = true;
    preserveMaterialsOnRebuild = false;
    pump();
    const auto savedPath = scenePathUi;
    const int savedSource = useSponza ? (useDonutScene ? 1 : 2) : 0;
    pendingSceneMode = 1;
    snprintf(scenePathUi.data(), scenePathUi.size(), "missing-scene-for-runtime-test.gltf");
    sceneSourceRequested = true;
    pump();
    if (runtimeError.empty() || int(useSponza ? (useDonutScene ? 1 : 2) : 0) != savedSource)
        throw std::runtime_error("Missing scene replaced active scene");
    scenePathUi = savedPath;
    runtimeError.clear();
    auto defaultScene =
        app::GetDirectoryWithExecutable().parent_path() / "assets/gltf-sample-assets/Models/Sponza/glTF/Sponza.gltf";
    if (std::filesystem::is_regular_file(defaultScene))
    {
        scenePathUi.fill(0);
        for (int mode : {1, 2, 0})
        {
            if (mode == 2)
            {
                pendingSceneMode = mode;
                sceneSourceRequested = true;
                pump();
            }
            else
            {
                click(uiBackground);
                click(uiBackgroundChoices[mode]);
            }
            if (!runtimeError.empty() || useSponza != (mode != 0) || bool(donutScene) != (mode == 1))
                throw std::runtime_error("Runtime scene source switch failed: " + runtimeError);
        }
    }
    scenePathUi = savedPath;
    pendingSceneMode = savedSource;
    sceneSourceRequested = true;
    pump();
    if (!runtimeError.empty())
        throw std::runtime_error(runtimeError);
    const auto savedCsv = csvPathUi;
    const bool savedAnimation = animate, savedOrderAnimation = animateOrder;
    snprintf(csvPathUi.data(), csvPathUi.size(), "live-benchmark-test.csv");
    interactiveBenchmarkFrames = 2;
    benchmarkRequested = true;
    pump();
    if (benchmarkRequested || animate != savedAnimation || animateOrder != savedOrderAnimation ||
        !std::filesystem::is_regular_file("live-benchmark-test.csv"))
        throw std::runtime_error("Interactive benchmark failed");
    csvPathUi = savedCsv;
    interactiveBenchmarkFrames = 180;
    printf("ImGui input/rebuild/profiling interaction tests PASS\n");
}
void NativeViewer::TestMaterialEdits(nvrhi::IFramebuffer *framebuffer)
{
    auto saved = materials.entries;
    auto readFile = [](const char *path)
    {
        std::ifstream file(path, std::ios::binary);
        return std::vector<char>(std::istreambuf_iterator<char>(file), {});
    };
    Render(framebuffer);
    Capture(framebuffer->getDesc().colorAttachments[0].texture, "material-before.ppm");
    auto before = readFile("material-before.ppm");
    for (auto &material : materials.entries)
    {
        if (material.kind == 1)
            material.transmission = {.1f, .45f, .8f, 0};
        if (material.kind == 2 || material.kind == 4)
        {
            material.transmission = {.22f, .58f, .91f, .7f};
            material.inheritOptics = false;
            material.ior = 1.7f;
            material.gain = .5f;
        }
    }
    bool oldDense = denseExtinction, oldPoison = poisonExtinction, oldFull = fullBlur;
    std::vector<char> referenceImage, referenceLut;
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        denseExtinction = mode == 0;
        fullBlur = mode == 0;
        poisonExtinction = mode == 2;
        Render(framebuffer);
        Capture(framebuffer->getDesc().colorAttachments[0].texture, "material-after.ppm");
        auto image = readFile("material-after.ppm"), lutBytes = readFile("native-lut.rgba8");
        if (mode == 0)
        {
            referenceImage = image;
            referenceLut = lutBytes;
        }
        else if (image != referenceImage || lutBytes != referenceLut)
            throw std::runtime_error("Edited material sparse/full reference mismatch");
    }
    if (before == referenceImage)
        throw std::runtime_error("Material edits did not change the rendered image");
    materials.entries = std::move(saved);
    denseExtinction = oldDense;
    poisonExtinction = oldPoison;
    fullBlur = oldFull;
    Render(framebuffer);
    printf("Live material edits, colored smoke and conservative sparse work checks PASS\n");
}

// Exercise the same resource-rebuild path as the live checkbox, and validate HDR
// history after static frames, a moving camera, a camera cut and a size change.
void NativeViewer::TestTemporalAA(nvrhi::IFramebuffer *framebuffer, bool captureUpscaleSequence)
{
    const unsigned savedWidth = Width, savedPreset = cameraPreset;
    auto validate = [&]()
    {
        auto *texture = temporalAA->Output();
        auto staging = GetDevice()->createStagingTexture(texture->getDesc(), nvrhi::CpuAccessMode::Read);
        commands->open();
        commands->copyTexture(staging, {}, texture, {});
        commands->close();
        GetDevice()->executeCommandList(commands);
        GetDevice()->waitForIdle();
        size_t pitch = 0;
        auto *data = static_cast<const unsigned char *>(
            GetDevice()->mapStagingTexture(staging, {}, nvrhi::CpuAccessMode::Read, &pitch));
        if (!data)
            throw std::runtime_error("TAA readback failed");
        bool finite = true, nonzero = false;
        for (unsigned y = 0; y < Height; ++y)
        {
            auto *row = reinterpret_cast<const uint16_t *>(data + pitch * y);
            for (unsigned x = 0; x < Width; ++x)
                for (unsigned c = 0; c < 3; ++c)
                {
                    auto bits = row[4 * x + c];
                    finite &= (bits & 0x7c00) != 0x7c00;
                    nonzero |= (bits & 0x7fff) != 0;
                }
        }
        GetDevice()->unmapStagingTexture(staging);
        if (!finite || !nonzero)
            throw std::runtime_error("TAA produced invalid or empty HDR output");
    };
    taaEnabled = false;
    rebuildRequested = preserveMaterialsOnRebuild = true;
    Render(framebuffer);
    if (temporalAA || camera[11][0] != 0 || camera[11][1] != 0)
        throw std::runtime_error("Disabling TAA retained resources or jitter");
    taaEnabled = true;
    rebuildRequested = preserveMaterialsOnRebuild = true;
    for (unsigned frame = 0; frame < 8; ++frame)
        Render(framebuffer);
    validate();
    const auto eye = navigation.Eye();
    for (unsigned frame = 0; frame < 8; ++frame)
    {
        navigation.SetPose({eye[0] + float(frame) * .025f, eye[1], eye[2]}, float(frame) * .003f);
        Render(framebuffer);
    }
    validate();
    ApplyCameraPreset((savedPreset + 2) % 6);
    Render(framebuffer);
    validate();
    Width += 4;
    rebuildRequested = preserveMaterialsOnRebuild = true;
    Render(framebuffer);
    if (temporalAA->Output()->getDesc().width != Width)
        throw std::runtime_error("TAA resize kept old history dimensions");
    validate();
    Width = savedWidth;
    rebuildRequested = preserveMaterialsOnRebuild = true;
    ApplyCameraPreset(savedPreset);
    Render(framebuffer);
    validate();
    if (lowResolutionVolumes && captureUpscaleSequence)
    {
        // Capture eight stationary and eight moving frames after TAA warm-up.
        const float savedSmokeFrame = SmokePlayback().frame;
        auto *color = framebuffer->getDesc().colorAttachments[0].texture;
        auto staging = GetDevice()->createStagingTexture(color->getDesc(), nvrhi::CpuAccessMode::Read);
        auto *preTaa = transparency.DistortionApply().Output();
        auto hdrStaging = GetDevice()->createStagingTexture(preTaa->getDesc(), nvrhi::CpuAccessMode::Read);
        std::ofstream phases("volume-upscale-phases.csv");
        phases << "frame,jitter_x,jitter_y,noise_phase\n";
        volumeSampleFrame = 0;
        ApplyCameraPreset(savedPreset);
        temporalAA->Invalidate();
        const auto startEye = navigation.Eye(), direction = navigation.Forward();
        const float heading = std::atan2(direction[0], direction[2]);
        const float pitchAngle = std::asin(std::clamp(direction[1], -1.f, 1.f));
        for (unsigned frame = 0; frame < 48; ++frame)
        {
            // Headless rendering does not call Animate. Advance the smoke at a fixed rate.
            if (bakedSmoke && !volumeSequence.frames.empty())
                SmokePlayback().frame = std::min(savedSmokeFrame + float(frame) * volumeSequence.fps / 60.f,
                                                 float(volumeSequence.frames.size() - 1));
            if (frame >= 40)
                navigation.SetPose({startEye[0] + float(frame - 39) * .02f, startEye[1], startEye[2]}, heading,
                                   pitchAngle);
            Render(framebuffer);
            phases << frame << "," << camera[11][0] << "," << camera[11][1] << ","
                   << camera[9][3] << "\n";
            if (frame < 32)
                continue;
            // Capture matching HDR inputs/outputs to distinguish source noise
            // from temporal reconstruction. Keep every 2x2 phase in a central crop.
            if (frame < 40 && preTaa->getDesc().format == nvrhi::Format::RGBA16_FLOAT)
                for (unsigned stage = 0; stage < 2; ++stage)
                {
                    auto *source = stage == 0 ? preTaa : temporalAA->Output();
                    commands->open();
                    commands->copyTexture(hdrStaging, {}, source, {});
                    commands->close();
                    GetDevice()->executeCommandList(commands);
                    GetDevice()->waitForIdle();
                    size_t hdrPitch = 0;
                    auto *hdr = static_cast<const unsigned char *>(
                        GetDevice()->mapStagingTexture(hdrStaging, {}, nvrhi::CpuAccessMode::Read, &hdrPitch));
                    if (!hdr)
                        throw std::runtime_error("Temporal HDR audit readback failed");
                    char hdrName[128];
                    snprintf(hdrName, sizeof(hdrName), "volume-upscale-bilateral-%s-%02u.rgba16f",
                             stage == 0 ? "pre" : "post", frame - 32);
                    std::ofstream hdrFile(hdrName, std::ios::binary);
                    const unsigned size[] = {Width / 2, Height / 2};
                    hdrFile.write(reinterpret_cast<const char *>(size), sizeof(size));
                    for (unsigned y = Height / 4; y < Height / 4 + size[1]; ++y)
                        hdrFile.write(reinterpret_cast<const char *>(hdr + y * hdrPitch + (Width / 4) * 8),
                                      size[0] * 8);
                    GetDevice()->unmapStagingTexture(hdrStaging);
                }
            commands->open();
            commands->copyTexture(staging, {}, color, {});
            commands->close();
            GetDevice()->executeCommandList(commands);
            GetDevice()->waitForIdle();
            size_t pitch = 0;
            auto *data = static_cast<const unsigned char *>(
                GetDevice()->mapStagingTexture(staging, {}, nvrhi::CpuAccessMode::Read, &pitch));
            if (!data)
                throw std::runtime_error("Volume upscale sequence readback failed");
            char name[128];
            snprintf(name, sizeof(name), "volume-upscale-bilateral-%02u.ppm", frame - 32);
            std::ofstream file(name, std::ios::binary);
            const auto w = color->getDesc().width, h = color->getDesc().height;
            file << "P6\n" << w << " " << h << "\n255\n";
            std::vector<unsigned char> row(w * 3);
            for (unsigned y = 0; y < h; ++y)
            {
                for (unsigned x = 0; x < w; ++x)
                    for (unsigned c = 0; c < 3; ++c)
                        row[x * 3 + c] = data[y * pitch + x * 4 + c];
                file.write(reinterpret_cast<const char *>(row.data()), row.size());
            }
            GetDevice()->unmapStagingTexture(staging);
        }
        SmokePlayback().frame = savedSmokeFrame;
        ApplyCameraPreset(savedPreset);
        temporalAA->Invalidate();
        Render(framebuffer);
    }
    printf("TAA toggle, moving camera, cut, resize and finite HDR checks PASS\n");
}

void NativeViewer::TestActorEditing(nvrhi::IFramebuffer *framebuffer)
{
    if (objectCount == 0)
        throw std::runtime_error("Actor test needs transparent actors");
    if (stressPreset == 26)
    {
        if (objectCount != 6)
            throw std::runtime_error("Layered fixture needs three independent inner/shell pairs");
        const float gaps[] = {0, .01f, .05f};
        for (unsigned pair = 0; pair < 3; ++pair)
        {
            const auto &inner = actors[pair * 2], &shell = actors[pair * 2 + 1];
            if (inner.endRecord - inner.firstRecord != shell.endRecord - shell.firstRecord ||
                materials.entries[inner.material].surfacePattern != 2 ||
                materials.entries[shell.material].surfacePattern != 1)
                throw std::runtime_error("Layered model topology/material mismatch");
            for (unsigned v = 0; v < inner.endRecord - inner.firstRecord; v += 4)
                for (unsigned c = 0; c < 3; ++c)
                {
                    float expected =
                        vertices[inner.firstRecord + v][c] + gaps[pair] * vertices[inner.firstRecord + v + 3][c];
                    if (std::abs(vertices[shell.firstRecord + v][c] - expected) > 1e-5f)
                        throw std::runtime_error("Shell does not match inner mesh plus normal displacement");
                }
        }
    }
    const auto savedVertices = vertices, savedBounds = bounds;
    const auto savedVolumes = localVolumes;
    auto readColor = [&]()
    {
        auto *texture = framebuffer->getDesc().colorAttachments[0].texture;
        auto staging = GetDevice()->createStagingTexture(texture->getDesc(), nvrhi::CpuAccessMode::Read);
        commands->open();
        commands->copyTexture(staging, {}, texture, {});
        commands->close();
        GetDevice()->executeCommandList(commands);
        GetDevice()->waitForIdle();
        size_t pitch;
        auto *data = static_cast<const unsigned char *>(
            GetDevice()->mapStagingTexture(staging, {}, nvrhi::CpuAccessMode::Read, &pitch));
        if (!data)
            throw std::runtime_error("Actor color readback failed");
        std::vector<unsigned char> image;
        for (unsigned y = 0; y < texture->getDesc().height; ++y)
            image.insert(image.end(), data + y * pitch, data + y * pitch + texture->getDesc().width * 4);
        GetDevice()->unmapStagingTexture(staging);
        return image;
    };
    Render(framebuffer);
    const auto before = readColor();
    if (stressPreset == 26)
    {
        auto &shell = materials.entries[actors[1].material];
        const float savedOffset = shell.cameraOffsetBins;
        shell.cameraOffsetBins = 2.f;
        Render(framebuffer);
        if (!hasCameraOffsets || (unsigned(camera[7][3]) & 2u) != 0 || vertices != savedVertices ||
            bounds != savedBounds)
            throw std::runtime_error("Camera offset changed geometry or left hardware Zero-T enabled");
        if (readColor() == before && savedOffset != .1f)
            throw std::runtime_error("Camera offset failed to change layered-shell color");
        shell.cameraOffsetBins = savedOffset;
        Render(framebuffer);
    }
    if (stressPreset == 32)
    {
        if (objectCount != 6 || !hasCameraOffsets || (unsigned(camera[7][3]) & 2u) != 0)
            throw std::runtime_error("Flattened fixture topology or Zero-T policy mismatch");
        for (unsigned index = 0; index < 6; ++index)
        {
            const auto &m = materials.entries[actors[index].material];
            const auto &record = uploadedMaterials[actors[index].material * avboit::MaterialTable::GpuRecordCount + 4];
            const auto &anchor =
                uploadedMaterials[actors[index & ~1u].material * avboit::MaterialTable::GpuRecordCount + 4];
            if (m.flatAnchorActor != int(index & ~1u) || record[1] <= 0 || record[1] != anchor[1] ||
                record[2] != float(index & 1u))
                throw std::runtime_error("Nested actors do not share an ordering anchor");
            materials.entries[actors[index].material].flatAnchorActor = -1;
        }
        Render(framebuffer);
        if (vertices != savedVertices || bounds != savedBounds || readColor() == before)
            throw std::runtime_error("Flat ordering toggle must change shading without changing geometry");
        for (unsigned index = 0; index < 6; ++index)
            materials.entries[actors[index].material].flatAnchorActor = int(index & ~1u);
        Render(framebuffer);
        if (readColor() != before)
            throw std::runtime_error("Flat ordering toggle did not restore the original frame");
    }
    const bool savedMinFilter = lutMinFilter;
    const auto minFilterLut = lut;
    SetLutMinFilter(!savedMinFilter);
    Render(framebuffer);
    if (((unsigned(camera[7][3]) & 32u) != 0) != !savedMinFilter || lut != minFilterLut)
        throw std::runtime_error("LUT min filter toggle changed allocation or lost its slope flag");
    SetLutMinFilter(savedMinFilter);
    Render(framebuffer);
    for (unsigned actor = 0; actor < objectCount; ++actor)
    {
        const F3 delta = {1.25f + actor * .1f, .3f, .5f};
        TranslateActor(actor, delta);
        auto center = ActorCenter(actor);
        for (unsigned a = 0; a < 3; ++a)
            if (std::abs(center[a] - actors[actor].homePosition[a] - delta[a]) > 1e-5f)
                throw std::runtime_error("Actor bounds did not move with geometry");
        const unsigned end =
            actor + 1 < objectCount ? objectFirstRecords[actor + 1] : (opaqueVertices + transparentVertices) * 4;
        for (unsigned v = objectFirstRecords[actor]; v < end; v += 4)
        {
            for (unsigned a = 0; a < 3; ++a)
                if (std::abs(vertices[v][a] - savedVertices[v][a] - delta[a]) > 1e-5f)
                    throw std::runtime_error("Actor translation corrupted mesh positions");
            for (unsigned r = 1; r < 4; ++r)
                if (vertices[v + r] != savedVertices[v + r])
                    throw std::runtime_error("Translation changed material, sphere normals or volume extents");
        }
        for (unsigned volume = 0; volume < localVolumeRecords.size(); ++volume)
            if (localVolumeRecords[volume] == objectFirstRecords[actor])
                for (unsigned a = 0; a < 3; ++a)
                    if (std::abs(localVolumes[volume].center[a] - savedVolumes[volume].center[a] - delta[a]) > 1e-5f)
                        throw std::runtime_error("Volume shadow proxy did not follow actor");
    }
    Render(framebuffer);
    if (before == readColor())
        throw std::runtime_error("Moving actors did not change the rendered image");
    const auto movedBounds = bounds;
    rebuildRequested = preserveMaterialsOnRebuild = true;
    Render(framebuffer);
    if (bounds != movedBounds)
        throw std::runtime_error("Quality rebuild lost actor positions");
    for (unsigned actor = 0; actor < objectCount; ++actor)
        SetActorPosition(actor, actors[actor].homePosition);
    for (unsigned v = 0; v < vertices.size(); ++v)
        for (unsigned a = 0; a < 4; ++a)
            if (std::abs(vertices[v][a] - savedVertices[v][a]) > 1e-5f)
                throw std::runtime_error("Reset actor position failed");
    // Exercise every editor actor, including opaque/VFX meshes and lights.
    const auto originalLighting = ActorLighting();
    for (unsigned actor = 0; actor < actors.size(); ++actor)
    {
        const auto &a = actors[actor];
        if (a.firstRecord != a.endRecord)
            for (unsigned other = 0; other < actor; ++other)
                if (actors[other].firstRecord != actors[other].endRecord && actors[other].material == a.material)
                    throw std::runtime_error("Actors unexpectedly share editable materials");
        auto rotation = a.homeRotation;
        rotation[0] += 19.f;
        rotation[1] += 73.f;
        rotation[2] += 11.f;
        SetActorRotation(actor, rotation);
        TranslateActor(actor, {.2f, -.1f, .3f});
        if (a.firstRecord == a.endRecord)
            continue;
        const unsigned kind = materials.entries[a.material].kind;
        for (unsigned v = a.firstRecord; v < a.endRecord; v += 4)
        {
            for (unsigned c = 0; c < 3; ++c)
                if (!std::isfinite(vertices[v][c]) || vertices[v][c] < a.lower[c] - 1e-5f ||
                    vertices[v][c] > a.upper[c] + 1e-5f)
                    throw std::runtime_error("Rotated mesh escaped its occupancy bounds");
            if (vertices[v + 1][3] != savedVertices[v + 1][3] || vertices[v + 2][3] != savedVertices[v + 2][3])
                throw std::runtime_error("Rotation corrupted actor/material identity");
            if (materials.entries[a.material].surfacePattern != 0 && vertices[v + 1] != savedVertices[v + 1])
                throw std::runtime_error("Rotation changed object-local noise coordinates");
            if (kind >= 5)
            {
                float xx = 0, yy = 0, xy = 0;
                for (unsigned c = 0; c < 3; ++c)
                {
                    xx += vertices[v + 1][c] * vertices[v + 1][c];
                    yy += vertices[v + 2][c] * vertices[v + 2][c];
                    xy += vertices[v + 1][c] * vertices[v + 2][c];
                }
                if (std::abs(xx - 1) > 1e-5f || std::abs(yy - 1) > 1e-5f || std::abs(xy) > 1e-5f)
                    throw std::runtime_error("Volume OBB axes are not orthonormal");
            }
        }
        for (unsigned v = 0; v < localVolumeRecords.size(); ++v)
            if (localVolumeRecords[v] == a.firstRecord &&
                (localVolumes[v].center != a.position || localVolumes[v].rotation != a.rotation))
                throw std::runtime_error("Rotated volume shadow proxy disagrees with camera proxy");
    }
    Render(framebuffer);
    if (before == readColor())
        throw std::runtime_error("Rotations did not change the image");
    const auto rotatedVertices = vertices;
    rebuildRequested = preserveMaterialsOnRebuild = true;
    Render(framebuffer);
    if (rotatedVertices != vertices)
        throw std::runtime_error("Quality rebuild lost actor rotation");
    for (unsigned actor = 0; actor < actors.size(); ++actor)
        ResetActor(actor);
    for (unsigned v = 0; v < vertices.size(); ++v)
        for (unsigned c = 0; c < 4; ++c)
            if (std::abs(vertices[v][c] - savedVertices[v][c]) > 1e-5f)
                throw std::runtime_error("Reset actor transform failed");
    auto restoredLighting = ActorLighting();
    for (unsigned c = 0; c < 3; ++c)
        if (std::abs(restoredLighting.sunDirection[c] - originalLighting.sunDirection[c]) > 1e-5f ||
            std::abs(restoredLighting.spotTarget[c] - originalLighting.spotTarget[c]) > 1e-5f)
            throw std::runtime_error("Reset light transform failed");
    std::vector<bool> enabled;
    for (auto &a : actors)
    {
        enabled.push_back(a.enabled);
        a.enabled = false;
    }
    interfaceSelectionDirty = true;
    Render(framebuffer);
    if (!geometryDraws.empty() || !interfaceDraws.empty() || HasVfxDraws())
        throw std::runtime_error("Disabled actors were still submitted");
    for (unsigned i = 0; i < actors.size(); ++i)
        actors[i].enabled = enabled[i];
    interfaceSelectionDirty = true;
    // Restore exact test inputs after checking the floating-point round trip.
    vertices = savedVertices;
    bounds = savedBounds;
    localVolumes = savedVolumes;
    actorGeometryDirty = true;
    Render(framebuffer);
    printf("Actor transforms, independent materials, lights, OBB shadow proxies, enable, rebuild and reset PASS\n");
}
