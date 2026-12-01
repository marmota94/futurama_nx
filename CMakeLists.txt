# futurama_nx: the recomp (base/, upstream, unchanged) built for the Nintendo Switch as a homebrew .nro.
# Configure through tools/build.sh: it passes FUT_BASE_DIR, a copy of base/ with patches/*.patch applied.
cmake_minimum_required(VERSION 3.25)
project(futurama_nx VERSION 0.1.0 LANGUAGES C CXX)

if(NOT NINTENDO_SWITCH)
    message(FATAL_ERROR "Switch only: configure with -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/Switch.cmake")
endif()

set(FUT_BASE_DIR "${CMAKE_SOURCE_DIR}/base" CACHE PATH "the upstream tree to build (tools/build.sh: patched copy)")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)                     # (gnu++20: newlib hides POSIX fseeko / ftello under strict -std=c++20)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# as upstream: no fused multiply-adds, so the floats stay as on the Xbox; 64-bit file offsets for the ISO.
# -O3 (M5: the CPU is the limit in the levels); no -ffast-math, so the float results stay those of -O2.
string(REPLACE "-O2" "-O3" CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}")
string(REPLACE "-O2" "-O3" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
add_compile_options(-Wall -Wextra -ffp-contract=off)
add_compile_definitions(_FILE_OFFSET_BITS=64)

# The game core: upstream's fut_core list (base/CMakeLists.txt), unchanged.
set(FUT_CORE_SOURCES
    src/core/FatalError.cpp
    src/core/XbeImage.cpp
    src/core/memory/MemoryManager.cpp
    src/core/fs/ImgArchive.cpp
    src/core/fs/Xdvdfs.cpp
    src/core/fs/Vfs.cpp
    src/game/script/ScriptVM.cpp
    src/game/script/ScriptNatives.cpp
    src/game/script/GameNatives.cpp
    src/engine/ni/NiStream.cpp
    src/engine/ni/NiObjects.cpp
    src/engine/ni/NiSceneGraph.cpp
    src/engine/ni/NiClone.cpp
    src/engine/ni/NiCollision.cpp
    src/engine/ni/NiCull.cpp
    src/engine/ni/NiOutline.cpp
    src/engine/ni/NiAnimation.cpp
    src/engine/ni/NiKeyframeManager.cpp
    src/engine/ni/NiRenderState.cpp
    src/engine/ni/ScreenCanvas.cpp
    src/engine/stream/StreamManager.cpp
    src/game/text/LanguageDb.cpp
    src/game/text/TextLayout.cpp
    src/game/text/TextObject.cpp
    src/game/input/Pad.cpp
    src/game/defs/Defs.cpp
    src/game/defs/CharacterDef.cpp
    src/game/defs/IngameEvent.cpp
    src/game/defs/ExplosionDef.cpp
    src/game/defs/EffectDefs.cpp
    src/game/defs/NpcDefs.cpp
    src/game/sound/GameSound.cpp
    src/game/sound/SoundEvents.cpp
    src/game/sound/SoundSystem.cpp
    src/game/level/LevelData.cpp
    src/game/level/LevelLoader.cpp
    src/game/level/LevelAnimation.cpp
    src/game/level/LightManager.cpp
    src/game/level/Intermission.cpp
    src/game/level/Session.cpp
    src/game/level/Hud.cpp
    src/game/level/Dialogue.cpp
    src/game/level/QuickSave.cpp
    src/game/level/Camera.cpp
    src/game/level/ScriptTriggers.cpp
    src/game/level/ClosestPoint.cpp
    src/game/level/Stage.cpp
    src/game/level/TriggerManager.cpp
    src/game/level/StagePreCache.cpp
    src/game/app/App.cpp
    src/game/app/Breakdown.cpp
    src/game/app/CheatCodes.cpp
    src/game/app/Contexts.cpp
    src/game/app/LanguageSelect.cpp
    src/game/app/ErrorOverlay.cpp
    src/game/app/Extras.cpp
    src/game/app/Frontend.cpp
    src/game/app/LoadPanel.cpp
    src/game/app/MemoryCards.cpp
    src/game/app/MenuScene.cpp
    src/game/app/MoviePlayer.cpp
    src/game/app/Options.cpp
    src/game/app/OptionsPanel.cpp
    src/game/app/PauseMenu.cpp
    src/game/app/SaveStorage.cpp
    src/game/object/Emitter.cpp
    src/game/object/Explosion.cpp
    src/game/object/Spell.cpp
    src/game/object/Fire.cpp
    src/game/object/GameObject.cpp
    src/game/object/Impact.cpp
    src/game/object/Ripple.cpp
    src/game/object/RespawnEffect.cpp
    src/game/object/Splash.cpp
    src/game/object/Laser.cpp
    src/game/object/Liquid.cpp
    src/game/object/MarkInstance.cpp
    src/game/object/Character.cpp
    src/game/object/LipSync.cpp
    src/game/object/CharacterUpdate.cpp
    src/game/object/Cannon.cpp
    src/game/object/ChickenWalker.cpp
    src/game/object/PlayerControl.cpp
    src/game/object/Destructable.cpp
    src/game/object/GenericNpc.cpp
    src/game/object/SimpleNpc.cpp
    src/game/object/Moveable.cpp
    src/game/object/Pickup.cpp
    src/game/object/RatRide.cpp
    src/game/object/Static.cpp
    src/game/physics/Physics.cpp
    src/game/data/ConfigFile.cpp
    src/render/xd3d/XD3DTypes.cpp
    src/render/xd3d/XD3DDevice.cpp
    src/render/nixbox/NiXBoxGeometryBuffers.cpp
    src/render/nixbox/NiXBoxRenderer.cpp
    src/render/nixbox/NiXBoxRenderState.cpp
    src/render/nixbox/NiXBoxLightManager.cpp
    src/render/nixbox/NiXBoxTexturePipeline.cpp
    src/audio/Wav.cpp
    src/audio/xdsound/XdsMath.cpp
    src/audio/xdsound/XdsDirectSound.cpp
    src/audio/vp/VpFrontEnd.cpp
    src/audio/vp/Vp.cpp
    src/audio/vp/VpBridge.cpp
    src/audio/vp/VpStream.cpp
    src/audio/dsp/DsImage.cpp
    src/audio/dsp/Dsp56300.cpp
    src/audio/dsp/McpxGp.cpp
    src/audio/dsp/McpxEp.cpp
    src/audio/dsp/AudioDsp.cpp
    src/video/xmv/XmvImage.cpp
    src/video/xmv/Wmv2Decoder.cpp
    src/video/xmv/Wmv2Kernels.cpp
    src/video/xmv/XmvDecoder.cpp
)
list(TRANSFORM FUT_CORE_SOURCES PREPEND "${FUT_BASE_DIR}/")
add_library(fut_core STATIC ${FUT_CORE_SOURCES})
target_include_directories(fut_core PUBLIC "${FUT_BASE_DIR}/src")

# The upstream platform files kept unchanged: the sound backend and the movie service (over the SDL shim in
# src/nx/SDL3), the texture decoder.
set(FUT_KEPT_SOURCES
    src/platform/sdl/SdlSoundBackend.cpp
    src/platform/sdl/MovieService.cpp
    src/render/TextureDecode.cpp
)
list(TRANSFORM FUT_KEPT_SOURCES PREPEND "${FUT_BASE_DIR}/")

# The Switch platform layer.
add_library(fut_nx STATIC
    src/nx/NxLog.cpp
    src/nx/NxLauncher.cpp
    src/nx/NxConfig.cpp
    src/nx/NxDevLoop.cpp
    src/nx/NxGamepads.cpp
    src/nx/NxAutotest.cpp
    src/nx/NxProfiler.cpp
    src/nx/NxTrainer.cpp
    src/nx/NxAudio.cpp
    src/nx/DkDevice.cpp
    ${FUT_KEPT_SOURCES}
)
find_package(ZLIB REQUIRED)                       # (portlibs: the dev loop's nxlink transfers)
target_include_directories(fut_nx PUBLIC src src/nx)   # (src/nx: the SDL3/SDL.h shim)
target_link_libraries(fut_nx PUBLIC fut_core ZLIB::ZLIB deko3d)

# The shaders (shaders/*.vert / *.frag, GLSL for uam) as romfs:/shaders/<name>.dksh.
dkp_add_asset_target(futurama_nx_romfs "${CMAKE_CURRENT_BINARY_DIR}/romfs")
foreach(shader fixedfunction.vert fixedfunction.frag simple.frag quad.vert clear.frag blit.frag overlay.vert overlay.frag)
    string(REGEX MATCH "[a-z]+$" stage "${shader}")
    string(REPLACE "." "_" name "${shader}")
    set(inlined "${CMAKE_CURRENT_BINARY_DIR}/shaders/${shader}")
    add_custom_command(
        OUTPUT "${inlined}"
        COMMAND "${CMAKE_COMMAND}" -DIN=${CMAKE_SOURCE_DIR}/shaders/${shader}
                -DINC=${CMAKE_SOURCE_DIR}/shaders/draw.glsl -DOUT=${inlined} -P ${CMAKE_SOURCE_DIR}/shaders/inline.cmake
        DEPENDS shaders/${shader} shaders/draw.glsl shaders/inline.cmake
        VERBATIM
    )
    nx_add_shader_program(shader_${name} "${inlined}" ${stage} OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/shaders/${shader}.dksh")
    dkp_install_assets(futurama_nx_romfs DESTINATION shaders TARGETS shader_${name})
endforeach()
# The draws' fragment programs' variants (DkDevice::Draw's choice), each <name>.frag.dksh from <source>.frag with
# defines: _early with EARLY_Z (no alpha test: its discard makes the GPU shade every fragment before the depth test;
# the depth test before the shader), simple_<m> with MODE=<m> (one stage setup, no specular, fog or YUV:
# shaders/simple.frag). Each entry: name:source:defines.
set(variants fixedfunction_early:fixedfunction:EARLY_Z simple_early:simple:EARLY_Z)
foreach(mode 0 5 10 13 16 26)                         # (DkDevice.cpp kSimpleModes)
    list(APPEND variants simple_${mode}:simple:MODE=${mode} simple_${mode}_early:simple:MODE=${mode},EARLY_Z)
endforeach()
foreach(variant IN LISTS variants)
    string(REPLACE ":" ";" parts "${variant}")
    list(GET parts 0 name)
    list(GET parts 1 base)
    list(GET parts 2 defines)
    set(inlined "${CMAKE_CURRENT_BINARY_DIR}/shaders/${name}.frag")
    add_custom_command(
        OUTPUT "${inlined}"
        COMMAND "${CMAKE_COMMAND}" -DIN=${CMAKE_SOURCE_DIR}/shaders/${base}.frag
                -DINC=${CMAKE_SOURCE_DIR}/shaders/draw.glsl -DOUT=${inlined} -DDEFINES=${defines}
                -P ${CMAKE_SOURCE_DIR}/shaders/inline.cmake
        DEPENDS shaders/${base}.frag shaders/draw.glsl shaders/inline.cmake
        VERBATIM
    )
    nx_add_shader_program(shader_${name}_frag "${inlined}" frag OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/shaders/${name}.frag.dksh")
    dkp_install_assets(futurama_nx_romfs DESTINATION shaders TARGETS shader_${name}_frag)
endforeach()

add_executable(futurama_nx
    app/nx/NxMain.cpp
)
# fut_core whole: every core object is linked now, so a symbol newlib / libnx lacks fails the build here, not later
# when the first caller appears
target_link_libraries(futurama_nx PRIVATE -Wl,--whole-archive fut_core -Wl,--no-whole-archive fut_nx)

nx_generate_nacp(futurama_nx.nacp
    NAME "Futurama"
    AUTHOR "futurama_nx"
    VERSION "${PROJECT_VERSION}"
)
nx_create_nro(futurama_nx
    NACP futurama_nx.nacp
    ROMFS futurama_nx_romfs
)
