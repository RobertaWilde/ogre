#!/usr/bin/env bash
# Reproducible precision and bake-time verification for the Ogre Lightmap
# component. Configures a minimal OgreMain build, builds the
# LightmapPrecisionCheck executable, runs every gate and writes the report
# plus preview images under artifacts/.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
BUILD_DIR="${ROOT}/build"
ARTIFACT_DIR="${ROOT}/artifacts"
IMAGE_DIR="${ARTIFACT_DIR}/lightmap-images"

mkdir -p "${IMAGE_DIR}"

cmake -S "${ROOT}" -B "${BUILD_DIR}" \
  -DCMAKE_BUILD_TYPE=Release \
  -DOGRE_BUILD_TESTS=OFF \
  -DOGRE_BUILD_SAMPLES=OFF \
  -DOGRE_BUILD_TOOLS=OFF \
  -DOGRE_BUILD_COMPONENT_BITES=OFF \
  -DOGRE_BUILD_COMPONENT_OVERLAY=OFF \
  -DOGRE_BUILD_COMPONENT_RTSHADERSYSTEM=OFF \
  -DOGRE_BUILD_COMPONENT_TERRAIN=OFF \
  -DOGRE_BUILD_COMPONENT_PAGING=OFF \
  -DOGRE_BUILD_COMPONENT_MESHLODGENERATOR=OFF \
  -DOGRE_BUILD_COMPONENT_PROPERTY=OFF \
  -DOGRE_BUILD_COMPONENT_VOLUME=OFF \
  -DOGRE_BUILD_COMPONENT_LIGHTMAP=ON \
  -DOGRE_BUILD_COMPONENT_PYTHON=OFF \
  -DOGRE_BUILD_COMPONENT_JAVA=OFF \
  -DOGRE_BUILD_COMPONENT_CSHARP=OFF \
  -DOGRE_BUILD_PLUGIN_BSP=OFF \
  -DOGRE_BUILD_PLUGIN_OCTREE=OFF \
  -DOGRE_BUILD_PLUGIN_PFX=OFF \
  -DOGRE_BUILD_PLUGIN_PCZ=OFF \
  -DOGRE_BUILD_PLUGIN_STBI=OFF \
  -DOGRE_BUILD_PLUGIN_DOT_SCENE=OFF \
  -DOGRE_BUILD_PLUGIN_EXRCODEC=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_GL3PLUS=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_GL=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_GLES2=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_VULKAN=OFF \
  -DOGRE_BUILD_DEPENDENCIES=OFF

cmake --build "${BUILD_DIR}" --target LightmapPrecisionCheck --parallel "$(nproc)"

export LD_LIBRARY_PATH="${BUILD_DIR}/lib:${BUILD_DIR}/bin${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
"${BUILD_DIR}/bin/LightmapPrecisionCheck" \
  --report "${ARTIFACT_DIR}/lightmap-verification-report.txt" \
  --dump-dir "${IMAGE_DIR}" \
  2>&1 | tee "${ARTIFACT_DIR}/lightmap-run-console.log"
