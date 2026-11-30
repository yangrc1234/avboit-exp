# Third-party notices and asset policy

Project additions are MIT licensed; see [LICENSE.txt](LICENSE.txt).
The host started from [NVIDIA Donut Samples](https://github.com/NVIDIA-RTX/Donut-Samples).
Its MIT copyright and permission text are retained in the root license and
inherited source headers. The AVBOIT implementation is based on public research,
not Activision or Call of Duty source. No additional CLA applies to this project.

## Dependencies

Donut is pinned by the root Git submodule. Its nested submodules pin NVRHI,
ShaderMake, ImGui, GLFW, cgltf and stb. Embedded JsonCpp retains its upstream
license. Do not remove notices when distributing a modified build.
`avboit/shaders/SceneShadows.hlsli` adapts Donut's 16-tap shadow filter to the
sample's Reversed-Z depth convention and retains the NVIDIA MIT notice.

| Component | Upstream | License in the checkout |
|---|---|---|
| Donut | [NVIDIA-RTX/Donut](https://github.com/NVIDIA-RTX/Donut) | `donut/LICENSE.txt` — MIT |
| NVRHI | [NVIDIA-RTX/NVRHI](https://github.com/NVIDIA-RTX/NVRHI) | `donut/nvrhi/LICENSE.txt` — MIT |
| ShaderMake | [NVIDIA-RTX/ShaderMake](https://github.com/NVIDIA-RTX/ShaderMake) | `donut/ShaderMake/LICENSE.txt` — MIT |
| Dear ImGui | [ocornut/imgui](https://github.com/ocornut/imgui) | `donut/thirdparty/imgui/LICENSE.txt` — MIT |
| GLFW | [glfw/glfw](https://github.com/glfw/glfw) | `donut/thirdparty/glfw/LICENSE.md` — zlib/libpng |
| cgltf | [jkuhlmann/cgltf](https://github.com/jkuhlmann/cgltf) | `donut/thirdparty/cgltf/LICENSE` — MIT |
| stb | [nothings/stb](https://github.com/nothings/stb) | `donut/thirdparty/stb/LICENSE` — public-domain/MIT choice |
| JsonCpp | [open-source-parsers/jsoncpp](https://github.com/open-source-parsers/jsoncpp) | `donut/thirdparty/jsoncpp-amalgam/LICENSE` — MIT/public domain |
| DirectX-Headers | [microsoft/DirectX-Headers](https://github.com/microsoft/DirectX-Headers) | fetched dependency `LICENSE` — MIT |
| ProggyClean (ImGui default font) | Dear ImGui's embedded font; Tristan Grimmer | `licenses/ProggyClean.txt` — MIT |

`tools/package_runtime.py` includes these license texts. DXC and the Windows SDK
are build prerequisites, not bundled runtime binaries. Python and formatting
packages in `requirements-dev.txt` are development dependencies, not vendored code.

## Optional Sponza

Sponza is **not MIT licensed by this project** and is not committed or bundled.
The optional downloader retrieves the pinned Khronos sample asset and its original
README, metadata and license references. The upstream metadata identifies Crytek
and the Cryengine Limited License Agreement; metadocumentation uses CC-BY-4.0.
Consult the upstream grant before redistributing the model or derived media:

- [Sponza model and attribution](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/Sponza)
- [Sponza license references](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/main/Models/Sponza/LICENSE.md)

`assets/sponza.lock.json` records the source revision and each file's Git blob hash
and size. The downloader preserves the files and directory relationships. A license
reference is not a new grant from this repository's maintainer.

All bundled scene fixtures are generated procedurally from the MIT source. No
external weapon model is distributed.

## Bundled frost normal

`assets/textures/frost-normal.dds` is derived from ambientCG / Lennart Demes's
[Plaster 001](https://ambientcg.com/view?id=Plaster001) NormalDX map, released under
[CC0 1.0](https://docs.ambientcg.com/license/). The texture retains its CC0 status.
See [conversion and provenance](assets/textures/README.md). Runtime packages carry
the same map at `bin/textures/frost-normal.dds`.

## Research references

- Michal Drobot, [Adaptive Voxel-Based Order-Independent Transparency, SIGGRAPH 2025](https://advances.realtimerendering.com/s2025/content/AVBOIT_SIG2025_MDROBOT-final.pdf).
- [XeGTAO / Vanilla](https://github.com/GameTechDev/XeGTAO) was studied for profiling
  organization; its profiler code is not vendored. See [profiling](docs/PROFILING.md).

The papers and third-party repositories are references, not relicensed copies.

## Bundled OpenVDB smoke sample

`assets/textures/smoke-volume.dds` derives from the OpenVDB project's official
`smoke.vdb`, distributed by the Academy Software Foundation / OpenVDB contributors
under the [resource repository's CC BY 4.0 license](https://github.com/AcademySoftwareFoundation/openvdb-website/blob/master/LICENSE.txt).
The cropped/resampled density and derived vertical light integral retain CC BY 4.0.
See [source, hash and conversion](assets/textures/README.md). The optional offline
converter uses the MIT `openvdb@0.5.1` JavaScript package; its code is not vendored.

## JangaFX animated smoke

`assets/textures/jangafx-smoke-q4.zip` contains the full 166-frame density sequence from JangaFX’s **High-Res Smoke Plume**, resampled to 128³ and 64³ sparse Q4 bricks with derived occlusion. The archive includes the original CC0 license. [JangaFX free VDBs](https://jangafx.com/software/embergen/download/free-vdb-animations) · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/)

## Moment quantization

`avboit/shaders/VolumeMomentEncoding.hlsli` adapts the four-power-moment
quantization/dequantization transform from the MBOIT authors (Cedrick Münstermann,
Stefan Krumpen, Reinhard Klein, Christoph Peters), released under CC0.
See the [reference shader archive](https://momentsingraphics.de/Media/I3D2018/Muenstermann2018-MBOITCode.zip)
and the author's [CC0 statement](https://momentsingraphics.de/MissingTMBOITCode.html).
