# 动画状态切换姿态连续性验收报告（UID 82163）

## 交付内容

- `OgreMain/include/OgreAnimationStateBlender.h`：公开的 `Ogre::AnimationStateBlender`、`Settings`、`PlayOptions`、`Snapshot`。
- `OgreMain/src/OgreAnimationStateBlender.cpp`：零权重入场、绝对时间重基线、有限活动状态、精确姿态回退、事务快照。
- `OgreMain/include/OgreSkeleton.h` / `OgreMain/src/OgreSkeleton.cpp`：在动画求值之后应用局部姿态混合的内部钩子，避免额外的骨架更新顺序依赖。
- `OgreMain/include/Ogre.h`、`Docs/src/manual.md`：公开头文件与使用说明。
- `Tests/OgreMain/src/AnimationStateBlenderTests.cpp`：6 个 GTest 用例，由现有 `Tests/CMakeLists.txt` 的 GLOB 自动收入 `Test_Ogre`。
- `Tests/benchmark/AnimationStateBlenderBench.cpp`：逐帧切换开销基准，注册为 `AnimationStateBlenderBench` CTest。

## 方案

1. `play()` 在切换瞬间把目标状态以零权重加入；现有状态权重不变，因此该帧输出姿态与切换前完全一致。
2. 淡入进度由 `elapsed / duration` 的绝对时间计算并做 smoothstep，不从上一帧权重累加。中断时把当前权重整体重基线，再引入新目标；任意 A→B→C、中途打断、重复切换都只改变连续量。
3. 默认最多同时求值 2 个状态。第三个重叠切换会捕获当前局部骨骼姿态，改为“一个目标动画 + 姿态快照插值”；活动状态数保持有界，同时避免为每个旧动画继续付出整副骨架的求值成本。
4. 所有活动状态、计时器、快照均属于 blender 实例；没有全局注册表、静态可变状态或跨角色互斥锁。
5. `play()` 先完成名称、层、时长、速度校验，失败不修改任何状态；`save()` / `restore()` 提供事务回退，恢复前先整体校验快照，避免部分写入。

## 验收对照

| 要求 | 实现与证据 |
| --- | --- |
| 任意切换路径下姿态连续 | `SwitchIsContinuousAcrossEveryOrderedPair` 遍历 A/B/C 全部有序对；切换瞬间根骨骼位移误差小于 `1e-6`。`InterruptedTransitionsDoNotJump` 连续打断 200 次；`PoseFallbackKeepsBurstsContinuousAndBounded` 在高频突发下最大跳变为 `0`（小于 `1e-6`）。 |
| 切换开销不超过基线 1.2 倍 | 24 骨骼、3 动画、每骨骼 21 关键帧、20 万帧、每 8 帧切换一次。实测基线 `3185.748 ns/帧`，blender `2777.223 ns/帧`，比值 `0.8718`，低于 `1.2`。基线是同样每帧求值骨架的两状态手动交叉淡入淡出。 |
| 大量角色同屏无竞争 | `ManyCharactersUpdateWithoutSharedContention` 创建 16 个独立角色，4 个线程各更新 4 个角色、每个 2000 次切换；权重和状态零失败。实现无全局可变状态、无共享临时缓冲、无跨实例锁。 |
| 连续切换一万次不累积误差 | `TenThousandSwitchesDoNotDrift` 连续切换 10000 次；每次完成后目标姿态与期望位置误差小于 `1e-5`，所有状态权重有限且位于 `[0,1]`，最终活动状态数为 1。 |
| 异常状态可回退 | `InvalidInputAndSnapshotsAreTransactional` 验证不存在动画名、`NaN` 时长、`Inf` 时长均返回 `false` 且权重/时间不变；修改后再 `restore(snapshot)` 能精确回到保存时刻，跨实例/过期快照被拒绝。 |

## 使用方式

```cpp
Ogre::AnimationStateBlender blender(entity);

// 目标状态以当前权重入场（通常为 0），本帧姿态不跳变。
blender.play("Run", 0.2f);

// 每帧、在实体骨架求值之前调用。
blender.update(frameDeltaSeconds);
```

分层角色（base、上半身、手部等）应为每层创建独立 blender，并通过 `Settings::managedAnimations` 指定互不重叠的状态集合。这样一层的切换不会淡出其他层。

## 复现命令

```bash
cmake -S . -B build-anim-tests -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DOGRE_BUILD_DEPENDENCIES=OFF -DOGRE_BUILD_TESTS=ON -DOGRE_BUILD_SAMPLES=OFF \
  -DOGRE_BUILD_TOOLS=OFF -DOGRE_BUILD_COMPONENT_BITES=ON \
  -DOGRE_BUILD_COMPONENT_OVERLAY=ON -DOGRE_BUILD_COMPONENT_RTSHADERSYSTEM=ON \
  -DOGRE_BUILD_RENDERSYSTEM_GL3PLUS=OFF -DOGRE_BUILD_RENDERSYSTEM_GL=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_GLES2=OFF -DOGRE_BUILD_RENDERSYSTEM_VULKAN=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_TINY=ON

cmake --build build-anim-tests --target Test_Ogre AnimationStateBlenderBench -j16

cd build-anim-tests/bin
./Test_Ogre --gtest_filter='AnimationStateBlenderTests.*' --gtest_color=no
./AnimationStateBlenderBench
```

## 实测结果

- GTest：`6/6 PASSED`，日志见 `artifacts/animation-state-blender-tests.log`。
- ASan + UBSan（`-O1`、`-fsanitize=address,undefined`）：`6/6 PASSED`，无 sanitizer 诊断，日志见 `artifacts/animation-state-blender-asan-ubsan.log`。
- 性能基准：`baseline_ns_per_frame=3185.748`、`blender_ns_per_frame=2777.223`、`ratio=0.8718`、`max_active_states=2`，`AnimationStateBlenderBench: PASS`，日志见 `artifacts/animation-state-blender-bench.log`。
- `git diff --check` 无空白错误；新增源码在项目现有 `-Wall -Wextra -Wshadow` 选项下无自身告警。

说明：本容器的最小构建 `resources.cfg` 未包含预置的 `Tests` 资源组，因此历史上依赖 `jaiqua.mesh` 等样例资源的用例无法在该配置下完成；新增测试已实际编译并链接进 `Test_Ogre`，并通过上述独立筛选运行。动画核心回归用例 `AnimationTests.CloneSplineNodeTrack` 与不依赖样例资源的 `SkeletonTests.MeshWithSkeletonDestroyedAfterRoot` 同样通过。
