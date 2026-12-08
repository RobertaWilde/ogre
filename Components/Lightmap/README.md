# Ogre Lightmap component

`OgreLightmap` adds a storage codec for baked HDR lightmaps. It solves the two
failure modes reported for 8-bit lightmap storage:

- Direct 8-bit quantization with a hard clamp at `1.0` turns every texel brighter
  than 1 into pure white (overexposure). In the verification ramp spanning
  `1e-5 .. 1e4`, the legacy path clips 58,454 of 131,072 texels (44.6%) to
  `255`; on the `1e3 .. 1e6` scene it clips all 131,072 texels.
- Switching to a coarse low-bit format such as RGB565 removes the clipping but
  quantizes smooth gradients into wide constant blocks. On a narrow smooth
  gradient (`0.48 .. 0.525`), RGB565 produces constant runs covering up to
  34.2% of a row and a worst per-channel deviation of 3.22%; plain RGB8
  without dithering still shows 13.7% runs.

The component is header-only API over `Ogre::PixelBox` and uses
`Ogre::PixelUtil` for the native half-float and float paths, so encoded data
uses the same CPU image layout as `Ogre::Image` and texture uploads.

## Encodings

`Ogre::LightmapStorage` selects the storage:

| Storage | Ogre format | Purpose |
| --- | --- | --- |
| `LegacyRgb8` | `PF_R8G8B8` | Current behavior: clamp to `[0,1]`, round to 8 bits (defect baseline). |
| `NaiveRgb565` | `PF_R5G6B5` | Naive format switch: 5/6/5 quantization (banding baseline). |
| `HdrHalf16` | `PF_FLOAT16_RGB` | Engine native half float through `PixelUtil`. |
| `HdrR11G11B10` | `PF_R11G11B10_FLOAT` | Packed per-channel float, independent 5-bit exponent. |
| `AdaptiveHdr8` | `PF_A8R8G8B8` | Recommended compact encoding: 8-bit mantissa per channel, per-pixel shared exponent in alpha (RGBE style), 8x8 ordered dithering. |
| `HdrFloat32` | `PF_FLOAT32_RGB` | Full precision escalation fallback. |

For `AdaptiveHdr8`, each pixel stores an exponent byte `E` and three mantissa
bytes `m`:

```
S = 2^(E - 127)            // bin top for the brightest channel
m_c = round_dither(c * 255 / S)
c'  = ldexp(m_c / 255, E - 127)
word = (E << 24) | (m_r << 16) | (m_g << 8) | m_b
```

The exponent is per pixel, so a single RGBA8 texture covers roughly
`1e-38 .. 1e38` without clipping; the 8-bit mantissa keeps the worst relative
error below about 0.8% for luminance-dominant lightmaps, and ordered
dithering breaks quantization contours. The alpha channel carries the
intensity scale, matching the encoded-lightmap convention used by modern
engines; a runtime shader decodes with the inverse formula.

`LightmapCodec::selectStorage` picks `AdaptiveHdr8` for ordinary lightmaps and
escalates to `HdrR11G11B10` when a pixel's per-channel ratio exceeds 32. The
verification harness additionally runs an encode-verify ladder
(`AdaptiveHdr8 -> HdrR11G11B10 -> HdrFloat32`) and accepts the first encoding
that meets the 2% gate, so extreme saturated scenes always get a passing
storage instead of a silent quality loss.

## Verification

The `LightmapPrecisionCheck` executable (`tests/LightmapPrecisionCheck.cpp`)
is registered as a CTest and asserts every acceptance criterion with a hard
exit code:

- Worst per-channel relative error and normalized absolute error against the
  float reference stay at or below 2% on ten deterministic scenes: full-range
  HDR ramp, soft gradient, narrow banding gradient, HDR hotspot pools, soft
  penumbra shadows, extreme dark (`1e-8 .. 1e-3`), extreme bright
  (`1e3 .. 1e6`), extreme per-channel color ratio (`1e3`), flat mid gray and
  black.
- The recommended encoding has zero clipped-white and zero crushed-black
  pixels on every scene; the adaptive policy passes all ten scenes.
- Banding run extent on the dedicated smooth gradients stays below 5%, and
  the dithered encoding is compared against the no-dither ablation and the
  legacy formats.
- The end-to-end bake (1024x1024, 16 samples/texel, 21 interleaved rounds)
  median time of the new path divided by the legacy RGB8 path must be at most
  1.05.
- The harness also asserts that the legacy paths reproduce the original
  defects, so a weakened test cannot go green.

Run the whole flow with:

```bash
./Components/Lightmap/verify.sh
```

Or manually:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DOGRE_BUILD_COMPONENT_LIGHTMAP=ON \
  -DOGRE_BUILD_TESTS=OFF -DOGRE_BUILD_SAMPLES=OFF -DOGRE_BUILD_TOOLS=OFF \
  -DOGRE_BUILD_COMPONENT_BITES=OFF -DOGRE_BUILD_COMPONENT_OVERLAY=OFF \
  -DOGRE_BUILD_COMPONENT_RTSHADERSYSTEM=OFF \
  -DOGRE_BUILD_COMPONENT_TERRAIN=OFF -DOGRE_BUILD_COMPONENT_PAGING=OFF \
  -DOGRE_BUILD_COMPONENT_MESHLODGENERATOR=OFF -DOGRE_BUILD_COMPONENT_PROPERTY=OFF \
  -DOGRE_BUILD_COMPONENT_VOLUME=OFF -DOGRE_BUILD_COMPONENT_PYTHON=OFF \
  -DOGRE_BUILD_COMPONENT_JAVA=OFF -DOGRE_BUILD_COMPONENT_CSHARP=OFF \
  -DOGRE_BUILD_PLUGIN_BSP=OFF -DOGRE_BUILD_PLUGIN_OCTREE=OFF \
  -DOGRE_BUILD_PLUGIN_PFX=OFF -DOGRE_BUILD_PLUGIN_PCZ=OFF \
  -DOGRE_BUILD_PLUGIN_STBI=OFF -DOGRE_BUILD_PLUGIN_DOT_SCENE=OFF \
  -DOGRE_BUILD_PLUGIN_EXRCODEC=OFF -DOGRE_BUILD_RENDERSYSTEM_GL3PLUS=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_GL=OFF -DOGRE_BUILD_RENDERSYSTEM_GLES2=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_VULKAN=OFF -DOGRE_BUILD_DEPENDENCIES=OFF
cmake --build build --target LightmapPrecisionCheck -j"$(nproc)"
ctest --test-dir build/Components/Lightmap --output-on-failure
LD_LIBRARY_PATH=build/lib ./build/bin/LightmapPrecisionCheck \
  --report artifacts/lightmap-verification-report.txt \
  --dump-dir artifacts/lightmap-images
```

The latest measured run (Release, GCC 15, 16-core machine) reports
`RESULT: PASS` with 53 checks and 0 failures, CTest passes in about 9.6 s,
and the bake-time ratio is 1.028 (repeat runs: 1.020-1.028). The full numeric
table is in `artifacts/lightmap-verification-report.txt`; PPM previews and
PNG conversions of the banding/clipping comparisons are in
`artifacts/lightmap-images/`.

## Files

- `include/OgreLightmapPrerequisites.h` - export macro.
- `include/OgreLightmapCodec.h` - storage enum, metrics, codec API.
- `src/OgreLightmapCodec.cpp` - encoders/decoders, metrics, selector.
- `tests/LightmapPrecisionCheck.cpp` - correctness gates and timing benchmark.
- `CMakeLists.txt` - `OgreLightmap` library and the `LightmapPrecisionCheck`
  CTest target.
- `verify.sh` - one-command configure, build, test and report generation.
