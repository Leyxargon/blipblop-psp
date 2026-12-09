cmake_minimum_required(VERSION 3.18)
set(PSP_PORT_VERSION "1.1" CACHE STRING "PSP release version")
set(PSP_PRODUCT_TITLE "Blip & Blop: Balls of Steel")
project(blipblop_psp VERSION ${PSP_PORT_VERSION} LANGUAGES C CXX)

if(NOT PSP)
    message(FATAL_ERROR "Configure this project with psp-cmake.")
endif()

option(PSP_DEV_TOOLS "Enable PSP developer input shortcuts and test arguments" OFF)
option(PSP_LEVEL_JUMPS "Enable SELECT+L/R level navigation in developer builds" ON)
if(PSP_PORT_VERSION STREQUAL "1.00" OR PSP_PORT_VERSION STREQUAL "1.1")
    set(STANDALONE_DEFAULT ON)
    set(LOGGING_DEFAULT OFF)
else()
    set(STANDALONE_DEFAULT OFF)
    set(LOGGING_DEFAULT ON)
endif()
option(PSP_STANDALONE "Read all game assets from DATA.PSAR" ${STANDALONE_DEFAULT})
option(PSP_LOGGING "Enable development logging and telemetry" ${LOGGING_DEFAULT})
set(OPTIMIZATION_DEFAULT Os)
set(MEDIA_ENGINE_DEFAULT OFF)
set(PSP_APP_VERSION "${PROJECT_VERSION}")
if(PSP_PORT_VERSION STREQUAL "1.1")
    set(PSP_APP_VERSION "1.10")
    set(OPTIMIZATION_DEFAULT O2)
    set(MEDIA_ENGINE_DEFAULT ON)
endif()
option(PSP_MEDIA_ENGINE "Decode music through the native PSP MP3 API" ${MEDIA_ENGINE_DEFAULT})
if(PSP_MEDIA_ENGINE AND NOT PSP_STANDALONE)
    message(FATAL_ERROR "The MP3 resource layout requires PSP_STANDALONE")
endif()
set(PSP_RELEASE_OPTIMIZATION "${OPTIMIZATION_DEFAULT}" CACHE STRING "Release optimization level (Os or O2)")
set_property(CACHE PSP_RELEASE_OPTIMIZATION PROPERTY STRINGS Os O2)
if(NOT PSP_RELEASE_OPTIMIZATION MATCHES "^(Os|O2)$")
    message(FATAL_ERROR "PSP_RELEASE_OPTIMIZATION must be Os or O2")
endif()
set(UPSTREAM "${CMAKE_CURRENT_SOURCE_DIR}/../sources/sdl2")
file(GLOB_RECURSE GAME_SOURCES CONFIGURE_DEPENDS "${UPSTREAM}/src/*.cpp")

find_package(SDL2 CONFIG REQUIRED COMPONENTS SDL2-static)
find_package(PkgConfig REQUIRED)
pkg_check_modules(IMAGE REQUIRED SDL2_image)
pkg_check_modules(MIXER REQUIRED SDL2_mixer)
find_program(PATCH_EXECUTABLE patch REQUIRED)

# Apply the platform adaptations to build-tree copies of upstream files.
set(OVERLAY "${CMAKE_CURRENT_BINARY_DIR}/overlay")
set(PATCH_WORK "${CMAKE_CURRENT_BINARY_DIR}/patch-work")
set(PSP_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/psp.patch")
set(FP32_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/fp32.patch")
set(NATIVE_RENDERER_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/native_renderer.patch")
set(ASSET_PACING_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/asset_pacing.patch")
set(REFINEMENT_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/refinement.patch")
set(FINAL_RELEASE_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/final_release.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${PSP_PATCH}" "${FP32_PATCH}" "${NATIVE_RENDERER_PATCH}" "${ASSET_PACING_PATCH}" "${REFINEMENT_PATCH}" "${FINAL_RELEASE_PATCH}")
set(PATCHED_FILES
    cinematics/rpg_player.cpp
    cinematics/rpg_player.h
    core/config.cpp
    core/config.h
    core/main.cpp
    core/game.cpp
    core/game.h
    core/game_screens.cpp
    core/startup.cpp
    engine/input.cpp
    engine/font.cpp
    engine/font.h
    engine/graphics.h
    engine/music_bank.h
    engine/picture.h
    engine/picture_bank.cpp
    engine/sdl_surface.cpp
    engine/sdl_surface.h
    engine/sound.h
    engine/sound_bank.h
    engine/update_regulator.h
    entities/gore_splatter.cpp
    entities/gore_splatter.h
    entities/sprite.cpp
    entities/sprite.h
    level/world.h
    level/scroll.cpp
    level/effects.cpp
    level/weather_snow.cpp
    level/scroll.h
    level/events/event_lock.cpp
    level/events/event_music.cpp
    level/backgrounds/background_poke_crate_falling.cpp
    level/backgrounds/background_poke_crate_platform.cpp
    level/backgrounds/background_poke_crate_platform_2.cpp
    level/backgrounds/background_poke_switch.cpp
    menus/main_menu.cpp
    menus/pause_menu.cpp
    menus/menu_list.h
    menus/menu_list.cpp
    menus/options_menu.h
    menus/options_menu.cpp
    menus/menu_game.h
    menus/title_screen.h
    menus/keys_menu.h
    menus/keys_menu.cpp
    menus/join_screen.cpp
    menus/character_selection.h
    menus/character_selection.cpp
    menus/options_panel.cpp
    menus/options_panel.h
)
file(STRINGS "${FP32_PATCH}" FP32_FILES REGEX "^--- a/")
list(TRANSFORM FP32_FILES REPLACE "^--- a/" "")
file(STRINGS "${REFINEMENT_PATCH}" REFINEMENT_FILES REGEX "^--- a/")
list(TRANSFORM REFINEMENT_FILES REPLACE "^--- a/" "")
file(STRINGS "${FINAL_RELEASE_PATCH}" FINAL_FILES REGEX "^--- a/")
list(TRANSFORM FINAL_FILES REPLACE "^--- a/" "")
list(APPEND PATCHED_FILES ${FP32_FILES} ${REFINEMENT_FILES} ${FINAL_FILES})
list(REMOVE_DUPLICATES PATCHED_FILES)
foreach(source IN LISTS PATCHED_FILES)
    configure_file("${UPSTREAM}/src/${source}" "${PATCH_WORK}/${source}" COPYONLY)
endforeach()
execute_process(COMMAND "${PATCH_EXECUTABLE}" --batch --forward --fuzz=0 -p1 -i "${PSP_PATCH}"
    WORKING_DIRECTORY "${PATCH_WORK}" RESULT_VARIABLE PSP_PATCH_RESULT)
if(NOT PSP_PATCH_RESULT STREQUAL "0")
    message(FATAL_ERROR "Cannot apply PSP adaptations: ${PSP_PATCH_RESULT}")
endif()
execute_process(COMMAND "${PATCH_EXECUTABLE}" --batch --forward --fuzz=0 -p1 -i "${FP32_PATCH}"
    WORKING_DIRECTORY "${PATCH_WORK}" RESULT_VARIABLE FP32_PATCH_RESULT)
if(NOT FP32_PATCH_RESULT STREQUAL "0")
    message(FATAL_ERROR "Cannot apply single-precision adaptations: ${FP32_PATCH_RESULT}")
endif()
execute_process(COMMAND "${PATCH_EXECUTABLE}" --batch --forward --fuzz=0 -p1 -i "${NATIVE_RENDERER_PATCH}"
    WORKING_DIRECTORY "${PATCH_WORK}" RESULT_VARIABLE NATIVE_RENDERER_PATCH_RESULT)
if(NOT NATIVE_RENDERER_PATCH_RESULT STREQUAL "0")
    message(FATAL_ERROR "Cannot apply PSP native renderer adaptations: ${NATIVE_RENDERER_PATCH_RESULT}")
endif()
execute_process(COMMAND "${PATCH_EXECUTABLE}" --batch --forward --fuzz=0 -p1 -i "${ASSET_PACING_PATCH}"
    WORKING_DIRECTORY "${PATCH_WORK}" RESULT_VARIABLE ASSET_PACING_PATCH_RESULT)
if(NOT ASSET_PACING_PATCH_RESULT STREQUAL "0")
    message(FATAL_ERROR "Cannot apply PSP asset pacing adaptations: ${ASSET_PACING_PATCH_RESULT}")
endif()
execute_process(COMMAND "${PATCH_EXECUTABLE}" --batch --forward --fuzz=0 -p1 -i "${REFINEMENT_PATCH}"
    WORKING_DIRECTORY "${PATCH_WORK}" RESULT_VARIABLE REFINEMENT_PATCH_RESULT)
if(NOT REFINEMENT_PATCH_RESULT STREQUAL "0")
    message(FATAL_ERROR "Cannot apply PSP release refinements: ${REFINEMENT_PATCH_RESULT}")
endif()
execute_process(COMMAND "${PATCH_EXECUTABLE}" --batch --forward --fuzz=0 -p1 -i "${FINAL_RELEASE_PATCH}"
    WORKING_DIRECTORY "${PATCH_WORK}" RESULT_VARIABLE FINAL_RELEASE_PATCH_RESULT)
if(NOT FINAL_RELEASE_PATCH_RESULT STREQUAL "0")
    message(FATAL_ERROR "Cannot apply standalone asset adaptations: ${FINAL_RELEASE_PATCH_RESULT}")
endif()
foreach(source IN LISTS PATCHED_FILES)
    configure_file("${PATCH_WORK}/${source}" "${OVERLAY}/${source}" COPYONLY)
    if(source MATCHES "\\.cpp$")
        list(REMOVE_ITEM GAME_SOURCES "${UPSTREAM}/src/${source}")
        list(APPEND GAME_SOURCES "${OVERLAY}/${source}")
    endif()
endforeach()

list(REMOVE_ITEM GAME_SOURCES
    "${UPSTREAM}/src/engine/graphics.cpp"
    "${UPSTREAM}/src/engine/music_bank.cpp"
    "${UPSTREAM}/src/engine/sound.cpp"
    "${UPSTREAM}/src/engine/sound_bank.cpp"
    "${OVERLAY}/engine/sound_bank.cpp"
)
if(NOT PSP_LOGGING)
    list(REMOVE_ITEM GAME_SOURCES "${UPSTREAM}/src/core/debug.cpp")
endif()
add_executable(blipblop ${GAME_SOURCES} src/platform.cpp src/graphics.cpp src/native_view.cpp src/png_region.c src/sound.cpp src/music_bank.cpp src/perf.cpp src/decor_tiles.cpp src/rotated_sprite.cpp src/water_rows.cpp)
set_property(SOURCE src/savedata.cpp "${OVERLAY}/core/startup.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
    PSP_PRODUCT_TITLE="${PSP_PRODUCT_TITLE}" PSP_PORT_VERSION="${PROJECT_VERSION}")
set_property(SOURCE src/platform.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    PSP_PRODUCT_TITLE="${PSP_PRODUCT_TITLE}" PSP_PORT_VERSION="${PROJECT_VERSION}" PSP_VERSION_MAJOR=${PROJECT_VERSION_MAJOR} PSP_VERSION_MINOR=${PROJECT_VERSION_MINOR})
target_compile_features(blipblop PRIVATE cxx_std_20)
target_compile_definitions(blipblop PRIVATE
    PSP_MEDIA_ENGINE=$<BOOL:${PSP_MEDIA_ENGINE}>
    PSP_LOGGING=$<BOOL:${PSP_LOGGING}>
    PSP_STANDALONE=$<BOOL:${PSP_STANDALONE}>
    PSP_DEV_TOOLS=$<BOOL:${PSP_DEV_TOOLS}>
    PSP_LEVEL_JUMPS=$<AND:$<BOOL:${PSP_DEV_TOOLS}>,$<BOOL:${PSP_LEVEL_JUMPS}>>)
target_sources(blipblop PRIVATE src/gameplay_ge.cpp src/asset_io.cpp src/savedata.cpp src/high_score_osk.cpp src/resources.cpp)
if(PSP_MEDIA_ENGINE)
    target_sources(blipblop PRIVATE src/mp3_player.cpp)
    target_link_libraries(blipblop PRIVATE pspmp3)
else()
    target_sources(blipblop PRIVATE src/music_stream.cpp src/music_activation.cpp)
    target_link_options(blipblop PRIVATE "-Wl,--wrap=ov_open_callbacks,--wrap=ov_time_seek,--wrap=SDL_LockAudioDevice")
endif()
target_link_libraries(blipblop PRIVATE pspgu)
target_include_directories(blipblop PRIVATE "${OVERLAY}" "${UPSTREAM}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(blipblop SYSTEM PRIVATE "${UPSTREAM}/include")
target_compile_options(blipblop PRIVATE -Wall -Wextra -Werror=double-promotion -Werror=float-conversion
    -ffunction-sections -fdata-sections $<$<CONFIG:Release>:-${PSP_RELEASE_OPTIMIZATION}>)
target_link_options(blipblop PRIVATE
    "-specs=${PSPDEV}/psp/sdk/lib/prxspecs"
    "-Wl,-q,-T${PSPDEV}/psp/sdk/lib/linkfile.prx"
    "${PSPDEV}/psp/sdk/lib/prxexports.o"
    "-Wl,--wrap=SDL_CreateRGBSurface"
    -Wl,--gc-sections "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/blipblop.map")
# The installed SDL2_image CMake config asks for codecs absent from its archive.
target_link_libraries(blipblop PRIVATE ${IMAGE_STATIC_LIBRARIES} ${MIXER_STATIC_LIBRARIES} SDL2::SDL2-static pspdebug pspdmac psputility)

set(GAME_DIR "${CMAKE_CURRENT_BINARY_DIR}/stage/BLIPBLOP_${PROJECT_VERSION}")
set(RELEASE_DIR "${GAME_DIR}")
set(PSAR NULL)
if(PSP_STANDALONE)
    set(GAME_DIR "${CMAKE_CURRENT_BINARY_DIR}/resource-tree")
    set(PSAR "${CMAKE_CURRENT_BINARY_DIR}/assets.psar")
    set(PSAR_DEPENDENCY resource_archive "${PSAR}")
endif()
set(PBP "${RELEASE_DIR}/EBOOT.PBP")
set(PRX "${CMAKE_CURRENT_BINARY_DIR}/blipblop.prx")
set(SFO "${CMAKE_CURRENT_BINARY_DIR}/PARAM.SFO")
set(XMB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../sources/xmb")
set(XMB_ICON "${XMB_DIR}/ICON0.png")
set(XMB_BACKGROUND "${XMB_DIR}/PIC1.png")
set(XMB_VERIFY "${CMAKE_CURRENT_SOURCE_DIR}/tools/verify_xmb.py")
find_package(Python3 REQUIRED COMPONENTS Interpreter)

add_custom_command(OUTPUT "${PRX}" "${SFO}"
    DEPENDS blipblop
    COMMAND "${PSPDEV}/bin/psp-fixup-imports" "$<TARGET_FILE:blipblop>"
    COMMAND "${PSPDEV}/bin/psp-prxgen" "$<TARGET_FILE:blipblop>" "${PRX}"
    COMMAND "${PSPDEV}/bin/mksfoex" -d MEMSIZE=0 -s DISC_ID=BBPS00001 -s APP_VER=${PSP_APP_VERSION} "${PSP_PRODUCT_TITLE}" "${SFO}"
    VERBATIM)

add_custom_command(OUTPUT "${PBP}"
    DEPENDS "${PRX}" "${SFO}" "${XMB_ICON}" "${XMB_BACKGROUND}" "${XMB_VERIFY}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_decor.py" ${PSAR_DEPENDENCY}
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${RELEASE_DIR}"
    COMMAND "${PSPDEV}/bin/pack-pbp" "${PBP}.tmp" "${SFO}"
        "${XMB_ICON}" NULL NULL "${XMB_BACKGROUND}" NULL "${PRX}" "${PSAR}"
    COMMAND "${Python3_EXECUTABLE}" -B "${XMB_VERIFY}" "${PBP}.tmp" "${XMB_ICON}" "${XMB_BACKGROUND}"
    COMMAND "${CMAKE_COMMAND}" -E rename "${PBP}.tmp" "${PBP}"
    VERBATIM)

if(Python3_Interpreter_FOUND)
    file(GLOB DECOR_MANIFESTS CONFIGURE_DEPENDS "${UPSTREAM}/assets/gfx/*.gfx.json")
    file(GLOB_RECURSE DECOR_IMAGES CONFIGURE_DEPENDS "${UPSTREAM}/assets/gfx/*/screens*.png")
    set(DECOR_STAMP "${GAME_DIR}/assets/psp-cache/decor-cache.stamp")
    add_custom_command(OUTPUT "${DECOR_STAMP}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${GAME_DIR}/assets/psp-cache"
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_decor.py"
            "${UPSTREAM}/assets/gfx" "${GAME_DIR}/assets/psp-cache/gfx"
        COMMAND "${CMAKE_COMMAND}" -E touch "${DECOR_STAMP}"
        DEPENDS tools/pack_decor.py tools/resize_graphics.py ${DECOR_MANIFESTS} ${DECOR_IMAGES}
        COMMENT "Preparing 3/4-scale PSP background strips"
        VERBATIM)

    set(MENU_STAMP "${GAME_DIR}/assets/psp-cache/menu-cache.stamp")
    set(MENU_DIR "${GAME_DIR}/assets/psp-cache/menu")
    set(SCREEN_BANKS intro.gfx inter.gfx end.gfx theend.gfx)
    foreach(bank IN LISTS SCREEN_BANKS)
        file(GLOB bank_images CONFIGURE_DEPENDS "${UPSTREAM}/assets/gfx/${bank}/*.png")
        list(APPEND MENU_INPUTS ${bank_images} "${UPSTREAM}/assets/gfx/${bank}.json")
        list(APPEND MENU_PACKS "${MENU_DIR}/${bank}.bbf")
    endforeach()
    add_custom_command(OUTPUT "${MENU_STAMP}"
        BYPRODUCTS ${MENU_PACKS} "${MENU_DIR}/controls_guide.bbf"
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_menu.py"
            "${UPSTREAM}/assets/gfx" "${MENU_DIR}"
        COMMAND "${CMAKE_COMMAND}" -E touch "${MENU_STAMP}"
        DEPENDS tools/pack_menu.py tools/pack_decor.py tools/pack_dork.py tools/resize_graphics.py ${MENU_INPUTS}
        COMMENT "Preparing native PSP screen images"
        VERBATIM)

    file(GLOB_RECURSE SPRITE_PNGS CONFIGURE_DEPENDS "${UPSTREAM}/assets/gfx/*.png" "${UPSTREAM}/assets/lft/*.png")
    file(GLOB SPRITE_MANIFESTS CONFIGURE_DEPENDS "${UPSTREAM}/assets/lft/*.json" "${UPSTREAM}/assets/lvl/*.lvl.json")
    set(SPRITE_DIR "${GAME_DIR}/assets/psp-cache/sprites")
    set(SPRITE_STAMP "${SPRITE_DIR}/sprite-cache.stamp")
    add_custom_command(OUTPUT "${SPRITE_STAMP}"
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_sprites.py"
            "${UPSTREAM}/assets" "${SPRITE_DIR}"
        COMMAND "${CMAKE_COMMAND}" -E touch "${SPRITE_STAMP}"
        DEPENDS tools/pack_sprites.py tools/pack_dork.py tools/pack_decor.py tools/resize_graphics.py
            ${SPRITE_PNGS} ${SPRITE_MANIFESTS} ${DECOR_MANIFESTS}
        COMMENT "Preparing 3/4-scale PSP sprites and glyphs"
        VERBATIM)

    set(PSP_HOST_SDL2_LIBRARY "" CACHE FILEPATH "Host SDL2 shared library for optional PCM assets")
    set(PSP_HOST_SDL2_LOADER "" CACHE FILEPATH "Optional loader for the host SDL2 shared library")
    set(PCM_RUN "${Python3_EXECUTABLE}")
    if(PSP_HOST_SDL2_LOADER)
        get_filename_component(PCM_RUNTIME "${PSP_HOST_SDL2_LOADER}" DIRECTORY)
        get_filename_component(PCM_LIB_DIR "${PSP_HOST_SDL2_LIBRARY}" DIRECTORY)
        list(PREPEND PCM_RUN "${PSP_HOST_SDL2_LOADER}" --library-path "${PCM_RUNTIME}:${PCM_LIB_DIR}")
    endif()
    file(GLOB_RECURSE EFFECT_SOURCES CONFIGURE_DEPENDS "${UPSTREAM}/assets/sfx/*.wav")
    file(GLOB PCM_MANIFESTS CONFIGURE_DEPENDS "${UPSTREAM}/assets/sfx/*.sfx.json")
    set(PCM_TOOLS "${CMAKE_CURRENT_BINARY_DIR}/pcm-tools.txt")
    file(GENERATE OUTPUT "${PCM_TOOLS}" CONTENT "${PCM_RUN}\n${PSP_HOST_SDL2_LIBRARY}\n")
    set(PCM_STAMP "${GAME_DIR}/assets/psp-cache/pcm-cache.stamp")
    set(PCM_LAYOUT "${CMAKE_CURRENT_BINARY_DIR}/generated/pcm_layout.h")
    target_include_directories(blipblop PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_sources(blipblop PRIVATE "${PCM_LAYOUT}")
    add_custom_command(OUTPUT "${PCM_STAMP}" "${PCM_LAYOUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${GAME_DIR}/assets/psp-cache"
        COMMAND ${PCM_RUN} "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_audio.py"
            "${UPSTREAM}/assets/sfx" "${GAME_DIR}/assets/psp-cache/sfx" "--sdl2=${PSP_HOST_SDL2_LIBRARY}" --layout "${PCM_LAYOUT}"
        COMMAND "${CMAKE_COMMAND}" -E touch "${PCM_STAMP}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_audio.py" "${PCM_TOOLS}" ${EFFECT_SOURCES} ${PCM_MANIFESTS}
            ${PSP_HOST_SDL2_LIBRARY} ${PSP_HOST_SDL2_LOADER}
        COMMENT "Preparing native PSP sound effects"
        VERBATIM)
endif()

set(PSP_APPROVED_CREDITS "${CMAKE_CURRENT_SOURCE_DIR}/approved-assets" CACHE PATH "Runtime assets with previously approved credits")
if(PSP_APPROVED_CREDITS)
    set(UI_CREDITS_ARGS --credits-from "${PSP_APPROVED_CREDITS}")
endif()

set(LOCALIZATION "${CMAKE_CURRENT_SOURCE_DIR}/../BlipBlop_090_localization")
file(GLOB_RECURSE LOCALIZATION_IMAGES CONFIGURE_DEPENDS "${LOCALIZATION}/assets/*.png")
set(LOCALIZATION_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/localization_data.h")
add_custom_command(OUTPUT "${LOCALIZATION_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/stage_localization.py"
        --header "${LOCALIZATION}" "${LOCALIZATION_HEADER}"
    DEPENDS tools/stage_localization.py "${LOCALIZATION}/ui_strings.json"
        "${LOCALIZATION}/asset_manifest.json" ${LOCALIZATION_IMAGES}
    VERBATIM)
target_sources(blipblop PRIVATE "${LOCALIZATION_HEADER}")

add_custom_target(stage_assets
    DEPENDS ${DECOR_STAMP} ${MENU_STAMP} ${SPRITE_STAMP} ${PCM_STAMP}
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${UPSTREAM}/assets" "${GAME_DIR}/assets"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_levels.py"
        "${UPSTREAM}/assets" "${GAME_DIR}/assets"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/stage_briefings.py" "${GAME_DIR}/assets"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_menu.py" --stage "${GAME_DIR}/assets/gfx"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_controls.py" "${GAME_DIR}/assets"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_gameplay_ui.py"
        "${UPSTREAM}/assets" "${GAME_DIR}/assets" ${UI_CREDITS_ARGS}
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/stage_localization.py"
        "${LOCALIZATION}" "${GAME_DIR}/assets" "${UPSTREAM}/assets"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${XMB_ICON}" "${GAME_DIR}/assets/psp-save-icon.png"
    COMMENT "Preparing BLIPBLOP_${PROJECT_VERSION} with the local asset tree"
    VERBATIM)

set(RESOURCE_INPUT stage_assets)
if(PSP_MEDIA_ENGINE)
    find_program(PSP_HOST_FFMPEG ffmpeg REQUIRED)
    find_program(PSP_HOST_FFPROBE ffprobe REQUIRED)
    set(MUSIC_BANKS "${UPSTREAM}/assets/mbk")
    set(PSP_MUSIC_ORIGINALS "" CACHE PATH "Directory containing locally supplied original gameover.zik and tambour.zik")
    set(MUSIC_ORIGINALS "${PSP_MUSIC_ORIGINALS}")
    if(NOT IS_DIRECTORY "${MUSIC_ORIGINALS}")
        message(FATAL_ERROR "Set PSP_MUSIC_ORIGINALS to the directory containing the original gameover.zik and tambour.zik. See docs/AUDIO.md.")
    endif()
    foreach(original IN ITEMS gameover tambour)
        if(NOT EXISTS "${MUSIC_ORIGINALS}/${original}.zik")
            message(FATAL_ERROR "Missing locally supplied music input: ${original}.zik")
        endif()
        file(SHA256 "${MUSIC_ORIGINALS}/${original}.zik" input_hash)
        if(original STREQUAL "gameover")
            set(expected_hash "68366f6959066575ccf4e5183470398b31c76c7737c63fdc5bbd251fd903eb26")
        else()
            set(expected_hash "e39490783aba8031793ccb249911bc92b070ab6fd8d4e3f670bbc1ddb18ec6a2")
        endif()
        if(NOT input_hash STREQUAL expected_hash)
            message(FATAL_ERROR "Unexpected SHA-256 for ${original}.zik. See docs/AUDIO.md.")
        endif()
    endforeach()
    set(MUSIC_TOOL "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_music.py")
    set(MUSIC_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/music-mp3")
    set(MUSIC_TRACKS "${CMAKE_CURRENT_BINARY_DIR}/generated/mp3_tracks.h")
    set(MUSIC_STAMP "${CMAKE_CURRENT_BINARY_DIR}/mp3-cache.stamp")
    file(GLOB MUSIC_INPUTS CONFIGURE_DEPENDS
        "${MUSIC_BANKS}/*.ogg" "${MUSIC_BANKS}/*.mbk.json" "${MUSIC_ORIGINALS}/*.zik")
    set(MUSIC_BYPRODUCTS)
    foreach(track IN LISTS MUSIC_INPUTS)
        if(track MATCHES "[.]ogg$")
            get_filename_component(name "${track}" NAME_WE)
            list(APPEND MUSIC_BYPRODUCTS "${MUSIC_OUTPUT}/${name}.mp3")
        endif()
    endforeach()
    add_custom_command(OUTPUT "${MUSIC_TRACKS}" "${MUSIC_STAMP}"
        BYPRODUCTS ${MUSIC_BYPRODUCTS}
        COMMAND "${Python3_EXECUTABLE}" -B "${MUSIC_TOOL}" prepare
            "${MUSIC_BANKS}" "${MUSIC_ORIGINALS}" "${MUSIC_OUTPUT}" "${MUSIC_TRACKS}"
            --ffmpeg "${PSP_HOST_FFMPEG}" --ffprobe "${PSP_HOST_FFPROBE}"
        COMMAND "${CMAKE_COMMAND}" -E touch "${MUSIC_STAMP}"
        DEPENDS "${MUSIC_TOOL}" "${PSP_HOST_FFMPEG}" "${PSP_HOST_FFPROBE}" ${MUSIC_INPUTS}
        COMMENT "Preparing bounded native PSP MP3 streams"
        VERBATIM)
    target_sources(blipblop PRIVATE "${MUSIC_TRACKS}")
    add_custom_target(stage_music
        COMMAND "${Python3_EXECUTABLE}" -B "${MUSIC_TOOL}" stage "${GAME_DIR}/assets/mbk" "${MUSIC_OUTPUT}"
        DEPENDS stage_assets "${MUSIC_STAMP}"
        VERBATIM)
    set(RESOURCE_INPUT stage_music)
endif()

if(PSP_STANDALONE)
    set(PSP_APPROVED_ENDING "${CMAKE_CURRENT_SOURCE_DIR}/approved-assets"
        CACHE PATH "Runtime assets with previously approved ending images")
    add_custom_target(resource_archive
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${PSP_APPROVED_ENDING}/gfx/end.gfx/cow_crush.png" "${GAME_DIR}/assets/gfx/end.gfx/cow_crush.png"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${PSP_APPROVED_ENDING}/psp-cache/menu/end.gfx.bbf" "${GAME_DIR}/assets/psp-cache/menu/end.gfx.bbf"
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_resources.py"
            pack "${GAME_DIR}/assets" "${PSAR}"
        BYPRODUCTS "${PSAR}"
        DEPENDS ${RESOURCE_INPUT} "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_resources.py"
        VERBATIM)
    add_custom_target(stage ALL DEPENDS "${PBP}")
else()
    add_custom_target(stage ALL DEPENDS "${PBP}" stage_assets
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${GAME_DIR}/config")
endif()
