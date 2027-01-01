cmake_minimum_required(VERSION 3.22.1)
project(dmcviewer LANGUAGES C CXX)

# The debug APK is the one people install and try: the software renderer
# needs optimised native code in every configuration (-O0 runs it 5-10x
# slower). Later compile options win over the configuration's -O0.
if(ANDROID AND NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    add_compile_options(-O2)
endif()
if(MSVC)
    # The sources are UTF-8 and so is every text the core returns; without this
    # the compiler reads and writes them in the machine's own code page.
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>")
endif()
# The same arithmetic on every CPU: clang on arm64 (Apple, iOS, Android devices) fuses a*b+c into one
# rounding by default, which moved a particle colour from 60 to 59 against the x86 references in the host
# tests. Keep every multiply and add rounded on its own.
if(NOT MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-ffp-contract=off>)
endif()

# The renderer rasterises row bands on several cores.
find_package(Threads REQUIRED)

set(DMC_RENGINE_VENDOR ${CMAKE_CURRENT_SOURCE_DIR}/vendor/dmc-rengine-cpp)

# Canonical portable read-only dependency slice owned by DMC Rengine.
# Its own language/toolchain contract is external to this repository; Native
# Reader consumes it without modifying the submodule during the C++23 migration.
include(${DMC_RENGINE_VENDOR}/cmake/reader_core.cmake)

# Read-only MOT/PAC slice of the pinned Rengine checkout, rebuilt by Native
# Reader as C++23 (the target is defined after
# dmc_native_reader_require_cpp23 below). ReaderCore does not list these
# canonical sources yet; the submodule itself is never edited. Every file here
# is a parser/evaluator; nothing in this slice writes or repacks resources.
set(DMC_NATIVE_READER_RENGINE_VIEWER_SOURCES
    ${DMC_RENGINE_VENDOR}/src/formats/mot/parser.cpp
    ${DMC_RENGINE_VENDOR}/src/analysis/mod/motion_group.cpp
    ${DMC_RENGINE_VENDOR}/src/analysis/mod/animation_binding.cpp
    ${DMC_RENGINE_VENDOR}/src/formats/container.cpp
    ${DMC_RENGINE_VENDOR}/src/formats/relative_slot_container.cpp
    ${DMC_RENGINE_VENDOR}/src/formats/pac.cpp
    ${DMC_RENGINE_VENDOR}/src/formats/pnst.cpp
    ${DMC_RENGINE_VENDOR}/src/formats/shw.cpp
    ${DMC_RENGINE_VENDOR}/src/formats/hits.cpp
    # Stage and enemy families read by modules/module_families.cpp.
    ${DMC_RENGINE_VENDOR}/src/formats/lig2.cpp
    ${DMC_RENGINE_VENDOR}/src/formats/dca.cpp
    ${DMC_RENGINE_VENDOR}/src/formats/stage_txt.cpp
    ${DMC_RENGINE_VENDOR}/src/formats/so/graph.cpp
)

# Native Reader language authority is centralized here and remains target-scoped.
# Do not use repository-global CMAKE_CXX_STANDARD or Gradle -std= flags because
# those would also alter vendored dependency targets. Public is used only where
# a target's headers expose C++23 types to consumers.
function(dmc_native_reader_require_cpp23 target visibility)
    target_compile_features(${target} ${visibility} cxx_std_23)
    set_target_properties(${target} PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
    )
endfunction()

# Everything compiled into Native Reader is C++23, including the vendored
# Rengine ReaderCore. Its reader_core.cmake keeps declaring the older standard as a
# minimum feature; the target-scoped CXX_STANDARD 23 set here decides the
# actual language mode. The submodule itself is not edited.
dmc_native_reader_require_cpp23(dmc_rengine_reader_core PRIVATE)

# The pinned ReaderCore still expands the MOD local rotation as Rz*Ry*Rx; the
# executable builds Rx*Ry*Rz (dmc-rengine-cpp b403108). Swap in the Native
# Reader port of that one translation unit until the pin moves.
get_target_property(_dmc_reader_core_sources dmc_rengine_reader_core SOURCES)
list(FILTER _dmc_reader_core_sources EXCLUDE REGEX "/src/formats/mod/world_transform\\.cpp$")
list(APPEND _dmc_reader_core_sources
    ${CMAKE_CURRENT_SOURCE_DIR}/modules/rengine_port/world_transform.cpp)
set_property(TARGET dmc_rengine_reader_core PROPERTY SOURCES ${_dmc_reader_core_sources})
unset(_dmc_reader_core_sources)

add_library(dmc_native_reader_rengine_viewer STATIC
    ${DMC_NATIVE_READER_RENGINE_VIEWER_SOURCES})
target_link_libraries(dmc_native_reader_rengine_viewer PUBLIC DMCRengine::ReaderCore)
dmc_native_reader_require_cpp23(dmc_native_reader_rengine_viewer PRIVATE)
set_target_properties(dmc_native_reader_rengine_viewer PROPERTIES
    POSITION_INDEPENDENT_CODE ON)
if(ANDROID)
    target_compile_options(dmc_native_reader_rengine_viewer PRIVATE
        -ffunction-sections -fdata-sections)
endif()

# Native Reader product core: platform-neutral C++23 modules only. Android JNI,
# Swift/ObjC++, Win32 and Web/WASM shells must link this target rather than
# enumerating parser/renderer sources themselves.
set(DMC_NATIVE_READER_CORE_SOURCES
    dmc_resource.cpp
    decode_pipeline.cpp
    inspection_format.cpp
    adapters/mod_adapter.cpp
    adapters/scm_adapter.cpp
    modules/composite_builder.cpp
    modules/composite_placement.cpp
    modules/mod_attachment_resolver.cpp
    modules/model_texture_binding.cpp
    modules/resource_session.cpp
    modules/environment_collision.cpp
    modules/session_gallery.cpp
    modules/file_health.cpp
    modules/file_facts.cpp
    modules/preflight.cpp
    ${DMC_RENGINE_VENDOR}/src/core/sha256.cpp
    modules/scm_layout_compat.cpp
    modules/crash_recorder.cpp
    modules/session_lock.cpp
    modules/view_benchmark.cpp
    modules/session_inspection.cpp
    modules/uv_gallery.cpp
    modules/nr_shaders.cpp
    modules/game_material.cpp
    modules/game_lights.cpp
    modules/effect_spawn_sites.cpp
    modules/scene_projection.cpp
    modules/module_registry.cpp
    modules/module_model.cpp
    modules/module_texture.cpp
    modules/module_evt.cpp
    modules/dds_bcn.cpp
    modules/dds_bcn_encode.cpp
    modules/texture_reencode.cpp
    modules/ptx_framing_compat.cpp
    modules/ptx_runtime_compat.cpp
    modules/texture_companion.cpp
    modules/texture_set.cpp
    modules/workspace_graph.cpp
    modules/motion/skeleton_rig.cpp
    modules/motion/animated_local.cpp
    modules/motion/motion_clip.cpp
    modules/motion/effect_runtime.cpp
    modules/motion/effect_profile_registry.cpp
    modules/motion/motion_player.cpp
    modules/motion/part_attachment.cpp
    modules/motion/cloth_chain.cpp
    modules/motion/model_cloth.cpp
    modules/motion/uv_scroll.cpp
    modules/motion/motion_script.cpp
    modules/motion/motion_chart.cpp
    modules/raster_card.cpp
    modules/text_glyphs.cpp
    modules/format_views.cpp
    modules/format_charts.cpp
    modules/light_scene.cpp
    modules/picture_view.cpp
    modules/place_scene.cpp
    modules/flat_view.cpp
    modules/file_links.cpp
    modules/scene_grid.cpp
    modules/collision_shapes.cpp
    modules/collision_debug.cpp
    modules/neutral_texture.cpp
    modules/stage_room.cpp
    modules/module_hits.cpp
    modules/effect_bank.cpp
    modules/particle_sprt.cpp
    modules/generator.cpp
    modules/motion/enemy_effects.cpp
    modules/module_effects.cpp
    modules/font.cpp
    modules/module_font.cpp
    modules/stage_config.cpp
    modules/stage_markers.cpp
    modules/module_stage_config.cpp
    modules/sound.cpp
    modules/video.cpp
    modules/messages.cpp
    modules/known_fields.cpp
    modules/file_map.cpp
    modules/work_pool.cpp
    modules/session_tables.cpp
    modules/player_fields.cpp
    modules/effect_fields.cpp
    modules/script_words.cpp
    modules/module_families.cpp
    modules/demo.cpp
    modules/demo_session.cpp
    modules/module_demo.cpp
    modules/camera_control.cpp
    modules/view_gesture.cpp
    modules/slot_inflate.cpp
    modules/ptx_rgba.cpp
    modules/plain_text.cpp
    modules/motion/object_visibility.cpp
    modules/motion/own_motions.cpp
    modules/motion/action_effects.cpp
    modules/motion/coat_states.cpp
    modules/texture_override.cpp
    modules/frame_profile.cpp
    modules/module_archive.cpp
    modules/module_shadow.cpp
    modules/module_scripts.cpp
    modules/shadow_hull.cpp
    modules/pac_assembly.cpp
    spider/crusader.cpp
    spider/black_widow.cpp
    spider/model_placement_actions.cpp
    spider/session_compose_actions.cpp
    spider/session_texture_actions.cpp
    spider/texture_reencode_actions.cpp
    spider/stage_actions.cpp
    spider/app_info.cpp
    spider/about.cpp
    spider/glossary.cpp
    spider/open_actions.cpp
    spider/viewer_settings.cpp
    spider/motion_strip.cpp
    spider/companion_menu.cpp
    spider/collision_report.cpp
    spider/camera.cpp
    spider/game_library.cpp
    spider/game_volume.cpp
    spider/tool_bar.cpp
    spider/playback.cpp
    spider/picture_run.cpp
    spider/view_switches.cpp
    spider/touch.cpp
    spider/qr_code.cpp
    spider/shared_scene.cpp
    spider/hands.cpp
    spider/phone_camera.cpp
    spider/png_file.cpp
    spider/blender_model.cpp
    spider/blender_start.cpp
    spider/base_rooms.cpp
    spider/orb_weaver.cpp
    spider/headset.cpp
    spider/camera_files.cpp
    spider/webp_file.cpp
    spider/film_sound.cpp
    view_renderer.cpp
)

# The NR shaders (shaders/nr/*.vert, *.frag) go into the core as text:
# one generated table of file name and source, rewritten only when a file
# changes, so the library and the files cannot drift apart.
file(GLOB _nr_shader_files CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/nr/*.vert
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/nr/*.frag)
list(SORT _nr_shader_files)
set(_nr_shader_text "// Generated by CMake from shaders/nr/; do not edit.\n")
string(APPEND _nr_shader_text "#include \"dmcresource/nr_shaders.h\"\n\n")
string(APPEND _nr_shader_text "namespace dmcresource::nr::detail {\nnamespace {\n")
string(APPEND _nr_shader_text "constexpr EmbeddedSource kSources[] = {\n")
foreach(_nr_shader_file IN LISTS _nr_shader_files)
    get_filename_component(_nr_shader_name "${_nr_shader_file}" NAME)
    file(READ "${_nr_shader_file}" _nr_shader_source)
    string(APPEND _nr_shader_text "    {\"${_nr_shader_name}\", R\"glsl(${_nr_shader_source})glsl\"},\n")
endforeach()
string(APPEND _nr_shader_text "};\n}  // namespace\n\n")
string(APPEND _nr_shader_text "std::span<const EmbeddedSource> embedded_sources() noexcept { return kSources; }\n\n")
string(APPEND _nr_shader_text "}  // namespace dmcresource::nr::detail\n")
set(_nr_shader_out ${CMAKE_CURRENT_BINARY_DIR}/generated/nr_shader_sources.cpp)
file(WRITE ${_nr_shader_out}.in "${_nr_shader_text}")
configure_file(${_nr_shader_out}.in ${_nr_shader_out} COPYONLY)
list(APPEND DMC_NATIVE_READER_CORE_SOURCES ${_nr_shader_out})
unset(_nr_shader_text)
unset(_nr_shader_source)
unset(_nr_shader_files)

# Duplicate source entries can silently compile/link the same responsibility
# twice as the project grows. Treat that as an architecture/build error rather
# than relying on the linker to expose it later.
set(_dmc_native_reader_core_sources_unique ${DMC_NATIVE_READER_CORE_SOURCES})
list(REMOVE_DUPLICATES _dmc_native_reader_core_sources_unique)
list(LENGTH DMC_NATIVE_READER_CORE_SOURCES _dmc_native_reader_core_source_count)
list(LENGTH _dmc_native_reader_core_sources_unique _dmc_native_reader_core_unique_count)
if(NOT _dmc_native_reader_core_source_count EQUAL _dmc_native_reader_core_unique_count)
    message(FATAL_ERROR "Duplicate source entry in DMC_NATIVE_READER_CORE_SOURCES")
endif()
unset(_dmc_native_reader_core_sources_unique)
unset(_dmc_native_reader_core_source_count)
unset(_dmc_native_reader_core_unique_count)

# Ogg Vorbis decoder (third_party/stb_vorbis, public domain), plain C.
add_library(dmc_native_reader_stb_vorbis STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb_vorbis/stb_vorbis.c
)
target_compile_definitions(dmc_native_reader_stb_vorbis PRIVATE STB_VORBIS_NO_STDIO STB_VORBIS_NO_PUSHDATA_API)
if(MSVC)
    target_compile_options(dmc_native_reader_stb_vorbis PRIVATE /w)
else()
    target_compile_options(dmc_native_reader_stb_vorbis PRIVATE -w)
endif()

# Movies (the HD release's .wmv: ASF, Windows Media video and audio): a
# minimal FFmpeg (LGPL 2.1 or later), its signed release tarball fetched at
# build time and pinned by hash, configured with only the ASF demuxer and
# the Windows Media decoders and linked statically. third_party/ffmpeg.
option(DMC_NATIVE_READER_FFMPEG "Decode WMV movies with a minimal FFmpeg" ON)
set(DMC_NATIVE_READER_FFMPEG_LIBS "")
if(DMC_NATIVE_READER_FFMPEG AND WIN32)
    # configure is a shell script: MSYS2's bash runs it (with its make), never
    # the bash of WSL that Windows keeps in System32.
    if(MSVC)
        find_program(DMC_BASH NAMES bash PATHS C:/msys64/usr/bin $ENV{MSYS2_ROOT}/usr/bin NO_DEFAULT_PATH)
    else()
        find_program(DMC_BASH NAMES bash)
    endif()
    if(NOT DMC_BASH)
        message(WARNING "MSYS2's bash was not found: WMV movies will not play in this build")
        set(DMC_NATIVE_READER_FFMPEG OFF)
    endif()
endif()
if(DMC_NATIVE_READER_FFMPEG)
    include(ExternalProject)
    set(DMC_FFMPEG_VERSION 7.1.1)
    set(DMC_FFMPEG_SHA256 733984395e0dbbe5c046abda2dc49a5544e7e0e1e2366bba849222ae9e3a03b1)
    set(DMC_FFMPEG_INSTALL ${CMAKE_CURRENT_BINARY_DIR}/ffmpeg-install)
    set(DMC_FFMPEG_CONFIGURE
        --disable-everything --disable-programs --disable-doc --disable-network
        --disable-autodetect --disable-avdevice --disable-swscale --disable-swresample
        --disable-postproc --disable-avfilter --disable-debug
        --enable-static --disable-shared --enable-pic
        --enable-demuxer=asf
        --enable-decoder=wmv1,wmv2,wmv3,vc1,msmpeg4v3,wmav1,wmav2,wmapro
        --enable-parser=vc1
    )
    if(MSVC)
        list(APPEND DMC_FFMPEG_CONFIGURE --toolchain=msvc --target-os=win64 --arch=x86_64)
        # The same C runtime as the core.
        if(NOT CMAKE_MSVC_RUNTIME_LIBRARY OR CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "DLL")
            list(APPEND DMC_FFMPEG_CONFIGURE --extra-cflags=-MD)
        endif()
    else()
        list(APPEND DMC_FFMPEG_CONFIGURE --cc=${CMAKE_C_COMPILER})
        if(WIN32)
            list(APPEND DMC_FFMPEG_CONFIGURE --target-os=mingw32 --arch=x86_64)
        endif()
    endif()
    if(ANDROID)
        if(ANDROID_ABI STREQUAL "arm64-v8a")
            set(_dmc_ffmpeg_arch aarch64)
        elseif(ANDROID_ABI STREQUAL "armeabi-v7a")
            set(_dmc_ffmpeg_arch arm)
        elseif(ANDROID_ABI STREQUAL "x86_64")
            set(_dmc_ffmpeg_arch x86_64)
        else()
            set(_dmc_ffmpeg_arch x86)
        endif()
        list(APPEND DMC_FFMPEG_CONFIGURE
            --enable-cross-compile --target-os=android --arch=${_dmc_ffmpeg_arch}
            "--extra-cflags=--target=${CMAKE_C_COMPILER_TARGET} --sysroot=${CMAKE_SYSROOT}"
            "--extra-ldflags=--target=${CMAKE_C_COMPILER_TARGET} --sysroot=${CMAKE_SYSROOT}"
            --ar=${CMAKE_AR} --ranlib=${CMAKE_RANLIB} --nm=${CMAKE_NM} --strip=${CMAKE_STRIP})
        if(NOT _dmc_ffmpeg_arch MATCHES "^(aarch64|arm)$")
            list(APPEND DMC_FFMPEG_CONFIGURE --disable-x86asm)
        endif()
    else()
        list(APPEND DMC_FFMPEG_CONFIGURE --disable-x86asm)
    endif()
    if(NOT WIN32)
        find_program(DMC_MAKE NAMES gmake make REQUIRED)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
        # apple/build-ios.sh gives one architecture and the SDK's whole path.
        set(_dmc_ffmpeg_ios "-target ${CMAKE_OSX_ARCHITECTURES}-apple-ios${CMAKE_OSX_DEPLOYMENT_TARGET}")
        if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
            string(APPEND _dmc_ffmpeg_ios "-simulator")
        endif()
        string(APPEND _dmc_ffmpeg_ios " -isysroot ${CMAKE_OSX_SYSROOT}")
        list(APPEND DMC_FFMPEG_CONFIGURE
            --enable-cross-compile --target-os=darwin --arch=${CMAKE_OSX_ARCHITECTURES}
            "--extra-cflags=${_dmc_ffmpeg_ios}" "--extra-ldflags=${_dmc_ffmpeg_ios}")
    elseif(APPLE AND CMAKE_OSX_DEPLOYMENT_TARGET)
        # The same minimum macOS as the core, or the linker warns on every object.
        list(APPEND DMC_FFMPEG_CONFIGURE
            --extra-cflags=-mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET}
            --extra-ldflags=-mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET})
    endif()
    set(_dmc_ffmpeg_download_options "")
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
        list(APPEND _dmc_ffmpeg_download_options DOWNLOAD_EXTRACT_TIMESTAMP ON)
    endif()
    if(WIN32)
        set(_dmc_ffmpeg_steps
            BUILD_IN_SOURCE ON
            CONFIGURE_COMMAND ${CMAKE_COMMAND} -E true
            BUILD_COMMAND ${DMC_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffmpeg/build.sh
                <SOURCE_DIR> ${DMC_FFMPEG_INSTALL} ${DMC_FFMPEG_CONFIGURE}
            INSTALL_COMMAND ${CMAKE_COMMAND} -E true)
    else()
        set(_dmc_ffmpeg_steps
            CONFIGURE_COMMAND <SOURCE_DIR>/configure --prefix=${DMC_FFMPEG_INSTALL} ${DMC_FFMPEG_CONFIGURE}
            BUILD_COMMAND ${DMC_MAKE} -j8
            INSTALL_COMMAND ${DMC_MAKE} install)
    endif()
    ExternalProject_Add(dmc_ffmpeg
        URL https://ffmpeg.org/releases/ffmpeg-${DMC_FFMPEG_VERSION}.tar.xz
        URL_HASH SHA256=${DMC_FFMPEG_SHA256}
        ${_dmc_ffmpeg_download_options}
        PREFIX ${CMAKE_CURRENT_BINARY_DIR}/ffmpeg
        ${_dmc_ffmpeg_steps}
        BUILD_BYPRODUCTS
            ${DMC_FFMPEG_INSTALL}/lib/libavformat.a
            ${DMC_FFMPEG_INSTALL}/lib/libavcodec.a
            ${DMC_FFMPEG_INSTALL}/lib/libavutil.a
    )
    file(MAKE_DIRECTORY ${DMC_FFMPEG_INSTALL}/include)
    foreach(_dmc_ffmpeg_lib avformat avcodec avutil)
        add_library(dmc_ffmpeg_${_dmc_ffmpeg_lib} STATIC IMPORTED)
        set_target_properties(dmc_ffmpeg_${_dmc_ffmpeg_lib} PROPERTIES
            IMPORTED_LOCATION ${DMC_FFMPEG_INSTALL}/lib/lib${_dmc_ffmpeg_lib}.a
            INTERFACE_INCLUDE_DIRECTORIES ${DMC_FFMPEG_INSTALL}/include)
        add_dependencies(dmc_ffmpeg_${_dmc_ffmpeg_lib} dmc_ffmpeg)
        list(APPEND DMC_NATIVE_READER_FFMPEG_LIBS dmc_ffmpeg_${_dmc_ffmpeg_lib})
    endforeach()
endif()

add_library(dmc_native_reader_core STATIC
    ${DMC_NATIVE_READER_CORE_SOURCES}
)
if(DMC_NATIVE_READER_FFMPEG_LIBS)
    target_compile_definitions(dmc_native_reader_core PRIVATE DMC_NATIVE_READER_FFMPEG=1)
    target_link_libraries(dmc_native_reader_core PRIVATE ${DMC_NATIVE_READER_FFMPEG_LIBS})
    if(WIN32)
        target_link_libraries(dmc_native_reader_core PRIVATE bcrypt)
    else()
        target_link_libraries(dmc_native_reader_core PRIVATE m)
    endif()
endif()
if(WIN32)
    # The phone camera's sockets and this machine's addresses.
    target_link_libraries(dmc_native_reader_core PUBLIC ws2_32 iphlpapi)
endif()
add_library(DMCNativeReader::Core ALIAS dmc_native_reader_core)

dmc_native_reader_require_cpp23(dmc_native_reader_core PUBLIC)

target_include_directories(dmc_native_reader_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(dmc_native_reader_core
    PUBLIC
        DMCRengine::ReaderCore
        dmc_native_reader_rengine_viewer
        Threads::Threads
    PRIVATE
        dmc_native_reader_stb_vorbis
)

target_compile_definitions(dmc_native_reader_core PUBLIC
    DMC_NATIVE_READER_CPP23=1
    DMC_NATIVE_READER_SPIDER_CPP=1
)
if(MSVC)
    target_compile_options(dmc_native_reader_core PRIVATE /W4)
else()
    target_compile_options(dmc_native_reader_core PRIVATE -Wall -Wextra -Wpedantic)
endif()
set_target_properties(dmc_native_reader_core PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

# The C API over the core (capi/include/dmc_reader.h) for shells that are
# not Android: the Swift shells for macOS and iOS import it as DMCReader.
add_library(dmc_reader_capi STATIC capi/dmc_reader.cpp capi/dmc_payload.cpp)
target_include_directories(dmc_reader_capi PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/capi/include)
target_link_libraries(dmc_reader_capi PUBLIC DMCNativeReader::Core)
dmc_native_reader_require_cpp23(dmc_reader_capi PRIVATE)
set_target_properties(dmc_reader_capi PROPERTIES POSITION_INDEPENDENT_CODE ON)

# The same as one library to load: the Blender add-on's (blender/), and any
# other tool's that is no C++ program. Only dmc_* is visible.
option(DMC_NATIVE_READER_SHARED "Build the C API as one shared library" OFF)
if(DMC_NATIVE_READER_SHARED)
    add_library(dmc_reader_shared SHARED capi/dmc_reader.cpp capi/dmc_payload.cpp)
    target_include_directories(dmc_reader_shared PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/capi/include)
    target_link_libraries(dmc_reader_shared PRIVATE DMCNativeReader::Core)
    dmc_native_reader_require_cpp23(dmc_reader_shared PRIVATE)
    set_target_properties(dmc_reader_shared PROPERTIES OUTPUT_NAME dmc_reader WINDOWS_EXPORT_ALL_SYMBOLS ON)
    if(APPLE)
        target_link_options(dmc_reader_shared PRIVATE "-Wl,-dead_strip" "-Wl,-exported_symbol,_dmc_*")
    elseif(UNIX)
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/dmc_reader.map "{ global: dmc_*; local: *; };\n")
        target_link_options(dmc_reader_shared PRIVATE "-Wl,--gc-sections" "-Wl,--no-undefined"
            "-Wl,--version-script=${CMAKE_CURRENT_BINARY_DIR}/dmc_reader.map" -static-libstdc++ -static-libgcc)
    endif()
endif()

# The Metal view backend (macOS app builds: apple/build-mac.sh turns it on;
# host tests keep the software rasteriser so their pictures stay exact).
option(DMC_NATIVE_READER_METAL "Draw the view with Metal (macOS / iOS)" OFF)
if(APPLE AND DMC_NATIVE_READER_METAL)
    enable_language(OBJCXX)
    target_sources(dmc_reader_capi PRIVATE apple/metal_view_backend.mm)
    set_source_files_properties(apple/metal_view_backend.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc;-std=c++2b")
    target_compile_definitions(dmc_reader_capi PRIVATE DMC_NATIVE_READER_METAL=1)
    target_link_libraries(dmc_reader_capi PUBLIC "-framework Metal" "-framework QuartzCore" "-framework Foundation")
endif()

# Diagnostics build identity shared by every shell (the C API reports it too).
# Best-effort: source archives/non-git builders fall back to "unknown".
if(TRUE)
    set(DMC_NATIVE_READER_BUILD_SHA "unknown")
    find_package(Git QUIET)
    if(GIT_EXECUTABLE)
        execute_process(
            COMMAND ${GIT_EXECUTABLE} rev-parse --short=12 HEAD
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            OUTPUT_VARIABLE _dmc_native_reader_git_sha
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE _dmc_native_reader_git_result
        )
        if(_dmc_native_reader_git_result EQUAL 0 AND _dmc_native_reader_git_sha)
            set(DMC_NATIVE_READER_BUILD_SHA "${_dmc_native_reader_git_sha}")
        endif()
        unset(_dmc_native_reader_git_sha)
        unset(_dmc_native_reader_git_result)
    endif()
endif()
target_compile_definitions(dmc_reader_capi PRIVATE
    DMC_NATIVE_READER_BUILD_SHA="${DMC_NATIVE_READER_BUILD_SHA}"
)

# Android is deliberately a thin shell. It owns JNI/FD/lifecycle integration
# and direct Bitmap transport only; application decisions, resource parsing,
# texture attachment and render contracts stay in DMCNativeReader::Core.
# Portable modules and Rengine ReaderCore remain static link-time components;
# the APK must contain exactly one runtime DSO: libdmcviewer.so.
if(ANDROID)
    target_compile_options(dmc_native_reader_core PRIVATE
        -ffunction-sections
        -fdata-sections
    )

    add_library(dmcviewer SHARED
        app_native.cpp
        android/gles_view_backend.cpp
    )

    dmc_native_reader_require_cpp23(dmcviewer PRIVATE)

    target_compile_definitions(dmcviewer PRIVATE
        DMC_NATIVE_READER_BUILD_SHA="${DMC_NATIVE_READER_BUILD_SHA}"
    )

    target_link_libraries(dmcviewer PRIVATE
        DMCNativeReader::Core
        jnigraphics
        android
        EGL
        GLESv3
    )

    target_include_directories(dmcviewer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(dmcviewer PRIVATE
        -Wall -Wextra -Wpedantic
        -ffunction-sections
        -fdata-sections
    )
    # This DSO is an Android JNI boundary, not a public C++ plugin ABI.
    # Keep every declared JNI entry point while hiding implementation symbols;
    # discard unreachable static-module sections instead of shipping duplicate
    # shim/core libraries.
    target_link_options(dmcviewer PRIVATE
        "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/jni_exports.map"
        "-Wl,--gc-sections"
    )
    set_property(TARGET dmcviewer APPEND PROPERTY LINK_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/jni_exports.map")
endif()

# Win32 is a thin shell too, mirroring the Android JNI boundary above: it owns
# only the window, file dialog and pixel blit. Parsing, inspection and
# rendering all stay in DMCNativeReader::Core.
if(WIN32)
    add_executable(dmc_native_reader_win WIN32
        win_shell.cpp
    )

    target_link_libraries(dmc_native_reader_win PRIVATE
        DMCNativeReader::Core
        comdlg32
        shlwapi
        windowscodecs
    )
    target_compile_definitions(dmc_native_reader_win PRIVATE
        DMC_NATIVE_READER_BUILD_SHA="${DMC_NATIVE_READER_BUILD_SHA}"
    )

    dmc_native_reader_require_cpp23(dmc_native_reader_win PRIVATE)

    if(MINGW)
        # wWinMain: MinGW links the wide entry points with -municode.
        target_compile_options(dmc_native_reader_win PRIVATE -municode)
        target_link_options(dmc_native_reader_win PRIVATE -municode)
    endif()
endif()

# The desktop shell over the C API: one shell (desktop/app*.cpp) with a thin
# host per platform. A feature added to it reaches Linux and Windows at once.
if(NOT ANDROID AND NOT APPLE)
    add_library(dmc_native_reader_desktop_app STATIC
        desktop/app.cpp
        desktop/app_view.cpp
    )
    file(STRINGS ../../../../packaging/VERSION DMC_READER_VERSION LIMIT_COUNT 1)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ../../../../packaging/VERSION)
    target_compile_definitions(dmc_native_reader_desktop_app PRIVATE DMC_READER_VERSION="${DMC_READER_VERSION}")
    target_link_libraries(dmc_native_reader_desktop_app PUBLIC
        dmc_reader_capi
        DMCNativeReader::Core
    )
    dmc_native_reader_require_cpp23(dmc_native_reader_desktop_app PUBLIC)
    find_package(Threads REQUIRED)
    if(WIN32)
        # The graphics chip: Direct3D 11, loaded when the window starts.
        add_library(dmc_native_reader_gpu STATIC desktop/gpu.cpp windows/d3d11_view_backend.cpp)
        target_include_directories(dmc_native_reader_gpu PUBLIC desktop PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_compile_definitions(dmc_native_reader_gpu
            PUBLIC DMC_NATIVE_READER_GPU=1
            PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
        target_link_libraries(dmc_native_reader_gpu PUBLIC DMCNativeReader::Core)
        dmc_native_reader_require_cpp23(dmc_native_reader_gpu PRIVATE)

        add_executable(dmc_native_reader_desktop WIN32 desktop/host_win32.cpp)
        # Its icon and version (packaging/); a copy of the core alone builds without them.
        set(DMC_PACKAGING ${CMAKE_CURRENT_SOURCE_DIR}/../../../../packaging)
        if(EXISTS ${DMC_PACKAGING}/VERSION)
            enable_language(RC)
            file(STRINGS ${DMC_PACKAGING}/VERSION DMC_VERSION_TEXT LIMIT_COUNT 1)
            string(REPLACE "." "," DMC_VERSION_COMMAS "${DMC_VERSION_TEXT}")
            configure_file(${DMC_PACKAGING}/windows/reader.rc.in ${CMAKE_CURRENT_BINARY_DIR}/reader.rc @ONLY)
            configure_file(${DMC_PACKAGING}/windows/reader.ico ${CMAKE_CURRENT_BINARY_DIR}/reader.ico COPYONLY)
            target_sources(dmc_native_reader_desktop PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/reader.rc)
        endif()
        target_compile_definitions(dmc_native_reader_desktop PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
        target_link_libraries(dmc_native_reader_desktop PRIVATE
            dmc_native_reader_desktop_app dmc_native_reader_gpu Threads::Threads
            ole32 shell32 user32 gdi32 winmm uuid)
        if(MINGW)
            target_compile_options(dmc_native_reader_desktop PRIVATE -municode)
            target_link_options(dmc_native_reader_desktop PRIVATE -municode)
        endif()
        dmc_native_reader_require_cpp23(dmc_native_reader_desktop PRIVATE)
    else()
        # The graphics chip: Android's OpenGL ES 3 renderer, where the headers
        # are installed (libegl-dev libgles-dev); else the software one.
        option(DMC_NATIVE_READER_GLES "Draw the Linux window with OpenGL ES 3" ON)
        find_path(DMC_GLES_INCLUDE GLES3/gl3.h)
        find_path(DMC_EGL_INCLUDE EGL/egl.h)
        find_library(DMC_GLES_LIBRARY GLESv2)
        find_library(DMC_EGL_LIBRARY EGL)
        if(DMC_NATIVE_READER_GLES AND DMC_GLES_INCLUDE AND DMC_EGL_INCLUDE AND DMC_GLES_LIBRARY AND DMC_EGL_LIBRARY)
            add_library(dmc_native_reader_gpu STATIC desktop/gpu.cpp android/gles_view_backend.cpp)
            target_include_directories(dmc_native_reader_gpu
                PUBLIC desktop
                PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${DMC_GLES_INCLUDE} ${DMC_EGL_INCLUDE})
            target_compile_definitions(dmc_native_reader_gpu PUBLIC DMC_NATIVE_READER_GPU=1)
            target_link_libraries(dmc_native_reader_gpu PUBLIC DMCNativeReader::Core
                PRIVATE ${DMC_GLES_LIBRARY} ${DMC_EGL_LIBRARY})
            dmc_native_reader_require_cpp23(dmc_native_reader_gpu PRIVATE)
        else()
            message(STATUS "OpenGL ES 3 not used: the Linux window draws in software")
        endif()
        find_package(X11)
        if(X11_FOUND)
            add_executable(dmc_native_reader_linux desktop/host_x11.cpp)
            target_link_libraries(dmc_native_reader_linux PRIVATE
                dmc_native_reader_desktop_app Threads::Threads ${X11_LIBRARIES})
            target_include_directories(dmc_native_reader_linux PRIVATE ${X11_INCLUDE_DIR})
            dmc_native_reader_require_cpp23(dmc_native_reader_linux PRIVATE)
            if(TARGET dmc_native_reader_gpu)
                target_link_libraries(dmc_native_reader_linux PRIVATE dmc_native_reader_gpu)
            endif()
        else()
            message(STATUS "libX11 not found: the Linux desktop window is not built")
        endif()
    endif()
endif()

# Portable CLI companion for Linux, macOS, and Windows:
# inspection topics, reports, workspace scan, PNG export, and benchmarking.
if(NOT ANDROID)
    add_executable(dmc_native_reader_cli
        dmc_cli.cpp
        mcp_server.cpp
    )
    target_link_libraries(dmc_native_reader_cli PRIVATE
        dmc_reader_capi
        DMCNativeReader::Core
        Threads::Threads
    )
    target_compile_definitions(dmc_native_reader_cli PRIVATE
        DMC_NATIVE_READER_BUILD_SHA="${DMC_NATIVE_READER_BUILD_SHA}"
    )
    dmc_native_reader_require_cpp23(dmc_native_reader_cli PRIVATE)
endif()

option(DMC_NATIVE_READER_BUILD_TESTS "Build portable native regressions" OFF)
if(DMC_NATIVE_READER_BUILD_TESTS)
    enable_testing()
    set(DMC_NATIVE_READER_TESTS
        black_widow_state composite_builder composite_mod_scene composite_placement core_model_pipeline cxx23_profile dds_ptx_v1
        em028_corpus_contract effect_visualization gdata_legacy mod_spatial_adapter module_registry
        png_export_session ptx_model_texture ptx_runtime_compat ptx_transaction render_scene scm_authority
        spider_event_execution spider_model_execution uv_gallery session_inspection tm2_legacy workspace_graph
        effect_runtime motion_playback pac_assembly player_coat particle generator enemy_effects action_effects ptx_single_level bcn_formats gallery_mosaic texture_reencode_action gpu_view_frame view_benchmark fly_camera font stage_config families camera_control demo video photo_camera nr_shaders effect_sites game_material game_lights light_scene file_health viewer_settings crash_recorder text_utf8 view_gesture picture_view slot_inflate ptx_rgba object_visibility coat_states texture_override game_library game_volume tool_bar base_rooms orb_weaver headset camera_files shell_steps touch hands shared_scene phone_camera blender preflight about file_map work_pool session_tables shell_parity
    )
    set(_dmc_native_reader_tests_unique ${DMC_NATIVE_READER_TESTS})
    list(REMOVE_DUPLICATES _dmc_native_reader_tests_unique)
    list(LENGTH DMC_NATIVE_READER_TESTS _dmc_native_reader_test_count)
    list(LENGTH _dmc_native_reader_tests_unique _dmc_native_reader_test_unique_count)
    if(NOT _dmc_native_reader_test_count EQUAL _dmc_native_reader_test_unique_count)
        message(FATAL_ERROR "Duplicate test entry in DMC_NATIVE_READER_TESTS")
    endif()
    unset(_dmc_native_reader_tests_unique)
    unset(_dmc_native_reader_test_count)
    unset(_dmc_native_reader_test_unique_count)

    foreach(test_name IN LISTS DMC_NATIVE_READER_TESTS)
        add_executable(${test_name}_test
            ../../test/native/${test_name}_test.cpp)
        dmc_native_reader_require_cpp23(${test_name}_test PRIVATE)
        target_link_libraries(${test_name}_test PRIVATE DMCNativeReader::Core)
        # These regressions use assert; keep checks active in Release builds.
        if(MSVC)
            target_compile_options(${test_name}_test PRIVATE /UNDEBUG)
        else()
            target_compile_options(${test_name}_test PRIVATE -UNDEBUG)
        endif()
        target_compile_definitions(${test_name}_test PRIVATE
            DMC_NATIVE_READER_REPO_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../../..")
        add_test(NAME ${test_name} COMMAND ${test_name}_test)
    endforeach()

    # The C API, used from C exactly as a Swift shell sees it.
    add_executable(c_api_test ../../test/native/c_api_test.c)
    set_target_properties(c_api_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON LINKER_LANGUAGE CXX)
    target_link_libraries(c_api_test PRIVATE dmc_reader_capi)
    if(MSVC)
        target_compile_options(c_api_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(c_api_test PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME c_api COMMAND c_api_test)

    target_compile_definitions(shell_parity_test PRIVATE
        DMC_READER_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../../../..")

    # The desktop shell (Linux, Windows) driven without a window.
    if(TARGET dmc_native_reader_desktop_app)
        # Files of our own for the guide and the phone test (docs/guide).
        add_executable(dmc_make_samples ../../../../tools/samples/make_samples.cpp)
        dmc_native_reader_require_cpp23(dmc_make_samples PRIVATE)
        add_executable(dmc_make_pictures ../../../../tools/samples/make_pictures.cpp)
        target_link_libraries(dmc_make_pictures PRIVATE dmc_native_reader_desktop_app)
        dmc_native_reader_require_cpp23(dmc_make_pictures PRIVATE)
        add_executable(desktop_shell_test ../../test/native/desktop_shell_test.cpp)
        target_link_libraries(desktop_shell_test PRIVATE dmc_native_reader_desktop_app)
        dmc_native_reader_require_cpp23(desktop_shell_test PRIVATE)
        add_test(NAME desktop_shell COMMAND desktop_shell_test)
        # The same run drawn by the graphics chip (an emulated one will do).
        if(TARGET dmc_native_reader_gpu)
            add_executable(desktop_shell_gpu_test ../../test/native/desktop_shell_test.cpp)
            target_link_libraries(desktop_shell_gpu_test PRIVATE dmc_native_reader_desktop_app dmc_native_reader_gpu)
            dmc_native_reader_require_cpp23(desktop_shell_gpu_test PRIVATE)
            add_test(NAME desktop_shell_gpu COMMAND desktop_shell_gpu_test)
            add_executable(gpu_view_test ../../test/native/gpu_view_test.cpp)
            target_link_libraries(gpu_view_test PRIVATE dmc_native_reader_gpu)
            dmc_native_reader_require_cpp23(gpu_view_test PRIVATE)
            add_test(NAME gpu_view COMMAND gpu_view_test)
            set_tests_properties(desktop_shell_gpu gpu_view PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "DMC_READER_GPU=1;EGL_PLATFORM=surfaceless")
        endif()
    endif()

    add_executable(mcp_test ../../test/native/mcp_test.cpp mcp_server.cpp)
    target_link_libraries(mcp_test PRIVATE dmc_reader_capi DMCNativeReader::Core Threads::Threads)
    dmc_native_reader_require_cpp23(mcp_test PRIVATE)
    add_test(NAME mcp COMMAND mcp_test)

    # The same scene through Metal.
    if(APPLE AND NOT IOS)
        enable_language(OBJCXX)
        add_executable(gpu_view_test ../../test/native/gpu_view_test.cpp apple/metal_view_backend.mm)
        set_source_files_properties(apple/metal_view_backend.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc;-std=c++2b")
        target_link_libraries(gpu_view_test PRIVATE DMCNativeReader::Core
            "-framework Metal" "-framework QuartzCore" "-framework Foundation")
        dmc_native_reader_require_cpp23(gpu_view_test PRIVATE)
        add_test(NAME gpu_view COMMAND gpu_view_test)
        set_tests_properties(gpu_view PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    # Decoded payloads for an engine (API v4): textures and effect banks from bytes.
    add_executable(c_api_payload_test ../../test/native/c_api_payload_test.c)
    set_target_properties(c_api_payload_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON LINKER_LANGUAGE CXX)
    target_link_libraries(c_api_payload_test PRIVATE dmc_reader_capi)
    if(MSVC)
        target_compile_options(c_api_payload_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(c_api_payload_test PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME c_api_payload COMMAND c_api_payload_test)

    # Its thread contract: frames and changes of one session never overlap.
    add_executable(c_api_threads_test ../../test/native/c_api_threads_test.cpp)
    target_link_libraries(c_api_threads_test PRIVATE dmc_reader_capi)
    dmc_native_reader_require_cpp23(c_api_threads_test PRIVATE)
    if(MSVC)
        target_compile_options(c_api_threads_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(c_api_threads_test PRIVATE -UNDEBUG)
    endif()
    # The handle registry (B9) lives in the library, which has it only without
    # NDEBUG: the asserts above are forced on in the test, so it is told how the
    # library was built.
    target_compile_definitions(c_api_threads_test PRIVATE
        $<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:DMC_CAPI_RELEASE_LIBRARY>)
    add_test(NAME c_api_threads COMMAND c_api_threads_test)
endif()
