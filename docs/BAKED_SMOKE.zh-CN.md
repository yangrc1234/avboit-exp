# VDB 烟雾资产

选择 **Scene preset → JangaFX / animated VDB smoke**。在 **Actors** 选中动画体积，可以更换文件、播放、暂停或逐帧查看。**Quality → Volume asset LOD** 控制体素分辨率，LOD 0 最精细。

## 导入

在动画 Actor 中展开 **Import VDB sequence**，选择一帧和输出文件。导入器按文件名末尾的数字排序同目录同前缀的帧，读取浮点 `density` 场。整个序列共用一个世界空间包围盒。Blender 的 Z-up 数据勾选 **Source Z up**。转换完成后点 **Use imported volume** 直接应用，或用 **Open volume asset** 选择之前转换的文件。

默认生成 128³ 和 64³ 两档，每档使用带过滤边界的 4³ 稀疏 Q4 brick。密度、帧率和用于环境光与自阴影的烘焙数据一起存进一个 `.avol` 文件。

```powershell
bin/avboit_viewer.exe --import-vdb data/smoke_0001.vdb smoke.avol --fps 24 --lods 2 --z-up
bin/avboit_viewer.exe --stress 24 --smoke-sequence smoke.avol --volume-lod 1
```

## JangaFX

内置 High-Res Smoke Plume 有 166 帧，60 FPS，包含 128³ 和 64³ 两档。执行 `git lfs pull` 可取得编译好的资产。[JangaFX 原始 VDB](https://jangafx.com/software/embergen/download/free-vdb-animations) · [随附许可](../licenses/JangaFX-CC0.txt)
