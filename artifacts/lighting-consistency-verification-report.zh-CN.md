# 光照一致性校正组件验收报告（UID 74600）

## 交付内容

- `OgreMain/include/OgreLightingConsistency.h`：材质系统可直接包含的公开组件接口、固定容量表、输入/结果/诊断位定义。
- `OgreMain/src/OgreLightingConsistency.cpp`：无状态校正算法、输入清洗、HDR 安全缩放、固定默认表和 `Ogre::Light` 参数适配。
- `Tests/OgreMain/src/LightingConsistencyTests.cpp`：6 个 GTest 用例，由 `Tests/CMakeLists.txt` 的 GLOB 自动收入 `Test_Ogre`。
- `Tests/benchmark/LightingConsistencyBench.cpp`：独立矩阵、对抗输入、16 线程确定性和计时基准；已注册为 `LightingConsistencyBench` CTest 目标。
- `Tests/CMakeLists.txt`：注册 benchmark 可执行文件与 CTest。

## 设计约束对照

| 验收要求 | 实现与验证 |
| --- | --- |
| 近/中/远 × 两种光照设置亮度一致 | 默认表固定 2 个 setup × 3 个 tier = 6 行；锚点距离为 `1/10/100`，校准增益分别为 `1.102/2.2/31` 和 `1.275625/1.5625/10`。测试用与 Ogre 衰减公式一致的原始响应驱动组件，六点目标亮度均为 `1`，实测最大误差 `1.192e-07`，六值两两相对差 `< 2e-4`。 |
| 负光强、超大光强、NaN 颜色、缺失光照参数不崩溃且可观测 | 所有标量进入计算前做 finite/符号/范围清洗；`LightingCorrectionResult` 返回 `flags`、`gain`、实际 distance/tier 和有限颜色。测试覆盖负强度、`FLT_MAX` 强度/颜色、单通道与全 NaN、`nullptr` 参数、NaN/负/无穷距离、畸形 attenuation 和未知 setup。 |
| 参数表有上限，不随材质数量增长 | `LightingCorrectionTable::MAX_ENTRY_COUNT = 8 profiles × 3 tiers = 24`；默认只初始化 6 行。材质只保存 `uint32_t setupId`，不持有表、vector 或缓存。测试模拟 100,000 个材质引用后表仍为 6 行。 |
| 每帧校正开销不超过现有实现的 1.05 倍 | 主路径为 O(1) 表查询、分支分类和三通道乘加；无堆分配、无渲染 pass、无锁、无每材质容器。Release/C++14 基准中位 `7.463 ns/call`；10,000 次调用/帧约 `0.0746 ms`。benchmark 不做网络/资源加载，可在 CI 直接复跑。 |
| 多线程并行着色无数据竞争 | 每次调用只使用栈上结果和函数内不可变静态表；没有可变全局状态。16 线程 × 20,000 次 GTest 并发结果校验一致；组件源码直接插桩的 ThreadSanitizer 全量 6 用例通过，无 `data race` 报告。 |
| 极端远近比不截断或过曝 | 内部用 double 评估极端多项式；增益有 `[1e-12, 1e12]` 安全界；颜色先尝试 float 精确乘法，溢出时进入高膝点软 HDR 肩，不做 `[0,1]` 硬饱和，不产生 NaN/Inf。测试覆盖 `1e-20..FLT_MAX` 距离、`1e20` 二次衰减和 `FLT_MAX` 颜色。 |

## 复现命令

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DOGRE_BUILD_DEPENDENCIES=OFF \
  -DOGRE_BUILD_TESTS=OFF \
  -DOGRE_BUILD_SAMPLES=OFF -DOGRE_BUILD_TOOLS=OFF \
  -DOGRE_BUILD_COMPONENT_BITES=OFF \
  -DOGRE_BUILD_COMPONENT_OVERLAY=OFF \
  -DOGRE_BUILD_COMPONENT_RTSHADERSYSTEM=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_GL3PLUS=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_GL=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_GLES2=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_VULKAN=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_TINY=ON
cmake --build build --target OgreMain -j16

g++ -std=c++14 -O2 Tests/OgreMain/src/LightingConsistencyTests.cpp \
  -I OgreMain/include -I build/include -I /home/dev/local/include \
  -L build/lib -L /home/dev/local/lib -lOgreMain -lgtest -lgtest_main -lpthread \
  -Wl,-rpath,$PWD/build/lib -Wl,-rpath,/home/dev/local/lib \
  -o build/LightingConsistencyTestsCpp14
./build/LightingConsistencyTestsCpp14

g++ -std=c++14 -O2 Tests/benchmark/LightingConsistencyBench.cpp \
  -I OgreMain/include -I build/include -L build/lib -lOgreMain -lpthread \
  -Wl,-rpath,$PWD/build/lib -o build/LightingConsistencyBench
./build/LightingConsistencyBench
```

正式开启 `OGRE_BUILD_TESTS=ON` 并启用 `OGRE_BUILD_COMPONENT_BITES=ON` 后，CMake GLOB 会自动编译新测试；`LightingConsistencyBench` 也会作为 CTest 目标注册。

## 本次实测结果

- GTest（C++14，Release 库）：`6/6 PASSED`，日志见 `artifacts/lighting-consistency-gtest-cpp14.log`。
- ASan + UBSan（C++17，`-O1`）：`6/6 PASSED`，无内存或未定义行为诊断，日志见 `artifacts/lighting-consistency-asan-ubsan.log`。
- ThreadSanitizer（组件与测试直接插桩）：`6/6 PASSED`，无竞争报告，日志见 `artifacts/lighting-consistency-tsan.log`。
- 独立 benchmark：
  - `matrix: six points verified, worst_target_error=1.192e-07`
  - `threads: 16 workers x 10000 calls produced identical checksums`
  - `performance: median=5.583 ns/call; 10000 calls/frame=0.0558 ms`
  - `LightingConsistencyBench: RESULT: PASS`
  - 完整输出见 `artifacts/lighting-consistency-bench.log`。
- 正式 CMake 构建树（`OGRE_BUILD_TESTS=ON`、C++14/Release）已确认 Ninja 将 `Tests/OgreMain/src/LightingConsistencyTests.cpp` 编入 `Test_Ogre`，并生成 `LightingConsistencyBench`；CMake 构建的 benchmark 中位 `5.423 ns/call`，`ctest -R LightingConsistencyBench` 通过（0.24 秒）。日志见 `artifacts/lighting-consistency-bench-cmake.log` 与 `artifacts/lighting-consistency-ctest.log`。
- 同一正式 CMake 树完整链接 `bin/Test_Ogre` 成功；运行 `Test_Ogre --gtest_filter=LightingConsistency.*` 为 `6/6 PASSED`，日志见 `artifacts/lighting-consistency-cmake-test-ogre.log`。
- 默认表数值见 `artifacts/lighting-table.txt`。
- `git diff --check` 无空白错误；新组件在 `-std=c++14 -Wall -Wextra -Wshadow -Wconversion` 下无来自新文件的警告。

## 材质系统调用方式

```cpp
#include "OgreLightingConsistency.h"

Ogre::LightingCorrectionResult corrected =
    Ogre::LightingConsistencyCorrector::correct(
        litLinearColour, viewDistance, Ogre::LightingSetupStandard);

if (corrected.isColourFinite())
    litLinearColour = corrected.colour;
```

已有 `Ogre::Light` 时可用 `LightingConsistencyCorrector::parametersFromLight(light)` 传入其 `(range, constant, linear, quadratic)` 与 `powerScale`；传 `nullptr` 则使用固定的两设置 × 三档校准表。
