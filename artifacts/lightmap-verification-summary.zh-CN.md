# 光照贴图存储格式修复与验收说明（UID 74546）

## 问题根因

原有 8 位光照贴图存储把线性 HDR 烘焙结果直接截断到 `[0,1]` 再量化为 8 位：
亮度超过 1 的区域全部变成 255，表现为成片纯白过曝；暗部低于一个量化步长的
值被压成黑色。把存储格式换成 RGB565 之类的低位深格式后，量化步长变大，平滑
渐变被切成宽条带，表现为色块（banding）。单纯换一种格式只能在“过曝”和
“色块”之间移动问题，需要在编码层同时保留动态范围并打散量化轮廓。

## 实现内容

新增 Ogre 可选组件 `Components/Lightmap`（CMake 选项
`OGRE_BUILD_COMPONENT_LIGHTMAP`，默认开启，已接入 `CMakeLists.txt` 与
`Components/CMakeLists.txt`）：

- `Components/Lightmap/include/OgreLightmapCodec.h` 与
  `Components/Lightmap/src/OgreLightmapCodec.cpp`：六种存储编码的编解码与
  质量度量。推荐编码 `AdaptiveHdr8` 使用 RGBA8 纹理：RGB 存 8 位尾数，Alpha
  存逐像素共享指数（RGBE 形式，解码公式 `c' = ldexp(m/255, E-127)`），
  配合 8×8 有序抖动打散等高线；单纹理覆盖约 `1e-38 .. 1e38`。
- 同时提供 `LegacyRgb8`（复现当前过曝路径）、`NaiveRgb565`（复现换格式后
  的色块路径）、引擎原生 `HdrHalf16`（经 `Ogre::PixelUtil` 转换）、
  `HdrR11G11B10`（逐通道指数打包浮点）和 `HdrFloat32` 升级兜底。
- `LightmapCodec::selectStorage` 按内容动态范围选格式；验证程序再执行
  `AdaptiveHdr8 -> R11G11B10 -> Float32` 的质量门升级链，任何极端场景都
  能落到满足 2% 门限的存储。
- `Components/Lightmap/tests/LightmapPrecisionCheck.cpp`：CMake 注册的
  CTest 可执行文件 `LightmapPrecisionCheck`，内置 10 个确定性场景、硬阈值
  断言、烘焙计时和预览图导出；`Components/Lightmap/verify.sh` 一键完成
  配置、构建、测试与报告生成。

## 四条验收要求的实测对照

所有数字来自最终代码的一次完整运行，原始输出见
`artifacts/lightmap-verification-report.txt`，构建与运行全程记录见
`artifacts/verify-run.log` 与 `artifacts/lightmap-run-console.log`。

1. 全亮度范围无过曝、无色块，与参考图偏差不超过 2%

   参考图是程序生成的线性浮点 HDR 光照场（等价于烘焙完成后、存储前的参考
   结果）。偏差采用严格口径：逐像素逐通道相对误差
   `|解码值-参考值| / max(参考值, 1e-12)` 的最大值，外加相对参考峰值的
   最大绝对误差。推荐 `AdaptiveHdr8` 在 9 个亮度主场景上的最大相对误差：
   全范围斜坡 `1e-5..1e4` 为 0.923%，柔和渐变 0.795%，窄幅渐变
   `0.48..0.525` 为 0.755%，HDR 热点（峰值 1500）为 1.833%（最差值），
   软阴影 0.771%，极端暗 `1e-8..1e-3` 为 0.824%，极端亮 `1e3..1e6` 为
   0.743%，中灰 0.392%，纯黑 0；最大归一化绝对误差均不超过 0.74%。
   全部低于 2% 硬门限，且每个场景的过曝白像素数与压黑黑像素数均为 0。
   极端饱和色场景（单像素通道比 996:1）下共享指数 RGBE 不适用，选择器
   先选 R11G11B10（暗通道仍有量化损失），升级到 Float32 后误差为 0；
   自适应策略 10/10 场景通过。

   色块度量（专用平滑渐变行上的最长等值钱连续段占行宽比例）：窄幅渐变上
   新编码 4.49%，无抖动消融 11.52%，旧 RGB8 为 13.67%，NaiveRGB565 为
   34.18%；`artifacts/lightmap-images/` 中的 PPM/PNG 预览可直接对照：
   `legacy_rgb8_narrow_banding.png` 是明显的宽条纹，
   `naive_rgb565_narrow_banding.png` 是大块色带，
   `adaptive_hdr8_narrow_banding.png` 只有细粒度抖动颗粒、没有等高色块；
   `legacy_rgb8_full_range_sdr.png` 右侧约 45% 为纯白过曝区，
   `adaptive_hdr8_full_range_log.png` 与
   `reference_full_range_log.png` 平滑一致。

2. 烘焙时间不超过现在的 1.05 倍

   计时 workload 为 1024×1024、每 texel 16 个采样的完整烘焙（光照求值加
   存储编码），新旧路径使用完全相同的求值开销，各 21 轮交错测量取中位数。
   正式报告中旧 RGB8 中位 174.467 ms，新 AdaptiveHdr8 中位 179.305 ms，
   比值 1.0277，门限 1.05，断言通过。后续三次独立运行比值分别为
   1.0229、1.0205、1.0199（见 `artifacts/stability-run1.log` 至
   `artifacts/stability-run3.log`），结果稳定。仅编码部分的中位耗时为
   3.70 ms（旧）对 7.57 ms（新，1024²），相对整次烘焙占比很小。

3. 极端明暗场景不失效

   极端暗场景 `1e-8..1e-3`：旧 RGB8 把 116,904 个像素压黑；引擎半浮点
   转换会 flush 次正规数，压黑 85,672 个像素；R11G11B10 压黑 40,960 个；
   新编码逐像素指数保留到 1e-8，最大相对误差 0.824%、零压黑。极端亮场景
   `1e3..1e6`：旧 RGB8 131,072 个像素全部纯白；Half16 在超过 65504 后
   溢出为无穷（报告中 maxRel=inf，clip=51,968）；R11 饱和；新编码误差
   0.743%、零截断。极端色比场景由自适应升级链兜底到 Float32。所有场景
   与所有编码组合均正常完成，验证程序无崩溃、无 NaN 传播。

4. 工程交付与可复现性

   最小 Ogre 配置（仅构建 OgreMain 与新组件，关闭所有 RenderSystem、
   样例、插件、测试与绑定）下 Release 编译零警告通过；
   `ctest --test-dir build/Components/Lightmap` 结果为
   `1/1 Test #1: LightmapPrecisionCheck ... Passed 9.56 sec`；
   验证程序自身输出 `Summary: 53 checks, 0 failures` 与
   `RESULT: PASS`，失败时返回非零退出码。复现命令：
   `./Components/Lightmap/verify.sh`（脚本会配置、增量构建、运行全部
   门限并重新生成报告与图片），或按 `Components/Lightmap/README.md`
   中的手动命令执行。

## 改动文件

- 新增 `Components/Lightmap/`：`include/OgreLightmapPrerequisites.h`、
  `include/OgreLightmapCodec.h`、`src/OgreLightmapCodec.cpp`、
  `tests/LightmapPrecisionCheck.cpp`、`CMakeLists.txt`、`verify.sh`、
  `README.md`。
- 修改 `CMakeLists.txt`：新增 `OGRE_BUILD_COMPONENT_LIGHTMAP` 选项。
- 修改 `Components/CMakeLists.txt`：加入 `Lightmap` 子目录。
- 新增 `artifacts/` 下的验证报告、运行日志与预览图片（构建目录 `build/`
  被 `.gitignore` 忽略，不进入交付副本）。
