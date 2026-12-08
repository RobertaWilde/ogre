#-------------------------------------------------------------------
# This file is part of the CMake build system for OGRE
#     (Object-oriented Graphics Rendering Engine)
# For the latest info, see http://www.ogre3d.org/
#
# The contents of this file are placed in the public domain. Feel
# free to make use of it in any way you like.
#-------------------------------------------------------------------

############################################################
# Lightmap component: HDR lightmap storage codecs and the
# precision / bake-time verification executable.
############################################################

file(GLOB HEADER_FILES "${CMAKE_CURRENT_SOURCE_DIR}/include/*.h")
file(GLOB SOURCE_FILES "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_definitions(-DOGRE_LIGHTMAP_EXPORTS ${OGRE_VISIBILITY_FLAGS})

add_library(OgreLightmap ${OGRE_COMP_LIB_TYPE} ${HEADER_FILES} ${SOURCE_FILES})
set_target_properties(OgreLightmap PROPERTIES VERSION ${OGRE_SOVERSION} SOVERSION ${OGRE_SOVERSION})
target_link_libraries(OgreLightmap PUBLIC OgreMain)

target_compile_options(OgreLightmap PRIVATE ${OGRE_FP_FLAGS})

target_include_directories(OgreLightmap PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
  $<INSTALL_INTERFACE:include/OGRE/Lightmap>)

include_directories("${PROJECT_SOURCE_DIR}/OgreMain/include" "${PROJECT_BINARY_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/include")

ogre_config_framework(OgreLightmap)
ogre_config_component(OgreLightmap)

install(FILES ${HEADER_FILES}
  DESTINATION include/OGRE/Lightmap
)

# Precision and performance gate for the lightmap storage codecs.
add_executable(LightmapPrecisionCheck tests/LightmapPrecisionCheck.cpp)
target_link_libraries(LightmapPrecisionCheck PRIVATE OgreLightmap OgreMain)
target_include_directories(LightmapPrecisionCheck PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${PROJECT_SOURCE_DIR}/OgreMain/include"
  "${PROJECT_BINARY_DIR}/include")
set_target_properties(LightmapPrecisionCheck PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
if(NOT WIN32)
  set_target_properties(LightmapPrecisionCheck PROPERTIES
    BUILD_RPATH "${PROJECT_BINARY_DIR}/lib:${PROJECT_BINARY_DIR}/bin")
endif()

enable_testing()
add_test(NAME LightmapPrecisionCheck
  COMMAND LightmapPrecisionCheck)
