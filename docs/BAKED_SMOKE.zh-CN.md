# VDB 烟雾资产

选择 **Scene preset → JangaFX / animated VDB smoke**。在 **Actors** 选中动画体积，可以更换文件、播放、暂停或逐帧查看。**Quality → Volume asset LOD** 控制体素分辨率，LOD 0 最精细。

## 导入

在动画 Actor 中展开 **Import VDB sequence**，用 **Select VDB sequence** 选择任意源帧。用 **Source domain origin** 和 **Source domain size (voxels)** 输入模拟域的起点和 XYZ 尺寸（源网格索引坐标）。原始 VDB 常只记录活跃体素范围，导入器会检查指定域能容纳每一帧。运行时使用立方体域，较短的轴补零并保留原有空白。序列各帧须共享同一均匀体素变换。Blender 的 Z-up 数据勾选 **Source Z up**。

**Base density resolution** 默认 **Source**，LOD 0 保留源体素分辨率。**Half / Quarter** 分别以 2³ / 4³ 体素求平均，三档都写为 Q4。**LOD count** 默认为 2，设为 1 可仅保留基础级。当前运行时支持的基础级最长轴为 512 个体素；超限会报错。输出使用稀疏 brick，省略全零块。

面板显示源序列帧数、磁盘大小、各 LOD 的网格尺寸和全部 brick 非空时的文件大小上限。点击 **Convert to Q4** 选择输出文件，完成后显示实际大小。点 **Use imported volume**。下例的源域对应 JangaFX plume，换用其他素材时填入其模拟域。

```powershell
bin/avboit_viewer.exe --import-vdb data/embergen_smoke_plume_a_0.vdb plume.avol --extent 288 512 320 --fps 60
bin/avboit_viewer.exe --stress 24 --smoke-sequence plume.avol --volume-lod 0
```

AVOL v3 把相邻的 4×4×4 个 brick 编为一组。每组存一个起始记录编号和 64 位占用掩码，共 12 字节。非空记录按掩码位顺序连续存放，每条 68 字节，包含独立的 Q4 量化范围和三线性插值边界。旧版外部资产需从源 VDB 重新导入。

## JangaFX

内置 High-Res Smoke Plume 有 166 帧，60 FPS，包含 128³ 和 64³ 两档，共 54.60 MiB。执行 `git lfs pull` 可取得编译好的资产。[JangaFX 原始 VDB](https://jangafx.com/software/embergen/download/free-vdb-animations) · [随附许可](../licenses/JangaFX-CC0.txt)

低透射率 brick 的简化 draw 在射线交段的 ¼ 和 ¾ 处分别取密度，用均值乘交段长度计算光学厚度。可见度仍在中点查一次。和单点相比，两点能减轻近看浓烟时沿 brick 边界出现的亮度跳变。
