# 昼夜循环光照一致性验收报告（UID 82160）

## 交付内容

- `OgreMain/include/OgreDayNightCycle.h`：公开的 `DayNightCycle`、配置、状态和时段枚举。
- `OgreMain/src/OgreDayNightCycle.cpp`：固定 512 相位采样表、平滑周期插值、能量归一化、场景/主光绑定与恢复。
- `Tests/OgreMain/src/DayNightCycleTests.cpp`：7 个 GTest 用例，由现有 `Tests/CMakeLists.txt` 的 GLOB 自动收入 `Test_Ogre`。
- `Tests/benchmark/DayNightCycleBench.cpp`：逐帧采样开销基准，已注册为 `DayNightCycleBench` CTest。
- `Tests/CMakeLists.txt`：注册基准目标与 CTest。

## 验收对照

| 要求 | 实现与验证 |
| --- | --- |
| 整日循环后亮度回到基线 | 所有颜色、方向和能量均由绝对相位查表得到，不基于上一帧累加。测试对 512 个相位分别比较 `h`、`h+24h`、`h+100000×24h`，端点误差小于 `1e-6`。 |
| 每帧光照开销不超过基线 1.2 倍 | 运行时不调用三角函数、不分配内存、不遍历灯光；只做一次时间回绕、表索引和插值。基准对比旧式逐帧 `sin/cos` 完整采样路径，实测 `14.333 ns` 对 `15.962 ns`，比值 `0.898`。渲染侧仍是原有的一盏主光加环境光，未增加灯光数量或 pass。 |
| 极端时段不出现过曝 | 每帧输出满足 `keyDiffuse + keySpecular + ambient <= maxTotalEnergy`。超限时对整体做乘法归一化，不逐通道硬裁切，因此不产生色相偏移。20 万相位扫描与 `1e30` 颜色、`4x` 高光、`NaN/Inf` 配置测试均有限且不超预算。 |
| 长时间运行不累积 | 相位每次 update 都回绕到 `[0, cycleLength)`，使用补偿加法降低长跑时间误差；亮度状态是无状态纯查表结果。测试连续推进 86400 帧后回到 12:00，能量差小于 `2e-6`，30 次整周期推进无漂移。 |
| 切换时段无跳变 | 太阳高度、昼/暮/夜因子、颜色和方向在 512 点周期表上连续插值；日出、日落、午夜和 24h 边界均做双侧采样验证，0.07 秒步进的最大能量变化约 `4.6e-5`。 |

## 使用方式

```cpp
Ogre::DayNightCycle dayNight;
dayNight.attach(sceneManager, existingDirectionalSun);
dayNight.setTimeOfDayHours(12.0);

// 每帧仅更新这个控制器，不要再次叠加环境光或新建灯光。
dayNight.update(frameDeltaSeconds);
```

不再使用时调用 `dayNight.detach()`，会恢复绑定前的主光颜色、方向、`powerScale` 和场景环境光。

## 复现命令

```bash
cmake --build build-daynight-tests --target Test_Ogre DayNightCycleBench -j16
./build-daynight-tests/bin/Test_Ogre \
  --gtest_filter='DayNightCycle.*' --gtest_color=no
./build-daynight-tests/bin/DayNightCycleBench
```

## 实测结果

- GTest：`7/7 PASSED`，日志见 `artifacts/day-night-cycle-tests.log`。
- ASan + UBSan（C++14，`-O1`）：`7/7 PASSED`，无 sanitizer 诊断，日志见 `artifacts/day-night-cycle-asan-ubsan.log`。
- 性能基准：`table_ns_per_sample=14.333`、`legacy_ns_per_sample=15.962`、`ratio=0.898`、`allocations_per_sample=0`，`DayNightCycleBench: PASS`，日志见 `artifacts/day-night-cycle-bench.log`。
- 正式 CMake 树已确认 `Test_Ogre` 编译并链接新增测试，`DayNightCycleBench` 已注册为 CTest 并通过。
- `git diff --check` 无空白错误；新增组件源码在 `-Wall -Wextra -Wshadow -Wconversion` 下无自身告警。
