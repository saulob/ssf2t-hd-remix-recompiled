# The recompiled game images and the SDK lookup live in cmake/ssf2t_guest_images.cmake.

cmake_minimum_required(VERSION 3.25)
project(ssf2t_hd_remix VERSION 0.5.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_compile_definitions(_CRT_SECURE_NO_WARNINGS)

add_compile_options("$<$<CONFIG:Release>:-fmacro-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=.>")

include(cmake/ssf2t_rexglue.cmake)
include(cmake/ssf2t_sdk_component.cmake)
include(cmake/ssf2t_guest_images.cmake)

# TRG Launcher: third_party/trg-launcher, or a local checkout named by SSF2T_TRG_LAUNCHER_DIR.
set(SSF2T_TRG_LAUNCHER_DIR "$ENV{SSF2T_TRG_LAUNCHER_DIR}" CACHE PATH
    "Local TRG Launcher checkout, used when third_party/trg-launcher is empty")
set(_trg_dir "${CMAKE_CURRENT_SOURCE_DIR}/third_party/trg-launcher")
if(NOT EXISTS "${_trg_dir}/CMakeLists.txt")
    set(_trg_dir "${SSF2T_TRG_LAUNCHER_DIR}")
endif()
if(NOT EXISTS "${_trg_dir}/CMakeLists.txt")
    message(FATAL_ERROR "TRG Launcher not found: place it in third_party/trg-launcher or set SSF2T_TRG_LAUNCHER_DIR")
endif()

# The TRG Launcher in third_party stays as upstream published it. Every build compiles a patched copy under the
# binary directory; the copy is rebuilt only when the source or a patch changes.
set(SSF2T_TRG_LAUNCHER_PATCH_DIR "${CMAKE_CURRENT_SOURCE_DIR}/patches/trg-launcher")
set(SSF2T_TRG_LAUNCHER_PATCH_STAMP_VERSION 1)
file(GLOB _trg_patch_names CONFIGURE_DEPENDS RELATIVE "${SSF2T_TRG_LAUNCHER_PATCH_DIR}"
    "${SSF2T_TRG_LAUNCHER_PATCH_DIR}/*.patch")
list(SORT _trg_patch_names)
foreach(_trg_patch_name IN LISTS _trg_patch_names)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${SSF2T_TRG_LAUNCHER_PATCH_DIR}/${_trg_patch_name}")
endforeach()

find_package(Git QUIET)
if(NOT Git_FOUND)
    message(FATAL_ERROR "TRG Launcher: git is required to apply patches/trg-launcher")
endif()

# GIT_CEILING_DIRECTORIES keeps git apply from discovering this repository around the generated copy.
function(ssf2t_prepare_patched_trg_launcher source_dir output_dir)
    file(GLOB_RECURSE _source_files LIST_DIRECTORIES false RELATIVE "${source_dir}" "${source_dir}/*")
    list(SORT _source_files)
    set(_source_state "")
    foreach(_file IN LISTS _source_files)
        file(SHA256 "${source_dir}/${_file}" _file_hash)
        string(APPEND _source_state "${_file}\n${_file_hash}\n")
    endforeach()
    set(_fingerprint "${SSF2T_TRG_LAUNCHER_PATCH_STAMP_VERSION}\n${source_dir}\n${_source_state}")
    foreach(_patch_name IN LISTS _trg_patch_names)
        file(SHA256 "${SSF2T_TRG_LAUNCHER_PATCH_DIR}/${_patch_name}" _patch_hash)
        string(APPEND _fingerprint "${_patch_name}\n${_patch_hash}\n")
    endforeach()
    string(SHA256 _fingerprint "${_fingerprint}")

    set(_stamp "${output_dir}/.ssf2t-trg-patch-stamp")
    if(EXISTS "${_stamp}" AND EXISTS "${output_dir}/CMakeLists.txt")
        file(READ "${_stamp}" _stamp_value)
        if(_stamp_value STREQUAL _fingerprint)
            return()
        endif()
    endif()

    message(STATUS "TRG Launcher: preparing patched copy in ${output_dir}")
    file(REMOVE_RECURSE "${output_dir}")
    file(MAKE_DIRECTORY "${output_dir}")
    file(COPY "${source_dir}/" DESTINATION "${output_dir}")

    get_filename_component(_ceiling "${output_dir}" DIRECTORY)
    foreach(_patch_name IN LISTS _trg_patch_names)
        set(_patch "${SSF2T_TRG_LAUNCHER_PATCH_DIR}/${_patch_name}")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${_ceiling}"
                        "${GIT_EXECUTABLE}" -C "${output_dir}" apply --check "${_patch}"
                        RESULT_VARIABLE _can_apply ERROR_VARIABLE _apply_error)
        if(NOT _can_apply EQUAL 0)
            message(FATAL_ERROR "TRG Launcher: ${_patch} does not apply to ${source_dir} (${_apply_error}); the patch and the source are out of sync.")
        endif()
        execute_process(COMMAND "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${_ceiling}"
                        "${GIT_EXECUTABLE}" -C "${output_dir}" apply "${_patch}"
                        RESULT_VARIABLE _apply_result)
        if(NOT _apply_result EQUAL 0)
            message(FATAL_ERROR "TRG Launcher: failed to apply ${_patch}")
        endif()
    endforeach()
    file(WRITE "${_stamp}" "${_fingerprint}")
endfunction()

set(_trg_patched_dir "${CMAKE_BINARY_DIR}/trg-launcher-patched")
ssf2t_prepare_patched_trg_launcher("${_trg_dir}" "${_trg_patched_dir}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_trg_dir}/CMakeLists.txt")

file(READ "${_trg_patched_dir}/src/launcher.cpp" _trg_launcher_source)
string(FIND "${_trg_launcher_source}" "void Launcher::HandleHotkeys() {" _hotkeys_pos)
string(SUBSTRING "${_trg_launcher_source}" ${_hotkeys_pos} -1 _hotkeys_source)
string(FIND "${_hotkeys_source}" "ctrl && ImGui::IsKeyPressed(ImGuiKey_S, false)" _ctrl_s_pos)
string(FIND "${_hotkeys_source}" "io.WantTextInput) return;" _text_guard_pos)
if(_hotkeys_pos EQUAL -1 OR _ctrl_s_pos EQUAL -1 OR _text_guard_pos EQUAL -1 OR _ctrl_s_pos GREATER _text_guard_pos)
    message(FATAL_ERROR "TRG Launcher: the staged HandleHotkeys does not handle Ctrl+S before the text-input guard (${_trg_patched_dir}/src/launcher.cpp)")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_trg_patched_dir}/src/launcher.cpp")

# The launcher and the game's own overlays share the one Dear ImGui that rexbase exports.
add_library(ssf2t_imgui INTERFACE)
target_link_libraries(ssf2t_imgui INTERFACE rex::sdk)
set(TRG_LAUNCHER_IMGUI_TARGET ssf2t_imgui CACHE STRING "" FORCE)
# Dear ImGui's SDL3 backends, which the runtime does not carry. They are part of this program, not of the ImGui DLL.
set(SSF2T_IMGUI_BACKENDS
    third_party/imgui-backends/imgui_impl_sdl3.cpp
    third_party/imgui-backends/imgui_impl_sdlrenderer3.cpp)
set_property(SOURCE ${SSF2T_IMGUI_BACKENDS} src/launcher_host.cpp APPEND PROPERTY COMPILE_DEFINITIONS "IMGUI_IMPL_API=")
set(TRG_LAUNCHER_STANDALONE OFF CACHE BOOL "" FORCE)
set(TRG_LAUNCHER_BUILD_DEMO OFF CACHE BOOL "" FORCE)
set(TRG_LAUNCHER_FETCH_DEPS OFF CACHE BOOL "" FORCE)
add_subdirectory("${_trg_patched_dir}" trg-launcher)
# ReXGlue's ImGui configuration header needs C++20 or later, but the launcher is written for C++17's u8string().
set_target_properties(trg_launcher PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
# Without char8_t the launcher builds UTF-8 paths with u8path, which C++20 deprecates.
target_compile_options(trg_launcher PRIVATE -fno-char8_t -Wno-deprecated-declarations)
find_package(Threads REQUIRED)
target_link_libraries(trg_launcher PUBLIC Threads::Threads)
get_directory_property(SSF2T_TRG_VERSION DIRECTORY "${_trg_patched_dir}" DEFINITION PROJECT_VERSION)

set(SSF2T_NETPLAY_SOURCES
    src/netplay/determinism.cpp
    src/netplay/frame_zero.cpp
    src/netplay/lobby_mux.cpp
    src/netplay/online_game_socket.cpp
    src/netplay/packet.cpp
    src/netplay/relay_frame.cpp
    src/netplay/rollback_core.cpp
    src/netplay/session.cpp
    src/netplay/udp_transport.cpp
)

# Online play: the lobby client, identity and signalling. No game runtime needed; the tests build it as it is.
set(SSF2T_ONLINE_SOURCES
    src/bug_report.cpp
    src/crash_dump_file.cpp
    src/log_scrubber.cpp
    src/report_history.cpp
    src/report_tracker.cpp
    src/netplay/online_game_socket.cpp
    src/netplay/relay_frame.cpp
    src/netplay/udp_transport.cpp
    src/online/connection_test.cpp
    src/online/fight_telemetry.cpp
    src/online/friend_view.cpp
    src/online/identity.cpp
    src/online/incident_client.cpp
    src/online/instance.cpp
    src/online/lobby_link.cpp
    src/online/local_addresses.cpp
    src/online/net_addr.cpp
    src/online/online_service.cpp
    src/online/protocol.cpp
    src/online/random.cpp
    src/online/rendezvous.cpp
    src/online/secret_characters.cpp
    src/online/secret_view.cpp
    src/online/stun.cpp
    src/online/upnp.cpp
    src/online/websocket.cpp
    src/online/websocket_frame.cpp
    src/updater/json.cpp
    src/updater/sha256.cpp
    src/updater/update_paths.cpp
    src/localization/game_text.cpp
    src/localization/pt_br_game_text.cpp
    src/localization/pt_br_ui_text.cpp
    src/localization/ui_text.cpp
    src/log_path.cpp
)
set(SSF2T_ONLINE_LIBS)
if(WIN32)
    list(APPEND SSF2T_ONLINE_SOURCES src/online/websocket_win.cpp)
    list(APPEND SSF2T_ONLINE_LIBS winhttp ws2_32 bcrypt)
else()
    # libssl is loaded at run time (src/online/websocket_posix.cpp), so no OpenSSL is needed to build.
    list(APPEND SSF2T_ONLINE_SOURCES src/online/websocket_posix.cpp)
    list(APPEND SSF2T_ONLINE_LIBS Threads::Threads ${CMAKE_DL_LIBS})
endif()

set(SSF2T_SOURCES
    src/main.cpp
    src/achievement_toast.cpp
    src/achievement_ui_hook.cpp
    src/achievements_overlay.cpp
    src/active_log.cpp
    src/aspect_render.cpp
    src/character/akuma.cpp
    src/character/akuma_bug_fixes.cpp
    src/character/cpu_palette_hook.cpp
    src/character/akuma_select.cpp
    src/character/akuma_navigation.cpp
    src/character/select_activity.cpp
    src/character/akuma_portrait.cpp
    src/character/character_moves.cpp
    src/character/character_moves_hook.cpp
    src/character/fighter_identity.cpp
    src/character/host_rollback.cpp
    src/character/character_packages.cpp
    src/character/ultra_fighters.cpp
    src/character/ultra_gameplay_hook.cpp
    src/character/ultra_hd_palette_hook.cpp
    src/character/ultra_hud_hook.cpp
    src/character/ultra_moves_hook.cpp
    src/character/ultra_confirm_hook.cpp
    src/character/ultra_cursor_hook.cpp
    src/character/ultra_navigation.cpp
    src/character/versus_cpu_hook.cpp
    src/character/cpu_marker.cpp
    src/character/evil_ryu_actions.cpp
    src/character/evil_ryu_assets.cpp
    src/character/evil_ryu_moves.cpp
    src/character/evil_ryu_sprites.cpp
    src/character/evil_ryu_audio.cpp
    src/character/violent_ken_audio.cpp
    src/character/evil_ryu_results.cpp
    src/character/ultra_audio_hook.cpp
    src/character/ultra_results_hook.cpp
    src/character/ultra_winner_hook.cpp
    src/character/ultra_ending.cpp
    src/character/ultra_ending_hook.cpp
    src/character/evil_ryu_palette.cpp
    src/character/violent_ken_actions.cpp
    src/character/violent_ken_data.cpp
    src/character/violent_ken_moves.cpp
    src/character/ultra_palette_hook.cpp
    src/character/roster_cells_hook.cpp
    src/character/select_labels_hook.cpp
    src/character/ultra_portraits.cpp
    src/audio_pass_hook.cpp
    src/crash_report.cpp
    src/diagnostics.cpp
    src/fight_area_hook.cpp
    src/frame_counter.cpp
    src/file_browser.cpp
    src/file_picker.cpp
    src/game_files.cpp
    src/gpu_fence_wait.cpp
    src/graphics_adapters.cpp
    src/bug_report_page.cpp
    src/friend_code_field.cpp
    src/imgui_gamepad.cpp
    src/guest_functions.cpp
    src/guest_image.cpp
    src/infinite_time.cpp
    src/infinite_time_ui.cpp
    src/input_summary.cpp
    src/invite_ui.cpp
    src/message_box_hook.cpp
    src/message_box_ui.cpp
    src/menu_text_hook.cpp
    src/localization/arcade_quotes.cpp
    src/localization/arcade_quotes_patch.cpp
    src/localization/baked_texture.cpp
    src/localization/game_text.cpp
    src/localization/game_text_hook.cpp
    src/localization/pt_br_baked_textures.cpp
    src/localization/pt_br_game_text.cpp
    src/localization/pt_br_ui_text.cpp
    src/localization/ui_text.cpp
    src/launcher.cpp
    src/launcher_achievements.cpp
    src/launcher_host.cpp
    src/launcher_journal.cpp
    src/local_session_host.cpp
    src/local_session_pads.cpp
    src/game_license.cpp
    src/log_filter.cpp
    src/match_end_fade_hook.cpp
    src/menu_documents.cpp
    src/modal_dialog.cpp
    src/netplay_hook.cpp
    src/online_menu.cpp
    src/online_menu_hook.cpp
    src/online_page.cpp
    src/online_runtime.cpp
    src/player_match.cpp
    src/player_match_hook.cpp
    src/player_match_lobby.cpp
    src/player_match_lobby_hook.cpp
    src/player_match_net.cpp
    src/player_match_net_hook.cpp
    src/ping_display.cpp
    src/path_text.cpp
    src/platform.cpp
    src/port_folder.cpp
    src/port_settings.cpp
    src/purchase_guard_hook.cpp
    src/purchase_menus.cpp
    src/relaunch.cpp
    src/session_log.cpp
    src/setting_access.cpp
    src/settings.cpp
    src/skip_intro_hook.cpp
    src/swap_present_order.cpp
    src/sound_voices_hook.cpp
    src/stfs.cpp
    src/system_info.cpp
    src/ui_texture.cpp
    src/update_config.cpp
    src/updater/github_release.cpp
    src/updater/json.cpp
    src/updater/sha256.cpp
    src/updater/update_controller.cpp
    src/updater/update_job.cpp
    src/updater/update_paths.cpp
    src/updater/update_platform.cpp
    src/updater/update_ui.cpp
    src/updater/update_zip.cpp
    src/updater/version.cpp
    src/updater/third_party/miniz/miniz.c
    src/user_data.cpp
    src/window_host.cpp
    ${SSF2T_NETPLAY_SOURCES}
)
if(WIN32)
    list(APPEND SSF2T_SOURCES src/clipboard_win32.cpp)
    list(APPEND SSF2T_SOURCES src/crash_dump_writer.cpp)
else()
    list(APPEND SSF2T_SOURCES src/clipboard_sdl.cpp)
    list(APPEND SSF2T_SOURCES src/notice_window.cpp)
endif()
foreach(_online_source IN LISTS SSF2T_ONLINE_SOURCES)
    if(NOT _online_source IN_LIST SSF2T_SOURCES)
        list(APPEND SSF2T_SOURCES ${_online_source})
    endif()
endforeach()
# The sidebar's page icons (assets/launcher/icons/*.svg) as a table of byte arrays, launcher_page_icons.cpp.
file(GLOB SSF2T_PAGE_ICONS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/launcher/icons/*.svg")
list(SORT SSF2T_PAGE_ICONS)
set(SSF2T_PAGE_ICON_LIST "${CMAKE_BINARY_DIR}/generated/page_icons.txt")
file(CONFIGURE OUTPUT "${SSF2T_PAGE_ICON_LIST}" CONTENT "${SSF2T_PAGE_ICONS}")
set(SSF2T_PAGE_ICON_SOURCE "${CMAKE_BINARY_DIR}/generated/page_icon_data.cpp")
add_custom_command(OUTPUT "${SSF2T_PAGE_ICON_SOURCE}"
    COMMAND "${CMAKE_COMMAND}" -DINPUT_LIST=${SSF2T_PAGE_ICON_LIST} -DOUTPUT=${SSF2T_PAGE_ICON_SOURCE} -DSYMBOL=kPageIconFiles
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_files.cmake"
    DEPENDS "${SSF2T_PAGE_ICON_LIST}" ${SSF2T_PAGE_ICONS} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_files.cmake"
    COMMENT "Embedding the page icons")
list(APPEND SSF2T_SOURCES src/launcher_page_icons.cpp "${SSF2T_PAGE_ICON_SOURCE}")
list(APPEND SSF2T_SOURCES ${SSF2T_IMGUI_BACKENDS})
include(cmake/ssf2t_runtime_identity.cmake)
set(SSF2T_RUNTIME_IDENTITY_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/runtime_identity.cpp")
ssf2t_write_runtime_identity("${SSF2T_RUNTIME_IDENTITY_SOURCE}" "${SSF2T_SDK_DIR}" "${CMAKE_BUILD_TYPE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated" ${SSF2T_TITLE_UPDATE_IMAGE_BUILT})
list(APPEND SSF2T_SOURCES "${SSF2T_RUNTIME_IDENTITY_SOURCE}")
set_source_files_properties(src/updater/third_party/miniz/miniz.c PROPERTIES COMPILE_OPTIONS "-w")
set_property(SOURCE src/update_config.cpp src/updater/github_release.cpp src/updater/json.cpp src/updater/sha256.cpp
    src/updater/update_controller.cpp src/updater/update_job.cpp src/updater/update_paths.cpp
    src/updater/update_platform.cpp src/updater/update_ui.cpp src/updater/update_zip.cpp src/updater/version.cpp
    APPEND PROPERTY COMPILE_OPTIONS -Wall -Wextra)
if(WIN32)
    # Resource 1 is the first icon in the executable: Explorer, and SDL's window class, use it.
    enable_language(RC)
    set(SSF2T_APP_RC "${CMAKE_CURRENT_BINARY_DIR}/ssf2t_hd_remix.rc")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/ssf2t_hd_remix.rc.in" "${SSF2T_APP_RC}" @ONLY)
    set_source_files_properties("${SSF2T_APP_RC}" PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/icons/app-icon.ico")
    list(APPEND SSF2T_SOURCES "${SSF2T_APP_RC}")
    list(APPEND SSF2T_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/ssf2t_hd_remix.manifest")
    add_executable(ssf2t_hd_remix WIN32 ${SSF2T_SOURCES})
else()
    add_executable(ssf2t_hd_remix ${SSF2T_SOURCES})
endif()

target_include_directories(ssf2t_hd_remix PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(ssf2t_hd_remix SYSTEM PRIVATE "${SSF2T_TOML_INCLUDE_DIR}")
target_link_libraries(ssf2t_hd_remix PRIVATE ${SSF2T_REXGLUE_LIBS} ${SSF2T_GUEST_IMAGES})
ssf2t_check_guest_images(ssf2t_hd_remix)
rexglue_configure_target(ssf2t_hd_remix ${SSF2T_REXGLUE_STAGE_ARGS})
target_link_libraries(ssf2t_hd_remix PRIVATE trg::launcher ${SSF2T_ONLINE_LIBS})
if(WIN32)
    target_link_libraries(ssf2t_hd_remix PRIVATE shcore synchronization dxgi ws2_32)
else()
    # The AppImage's usr/lib holds a fallback C++ runtime that only AppRun may select.
    set_target_properties(ssf2t_hd_remix PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()

# Every build checks that tools/rexglue holds the modules built from this branch's patches, and that the copies next to
# the program are those; tools/build.ps1 rebuilds them when they are not.
if(WIN32)
    find_program(SSF2T_WINDOWS_POWERSHELL NAMES powershell REQUIRED)
    set(SSF2T_REXGLUE_CHECK "${CMAKE_COMMAND}" -E env --unset=PSModulePath
        "${SSF2T_WINDOWS_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/build-patched-rexruntime.ps1" -Check -Config $<CONFIG>)
    set(SSF2T_REXGLUE_STAGED -Staged)
else()
    find_program(SSF2T_BASH bash REQUIRED)
    set(SSF2T_REXGLUE_CHECK "${SSF2T_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/build-patched-rexruntime.sh"
        --check "${SSF2T_SDK_DIR}" --config $<CONFIG>)
    set(SSF2T_REXGLUE_STAGED --staged)
endif()
get_property(_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT _multi_config AND NOT CMAKE_BUILD_TYPE MATCHES "^(Debug|RelWithDebInfo|Release)$")
    message(FATAL_ERROR "Set CMAKE_BUILD_TYPE to Debug, RelWithDebInfo or Release (tools/build.ps1 does)")
endif()
add_custom_target(ssf2t_rexglue_check COMMAND ${SSF2T_REXGLUE_CHECK} VERBATIM)
add_dependencies(ssf2t_hd_remix ssf2t_rexglue_check)
add_custom_target(ssf2t_rexglue_staging ALL
    COMMAND ${SSF2T_REXGLUE_CHECK} ${SSF2T_REXGLUE_STAGED} "$<TARGET_FILE_DIR:ssf2t_hd_remix>"
    VERBATIM
)
add_dependencies(ssf2t_rexglue_staging ssf2t_hd_remix)

# ThinLTO in Release and RelWithDebInfo; Debug compiles at -O0, where LTO would optimize nothing.
function(ssf2t_enable_thinlto target)
    set(_lto "$<CONFIG:Release,RelWithDebInfo>")
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
        set(_link -flto=thin "$<$<CONFIG:Release>:-Wl,/opt:lldlto=3>"
            "-Wl,/lldltocache:${CMAKE_BINARY_DIR}/lto-cache")
    elseif(UNIX AND NOT APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set(_link -flto=thin -fuse-ld=lld "-Wl,--thinlto-cache-dir=${CMAKE_BINARY_DIR}/lto-cache")
    else()
        return()
    endif()
    target_compile_options(${target} PRIVATE "$<$<AND:${_lto},$<COMPILE_LANGUAGE:CXX>>:-flto=thin>")
    target_link_options(${target} PRIVATE "$<${_lto}:${_link}>")
endfunction()
ssf2t_enable_thinlto(ssf2t_hd_remix)
# A crash dump of a release needs that build's PDB; tools/package-release.ps1 keeps it outside the ZIP. /debug turns off
# the two /opt defaults, and /pdbaltpath keeps the build folder out of the executable.
if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
    target_compile_options(ssf2t_hd_remix PRIVATE "$<$<CONFIG:Release>:-gline-tables-only;-gcodeview>")
    target_link_options(ssf2t_hd_remix PRIVATE
        "$<$<CONFIG:Release>:-Wl,/debug;-Wl,/opt:ref;-Wl,/opt:icf;-Wl,/pdbaltpath:ssf2t_hd_remix.pdb>")
endif()

# tools/test.sh: every production source of the program, compiled and linked without the recompiled game images (their
# symbols stay unresolved). Nothing runs it; it exists so the compile, the glibc versions and the library dependencies
# of the real sources can be checked without a full build.
if(UNIX AND NOT APPLE)
    add_executable(ssf2t_linux_production_check EXCLUDE_FROM_ALL ${SSF2T_SOURCES})
    target_include_directories(ssf2t_linux_production_check PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(ssf2t_linux_production_check PRIVATE
        SSF2T_PORT_VERSION="${PROJECT_VERSION}"
        SSF2T_TRG_VERSION="${SSF2T_TRG_VERSION}"
        SSF2T_BUILD_CONFIG="$<CONFIG>")
    target_include_directories(ssf2t_linux_production_check SYSTEM PRIVATE "${SSF2T_TOML_INCLUDE_DIR}")
    target_link_libraries(ssf2t_linux_production_check PRIVATE ${SSF2T_REXGLUE_LIBS} trg::launcher ${SSF2T_ONLINE_LIBS})
    target_link_options(ssf2t_linux_production_check PRIVATE -Wl,--unresolved-symbols=ignore-all)
    rexglue_configure_target(ssf2t_linux_production_check ${SSF2T_REXGLUE_STAGE_ARGS})
    set_target_properties(ssf2t_linux_production_check PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()

# The update helper runs from the temporary update workspace, away from the installation, so it keeps its runtime
# inside the executable. Release packages ship the MSYS2 CLANG64 build of these sources (tools/build-updater.ps1).
if(WIN32)
    add_executable(trg-updater WIN32
        src/updater/helper_main.cpp
        src/updater/install_transaction.cpp
        src/updater/sha256.cpp
        src/updater/update_job.cpp
        src/updater/update_paths.cpp
        src/updater/update_platform.cpp
    )
    target_include_directories(trg-updater PRIVATE src)
    target_link_libraries(trg-updater PRIVATE shell32)
    target_link_options(trg-updater PRIVATE -static)
    set_property(TARGET trg-updater PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(trg-updater PRIVATE -Wall -Wextra)
    add_dependencies(ssf2t_hd_remix trg-updater)
endif()
target_compile_definitions(ssf2t_hd_remix PRIVATE
    SSF2T_PORT_VERSION="${PROJECT_VERSION}"
    SSF2T_TRG_VERSION="${SSF2T_TRG_VERSION}"
    SSF2T_BUILD_CONFIG="$<CONFIG>")

# Headless regression tests of the patched runtime, not part of the default build (tools/test.ps1):
#   cmake --build <dir> --target ssf2t_runtime_tests
add_custom_target(ssf2t_runtime_tests)
foreach(_test physical_heap_stress title_thread_shutdown_tests runtime_modules_tests dispatch_shutdown_tests
        handle_ownership_tests log_digest_tests controller_mappings_tests)
    set(_name ssf2t_${_test})
    add_executable(${_name} EXCLUDE_FROM_ALL tests/${_test}.cpp)
    ssf2t_link_test_runtime(${_name})
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()
target_compile_definitions(ssf2t_runtime_modules_tests PRIVATE SSF2T_SDK_VERSION="${SSF2T_SDK_VERSION}")
target_compile_definitions(ssf2t_controller_mappings_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(ssf2t_window_placement_tests EXCLUDE_FROM_ALL tests/window_placement_tests.cpp)
target_include_directories(ssf2t_window_placement_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_window_placement_tests)

add_executable(ssf2t_akuma_setting_tests EXCLUDE_FROM_ALL tests/akuma_setting_tests.cpp
    src/character/akuma_select.cpp src/character/akuma_portrait.cpp src/updater/third_party/miniz/miniz.c)
target_include_directories(ssf2t_akuma_setting_tests PRIVATE src "${SSF2T_SDK_DIR}/include" "${_trg_dir}/include")
add_dependencies(ssf2t_runtime_tests ssf2t_akuma_setting_tests)

add_executable(ssf2t_akuma_bug_fixes_tests EXCLUDE_FROM_ALL tests/akuma_bug_fixes_tests.cpp)
target_include_directories(ssf2t_akuma_bug_fixes_tests PRIVATE src)
target_compile_definitions(ssf2t_akuma_bug_fixes_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_akuma_bug_fixes_tests PRIVATE -Wall -Wextra)
add_dependencies(ssf2t_runtime_tests ssf2t_akuma_bug_fixes_tests)

add_executable(ssf2t_ultra_portraits_tests EXCLUDE_FROM_ALL tests/ultra_portraits_tests.cpp
    src/character/ultra_portraits.cpp src/character/akuma_portrait.cpp src/updater/third_party/miniz/miniz.c)
target_include_directories(ssf2t_ultra_portraits_tests PRIVATE src "${SSF2T_SDK_DIR}/include" "${_trg_dir}/include")
add_dependencies(ssf2t_runtime_tests ssf2t_ultra_portraits_tests)

add_executable(ssf2t_fighter_identity_tests EXCLUDE_FROM_ALL tests/fighter_identity_tests.cpp
    src/character/fighter_identity.cpp)
target_include_directories(ssf2t_fighter_identity_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_fighter_identity_tests)

add_executable(ssf2t_rollback_verdict_tests EXCLUDE_FROM_ALL tests/rollback_verdict_tests.cpp)
target_include_directories(ssf2t_rollback_verdict_tests PRIVATE tests)
add_dependencies(ssf2t_runtime_tests ssf2t_rollback_verdict_tests)

add_executable(ssf2t_defect_verdict_tests EXCLUDE_FROM_ALL tests/defect_verdict_tests.cpp)
target_include_directories(ssf2t_defect_verdict_tests PRIVATE tests)
target_compile_options(ssf2t_defect_verdict_tests PRIVATE -Wall -Wextra)
target_link_libraries(ssf2t_defect_verdict_tests PRIVATE Threads::Threads)
add_dependencies(ssf2t_runtime_tests ssf2t_defect_verdict_tests)

add_executable(ssf2t_ultra_navigation_tests EXCLUDE_FROM_ALL tests/ultra_navigation_tests.cpp
    src/character/ultra_navigation.cpp src/character/fighter_identity.cpp)
target_include_directories(ssf2t_ultra_navigation_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_ultra_navigation_tests)

add_executable(ssf2t_local_join_select_tests EXCLUDE_FROM_ALL tests/local_join_select_tests.cpp
    src/character/ultra_navigation.cpp src/character/fighter_identity.cpp)
target_include_directories(ssf2t_local_join_select_tests PRIVATE src)
target_compile_definitions(ssf2t_local_join_select_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_local_join_select_tests)

add_executable(ssf2t_violent_ken_tests EXCLUDE_FROM_ALL tests/violent_ken_tests.cpp
    src/character/ultra_navigation.cpp src/character/fighter_identity.cpp src/character/evil_ryu_moves.cpp
    src/character/evil_ryu_actions.cpp src/character/evil_ryu_sprites.cpp src/character/evil_ryu_palette.cpp
    src/character/violent_ken_actions.cpp src/character/violent_ken_data.cpp src/character/violent_ken_moves.cpp
    src/online/secret_characters.cpp)
target_include_directories(ssf2t_violent_ken_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_violent_ken_tests)

# Secret characters online: the negotiation rule, the Character Select gating, the rollback-saved host selection and
# the validation of a selection. Headless.
add_executable(ssf2t_secret_select_tests EXCLUDE_FROM_ALL tests/secret_select_tests.cpp
    src/character/ultra_navigation.cpp src/character/fighter_identity.cpp src/character/evil_ryu_moves.cpp
    src/online/secret_characters.cpp)
target_include_directories(ssf2t_secret_select_tests PRIVATE src)
target_compile_options(ssf2t_secret_select_tests PRIVATE -Wall -Wextra)
add_dependencies(ssf2t_runtime_tests ssf2t_secret_select_tests)

add_executable(ssf2t_evil_ryu_assets_tests EXCLUDE_FROM_ALL tests/evil_ryu_assets_tests.cpp
    src/character/evil_ryu_assets.cpp)
target_include_directories(ssf2t_evil_ryu_assets_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_evil_ryu_assets_tests)

add_executable(ssf2t_evil_ryu_palette_tests EXCLUDE_FROM_ALL tests/evil_ryu_palette_tests.cpp
    src/character/evil_ryu_palette.cpp)
target_include_directories(ssf2t_evil_ryu_palette_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_evil_ryu_palette_tests)

add_executable(ssf2t_evil_ryu_actions_tests EXCLUDE_FROM_ALL tests/evil_ryu_actions_tests.cpp
    src/character/evil_ryu_actions.cpp src/character/evil_ryu_sprites.cpp)
target_include_directories(ssf2t_evil_ryu_actions_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_evil_ryu_actions_tests)

add_executable(ssf2t_evil_ryu_moves_tests EXCLUDE_FROM_ALL tests/evil_ryu_moves_tests.cpp
    src/character/evil_ryu_moves.cpp)
target_include_directories(ssf2t_evil_ryu_moves_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_evil_ryu_moves_tests)

add_executable(ssf2t_evil_ryu_hud_tests EXCLUDE_FROM_ALL tests/evil_ryu_hud_tests.cpp
    src/character/evil_ryu_sprites.cpp src/character/fighter_identity.cpp)
target_include_directories(ssf2t_evil_ryu_hud_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_evil_ryu_hud_tests)

add_executable(ssf2t_debug_hotkeys_removed_tests EXCLUDE_FROM_ALL tests/debug_hotkeys_removed_tests.cpp)
target_include_directories(ssf2t_debug_hotkeys_removed_tests PRIVATE src)
target_compile_definitions(ssf2t_debug_hotkeys_removed_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_debug_hotkeys_removed_tests)

add_executable(ssf2t_console_removed_tests EXCLUDE_FROM_ALL tests/console_removed_tests.cpp)
target_include_directories(ssf2t_console_removed_tests PRIVATE src)
target_compile_definitions(ssf2t_console_removed_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_console_removed_tests)

add_executable(ssf2t_skip_intro_tests EXCLUDE_FROM_ALL tests/skip_intro_tests.cpp
    src/updater/third_party/miniz/miniz.c)
target_include_directories(ssf2t_skip_intro_tests PRIVATE src)
target_compile_definitions(ssf2t_skip_intro_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_skip_intro_tests)

add_executable(ssf2t_versus_cpu_tests EXCLUDE_FROM_ALL tests/versus_cpu_tests.cpp
    src/character/cpu_marker.cpp src/character/akuma_portrait.cpp src/updater/third_party/miniz/miniz.c)
target_include_directories(ssf2t_versus_cpu_tests PRIVATE src)
target_compile_definitions(ssf2t_versus_cpu_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_versus_cpu_tests)

add_executable(ssf2t_character_moves_tests EXCLUDE_FROM_ALL tests/character_moves_tests.cpp
    src/character/character_moves.cpp src/character/ultra_ending.cpp src/updater/third_party/miniz/miniz.c)
target_include_directories(ssf2t_character_moves_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_character_moves_tests)

add_executable(ssf2t_character_packages_tests EXCLUDE_FROM_ALL tests/character_packages_tests.cpp
    src/character/character_packages.cpp src/updater/sha256.cpp src/updater/update_paths.cpp)
target_include_directories(ssf2t_character_packages_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_character_packages_tests)

add_executable(ssf2t_ultra_ending_tests EXCLUDE_FROM_ALL tests/ultra_ending_tests.cpp
    src/character/character_moves.cpp src/character/ultra_ending.cpp src/updater/third_party/miniz/miniz.c)
target_include_directories(ssf2t_ultra_ending_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_ultra_ending_tests)

add_executable(ssf2t_roster_cells_tests EXCLUDE_FROM_ALL tests/roster_cells_tests.cpp)
target_include_directories(ssf2t_roster_cells_tests PRIVATE src)
target_compile_definitions(ssf2t_roster_cells_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_roster_cells_tests)

add_executable(ssf2t_ultra_select_presentation_tests EXCLUDE_FROM_ALL tests/ultra_select_presentation_tests.cpp
    src/character/ultra_navigation.cpp src/character/fighter_identity.cpp)
target_include_directories(ssf2t_ultra_select_presentation_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_ultra_select_presentation_tests)

add_executable(ssf2t_evil_ryu_audio_tests EXCLUDE_FROM_ALL tests/evil_ryu_audio_tests.cpp
    src/character/evil_ryu_audio.cpp)
target_include_directories(ssf2t_evil_ryu_audio_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_evil_ryu_audio_tests)

add_executable(ssf2t_violent_ken_audio_tests EXCLUDE_FROM_ALL tests/violent_ken_audio_tests.cpp
    src/character/evil_ryu_audio.cpp src/character/violent_ken_audio.cpp)
target_include_directories(ssf2t_violent_ken_audio_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_violent_ken_audio_tests)

add_executable(ssf2t_evil_ryu_results_tests EXCLUDE_FROM_ALL tests/evil_ryu_results_tests.cpp
    src/character/evil_ryu_results.cpp src/updater/third_party/miniz/miniz.c)
target_include_directories(ssf2t_evil_ryu_results_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_evil_ryu_results_tests)

add_executable(ssf2t_evil_ryu_fingerprint_tests EXCLUDE_FROM_ALL tests/evil_ryu_fingerprint_tests.cpp)
target_include_directories(ssf2t_evil_ryu_fingerprint_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_evil_ryu_fingerprint_tests)

# Launcher and window behaviour that needs no window: keyboard remapping, Escape not quitting, per-monitor DPI
# helpers, the input-aware cursor and the window title.
foreach(_test keyboard launcher_quit launcher_gamepad dpi window_host player_name)
    set(_name ssf2t_${_test}_tests)
    add_executable(${_name} EXCLUDE_FROM_ALL tests/${_test}_tests.cpp)
    target_include_directories(${_name} PRIVATE src)
    target_include_directories(${_name} SYSTEM PRIVATE "${SSF2T_SDK_DIR}/include" "${_trg_dir}/include")
    target_compile_definitions(${_name} PRIVATE SSF2T_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()
target_sources(ssf2t_keyboard_tests PRIVATE
    src/localization/game_text.cpp src/localization/pt_br_game_text.cpp src/localization/pt_br_ui_text.cpp src/localization/ui_text.cpp)

add_executable(ssf2t_menu_text_tests EXCLUDE_FROM_ALL tests/menu_text_tests.cpp)
target_include_directories(ssf2t_menu_text_tests PRIVATE src)
target_compile_definitions(ssf2t_menu_text_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_menu_text_tests)

# pt-BR localization: registration, the translated tables against the real game string tables and fonts. Headless.
add_executable(ssf2t_localization_tests EXCLUDE_FROM_ALL tests/localization_tests.cpp
    src/localization/arcade_quotes.cpp src/localization/arcade_quotes_patch.cpp
    src/localization/baked_texture.cpp src/localization/pt_br_baked_textures.cpp
    src/localization/game_text.cpp src/localization/pt_br_game_text.cpp
    src/localization/ui_text.cpp src/localization/pt_br_ui_text.cpp
    src/updater/third_party/miniz/miniz.c)
target_include_directories(ssf2t_localization_tests PRIVATE src)
target_compile_definitions(ssf2t_localization_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_localization_tests)

add_executable(ssf2t_launcher_settings_tests EXCLUDE_FROM_ALL tests/launcher_settings_tests.cpp)
target_include_directories(ssf2t_launcher_settings_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_launcher_settings_tests)

# Launcher visual contracts: page order and icons, sidebar fit, layout constants of the patched TRG Launcher. Headless.
add_executable(ssf2t_launcher_visual_tests EXCLUDE_FROM_ALL tests/launcher_visual_tests.cpp
    src/launcher_page_icons.cpp "${SSF2T_PAGE_ICON_SOURCE}")
target_include_directories(ssf2t_launcher_visual_tests PRIVATE src "${CMAKE_CURRENT_SOURCE_DIR}" "${_trg_patched_dir}/include")
target_compile_definitions(ssf2t_launcher_visual_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    SSF2T_TRG_PATCHED_DIR="${_trg_patched_dir}")
add_dependencies(ssf2t_runtime_tests ssf2t_launcher_visual_tests)

# Issue #20: the CPU Opponent Colors option in the settings file, the settings code and the launcher. Headless.
add_executable(ssf2t_cpu_palette_setting_tests EXCLUDE_FROM_ALL tests/cpu_palette_setting_tests.cpp
    src/localization/game_text.cpp src/localization/pt_br_game_text.cpp src/localization/pt_br_ui_text.cpp
    src/localization/ui_text.cpp src/path_text.cpp src/port_settings.cpp src/setting_access.cpp src/settings.cpp)
target_include_directories(ssf2t_cpu_palette_setting_tests PRIVATE src)
target_compile_definitions(ssf2t_cpu_palette_setting_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
ssf2t_link_test_runtime(ssf2t_cpu_palette_setting_tests)
target_link_libraries(ssf2t_cpu_palette_setting_tests PRIVATE trg::launcher)
add_dependencies(ssf2t_runtime_tests ssf2t_cpu_palette_setting_tests)

# Issue #18: the Match End Music Fade option in the settings file, the settings code and the launcher. Headless.
add_executable(ssf2t_match_end_fade_setting_tests EXCLUDE_FROM_ALL tests/match_end_fade_setting_tests.cpp
    src/localization/game_text.cpp src/localization/pt_br_game_text.cpp src/localization/pt_br_ui_text.cpp
    src/localization/ui_text.cpp src/path_text.cpp src/port_settings.cpp src/setting_access.cpp src/settings.cpp)
target_include_directories(ssf2t_match_end_fade_setting_tests PRIVATE src)
target_compile_definitions(ssf2t_match_end_fade_setting_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
ssf2t_link_test_runtime(ssf2t_match_end_fade_setting_tests)
target_link_libraries(ssf2t_match_end_fade_setting_tests PRIVATE trg::launcher)
add_dependencies(ssf2t_runtime_tests ssf2t_match_end_fade_setting_tests)

# Issue #18: how long the fade takes and how far it moves at once, under a clock the test drives.
add_executable(ssf2t_match_end_fade_timing_tests EXCLUDE_FROM_ALL tests/match_end_fade_timing_tests.cpp)
target_include_directories(ssf2t_match_end_fade_timing_tests PRIVATE src)
ssf2t_link_test_runtime(ssf2t_match_end_fade_timing_tests)
add_dependencies(ssf2t_runtime_tests ssf2t_match_end_fade_timing_tests)

add_executable(ssf2t_fight_area_tests EXCLUDE_FROM_ALL tests/fight_area_tests.cpp)
target_include_directories(ssf2t_fight_area_tests PRIVATE src)
target_compile_definitions(ssf2t_fight_area_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_fight_area_tests)

# Graphics card setting: values, persistence, registration and, on Windows, the DXGI adapter order. Headless.
add_executable(ssf2t_graphics_adapter_tests EXCLUDE_FROM_ALL tests/graphics_adapter_tests.cpp src/graphics_adapters.cpp)
target_include_directories(ssf2t_graphics_adapter_tests PRIVATE src)
target_include_directories(ssf2t_graphics_adapter_tests SYSTEM PRIVATE "${SSF2T_SDK_DIR}/include" "${_trg_dir}/include")
target_link_libraries(ssf2t_graphics_adapter_tests PRIVATE trg::launcher)
if(WIN32)
    target_link_libraries(ssf2t_graphics_adapter_tests PRIVATE dxgi d3d12)
else()
    target_link_libraries(ssf2t_graphics_adapter_tests PRIVATE ${CMAKE_DL_LIBS})
    add_library(ssf2t_fake_vulkan SHARED EXCLUDE_FROM_ALL tests/fake_vulkan_driver.cpp)
    target_include_directories(ssf2t_fake_vulkan SYSTEM PRIVATE "${SSF2T_SDK_DIR}/include")
    add_dependencies(ssf2t_graphics_adapter_tests ssf2t_fake_vulkan)
    target_compile_definitions(ssf2t_graphics_adapter_tests PRIVATE SSF2T_FAKE_VULKAN_LIBRARY="$<TARGET_FILE:ssf2t_fake_vulkan>")
endif()
target_compile_definitions(ssf2t_graphics_adapter_tests PRIVATE SSF2T_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")
add_dependencies(ssf2t_runtime_tests ssf2t_graphics_adapter_tests)

# Infinite Time: the setting, the F10 toggle, the notice and the timer hook decision. Headless.
add_executable(ssf2t_infinite_time_tests EXCLUDE_FROM_ALL tests/infinite_time_tests.cpp
    src/updater/sha256.cpp src/updater/update_paths.cpp)
target_include_directories(ssf2t_infinite_time_tests PRIVATE src)
target_link_libraries(ssf2t_infinite_time_tests PRIVATE trg::launcher)
target_compile_definitions(ssf2t_infinite_time_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_infinite_time_tests)

# The Netplay Determinism Test setting: default, launcher wiring and persisted value. Headless.
add_executable(ssf2t_netplay_setting_tests EXCLUDE_FROM_ALL tests/netplay_setting_tests.cpp)
target_include_directories(ssf2t_netplay_setting_tests PRIVATE src)
target_link_libraries(ssf2t_netplay_setting_tests PRIVATE trg::launcher)
target_compile_definitions(ssf2t_netplay_setting_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_netplay_setting_tests)

# Copies src/<source> into mutants/<mutant>, with `old` replaced by `new` when given.
function(ssf2t_mutant_source mutant source old new)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/${source}" _text)
    if(NOT old STREQUAL "")
        string(FIND "${_text}" "${old}" _at)
        if(_at EQUAL -1)
            message(FATAL_ERROR "mutant ${mutant}: src/${source} no longer contains: ${old}")
        endif()
        string(REPLACE "${old}" "${new}" _text "${_text}")
    endif()
    if(ARGC GREATER 5)
        string(FIND "${_text}" "${ARGV4}" _at)
        if(_at EQUAL -1)
            message(FATAL_ERROR "mutant ${mutant}: src/${source} no longer contains: ${ARGV4}")
        endif()
        string(REPLACE "${ARGV4}" "${ARGV5}" _text "${_text}")
    endif()
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/mutants/${mutant}/${source}" CONTENT "${_text}" @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/${source}")
endfunction()

# Copies src/<source> into mutants/<directory> with every "old" "new" pair replaced. The copies hold several defects, which
# DEFECT(name) of tests/defect_switch.h turns on one at a time.
function(ssf2t_defective_source directory source)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/${source}" _text)
    math(EXPR _last "${ARGC} - 1")
    foreach(_old_at RANGE 2 ${_last} 2)
        math(EXPR _new_at "${_old_at} + 1")
        set(_old "${ARGV${_old_at}}")
        set(_new "${ARGV${_new_at}}")
        string(FIND "${_text}" "${_old}" _first)
        string(FIND "${_text}" "${_old}" _again REVERSE)
        if(_first EQUAL -1 OR NOT _first EQUAL _again)
            message(FATAL_ERROR "defects of ${directory}: src/${source} must hold this once: ${_old}")
        endif()
        string(REPLACE "${_old}" "${_new}" _text "${_text}")
    endforeach()
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/mutants/${directory}/${source}" CONTENT "${_text}" @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/${source}")
endfunction()

# Force-includes tests/defect_switch.h, so that the target's copies of ssf2t_defective_source can turn a defect on.
function(ssf2t_enable_defects target)
    target_compile_definitions(${target} PRIVATE SSF2T_HAS_DEFECTS)
    target_compile_options(${target} PRIVATE
        "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include \"${CMAKE_CURRENT_SOURCE_DIR}/tests/defect_switch.h\" -Wno-invalid-constexpr>")
endfunction()

# Netplay foundation: packets, rollback core, session, UDP loopback and the guest bindings. Headless; the UDP test
# binds 127.0.0.1 only.
foreach(_test packet rollback session guest input state online_game_socket)
    set(_name ssf2t_netplay_${_test}_tests)
    add_executable(${_name} EXCLUDE_FROM_ALL tests/netplay_${_test}_tests.cpp ${SSF2T_NETPLAY_SOURCES})
    target_include_directories(${_name} PRIVATE src tests)
    target_compile_definitions(${_name} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_options(${_name} PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(${_name} PRIVATE ws2_32)
    endif()
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# Online play: protocol, identity and instance isolation, the service state machine over a scripted channel, and the
# settings wiring. Headless; nothing opens a window. The integration test skips unless SSF2T_LOBBY_TEST_URL names a
# lobby server (node server/ssf2t-lobby/local/server.js).
foreach(_test protocol identity service rendezvous connection integration)
    set(_name ssf2t_online_${_test}_tests)
    add_executable(${_name} EXCLUDE_FROM_ALL tests/online_${_test}_tests.cpp ${SSF2T_ONLINE_SOURCES})
    target_include_directories(${_name} PRIVATE src tests)
    target_compile_options(${_name} PRIVATE -Wall -Wextra)
    target_link_libraries(${_name} PRIVATE ${SSF2T_ONLINE_LIBS})
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

if(NOT WIN32)
    ssf2t_defective_source(online_identity online/identity.cpp
        "KeepPrivate(file);" "if (!DEFECT(open_identity_kept)) KeepPrivate(file);")
    set(_sources ${SSF2T_ONLINE_SOURCES})
    list(REMOVE_ITEM _sources src/online/identity.cpp)
    add_executable(ssf2t_online_identity_defect_tests EXCLUDE_FROM_ALL tests/online_identity_tests.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/mutants/online_identity/online/identity.cpp" ${_sources})
    target_include_directories(ssf2t_online_identity_defect_tests PRIVATE src tests)
    target_compile_options(ssf2t_online_identity_defect_tests PRIVATE -Wall -Wextra)
    target_link_libraries(ssf2t_online_identity_defect_tests PRIVATE ${SSF2T_ONLINE_LIBS})
    ssf2t_enable_defects(ssf2t_online_identity_defect_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_online_identity_defect_tests)
endif()

# Bug reports: the log scrubber, the report and its preview, My reports and the service calls over a scripted channel.
# Headless; nothing opens a window.
foreach(_test log_scrubber bug_report)
    set(_name ssf2t_${_test}_tests)
    add_executable(${_name} EXCLUDE_FROM_ALL tests/${_test}_tests.cpp ${SSF2T_ONLINE_SOURCES})
    target_include_directories(${_name} PRIVATE src tests)
    target_compile_definitions(${_name} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_options(${_name} PRIVATE -Wall -Wextra)
    target_link_libraries(${_name} PRIVATE ${SSF2T_ONLINE_LIBS})
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# What a shortened report still tells about the GPU, its loss included, and what it never tells. Headless.
function(ssf2t_add_report_graphics_test name)
    add_executable(${name} EXCLUDE_FROM_ALL tests/report_graphics_tests.cpp ${ARGN})
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    target_link_libraries(${name} PRIVATE ssf2t_report_service)
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()
ssf2t_add_report_graphics_test(ssf2t_report_graphics_tests)

# Online fight telemetry: the reporter, the guest reads on both images, the service queue and the wire message. Headless.
add_executable(ssf2t_fight_telemetry_tests EXCLUDE_FROM_ALL tests/fight_telemetry_tests.cpp ${SSF2T_ONLINE_SOURCES})
target_include_directories(ssf2t_fight_telemetry_tests PRIVATE src tests)
target_compile_definitions(ssf2t_fight_telemetry_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_fight_telemetry_tests PRIVATE -Wall -Wextra)
target_link_libraries(ssf2t_fight_telemetry_tests PRIVATE ${SSF2T_ONLINE_LIBS})
add_dependencies(ssf2t_runtime_tests ssf2t_fight_telemetry_tests)

if(NOT WIN32)
    add_executable(ssf2t_online_websocket_tls_tests EXCLUDE_FROM_ALL tests/online_websocket_tls_tests.cpp ${SSF2T_ONLINE_SOURCES})
    target_include_directories(ssf2t_online_websocket_tls_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_online_websocket_tls_tests PRIVATE SSF2T_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_options(ssf2t_online_websocket_tls_tests PRIVATE -Wall -Wextra)
    target_link_libraries(ssf2t_online_websocket_tls_tests PRIVATE ${SSF2T_ONLINE_LIBS})
    add_dependencies(ssf2t_runtime_tests ssf2t_online_websocket_tls_tests)
endif()

# One WebSocket stream used by several threads, and the UPnP client against a scripted router. Loopback only, headless.
add_executable(ssf2t_websocket_threads_tests EXCLUDE_FROM_ALL tests/websocket_threads_tests.cpp ${SSF2T_ONLINE_SOURCES})
add_executable(ssf2t_upnp_socket_tests EXCLUDE_FROM_ALL tests/upnp_socket_tests.cpp src/online/net_addr.cpp)
foreach(_name ssf2t_websocket_threads_tests ssf2t_upnp_socket_tests)
    target_include_directories(${_name} PRIVATE src tests)
    target_compile_options(${_name} PRIVATE -Wall -Wextra)
    target_link_libraries(${_name} PRIVATE ${SSF2T_ONLINE_LIBS})
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

add_executable(ssf2t_online_setting_tests EXCLUDE_FROM_ALL tests/online_setting_tests.cpp)
target_include_directories(ssf2t_online_setting_tests PRIVATE src)
target_link_libraries(ssf2t_online_setting_tests PRIVATE trg::launcher)
target_compile_definitions(ssf2t_online_setting_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_online_setting_tests)

add_executable(ssf2t_player_match_tests EXCLUDE_FROM_ALL tests/player_match_tests.cpp src/player_match.cpp
    src/player_match_net.cpp src/online/protocol.cpp src/updater/json.cpp)
target_include_directories(ssf2t_player_match_tests PRIVATE src)
target_compile_options(ssf2t_player_match_tests PRIVATE -Wall -Wextra)
add_dependencies(ssf2t_runtime_tests ssf2t_player_match_tests)

set(SSF2T_LICENSE_TEST_SOURCES src/path_text.cpp src/setting_access.cpp src/updater/third_party/miniz/miniz.c
    src/game_files.cpp src/stfs.cpp src/localization/game_text.cpp src/localization/pt_br_game_text.cpp
    src/localization/pt_br_ui_text.cpp src/localization/ui_text.cpp)
add_executable(ssf2t_game_license_tests EXCLUDE_FROM_ALL tests/game_license_tests.cpp src/game_license.cpp
    ${SSF2T_LICENSE_TEST_SOURCES})
target_include_directories(ssf2t_game_license_tests PRIVATE src)
target_compile_definitions(ssf2t_game_license_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
ssf2t_link_test_runtime(ssf2t_game_license_tests)
add_dependencies(ssf2t_runtime_tests ssf2t_game_license_tests)

# Every page of the real launcher in every size its window opens in. Headless; the sources are the program's own.
if(SSF2T_TITLE_UPDATE_IMAGE_BUILT)
    set(_pages_mutant "${CMAKE_CURRENT_BINARY_DIR}/mutants/launcher_pages/trg_launcher.cpp")
    file(READ "${_trg_patched_dir}/src/launcher.cpp" _text)
    foreach(_change "layout::SidebarRowFor(int(config_.pages.size()), size.y / s_)|(DEFECT(last_pages_cut) ? 32.0f : layout::SidebarRowFor(int(config_.pages.size()), size.y / s_))"
            "ImGui::PushTextWrapPos(size.x - pad)|ImGui::PushTextWrapPos(DEFECT(description_cut) ? -1.0f : size.x - pad)"
            "if (show_status && status_w > room) {|if (!DEFECT(message_under_buttons) && show_status && status_w > room) {"
            # No text of the launcher is long enough to show either defect at the size of the counterproof.
            "const char* blurb = T(page.blurb.c_str())|const char* blurb = DEFECT(description_cut) ? \"A text far longer than any the launcher holds, so that it cannot fit beside anything however wide the window of this walk turns out to be on the screen.\" : T(page.blurb.c_str())"
            "status_ = T(text.c_str())|status_ = DEFECT(message_under_buttons) ? \"A text far longer than any the launcher holds, so that it cannot fit beside anything however wide the window of this walk turns out to be on the screen.\" : T(text.c_str())")
        string(REPLACE "|" ";" _change "${_change}")
        list(GET _change 0 _old)
        list(GET _change 1 _new)
        string(FIND "${_text}" "${_old}" _first)
        string(FIND "${_text}" "${_old}" _again REVERSE)
        if(_first EQUAL -1 OR NOT _first EQUAL _again)
            message(FATAL_ERROR "defects of launcher_pages: the staged launcher.cpp must hold this once: ${_old}")
        endif()
        string(REPLACE "${_old}" "${_new}" _text "${_text}")
    endforeach()
    file(CONFIGURE OUTPUT "${_pages_mutant}" CONTENT "${_text}" @ONLY)
    set(_pages_sources ${SSF2T_SOURCES})
    list(REMOVE_DUPLICATES _pages_sources)
    list(REMOVE_ITEM _pages_sources src/main.cpp src/launcher.cpp)
    list(FILTER _pages_sources EXCLUDE REGEX "\\.(rc|manifest)$")
    add_executable(ssf2t_launcher_pages_tests EXCLUDE_FROM_ALL tests/launcher_pages_tests.cpp ${_pages_sources} "${_pages_mutant}")
    target_include_directories(ssf2t_launcher_pages_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" src tests)
    target_include_directories(ssf2t_launcher_pages_tests SYSTEM PRIVATE "${SSF2T_TOML_INCLUDE_DIR}")
    target_compile_definitions(ssf2t_launcher_pages_tests PRIVATE SSF2T_PORT_VERSION="${PROJECT_VERSION}"
        SSF2T_TRG_VERSION="${SSF2T_TRG_VERSION}" SSF2T_BUILD_CONFIG="$<CONFIG>")
    ssf2t_link_test_runtime(ssf2t_launcher_pages_tests)
    target_link_libraries(ssf2t_launcher_pages_tests PRIVATE ${SSF2T_REXGLUE_LIBS} ${SSF2T_GUEST_IMAGES} trg::launcher ${SSF2T_ONLINE_LIBS})
    if(WIN32)
        target_link_libraries(ssf2t_launcher_pages_tests PRIVATE shcore synchronization dxgi ws2_32)
    endif()
    ssf2t_enable_thinlto(ssf2t_launcher_pages_tests)
    ssf2t_enable_defects(ssf2t_launcher_pages_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_launcher_pages_tests)
endif()

# An earlier online name in a shared log. Headless.
ssf2t_defective_source(log_scrubber log_scrubber.cpp
    "line = MaskSignInName(std::move(line));" "if (!DEFECT(earlier_name_kept)) line = MaskSignInName(std::move(line));"
    "return local_session::EnvironmentUtf8(name);"
    "if (DEFECT(system_name_in_code_page)) { const char* value = std::getenv(name); return value ? value : \"\"; } return local_session::EnvironmentUtf8(name);")
set(_sources ${SSF2T_ONLINE_SOURCES})
list(REMOVE_ITEM _sources src/log_scrubber.cpp)
add_executable(ssf2t_log_scrubber_defect_tests EXCLUDE_FROM_ALL tests/log_scrubber_tests.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/mutants/log_scrubber/log_scrubber.cpp" ${_sources})
target_include_directories(ssf2t_log_scrubber_defect_tests PRIVATE src tests)
target_compile_definitions(ssf2t_log_scrubber_defect_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_log_scrubber_defect_tests PRIVATE -Wall -Wextra)
target_link_libraries(ssf2t_log_scrubber_defect_tests PRIVATE ${SSF2T_ONLINE_LIBS})
ssf2t_enable_defects(ssf2t_log_scrubber_defect_tests)
add_dependencies(ssf2t_runtime_tests ssf2t_log_scrubber_defect_tests)

# A request the link lost, and an invite that was never sent. Headless.
ssf2t_defective_source(online_service online/online_service.cpp
    "unsent_leave_ = request.player;" "if (!DEFECT(leave_not_resent)) unsent_leave_ = request.player;"
    "if (request.purpose == Purpose::kPlayerMatchCancel)" "if (!DEFECT(cancel_not_resent) && request.purpose == Purpose::kPlayerMatchCancel)"
    "if (pending.first_invite)" "if (!DEFECT(failed_invite_kept) && pending.first_invite)"
    "retry_delay_ = std::min(retry_delay_ * 2.0, kMaxRetrySeconds);"
    "if (!DEFECT(refused_sign_in_hammers)) retry_delay_ = std::min(retry_delay_ * 2.0, kMaxRetrySeconds);"
    "unsent_cancel_ = unsent_cancel_ || !Connected();"
    "unsent_cancel_ = unsent_cancel_ || (!Connected() && (!DEFECT(unanswered_room_kept) || !room.empty()));"
    "(hosting_ && !Connected())"
    "(!DEFECT(unanswered_room_kept_when_off) && hosting_ && !Connected())")
set(_sources ${SSF2T_ONLINE_SOURCES})
list(REMOVE_ITEM _sources src/online/online_service.cpp)
add_executable(ssf2t_online_service_defect_tests EXCLUDE_FROM_ALL tests/online_service_tests.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/mutants/online_service/online/online_service.cpp" ${_sources})
target_include_directories(ssf2t_online_service_defect_tests PRIVATE src tests)
target_compile_options(ssf2t_online_service_defect_tests PRIVATE -Wall -Wextra)
target_link_libraries(ssf2t_online_service_defect_tests PRIVATE ${SSF2T_ONLINE_LIBS})
ssf2t_enable_defects(ssf2t_online_service_defect_tests)
add_dependencies(ssf2t_runtime_tests ssf2t_online_service_defect_tests)

# A TLS stream used by two threads at once, and a peer that is gone. Headless.
if(NOT WIN32)
    ssf2t_defective_source(websocket_tls online/websocket_posix.cpp
        "const std::lock_guard<std::mutex> one(tls_mutex_);"
        "std::unique_lock<std::mutex> one(tls_mutex_, std::defer_lock); if (!DEFECT(tls_calls_overlap)) one.lock();"
        "sigaddset(&pipe_, SIGPIPE);" "if (!DEFECT(pipe_signal)) sigaddset(&pipe_, SIGPIPE);"
        "if (!whole)" "if (!whole && !DEFECT(half_message_kept))")
    set(_sources ${SSF2T_ONLINE_SOURCES})
    list(REMOVE_ITEM _sources src/online/websocket_posix.cpp)
    add_executable(ssf2t_online_websocket_tls_defect_tests EXCLUDE_FROM_ALL tests/online_websocket_tls_tests.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/mutants/websocket_tls/online/websocket_posix.cpp" ${_sources})
    target_include_directories(ssf2t_online_websocket_tls_defect_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_online_websocket_tls_defect_tests PRIVATE SSF2T_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_options(ssf2t_online_websocket_tls_defect_tests PRIVATE -Wall -Wextra)
    target_link_libraries(ssf2t_online_websocket_tls_defect_tests PRIVATE ${SSF2T_ONLINE_LIBS})
    ssf2t_enable_defects(ssf2t_online_websocket_tls_defect_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_online_websocket_tls_defect_tests)
endif()

if(WIN32)
    ssf2t_defective_source(websocket_win online/websocket_win.cpp
        "lock.unlock();" "if (!DEFECT(stuck_send_holds_stream)) lock.unlock();"
        # EndBrokenStream takes the lock that stuck_send_holds_stream kept through the send.
        "    EndBrokenStream();"
        "    if (lock.owns_lock()) lock.unlock();\n    if (!DEFECT(failed_send_goes_on)) EndBrokenStream();"
        "SetThreadpoolTimer(timer, &due, 0, 0);" "if (!DEFECT(stuck_goodbye_holds_close)) SetThreadpoolTimer(timer, &due, 0, 0);"
        "if (sending.owns_lock())" "if (sending.owns_lock() || DEFECT(goodbye_during_send))"
        "const std::lock_guard<std::mutex> sending(send_mutex_);"
        "std::unique_lock<std::mutex> sending(send_mutex_, std::defer_lock); if (!DEFECT(sends_overlap)) sending.lock();"
        "WinHttpCloseHandle(session_);" "if (!DEFECT(session_left_open)) WinHttpCloseHandle(session_);")
    set(_socket_source online/websocket_win.cpp)
    set(_socket_mutant "${CMAKE_CURRENT_BINARY_DIR}/mutants/websocket_win/online/websocket_win.cpp")
else()
    set(_socket_source online/websocket_posix.cpp)
    set(_socket_mutant "${CMAKE_CURRENT_BINARY_DIR}/mutants/websocket_tls/online/websocket_posix.cpp")
endif()
set(_sources ${SSF2T_ONLINE_SOURCES})
list(REMOVE_ITEM _sources src/${_socket_source})
add_executable(ssf2t_websocket_threads_defect_tests EXCLUDE_FROM_ALL tests/websocket_threads_tests.cpp "${_socket_mutant}" ${_sources})

# The Windows stream on a stand-in for WinHTTP. The suite includes online/websocket_win.cpp itself. Headless.
if(WIN32)
    foreach(_name ssf2t_websocket_winhttp_tests ssf2t_websocket_winhttp_defect_tests)
        add_executable(${_name} EXCLUDE_FROM_ALL tests/websocket_winhttp_tests.cpp ${_sources})
        if(_name MATCHES "_defect_")
            target_include_directories(${_name} BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/mutants/websocket_win")
            ssf2t_enable_defects(${_name})
        endif()
        target_include_directories(${_name} PRIVATE src tests)
        target_compile_options(${_name} PRIVATE -Wall -Wextra)
        target_link_libraries(${_name} PRIVATE ${SSF2T_ONLINE_LIBS})
        add_dependencies(ssf2t_runtime_tests ${_name})
    endforeach()
endif()

# The suite includes online/upnp.cpp, so the copy with the defects comes first in its include path.
ssf2t_defective_source(upnp online/upnp.cpp
    "int(request.size() - sent), kSendFlags)" "int(request.size() - sent), DEFECT(router_hangup_signal) ? 0 : kSendFlags)"
    "if (end != std::string::npos && std::sscanf" "if ((end != std::string::npos || DEFECT(truncated_head)) && std::sscanf"
    "if (service_end == std::string::npos) return false;"
    "if (service_end == std::string::npos && !DEFECT(truncated_description)) return false;")
add_executable(ssf2t_upnp_socket_defect_tests EXCLUDE_FROM_ALL tests/upnp_socket_tests.cpp src/online/net_addr.cpp)
target_include_directories(ssf2t_upnp_socket_defect_tests BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/mutants/upnp")
foreach(_name ssf2t_websocket_threads_defect_tests ssf2t_upnp_socket_defect_tests)
    target_include_directories(${_name} PRIVATE src tests)
    target_compile_options(${_name} PRIVATE -Wall -Wextra)
    target_link_libraries(${_name} PRIVATE ${SSF2T_ONLINE_LIBS})
    ssf2t_enable_defects(${_name})
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# Issues #19 and #26 mutation checks: each reintroduces one defect and its suite must then fail.
ssf2t_mutant_source(fix_removed game_license.h "" "")
ssf2t_mutant_source(fix_removed game_license.cpp "const bool applied = SetSettingText(kLicenseSetting, wanted, rex::SettingLayer::kRuntime) &&"
    "const bool applied = true ||")
ssf2t_mutant_source(trial_unlocked game_license.h "? kFullLicense : kNoLicense" "? kFullLicense : kFullLicense")
ssf2t_mutant_source(trial_unlocked game_license.cpp "" "")
ssf2t_mutant_source(record_ignored game_license.h "(!record || (*record & kFullLicense))" "true")
ssf2t_mutant_source(record_ignored game_license.cpp "" "")
foreach(_mutant fix_removed trial_unlocked record_ignored)
    set(_name ssf2t_game_license_${_mutant}_mutant_tests)
    set(_dir "${CMAKE_CURRENT_BINARY_DIR}/mutants/${_mutant}")
    add_executable(${_name} EXCLUDE_FROM_ALL tests/game_license_tests.cpp "${_dir}/game_license.cpp"
        ${SSF2T_LICENSE_TEST_SOURCES})
    target_include_directories(${_name} PRIVATE "${_dir}" src tests)
    target_compile_definitions(${_name} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" SSF2T_EXPECT_FAILURE)
    ssf2t_link_test_runtime(${_name})
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# Bug report SSF2-3HBC4R: an install that is not ready must not start, and the Title Update must not touch the license.
ssf2t_defective_source(install_license game_license.h
    "if (!applied || LicenseFor(check.state, record) != kFullLicense) return refuse(check);"
    "if (!DEFECT(refusal_ignored) && (!applied || LicenseFor(check.state, record) != kFullLicense)) return refuse(check);")
ssf2t_mutant_source(install_license game_license.cpp "" "")
ssf2t_defective_source(install_license game_files.cpp
    "std::erase_if(text, [](char c) { return c == ' ' || c == '\\t' || c == '\\0'; });"
    "if (!DEFECT(trial_record_missed)) std::erase_if(text, [](char c) { return c == ' ' || c == '\\t' || c == '\\0'; });"
    "const GameFiles verified = !license ||" "const GameFiles verified = DEFECT(unlicensed_accepted) || !license ||"
    "result.removed = std::filesystem::remove(game_dir / kTitleUpdateFile, ec) && !ec;"
    "result.removed = std::filesystem::remove(game_dir / kTitleUpdateFile, ec) && !ec; if (DEFECT(update_removal_drops_license)) std::filesystem::remove(game_dir / kLicenseRecord, ec);")
set(_dir "${CMAKE_CURRENT_BINARY_DIR}/mutants/install_license")
add_executable(ssf2t_game_license_defect_tests EXCLUDE_FROM_ALL tests/game_license_tests.cpp "${_dir}/game_license.cpp"
    ${SSF2T_LICENSE_TEST_SOURCES})
target_include_directories(ssf2t_game_license_defect_tests PRIVATE "${_dir}" src tests)
ssf2t_link_test_runtime(ssf2t_game_license_defect_tests)
add_executable(ssf2t_game_files_defect_tests EXCLUDE_FROM_ALL tests/game_files_tests.cpp "${_dir}/game_files.cpp" src/stfs.cpp
    src/localization/game_text.cpp src/localization/pt_br_game_text.cpp src/localization/pt_br_ui_text.cpp
    src/localization/ui_text.cpp)
target_include_directories(ssf2t_game_files_defect_tests PRIVATE src tests)

# Bug report SSF2-3HBC4R: the menu flows of the game without their purchase screens.
set(SSF2T_PURCHASE_TEST_SOURCES src/player_match.cpp src/player_match_net.cpp src/online/protocol.cpp src/updater/json.cpp
    src/updater/third_party/miniz/miniz.c src/localization/game_text.cpp src/localization/pt_br_game_text.cpp
    src/localization/pt_br_ui_text.cpp src/localization/ui_text.cpp)
ssf2t_defective_source(purchase_menus purchase_menus.cpp
    "if (name.empty()) return PurchaseRemoval::kNone;" "if (DEFECT(flows_left) || name.empty()) return PurchaseRemoval::kNone;"
    "if (!action.empty()) {" "if (!action.empty() && !DEFECT(menu_not_shown)) {"
    "if (!known) edited = xml;" "if (!known) { if (DEFECT(half_edited)) xml = edited; edited = xml; }"
    "if (!offers) return PurchaseRemoval::kUnsafeLayout;"
    "if (!offers || (!known && DEFECT(offers_left))) return DEFECT(offers_left) ? PurchaseRemoval::kNone : PurchaseRemoval::kUnsafeLayout;"
    "return automatic && (node.kind == \"ChoiceNode\" || !certain);"
    "return !DEFECT(dead_end) && automatic && (node.kind == \"ChoiceNode\" || !certain);"
    "if (node.kind == \"EmptyNode\") return std::nullopt;"
    "if (node.kind == \"EmptyNode\" && !DEFECT(starts_on_an_offer)) return std::nullopt;"
    "if (exit.signal == \"accept_returntoarcade\") return std::nullopt;"
    "if (exit.signal == \"accept_returntoarcade\" && !DEFECT(exit_game_lost)) return std::nullopt;")
ssf2t_defective_source(purchase_menus online_menu.cpp
    "patch.network_smoothing = PatchScreen(patch.xml, kGameSettingsScreen, PatchGameSettings);"
    "patch.network_smoothing = !DEFECT(smoothing_left) && PatchScreen(patch.xml, kGameSettingsScreen, PatchGameSettings);")
set(_dir "${CMAKE_CURRENT_BINARY_DIR}/mutants/purchase_menus")
add_executable(ssf2t_purchase_menus_tests EXCLUDE_FROM_ALL tests/purchase_menus_tests.cpp src/purchase_menus.cpp
    src/online_menu.cpp ${SSF2T_PURCHASE_TEST_SOURCES})
add_executable(ssf2t_purchase_menus_defect_tests EXCLUDE_FROM_ALL tests/purchase_menus_tests.cpp "${_dir}/purchase_menus.cpp"
    "${_dir}/online_menu.cpp" ${SSF2T_PURCHASE_TEST_SOURCES})
foreach(_name ssf2t_purchase_menus_tests ssf2t_purchase_menus_defect_tests)
    target_include_directories(${_name} PRIVATE src tests)
    target_compile_definitions(${_name} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_options(${_name} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Wall>" "$<$<COMPILE_LANGUAGE:CXX>:-Wextra>")
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()
ssf2t_enable_defects(ssf2t_purchase_menus_defect_tests)
foreach(_name ssf2t_game_license_defect_tests ssf2t_game_files_defect_tests)
    target_compile_definitions(${_name} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    ssf2t_enable_defects(${_name})
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# Bug report SSF2-3HBC4R: the Play page for every state of the installed game. Headless.
add_executable(ssf2t_play_page_tests EXCLUDE_FROM_ALL tests/play_page_tests.cpp src/game_files.cpp src/stfs.cpp
    src/localization/game_text.cpp src/localization/pt_br_game_text.cpp src/localization/pt_br_ui_text.cpp
    src/localization/ui_text.cpp)
target_include_directories(ssf2t_play_page_tests PRIVATE src)
ssf2t_link_test_runtime(ssf2t_play_page_tests)
target_link_libraries(ssf2t_play_page_tests PRIVATE trg::launcher)
add_dependencies(ssf2t_runtime_tests ssf2t_play_page_tests)

ssf2t_mutant_source(online_off_ignored player_match.h "if (!online_enabled) return OnlineGate::kOnlineOff;"
    "if (!online_enabled) return OnlineGate::kOriginal;")
ssf2t_mutant_source(online_off_ignored player_match.cpp "" "")
set(_dir "${CMAKE_CURRENT_BINARY_DIR}/mutants/online_off_ignored")
add_executable(ssf2t_player_match_online_off_mutant_tests EXCLUDE_FROM_ALL tests/player_match_tests.cpp
    "${_dir}/player_match.cpp" src/player_match_net.cpp src/online/protocol.cpp src/updater/json.cpp)
target_include_directories(ssf2t_player_match_online_off_mutant_tests PRIVATE "${_dir}" src)
target_compile_definitions(ssf2t_player_match_online_off_mutant_tests PRIVATE SSF2T_EXPECT_FAILURE)
add_dependencies(ssf2t_runtime_tests ssf2t_player_match_online_off_mutant_tests)

# Issue #18: the match end fade follows a session's rollback depth and never changes it. Each mutant breaks one of the two.
ssf2t_mutant_source(rollback_capped netplay/session.cpp "rc.max_rollback = config_.max_rollback;"
    "rc.max_rollback = std::min(config_.max_rollback, kMaxRollback);")
ssf2t_mutant_source(depth_ignored match_end_fade.h "std::max(netplay::kMaxRollback, netplay::g_rollback_depth)"
    "netplay::kMaxRollback")
foreach(_variant none rollback_capped depth_ignored)
    set(_sources ${SSF2T_NETPLAY_SOURCES})
    set(_includes src tests)
    if(_variant STREQUAL "none")
        set(_name ssf2t_match_end_fade_rollback_tests)
    else()
        set(_name ssf2t_match_end_fade_rollback_${_variant}_mutant_tests)
        set(_includes "${CMAKE_CURRENT_BINARY_DIR}/mutants/${_variant}" src tests)
    endif()
    if(_variant STREQUAL "rollback_capped")
        list(REMOVE_ITEM _sources src/netplay/session.cpp)
        list(APPEND _sources "${CMAKE_CURRENT_BINARY_DIR}/mutants/${_variant}/netplay/session.cpp")
    endif()
    add_executable(${_name} EXCLUDE_FROM_ALL tests/match_end_fade_rollback_tests.cpp ${_sources})
    target_include_directories(${_name} PRIVATE ${_includes})
    if(WIN32)
        target_link_libraries(${_name} PRIVATE ws2_32)
    endif()
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# Bug report SSF2-PNZSUH: how long a press waits in an online fight, and again with one defect of the delay at a time.
ssf2t_mutant_source(delay_twice netplay/session.cpp "rc.input_delay = input_delay;" "rc.input_delay = input_delay * 2;")
ssf2t_mutant_source(delay_grows netplay/session.cpp "rc.input_delay = input_delay;"
    "rc.input_delay = input_delay + fights_begun_;")
ssf2t_mutant_source(online_after_the_fight netplay/session.cpp "void Session::EndFight(uint64_t) {"
    "void Session::EndFight(uint64_t) { if (core_) return;")
ssf2t_mutant_source(new_input_in_replay netplay/rollback_core.cpp "if (!sim_.Advance(inputs, true)"
    "inputs[config_.local_player] = local_[Slot(local_next_ - 1)].value; if (!sim_.Advance(inputs, true)")
foreach(_variant none delay_twice delay_grows online_after_the_fight new_input_in_replay)
    set(_sources ${SSF2T_NETPLAY_SOURCES})
    if(_variant STREQUAL "none")
        set(_name ssf2t_online_latency_tests)
    else()
        set(_name ssf2t_online_latency_${_variant}_mutant_tests)
        set(_mutated netplay/session.cpp)
        if(_variant STREQUAL "new_input_in_replay")
            set(_mutated netplay/rollback_core.cpp)
        endif()
        list(REMOVE_ITEM _sources "src/${_mutated}")
        list(APPEND _sources "${CMAKE_CURRENT_BINARY_DIR}/mutants/${_variant}/${_mutated}")
    endif()
    add_executable(${_name} EXCLUDE_FROM_ALL tests/online_latency_tests.cpp ${_sources})
    target_include_directories(${_name} PRIVATE src tests)
    if(WIN32)
        target_link_libraries(${_name} PRIVATE ws2_32)
    endif()
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# Bug report SSF2-PNZSUH: the keyboard and the controllers on the SDK's input system.
add_executable(ssf2t_input_source_latency_tests EXCLUDE_FROM_ALL tests/input_source_latency_tests.cpp)
target_include_directories(ssf2t_input_source_latency_tests PRIVATE src tests)
ssf2t_link_test_runtime(ssf2t_input_source_latency_tests)
add_dependencies(ssf2t_runtime_tests ssf2t_input_source_latency_tests)

# Akuma closed online, his portrait beside Evil Ryu's, and game folders with any name, again with one defect at a time.
ssf2t_defective_source(select_safety character/select_grid.h
    "if (OnlineSelectMode(game_mode)) return kNoRoute;"
    "if (OnlineSelectMode(game_mode) && !DEFECT(closed_akuma_reachable)) return kNoRoute;"
    "(OnlineSelectMode(game_mode) && live == kHondaLive && direction == PadDirection::kUp);"
    "(OnlineSelectMode(game_mode) && !DEFECT(guest_grid_left_open) && live == kHondaLive && direction == PadDirection::kUp);")
ssf2t_defective_source(select_safety character/ultra_select_presentation.h
    "return akuma_shown ? uint32_t(kRyuGuestCharacter) : kEvilPortraitSlot;"
    "return akuma_shown && !DEFECT(akuma_palette_lent) ? uint32_t(kRyuGuestCharacter) : kEvilPortraitSlot;")
ssf2t_defective_source(select_safety game_files.cpp
    "const std::u8string utf8 = path.u8string();"
    "const std::u8string utf8 = path.u8string(); if (DEFECT(names_need_code_page) && std::ranges::any_of(utf8, [](char8_t c) { return c >= 0x80; })) throw std::system_error(std::make_error_code(std::errc::illegal_byte_sequence));")
function(ssf2t_add_select_safety_test name dir)
    add_executable(${name} EXCLUDE_FROM_ALL tests/select_safety_tests.cpp "${dir}/game_files.cpp" src/stfs.cpp
        src/character/ultra_navigation.cpp src/character/fighter_identity.cpp src/localization/game_text.cpp
        src/localization/pt_br_game_text.cpp src/localization/pt_br_ui_text.cpp src/localization/ui_text.cpp)
    target_include_directories(${name} PRIVATE "${dir}" src tests)
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    target_link_libraries(${name} PRIVATE Threads::Threads)
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()
ssf2t_add_select_safety_test(ssf2t_select_safety_tests "${CMAKE_CURRENT_SOURCE_DIR}/src")
ssf2t_add_select_safety_test(ssf2t_select_safety_defect_tests "${CMAKE_CURRENT_BINARY_DIR}/mutants/select_safety")
ssf2t_enable_defects(ssf2t_select_safety_defect_tests)

# What rollbacks cost on a bad link: replayed frames and log lines, counted.
ssf2t_defective_source(rollback_work netplay/rollback_core.h
    "return now.max_depth > before.max_depth;"
    "return DEFECT(every_rollback_logged) ? now.rollbacks > before.rollbacks : now.max_depth > before.max_depth;")
foreach(_name ssf2t_rollback_work_tests ssf2t_rollback_work_defect_tests)
    add_executable(${_name} EXCLUDE_FROM_ALL tests/rollback_work_tests.cpp src/netplay/rollback_core.cpp)
    if(_name MATCHES defect)
        target_include_directories(${_name} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/mutants/rollback_work")
        ssf2t_enable_defects(${_name})
    endif()
    target_include_directories(${_name} PRIVATE src tests)
    target_compile_options(${_name} PRIVATE -Wall -Wextra)
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# An online fight that cannot start, on two real sessions and a clock the test drives.
ssf2t_defective_source(fight_start netplay/fight_start_limit.h
    "case FightStart::kRefused: return kRefusedMs;"
    "case FightStart::kRefused: return DEFECT(refusal_never_ends) ? ~uint64_t{0} : kRefusedMs;"
    "case FightStart::kAgreeing: return kAgreeingMs;"
    "case FightStart::kAgreeing: return DEFECT(no_answer_never_ends) ? ~uint64_t{0} : kAgreeingMs;"
    "      since_ms_ = now_ms;" "      if (!DEFECT(stage_time_carried)) since_ms_ = now_ms;"
    "&& reason != RejectReason::kBusy;" "&& (DEFECT(busy_host_given_up) || reason != RejectReason::kBusy);"
    "if (!held || peer_seen || !unanswered) {" "if (DEFECT(held_start_dropped) || !held || peer_seen || !unanswered) {")
ssf2t_defective_source(fight_start netplay/frame_zero.cpp
    "if (!SetupMatches()) return FrameZeroVerdict::kMismatch;"
    "if (!DEFECT(different_state_accepted) && !SetupMatches()) return FrameZeroVerdict::kMismatch;")
foreach(_name ssf2t_fight_start_tests ssf2t_fight_start_defect_tests)
    set(_sources ${SSF2T_NETPLAY_SOURCES})
    if(_name MATCHES defect)
        list(REMOVE_ITEM _sources src/netplay/frame_zero.cpp)
        list(APPEND _sources "${CMAKE_CURRENT_BINARY_DIR}/mutants/fight_start/netplay/frame_zero.cpp")
    endif()
    add_executable(${_name} EXCLUDE_FROM_ALL tests/fight_start_tests.cpp ${_sources})
    if(_name MATCHES defect)
        target_include_directories(${_name} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/mutants/fight_start")
        ssf2t_enable_defects(${_name})
    endif()
    target_include_directories(${_name} PRIVATE src tests)
    target_compile_options(${_name} PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(${_name} PRIVATE ws2_32)
    else()
        target_link_libraries(${_name} PRIVATE Threads::Threads)
    endif()
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# The cut of the sound at the end of a match, held by one thread and used by another. The copy of the hook lets a thread
# in between, with and without a defect.
ssf2t_defective_source(fade_cut match_end_fade_hook.cpp
    "if (const std::optional<uint64_t> cut = FollowMatch<G>(base)) {"
    "if (const std::optional<uint64_t> cut = FollowMatch<G>(base)) {\n    std::unique_lock<std::mutex> over_the_game(g_state.mutex, std::defer_lock);\n    if (DEFECT(lock_over_the_game)) over_the_game.lock();\n    ssf2t::test::BetweenLockAndUse();"
    "ctx.r3.u64 = *cut;" "ctx.r3.u64 = DEFECT(cut_read_after_unlock) ? g_state.cut_argument : *cut;"
    "g_state.result_used = MatchIsOver<G>({base});"
    "g_state.result_used = MatchIsOver<G>({base}); if (DEFECT(cut_outlives_its_music) && g_state.cut_argument != 0) g_state.cut_held = true;"
    "return cut_held ? std::optional(g_state.cut_argument) : std::nullopt;"
    "return cut_held && !DEFECT(cut_lost_without_music) ? std::optional(g_state.cut_argument) : std::nullopt;")
add_executable(ssf2t_fade_cut_tests EXCLUDE_FROM_ALL tests/fade_cut_tests.cpp src/port_settings.cpp)
target_include_directories(ssf2t_fade_cut_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/mutants/fade_cut" src tests)
ssf2t_enable_defects(ssf2t_fade_cut_tests)
ssf2t_link_test_runtime(ssf2t_fade_cut_tests)
add_dependencies(ssf2t_runtime_tests ssf2t_fade_cut_tests)

# The extra fighters without the guest memory of their moves.
ssf2t_defective_source(ultra_offer character/ultra_fighters.cpp
    "UltraFightersEnabled() && !UltraMoveMemoryRefused();"
    "UltraFightersEnabled() && (DEFECT(offered_without_memory) || !UltraMoveMemoryRefused());")
foreach(_name ssf2t_ultra_offer_tests ssf2t_ultra_offer_defect_tests)
    set(_dir "${CMAKE_CURRENT_SOURCE_DIR}/src")
    if(_name MATCHES defect)
        set(_dir "${CMAKE_CURRENT_BINARY_DIR}/mutants/ultra_offer")
    endif()
    add_executable(${_name} EXCLUDE_FROM_ALL tests/ultra_offer_tests.cpp "${_dir}/character/ultra_fighters.cpp" src/port_settings.cpp)
    target_include_directories(${_name} PRIVATE src tests)
    ssf2t_link_test_runtime(${_name})
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()
ssf2t_enable_defects(ssf2t_ultra_offer_defect_tests)

# Issue #23: the 7x3 Character Select grid, and again with one defect at a time. An optional last argument names a check
# the defect must leave alone.
add_executable(ssf2t_select_grid_tests EXCLUDE_FROM_ALL tests/select_grid_tests.cpp
    src/character/ultra_navigation.cpp src/character/fighter_identity.cpp)
target_include_directories(ssf2t_select_grid_tests PRIVATE src)
target_compile_definitions(ssf2t_select_grid_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_select_grid_tests PRIVATE -Wall -Wextra)
add_dependencies(ssf2t_runtime_tests ssf2t_select_grid_tests)

function(ssf2t_select_grid_mutant mutant old new expected)
    ssf2t_mutant_source(grid_${mutant} character/select_grid.h "${old}" "${new}")
    set(_name ssf2t_select_grid_${mutant}_mutant_tests)
    add_executable(${_name} EXCLUDE_FROM_ALL tests/select_grid_tests.cpp
        src/character/ultra_navigation.cpp src/character/fighter_identity.cpp)
    target_include_directories(${_name} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/mutants/grid_${mutant}" src)
    target_compile_definitions(${_name} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_EXPECTED_CHECK="${expected}")
    if(ARGC GREATER 4)
        target_compile_definitions(${_name} PRIVATE SSF2T_SPARED_CHECK="${ARGV4}")
    endif()
    add_dependencies(ssf2t_runtime_tests ${_name})
endfunction()

ssf2t_select_grid_mutant(ultra_over_p2 "(cell.column - kSecretColumn) * kGridCellSize"
    "(cell.column == kSecretColumn && cell.row > 0 ? 4 : cell.column - kSecretColumn) * kGridCellSize"
    "no cell overlaps player 2's large portrait" "no cell overlaps player 1's large portrait")
ssf2t_select_grid_mutant(akuma_over_map "kGridTopRowY - cell.row * kGridCellSize"
    "(cell.column == kSecretColumn && cell.row == 0 ? 96 : kGridTopRowY - cell.row * kGridCellSize)"
    "nothing is drawn over the world map")
ssf2t_select_grid_mutant(duplicate_cell "{11, 13, 14, kViolentKenCursorLive," "{11, 13, 14, kEvilRyuCursorLive,"
    "no fighter has two cells")
ssf2t_select_grid_mutant(fourth_column_shifted "return {kScreenCentreX - kGridHalfShift + (" "return {kScreenCentreX + ("
    "Akuma, Evil Ryu and Violent Ken fill the fourth column")
ssf2t_select_grid_mutant(p1_portrait_too_far "return {offset < 0 ?"
    "return {offset < -100.0f ? -3 * kGridHalfShift : offset < 0 ?"
    "player 1's large portrait is where the picture has it" "player 2's large portrait is where the picture has it")
ssf2t_select_grid_mutant(p2_left_behind "? -kGridHalfShift : kGridHalfShift, 0};" "? -kGridHalfShift : 0, 0};"
    "player 2's large portrait is where the picture has it" "player 1's large portrait is where the picture has it")
ssf2t_select_grid_mutant(cursor_off_cell "{origin.x + kGridCellSize / 2," "{origin.x + kGridCellSize * 2,"
    "each cursor is centred on its cell")
ssf2t_select_grid_mutant(ultra_cells_swapped "return kSelectGrid[size_t(cell.row)]"
    "return kSelectGrid[size_t(cell.column == kSecretColumn && cell.row > 0 ? 3 - cell.row : cell.row)]"
    "the 21 cells are the approved ones")
ssf2t_select_grid_mutant(fighter_unreachable "!GridIdAvailable(GridIdAt(to), cells)"
    "(!GridIdAvailable(GridIdAt(to), cells) || GridIdAt(to) == 12)" "every open cell is reachable from every other")
ssf2t_select_grid_mutant(old_side_route "if (!from) return std::nullopt;"
    "if (!from) return std::nullopt; if (id == 9 && direction == PadDirection::kRight) return kEvilRyuCursorLive;"
    "every move wraps along its row or column, past closed cells only")
ssf2t_select_grid_mutant(wrong_fighter "return FighterIdentity::kEvilRyu;" "return FighterIdentity::kViolentKen;"
    "the confirmed fighter is the one in the cell")
ssf2t_select_grid_mutant(closed_cell_selectable "return cells.evil_ryu;" "return true;" "no move lands on a closed cell")
ssf2t_select_grid_mutant(arcade_left_out "if (game_mode == kArcadeGameMode) return ArcadeQuadShift(quad);"
    "if (game_mode == kArcadeGameMode) return {};" "Arcade's cells are the ones of the other modes"
    "no fighter has two cells")
ssf2t_select_grid_mutant(arcade_title_stays "{546, 553, {0, -140}}" "{546, 553, {0, 0}}"
    "Arcade's title is above the map, clear of the third row and the timer" "Arcade's cells are the ones of the other modes")

# Issues #19 and #26 on both recompiled images: the real hooks and the game's own functions and menus. Headless.
if(SSF2T_TITLE_UPDATE_IMAGE_BUILT)
    add_executable(ssf2t_online_access_tests EXCLUDE_FROM_ALL tests/online_access_tests.cpp
        src/game_files.cpp src/game_license.cpp src/guest_image.cpp src/player_match.cpp src/player_match_hook.cpp
        src/player_match_lobby.cpp src/path_text.cpp src/player_match_net.cpp src/port_settings.cpp
        src/purchase_guard_hook.cpp src/purchase_menus.cpp src/setting_access.cpp src/stfs.cpp
        src/updater/third_party/miniz/miniz.c ${SSF2T_ONLINE_SOURCES} ${SSF2T_NETPLAY_SOURCES})
    target_include_directories(ssf2t_online_access_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_online_access_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_online_access_tests)
    target_link_libraries(ssf2t_online_access_tests PRIVATE ${SSF2T_GUEST_IMAGES} trg::launcher ${SSF2T_ONLINE_LIBS})
    ssf2t_enable_thinlto(ssf2t_online_access_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_online_access_tests)

    # Bug reports SSF2-28576Y, SSF2-3HBC4R, SSF2-EU6TA6 and SSF2-7365LS: the game's own menu engine on both recompiled images. The
    # test includes player_match_hook.cpp and purchase_guard_hook.cpp. The second program also fights the matches.
    foreach(_suite ssf2t_menu_engine_tests ssf2t_results_fight_tests)
        set(_fight "")
        if(_suite STREQUAL "ssf2t_results_fight_tests")
            set(_fight tests/results_fight.cpp)
        endif()
        add_executable(${_suite} EXCLUDE_FROM_ALL ${_fight} tests/menu_engine_tests.cpp
            src/character/evil_ryu_results.cpp src/character/fighter_identity.cpp src/character/ultra_results_hook.cpp
            src/active_log.cpp src/game_files.cpp src/game_license.cpp src/guest_image.cpp src/log_filter.cpp
            src/menu_documents.cpp src/path_text.cpp src/player_match.cpp src/player_match_lobby.cpp
            src/player_match_net.cpp src/port_settings.cpp src/purchase_menus.cpp
            src/relaunch.cpp src/session_log.cpp src/setting_access.cpp src/stfs.cpp src/updater/third_party/miniz/miniz.c
            ${SSF2T_ONLINE_SOURCES} ${SSF2T_NETPLAY_SOURCES})
        target_include_directories(${_suite} PRIVATE src tests)
        target_compile_definitions(${_suite} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
            SSF2T_TITLE_UPDATE_IMAGE=1)
        ssf2t_link_test_runtime(${_suite})
        target_link_libraries(${_suite} PRIVATE ${SSF2T_GUEST_IMAGES} trg::launcher ${SSF2T_ONLINE_LIBS})
        ssf2t_enable_thinlto(${_suite})
        add_dependencies(ssf2t_runtime_tests ${_suite})
    endforeach()

    # Issue #22: the game's own sound code on both recompiled images, heard on a device in memory.
    add_executable(ssf2t_sound_voices_tests EXCLUDE_FROM_ALL tests/sound_voices_tests.cpp src/guest_image.cpp
        src/updater/third_party/miniz/miniz.c)
    target_include_directories(ssf2t_sound_voices_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_sound_voices_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_sound_voices_tests)
    target_link_libraries(ssf2t_sound_voices_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    if(WIN32)
        target_link_libraries(ssf2t_sound_voices_tests PRIVATE synchronization)
    endif()
    ssf2t_enable_thinlto(ssf2t_sound_voices_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_sound_voices_tests)

    # Bug report SSF2-8DAU7J: fights and sounds on both sides of the screen, from the fighter's place to the output.
    add_executable(ssf2t_character_pan_tests EXCLUDE_FROM_ALL tests/character_pan_tests.cpp
        src/character/evil_ryu_audio.cpp src/character/fighter_identity.cpp src/character/violent_ken_audio.cpp
        src/guest_image.cpp src/port_settings.cpp src/updater/third_party/miniz/miniz.c)
    target_include_directories(ssf2t_character_pan_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_character_pan_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_character_pan_tests)
    target_link_libraries(ssf2t_character_pan_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    ssf2t_enable_thinlto(ssf2t_character_pan_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_character_pan_tests)

    # Bug report SSF2-CJUTR7: the end of a mixer pass, in the game's own code and with the port's hook. No game files.
    add_executable(ssf2t_audio_pass_tests EXCLUDE_FROM_ALL tests/audio_pass_tests.cpp)
    target_include_directories(ssf2t_audio_pass_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_audio_pass_tests PRIVATE SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_audio_pass_tests)
    target_link_libraries(ssf2t_audio_pass_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    if(WIN32)
        target_link_libraries(ssf2t_audio_pass_tests PRIVATE synchronization)
    endif()
    ssf2t_enable_thinlto(ssf2t_audio_pass_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_audio_pass_tests)

    # Bug report SSF2-CJUTR7: Character Select with its music and sounds on both recompiled images, heard in memory.
    add_executable(ssf2t_select_audio_tests EXCLUDE_FROM_ALL tests/select_audio_tests.cpp
        src/character/akuma_navigation.cpp src/character/akuma_select.cpp src/character/evil_ryu_audio.cpp
        src/character/evil_ryu_moves.cpp src/character/fighter_identity.cpp src/character/select_activity.cpp
        src/character/ultra_audio_hook.cpp src/character/ultra_confirm_hook.cpp src/character/ultra_cursor_hook.cpp
        src/character/ultra_navigation.cpp src/character/violent_ken_audio.cpp src/guest_image.cpp
        src/match_end_fade_hook.cpp src/port_settings.cpp src/updater/third_party/miniz/miniz.c)
    target_include_directories(ssf2t_select_audio_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_select_audio_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_select_audio_tests)
    target_link_libraries(ssf2t_select_audio_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    if(WIN32)
        target_link_libraries(ssf2t_select_audio_tests PRIVATE synchronization)
    endif()
    ssf2t_enable_thinlto(ssf2t_select_audio_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_select_audio_tests)

    # Bug report SSF2-PNZSUH: pads, fights and swaps on both recompiled images. The test includes swap_present_order.cpp.
    add_executable(ssf2t_input_latency_tests EXCLUDE_FROM_ALL tests/input_latency_tests.cpp src/guest_image.cpp)
    target_include_directories(ssf2t_input_latency_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_input_latency_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_input_latency_tests)
    target_link_libraries(ssf2t_input_latency_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    ssf2t_enable_thinlto(ssf2t_input_latency_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_input_latency_tests)

    # Bug report SSF2-AMZHP5: every stage of the game drawn on both recompiled images, and what of the picture it covers.
    ssf2t_defective_source(arena fight_area.h
        "if (!(missing > 0.0f) ||" "if (DEFECT(before) || DEFECT(ground_ends_early) || !(missing > 0.0f) ||"
        "if (columns * column < missing) {" "if (columns * column < missing && !DEFECT(ground_one_column_short)) {"
        "const float near_part = share" "const float near_part = (DEFECT(ground_bends) ? 0.5f : 1.0f) * share"
        "const float u_part = share" "const float u_part = (DEFECT(ground_repeats) ? 0.0f : 1.0f) * share"
        "return stage ? stage->trim" "return stage && !DEFECT(before) && !DEFECT(stage_ends_uncovered) ? stage->trim"
        "if (!stage || stage->shift.depth" "if (DEFECT(before) || DEFECT(far_layer_ends) || DEFECT(far_wall_late) || !stage || stage->shift.depth"
        "return shift.at_end + (shift.at_start - shift.at_end) * left * left;"
        "return shift.at_end + (shift.at_start - shift.at_end) * (DEFECT(far_layer_jumps) ? (left > 0.73f ? 1.0f : 0.0f) : DEFECT(far_layer_bends) ? (left > 0.55f ? (left - 0.55f) / 0.45f : 0.0f) : DEFECT(far_layer_drifts) ? 3.0f * left - 2.0f : left * left);"
        "(2.0f * kFightFillMargin + trim.left + trim.right) * t;"
        "(2.0f * kFightFillMargin + trim.left + trim.right) * (DEFECT(clamp_jumps) && t > 0.97f ? 1.0f : t);"
        "ground.u_left - u_part, ground.u_left, texture_part"
        "ground.u_left - u_part + (DEFECT(ground_misaligned) ? 0.01f : 0.0f), ground.u_left + (DEFECT(ground_misaligned) ? 0.01f : 0.0f), texture_part"
        "return left_out && x <" "return !DEFECT(before) && !DEFECT(layers_dropped) && left_out && x <")
    ssf2t_defective_source(arena fight_area_hook.cpp
        "g_fill.load(std::memory_order_relaxed) && RenderPathMatches<G>"
        "(DEFECT(option_ignored) || g_fill.load(std::memory_order_relaxed)) && RenderPathMatches<G>"
        "if (g_scene_depth > 0 && g_in_projection_setup" "if (!(DEFECT(super_unslid) && ssf2t::GuestHost(base, ssf2t::LoadBE32(base, G::kGameRam))[46] != 0) && (DEFECT(everywhere) || g_scene_depth > 0) && g_in_projection_setup"
        "if (FillActive<G>(base) || pre_fight) {"
        "if ((FillActive<G>(base) && !(DEFECT(super_framed) && ssf2t::GuestHost(base, ssf2t::LoadBE32(base, G::kGameRam))[46] != 0)) || pre_fight) {"
        "const float shift = ssf2t::OrthoShift(" "const float shift = (DEFECT(wrong_way) ? -1.0f : 1.0f) * ssf2t::OrthoShift("
        "double(right + shift)" "double(right + (DEFECT(window_stretched) ? -shift : shift))"
        "g_window_slid = true;" "g_window_slid = true; if (DEFECT(camera_moved)) ssf2t::StoreBE16(ssf2t::GuestHost(base, ssf2t::LoadBE32(base, G::kGameRam)), 52, 300);"
        "vertex.x += offset;" "vertex.x += DEFECT(layer_misplaced) ? 0.0f : offset;"
        "draw(ground);" "draw(DEFECT(ground_stretched) ? ssf2t::GroundSpan{window_left, window_left + ssf2t::kFightCanvasWidth, x(2), x(3), ground.u_left, ground.u_right, ground.texture_width, ground.column_width} : ground);"
        "GroundDraw<ssf2t::TitleUpdate023Fight>(ctx, base, __imp__tu023_sub_82175110);"
        "if (DEFECT(update_left_out)) return __imp__tu023_sub_82175110(ctx, base); GroundDraw<ssf2t::TitleUpdate023Fight>(ctx, base, __imp__tu023_sub_82175110);"
        ": g_window_slid                ? Use::kFill" ": g_window_slid || DEFECT(wish_logged) ? Use::kFill"
        ".stage = ssf2t::FindStage(stage)" ".stage = DEFECT(stage_not_logged) ? uint8_t(0) : ssf2t::FindStage(stage)")
    ssf2t_mutant_source(arena fight_area_state.h "" "")
    function(ssf2t_add_arena_coverage_test name sources)
        add_executable(${name} EXCLUDE_FROM_ALL tests/arena_coverage_tests.cpp "${sources}/fight_area_hook.cpp"
            src/guest_image.cpp src/netplay/rollback_core.cpp src/port_settings.cpp src/updater/third_party/miniz/miniz.c)
        target_include_directories(${name} PRIVATE "${sources}" src tests)
        target_compile_definitions(${name} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" SSF2T_TITLE_UPDATE_IMAGE=1)
        ssf2t_link_test_runtime(${name})
        target_link_libraries(${name} PRIVATE ${SSF2T_GUEST_IMAGES})
        ssf2t_enable_thinlto(${name})
        add_dependencies(ssf2t_runtime_tests ${name})
    endfunction()
    ssf2t_add_arena_coverage_test(ssf2t_arena_coverage_tests "${CMAKE_CURRENT_SOURCE_DIR}/src")
    ssf2t_add_arena_coverage_test(ssf2t_arena_coverage_defect_tests "${CMAKE_CURRENT_BINARY_DIR}/mutants/arena")
    ssf2t_enable_defects(ssf2t_arena_coverage_defect_tests)

    # ReXGlue's code generator: arithmetic, kept registers and replayed fights on both recompiled images.
    add_executable(ssf2t_guest_arithmetic_tests EXCLUDE_FROM_ALL tests/guest_arithmetic_tests.cpp src/guest_image.cpp)
    target_include_directories(ssf2t_guest_arithmetic_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_guest_arithmetic_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_guest_arithmetic_tests)
    target_link_libraries(ssf2t_guest_arithmetic_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    ssf2t_enable_thinlto(ssf2t_guest_arithmetic_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_guest_arithmetic_tests)

    # The game's own save calls on the real runtime, in a folder of the test alone.
    add_executable(ssf2t_save_content_tests EXCLUDE_FROM_ALL tests/save_content_tests.cpp src/guest_image.cpp)
    target_include_directories(ssf2t_save_content_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_save_content_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_save_content_tests)
    target_link_libraries(ssf2t_save_content_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    ssf2t_enable_thinlto(ssf2t_save_content_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_save_content_tests)

    # Issue #23: the game's own Character Select on both recompiled images, its drawing captured in memory.
    add_executable(ssf2t_select_screen_tests EXCLUDE_FROM_ALL tests/select_screen_tests.cpp
        src/character/akuma_portrait.cpp src/character/akuma_select.cpp src/character/evil_ryu_assets.cpp
        src/character/evil_ryu_moves.cpp src/character/evil_ryu_sprites.cpp src/character/fighter_identity.cpp
        src/character/ultra_confirm_hook.cpp src/character/ultra_navigation.cpp src/character/ultra_portraits.cpp
        src/guest_image.cpp src/updater/third_party/miniz/miniz.c)
    target_include_directories(ssf2t_select_screen_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_select_screen_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_select_screen_tests)
    target_link_libraries(ssf2t_select_screen_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    ssf2t_enable_thinlto(ssf2t_select_screen_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_select_screen_tests)

    # Issue #17: fights against the game's own AI on both recompiled images, at every level.
    add_executable(ssf2t_versus_cpu_ai_tests EXCLUDE_FROM_ALL tests/versus_cpu_ai_tests.cpp
        src/character/evil_ryu_actions.cpp src/character/evil_ryu_moves.cpp src/character/evil_ryu_palette.cpp
        src/character/evil_ryu_sprites.cpp src/character/fighter_identity.cpp src/character/ultra_moves_hook.cpp
        src/character/violent_ken_actions.cpp src/character/violent_ken_data.cpp src/character/violent_ken_moves.cpp
        src/guest_image.cpp src/port_settings.cpp src/updater/third_party/miniz/miniz.c)
    target_include_directories(ssf2t_versus_cpu_ai_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_versus_cpu_ai_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_versus_cpu_ai_tests)
    target_link_libraries(ssf2t_versus_cpu_ai_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    ssf2t_enable_thinlto(ssf2t_versus_cpu_ai_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_versus_cpu_ai_tests)

    # Issue #13: Akuma's bug fixes in fights on both recompiled images, Off against On.
    add_executable(ssf2t_akuma_combat_tests EXCLUDE_FROM_ALL tests/akuma_combat_tests.cpp
        src/character/evil_ryu_actions.cpp src/character/evil_ryu_moves.cpp src/character/evil_ryu_palette.cpp
        src/character/evil_ryu_sprites.cpp src/character/fighter_identity.cpp src/character/ultra_moves_hook.cpp
        src/character/violent_ken_actions.cpp src/character/violent_ken_data.cpp src/character/violent_ken_moves.cpp
        src/guest_image.cpp src/port_settings.cpp src/updater/third_party/miniz/miniz.c)
    target_include_directories(ssf2t_akuma_combat_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_akuma_combat_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_akuma_combat_tests)
    target_link_libraries(ssf2t_akuma_combat_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    ssf2t_enable_thinlto(ssf2t_akuma_combat_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_akuma_combat_tests)

    # Evil Ryu and Violent Ken after different histories, and rolled back, on both recompiled images.
    ssf2t_defective_source(secret_determinism character/ultra_move_memory.h
        "#include \"character/violent_ken_actions.h\""
        "#include \"character/violent_ken_actions.h\"\nnamespace ssf2t::test { uint32_t HeapCopies(int side); bool InHeapCopies(uint32_t address); void KeepOnePage(); }"
        "static constexpr uint32_t At(int side, uint32_t offset) { return kBase"
        "static uint32_t At(int side, uint32_t offset) { return DEFECT(addresses_from_heap) ? ssf2t::test::HeapCopies(side) + offset : kBase")
    ssf2t_defective_source(secret_determinism character/ultra_moves_hook.cpp
        "return address - UltraMoveMemory::kBase < UltraMoveMemory::kBytes;"
        "return address - UltraMoveMemory::kBase < UltraMoveMemory::kBytes || ssf2t::test::InHeapCopies(address);"
        "if (build(source, copy)) GuestStoreBE32"
        "if (DEFECT(memory_grows)) ssf2t::test::KeepOnePage();\n  if (DEFECT(copy_too_long) && offset == UltraMoveMemory::kViolentWalk && SideOf<H>(base, fighter) == 1) for (uint32_t i = 0; i < UltraMoveMemory::kPageBytes; ++i) base[copy + kEvilWalkBytes + i] = 0;\n  if (build(source, copy)) GuestStoreBE32"
        "return take(kMemoryAllocationReserve) && take(kMemoryAllocationCommit);"
        "return DEFECT(taken_memory_overwritten) ? take(kMemoryAllocationReserve | kMemoryAllocationCommit) : take(kMemoryAllocationReserve) && take(kMemoryAllocationCommit);")
    ssf2t_defective_source(secret_determinism character/host_rollback.cpp
        "LoadHostRollback(GlobalUltraNavigation(), GlobalHostMoves(), in);"
        "if (!DEFECT(rollback_forgets_moves)) LoadHostRollback(GlobalUltraNavigation(), GlobalHostMoves(), in);")
    function(ssf2t_add_secret_determinism_test name dir)
        add_executable(${name} EXCLUDE_FROM_ALL tests/secret_determinism_tests.cpp
            "${dir}/character/ultra_moves_hook.cpp" "${dir}/character/host_rollback.cpp"
            src/character/evil_ryu_actions.cpp src/character/evil_ryu_moves.cpp src/character/evil_ryu_palette.cpp
            src/character/evil_ryu_sprites.cpp src/character/fighter_identity.cpp src/character/ultra_navigation.cpp
            src/character/violent_ken_actions.cpp src/character/violent_ken_data.cpp src/character/violent_ken_moves.cpp
            src/guest_image.cpp src/port_settings.cpp src/updater/third_party/miniz/miniz.c)
        target_include_directories(${name} PRIVATE "${dir}" src tests)
        target_compile_definitions(${name} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" SSF2T_TITLE_UPDATE_IMAGE=1)
        ssf2t_link_test_runtime(${name})
        target_link_libraries(${name} PRIVATE ${SSF2T_GUEST_IMAGES})
        ssf2t_enable_thinlto(${name})
        add_dependencies(ssf2t_runtime_tests ${name})
    endfunction()
    ssf2t_add_secret_determinism_test(ssf2t_secret_determinism_tests "${CMAKE_CURRENT_SOURCE_DIR}/src")
    ssf2t_add_secret_determinism_test(ssf2t_secret_determinism_defect_tests "${CMAKE_CURRENT_BINARY_DIR}/mutants/secret_determinism")
    ssf2t_enable_defects(ssf2t_secret_determinism_defect_tests)

    # The record the game keeps of a match, with and without the extra fighters, on both recompiled images.
    ssf2t_defective_source(match_record character/ultra_results_hook.cpp
        "bool counted = false;" "bool counted = DEFECT(counted_without_the_game);"
        "if (after[record] != before[record] + 1) continue;"
        "if (after[record] != before[record] + 1 || (DEFECT(session_row_left) && record >= kLocalPlayers)) continue;"
        "const int winner = any ? int(LoadBE32(GuestHost(base, H::kMatchWinner), 0)) : -1;"
        "int winner = any ? int(LoadBE32(GuestHost(base, H::kMatchWinner), 0)) : -1; if (DEFECT(winner_swapped) && (winner == 0 || winner == 1)) winner = 1 - winner;"
        "GlobalHostResults(int(host)).Record(counted ? winner : -1, fought[host]);"
        "GlobalHostResults(int(host)).Record(counted ? winner : -1, fought[host]); if (DEFECT(counted_twice)) GlobalHostResults(int(host)).Record(counted ? winner : -1, fought[host]);")
    foreach(_name ssf2t_match_record_tests ssf2t_match_record_defect_tests)
        set(_dir "${CMAKE_CURRENT_SOURCE_DIR}/src")
        if(_name MATCHES defect)
            set(_dir "${CMAKE_CURRENT_BINARY_DIR}/mutants/match_record")
        endif()
        add_executable(${_name} EXCLUDE_FROM_ALL tests/match_record_tests.cpp "${_dir}/character/ultra_results_hook.cpp"
            src/character/evil_ryu_results.cpp src/character/fighter_identity.cpp src/guest_image.cpp
            src/port_settings.cpp src/updater/third_party/miniz/miniz.c)
        target_include_directories(${_name} PRIVATE src tests)
        target_compile_definitions(${_name} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" SSF2T_TITLE_UPDATE_IMAGE=1)
        ssf2t_link_test_runtime(${_name})
        target_link_libraries(${_name} PRIVATE ${SSF2T_GUEST_IMAGES})
        ssf2t_enable_thinlto(${_name})
        add_dependencies(ssf2t_runtime_tests ${_name})
    endforeach()
    ssf2t_enable_defects(ssf2t_match_record_defect_tests)

    # The buffer a text table was read into, in the game's own loader on both recompiled images.
    ssf2t_defective_source(text_buffer localization/game_text_hook.cpp
        "if (!english_table && moves == 0 && lobby_help == 0) return;"
        "if (!english_table && moves == 0 && lobby_help == 0) { if (DEFECT(unchanged_given_back)) release(ctx, base); return; }"
        "ctx.r3.u64 = buffer;" "ctx.r3.u64 = DEFECT(original_left) ? 0 : DEFECT(copy_given_back) ? copy : buffer;")
    foreach(_name ssf2t_text_buffer_tests ssf2t_text_buffer_defect_tests)
        set(_dir "${CMAKE_CURRENT_SOURCE_DIR}/src")
        if(_name MATCHES defect)
            set(_dir "${CMAKE_CURRENT_BINARY_DIR}/mutants/text_buffer")
        endif()
        add_executable(${_name} EXCLUDE_FROM_ALL tests/text_buffer_tests.cpp "${_dir}/localization/game_text_hook.cpp"
            src/localization/game_text.cpp src/localization/pt_br_game_text.cpp src/guest_image.cpp
            src/port_settings.cpp src/updater/third_party/miniz/miniz.c)
        target_include_directories(${_name} PRIVATE src tests)
        target_compile_definitions(${_name} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" SSF2T_TITLE_UPDATE_IMAGE=1)
        ssf2t_link_test_runtime(${_name})
        target_link_libraries(${_name} PRIVATE ${SSF2T_GUEST_IMAGES})
        ssf2t_enable_thinlto(${_name})
        add_dependencies(ssf2t_runtime_tests ${_name})
    endforeach()
    ssf2t_enable_defects(ssf2t_text_buffer_defect_tests)

    # Issue #20: the colors of the CPU's fighter on both recompiled images, down to the palettes the game draws with.
    add_executable(ssf2t_cpu_palette_tests EXCLUDE_FROM_ALL tests/cpu_palette_tests.cpp
        src/character/evil_ryu_actions.cpp src/character/evil_ryu_moves.cpp src/character/evil_ryu_palette.cpp
        src/character/evil_ryu_sprites.cpp src/character/fighter_identity.cpp src/character/ultra_hd_palette_hook.cpp
        src/character/ultra_moves_hook.cpp src/character/ultra_navigation.cpp src/character/violent_ken_actions.cpp
        src/character/violent_ken_data.cpp src/character/violent_ken_moves.cpp
        src/guest_image.cpp src/port_settings.cpp src/updater/third_party/miniz/miniz.c)
    target_include_directories(ssf2t_cpu_palette_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_cpu_palette_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_cpu_palette_tests)
    target_link_libraries(ssf2t_cpu_palette_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    ssf2t_enable_thinlto(ssf2t_cpu_palette_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_cpu_palette_tests)

    # Issue #18: matches of the game itself on both recompiled images, and what happens to their music.
    add_executable(ssf2t_match_end_fade_tests EXCLUDE_FROM_ALL tests/match_end_fade_tests.cpp
        src/guest_image.cpp src/netplay/rollback_core.cpp src/port_settings.cpp)
    target_include_directories(ssf2t_match_end_fade_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_match_end_fade_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_match_end_fade_tests)
    target_link_libraries(ssf2t_match_end_fade_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    ssf2t_enable_thinlto(ssf2t_match_end_fade_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_match_end_fade_tests)

    # Issue #18: the end of a match in the game's own sound code, heard on a device in memory.
    add_executable(ssf2t_match_end_fade_audio_tests EXCLUDE_FROM_ALL tests/match_end_fade_audio_tests.cpp
        src/guest_image.cpp src/port_settings.cpp src/updater/third_party/miniz/miniz.c)
    target_include_directories(ssf2t_match_end_fade_audio_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_match_end_fade_audio_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_match_end_fade_audio_tests)
    target_link_libraries(ssf2t_match_end_fade_audio_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    ssf2t_enable_thinlto(ssf2t_match_end_fade_audio_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_match_end_fade_audio_tests)

    # Issue #18: a fight of the game and the sound of its end together, on a device in memory.
    add_executable(ssf2t_match_end_fade_live_tests EXCLUDE_FROM_ALL tests/match_end_fade_live_tests.cpp
        src/guest_image.cpp src/port_settings.cpp src/updater/third_party/miniz/miniz.c)
    target_include_directories(ssf2t_match_end_fade_live_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_match_end_fade_live_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_match_end_fade_live_tests)
    target_link_libraries(ssf2t_match_end_fade_live_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    ssf2t_enable_thinlto(ssf2t_match_end_fade_live_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_match_end_fade_live_tests)
endif()

add_executable(ssf2t_audio_output_tests EXCLUDE_FROM_ALL tests/audio_output_tests.cpp)
target_include_directories(ssf2t_audio_output_tests PRIVATE tests)
ssf2t_link_test_runtime(ssf2t_audio_output_tests)
add_dependencies(ssf2t_runtime_tests ssf2t_audio_output_tests)

# Issue #22 and bug report SSF2-CJUTR7: the runtime sources patches 0077 to 0079 and 0086 change, compiled alone, and each
# again without its patch.
ssf2t_add_sdk_component_test(xma_context 0077
    FILES src/kernel/xma/context.cpp src/kernel/xma/context.h src/kernel/xma/packet.h
    STUBS kernel/xma/decoder.h libavcodec/avcodec.h libavutil/error.h rex/kernel/heap.h)
ssf2t_add_sdk_component_test(audio_worker "0078;0086"
    FILES src/kernel/apu.cpp src/kernel/apu.h
    STUBS kernel/thread_wait.h kernel/title_state.h kernel/xma/decoder.h rex/apu/audio_system.h
        rex/kernel/function_dispatcher.h rex/kernel/heap.h rex/kernel/object/kernel_thread.h
        rex/kernel/object/object.h rex/kernel/object/object_table.h rex/kernel/thread_registry.h
        rex/kernel/title_runtime.h)
ssf2t_add_sdk_mutant_test(audio_worker stream_left_open src/kernel/apu.cpp "    audio_->CloseStream(client.stream);\n" "")
ssf2t_add_sdk_mutant_test(audio_worker called_while_leaving src/kernel/apu.cpp "if (!clients_[index].closing) {" "{")
ssf2t_add_sdk_mutant_test(audio_worker waits_for_itself src/kernel/apu.cpp " && !t_in_client_callback) {" ") {")
ssf2t_add_sdk_mutant_test(audio_worker gone_client_submits src/kernel/apu.cpp
    "if (index >= kMaxClients || !clients_[index].in_use) {\n    return;\n  }\n  Client& client"
    "if (index >= kMaxClients) {\n    return;\n  }\n  Client& client")
ssf2t_add_sdk_mutant_test(audio_worker one_signal_for_all src/kernel/apu.h
    "return callback_done_events_[index].get();" "return callback_done_events_[index * 0].get();")
# What a crash report says about the guest (patch 0080, which only the Linux library needs).
set(_crash_address_patches 0080)
set(_crash_address_dirs patched without_0080)
set(_crash_address_old "cursor += std::min<std::ptrdiff_t>(text.size, end - cursor);")
set(_crash_address_new "static_cast<void>(text), cursor = end;")
if(WIN32)
    set(_crash_address_patches "")
    set(_crash_address_dirs patched)
    set(_crash_address_old "std::forward<Args>(args)...).out;")
    set(_crash_address_new "std::forward<Args>(args)...).out, cursor = end;")
endif()
ssf2t_add_sdk_component_test(crash_address "${_crash_address_patches}" FILES src/kernel/memory.cpp)
if(SSF2T_SDK_COMPONENTS)
    foreach(_dir ${_crash_address_dirs})
        set(_root "${CMAKE_CURRENT_BINARY_DIR}/sdk_component/crash_address/${_dir}/src")
        set(_code "")
        ssf2t_sdk_excerpt(_code "${_root}/kernel/memory.cpp" "enum class GuestFaultType"
            "thread_local std::optional<GuestFault> t_guest_fault;" "thread_local std::optional<GuestFault> t_guest_fault;\n")
        ssf2t_sdk_excerpt(_code "${_root}/kernel/memory.cpp" "u32 DescribeCrashAddress(" "\n}\n" "\n}\n")
        file(CONFIGURE OUTPUT "${_root}/crash_address.inc" CONTENT "${_code}" @ONLY)
    endforeach()
endif()
ssf2t_add_sdk_mutant_test(crash_address whole_buffer src/crash_address.inc
    "${_crash_address_old}" "${_crash_address_new}")
# Bug report SSF2-CJUTR7: the placement of the game's threads, copied into the test as the patches leave it.
ssf2t_add_sdk_component_test(thread_processor "" FILES src/kernel/kernel_thread.cpp)
if(SSF2T_SDK_COMPONENTS)
    set(_root "${CMAKE_CURRENT_BINARY_DIR}/sdk_component/thread_processor/patched/src")
    set(_code "")
    ssf2t_sdk_excerpt(_code "${_root}/kernel/kernel_thread.cpp" "void KernelThread::SetActiveCPU(" "\n}\n" "\n}\n")
    file(CONFIGURE OUTPUT "${_root}/set_active_cpu.inc" CONTENT "${_code}" @ONLY)
endif()
ssf2t_add_sdk_mutant_test(thread_processor warning_every_call src/set_active_cpu.inc
    "static log::OncePerKey<1>" "log::OncePerKey<1>")
ssf2t_add_sdk_mutant_test(thread_processor binds_on_few_processors src/set_active_cpu.inc
    "GetLogicalProcessorCount() >= 6" "GetLogicalProcessorCount() >= 1")
ssf2t_add_sdk_mutant_test(thread_processor processor_not_recorded src/set_active_cpu.inc
    "thread_object.current_cpu = cpu_index;" "")
ssf2t_add_sdk_component_test(audio_driver "0079;0082"
    FILES src/apu/sdl3/sdl3_audio_driver.cpp src/apu/sdl3/sdl3_audio_driver.h)
# Bug report SSF2-PNZSUH: what the present policy of patch 0083 asks of the display, and again without the patch.
ssf2t_add_sdk_component_test(present_latency 0083 FILES src/gpu/xenos/host/present_policy.h)
ssf2t_add_sdk_mutant_test(present_latency vsync_off_waits src/gpu/xenos/host/present_policy.h
    "return PresentSync{0, tearing_supported && !vsync};" "return PresentSync{vsync ? 0u : 1u, false};")
# Two games on one PC: each one's 60 Hz comes from the runtime's own vertical blank schedule.
ssf2t_add_sdk_component_test(dual_pacing "" FILES src/gpu/xenos/vblank_pacing.h)
ssf2t_add_sdk_mutant_test(dual_pacing schedule_drifts src/gpu/xenos/vblank_pacing.h
    "last_frame_time += interval_ticks;" "last_frame_time = now;")
ssf2t_add_sdk_mutant_test(dual_pacing burst_after_stall src/gpu/xenos/vblank_pacing.h
    "if (delivered == max_catch_up) {" "if (delivered == max_catch_up && !running()) {")
# The key binds of the runtime with the left and right modifier keys that ReXGlue 0.16 reports.
ssf2t_add_sdk_component_test(key_chord "" FILES src/base/key_chord.cpp)
ssf2t_add_sdk_mutant_test(key_chord modifiers_ignored src/base/key_chord.cpp
    "return chord.modifiers == (held & ~GetKeyModifier(chord.key));" "static_cast<void>(chord), static_cast<void>(held);\n  return true;")
ssf2t_add_sdk_mutant_test(key_chord right_side_ignored src/base/key_chord.cpp
    " || pressed == VirtualKey::kRControl;" ";")
# What the runtime tells about the GPU at the start and when it is lost (patch 0084).
ssf2t_add_sdk_component_test(gpu_diagnostics ""
    FILES src/gpu/xenos/host/gpu_diagnostics.h src/gpu/xenos/host/vulkan/vulkan_device_fault.h
    STUBS gpu/xenos/host/vulkan/api.h)
set(_gpu_diagnostics src/gpu/xenos/host/gpu_diagnostics.h)
ssf2t_add_sdk_mutant_test(gpu_diagnostics loss_not_kept ${_gpu_diagnostics} "if (loss_) {" "if (!loss_) {")
ssf2t_add_sdk_mutant_test(gpu_diagnostics last_error_wins ${_gpu_diagnostics} "if (loss_) {" "if (false) {")
ssf2t_add_sdk_mutant_test(gpu_diagnostics error_number_lost ${_gpu_diagnostics}
    "return std::format(\"0x{:08X} {}\", reason, name);" "return std::string(name);")
ssf2t_add_sdk_mutant_test(gpu_diagnostics every_failure_logged ${_gpu_diagnostics}
    "std::ranges::find(failures_, code) != failures_.end()" "false")
ssf2t_add_sdk_mutant_test(gpu_diagnostics every_size_logged ${_gpu_diagnostics} "policy.width = policy.height = 0;" "")
ssf2t_add_sdk_mutant_test(gpu_diagnostics driver_text_unbounded ${_gpu_diagnostics} "if (out.size() == most) {" "if (false) {")

# The code the pinned ReXGlue generator writes for the instructions that 0.16.0 translated wrongly, run beside what that wrote.
add_executable(ssf2t_ppc_instructions_tests EXCLUDE_FROM_ALL tests/ppc_instructions_tests.cpp)
target_include_directories(ssf2t_ppc_instructions_tests PRIVATE tests generated/base)
ssf2t_link_test_runtime(ssf2t_ppc_instructions_tests)
add_dependencies(ssf2t_runtime_tests ssf2t_ppc_instructions_tests)
# Its page table entry, and the calls that kept a pointer into the game's memory until they were carried out.
ssf2t_add_sdk_component_test(page_entry "" FILES include/rex/kernel/heap.h)
ssf2t_add_sdk_component_test(keyboard_text "" FILES src/xam/xam_ui.cpp)
ssf2t_add_sdk_component_test(content_root "" FILES src/xam/xam_content.cpp)
if(SSF2T_SDK_COMPONENTS)
    set(_components "${CMAKE_CURRENT_BINARY_DIR}/sdk_component")
    set(_code "")
    ssf2t_sdk_excerpt(_code "${_components}/page_entry/patched/include/rex/kernel/heap.h" "union PageEntry {" "\n};\n" "\n};\n")
    file(CONFIGURE OUTPUT "${_components}/page_entry/patched/src/page_entry.inc" CONTENT "${_code}" @ONLY)
    set(_code "")
    ssf2t_sdk_excerpt(_code "${_components}/keyboard_text/patched/src/xam/xam_ui.cpp"
        "u32 XamShowKeyboardUI_entry(" "\n}\n" "\n}\n")
    file(CONFIGURE OUTPUT "${_components}/keyboard_text/patched/src/show_keyboard.inc" CONTENT "${_code}" @ONLY)
    set(_code "")
    set(_content "${_components}/content_root/patched/src/xam/xam_content.cpp")
    ssf2t_sdk_excerpt(_code "${_content}" "enum class DispositionState" "\n" "\n")
    ssf2t_sdk_excerpt(_code "${_content}" "DispositionState ReplaceExisting(" "\n}\n" "\n}\n")
    ssf2t_sdk_excerpt(_code "${_content}" "u32 CreateAndMountContent(" "\n}\n" "\n}\n")
    file(CONFIGURE OUTPUT "${_components}/content_root/patched/src/create_content.inc" CONTENT "${_code}" @ONLY)
endif()
ssf2t_add_sdk_mutant_test(page_entry entry_of_0160 src/page_entry.inc "  struct {" "#define u64 u32\n  struct {")
ssf2t_add_sdk_mutant_test(page_entry field_too_narrow src/page_entry.inc
    "u64 region_page_count : 20;" "u64 region_page_count : 16;")
ssf2t_add_sdk_mutant_test(keyboard_text text_read_late src/show_keyboard.inc
    "default_value = std::u16string(default_text.GetValue())" "default_value = default_text.GetValue()")
ssf2t_add_sdk_mutant_test(keyboard_text no_text_ignored src/show_keyboard.inc "if (!has_default) {" "if (false) {")
ssf2t_add_sdk_mutant_test(content_root root_read_late src/create_content.inc
    "root_name = std::string(root_name.GetValue())" "root_name = root_name.GetValue()")
ssf2t_add_sdk_mutant_test(content_root undeletable_lost src/create_content.inc
    "return DispositionState::kOpen;" "return DispositionState::kCreate;")
ssf2t_add_sdk_mutant_test(content_root header_failure_leaves_content src/create_content.inc
    "if (auto deleted = content_manager->DeleteContent(xuid, content_data); !deleted) {"
    "if (auto deleted = Result<void>(Ok()); !deleted) {")

# Issue #16: the guest's GPU waits, and the fence writes of the patched command processor (patches 0018 and 0038), whose
# functions and the port's host block are copied into the test as they are.
ssf2t_add_sdk_component_test(gpu_fence_wait ""
    FILES src/gpu/xenos/command_processor.cpp src/gpu/xenos/guest_wake.cpp src/gpu/xenos/guest_wake.h
        src/gpu/xenos/guest_endian.h src/xenos/physical_memory.h)
if(SSF2T_SDK_COMPONENTS)
    set(_root "${CMAKE_CURRENT_BINARY_DIR}/sdk_component/gpu_fence_wait/patched/src")
    set(_processor "${_root}/gpu/xenos/command_processor.cpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu_fence_wait.h")
    set(_code "")
    ssf2t_sdk_excerpt(_code "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu_fence_wait.h"
        "inline GpuBlockResult BlockWhileWordHolds(" "\n}\n" "\n}\n")
    foreach(_function "void StoreReleaseHost(" "void StoreReleaseSwapped(" "u32 LoadAcquireSwapped("
            "void CommandProcessor::PublishReadPointer(" "void CommandProcessor::StorePacketDword("
            "bool CommandProcessor::ExecutePacketType3_REG_TO_MEM("
            "bool CommandProcessor::ExecutePacketType3_MEM_WRITE("
            "bool CommandProcessor::ExecutePacketType3_COND_WRITE("
            "bool CommandProcessor::ExecutePacketType3_EVENT_WRITE("
            "bool CommandProcessor::ExecutePacketType3_EVENT_WRITE_SHD("
            "void CommandProcessor::WaitForRegisterOrMemory(" "void CommandProcessor::Shutdown() {")
        ssf2t_sdk_excerpt(_code "${_processor}" "${_function}" "\n}\n" "\n}\n")
    endforeach()
    string(APPEND _code "void CommandProcessor::WriteRegister(u32 index, u32 value) {\n"
        "  RegisterFile& regs = *register_file_;\n  regs.values[index] = value;\n")
    ssf2t_sdk_excerpt(_code "${_processor}" "  if (index >= std::to_underlying(xenos::Register::SCRATCH_REG0) &&"
        "\n  } else {\n    switch (index) {" "\n  }\n}\n")
    string(APPEND _code "bool CommandProcessor::Dispatch(u32 opcode, memory::RingBuffer* reader, u32 packet, u32 count) {\n"
        "  bool result = false;\n  switch (opcode) {\n")
    ssf2t_sdk_excerpt(_code "${_processor}" "    case PM4_REG_TO_MEM:" "\n    case PM4_EVENT_WRITE_CFL:" "\n")
    string(APPEND _code "  }\n  return result;\n}\n")
    # The first is what a mutant changes; the second always stays as shipped.
    foreach(_copy gpu_fence_packets.inc gpu_fence_packets_shipped.inc)
        file(CONFIGURE OUTPUT "${_root}/${_copy}" CONTENT "${_code}" @ONLY)
    endforeach()
endif()
ssf2t_add_sdk_mutant_test(gpu_fence_wait wake_removed src/gpu_fence_packets.inc
    "  WakeGuestWordWaiters(GetPhysicalForRead(physical_memory_, address & ~u32(3), sizeof(u32)));\n" "")
ssf2t_add_sdk_mutant_test(gpu_fence_wait wake_before_store src/gpu_fence_packets.inc
    "  StoreReleaseSwapped(physical_memory_, address, value);\n  OnPacketMemoryWrite(address & kPhysicalAddressMask & ~u32(3), sizeof(u32));\n  WakeGuestWordWaiters(GetPhysicalForRead(physical_memory_, address & ~u32(3), sizeof(u32)));\n"
    "  WakeGuestWordWaiters(GetPhysicalForRead(physical_memory_, address & ~u32(3), sizeof(u32)));\n  StoreReleaseSwapped(physical_memory_, address, value);\n  OnPacketMemoryWrite(address & kPhysicalAddressMask & ~u32(3), sizeof(u32));\n")
ssf2t_add_sdk_mutant_test(gpu_fence_wait event_write_shd_ignored src/gpu_fence_packets.inc
    "result = ExecutePacketType3_EVENT_WRITE_SHD(reader, packet, count);" "result = true;")
ssf2t_add_sdk_mutant_test(gpu_fence_wait waiter_rereads src/gpu_fence_packets.inc
    "uint32_t seen, uint32_t timeout_ms) {\n"
    "uint32_t seen, uint32_t timeout_ms) {\n  seen = __atomic_load_n(word, __ATOMIC_ACQUIRE);\n")
ssf2t_add_sdk_mutant_test(gpu_fence_wait shutdown_ignored src/gpu_fence_packets.inc
    "if (!worker_running_) {" "if (false) {")
if(SSF2T_SDK_COMPONENTS)
    foreach(_name gpu_fence_wait gpu_fence_wait_wake_removed_mutant gpu_fence_wait_wake_before_store_mutant
            gpu_fence_wait_event_write_shd_ignored_mutant gpu_fence_wait_waiter_rereads_mutant
            gpu_fence_wait_shutdown_ignored_mutant)
        set(_target ssf2t_${_name}_tests)
        target_include_directories(${_target} PRIVATE src)
        target_compile_definitions(${_target} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
            SSF2T_PATCHED_PROCESSOR="${_processor}")
        target_link_libraries(${_target} PRIVATE Threads::Threads)
        if(WIN32)
            target_link_libraries(${_target} PRIVATE synchronization)
        endif()
    endforeach()
endif()

add_executable(ssf2t_guest_ui_tests EXCLUDE_FROM_ALL tests/guest_ui_tests.cpp)
target_include_directories(ssf2t_guest_ui_tests PRIVATE src)
target_compile_definitions(ssf2t_guest_ui_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_guest_ui_tests PRIVATE -Wall -Wextra)
add_dependencies(ssf2t_runtime_tests ssf2t_guest_ui_tests)

add_executable(ssf2t_player_match_lobby_tests EXCLUDE_FROM_ALL tests/player_match_lobby_tests.cpp
    src/player_match_lobby.cpp)
target_include_directories(ssf2t_player_match_lobby_tests PRIVATE src)
target_compile_definitions(ssf2t_player_match_lobby_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_player_match_lobby_tests PRIVATE -Wall -Wextra)
add_dependencies(ssf2t_runtime_tests ssf2t_player_match_lobby_tests)

add_executable(ssf2t_online_menu_tests EXCLUDE_FROM_ALL tests/online_menu_tests.cpp src/online_menu.cpp
    src/player_match.cpp src/player_match_net.cpp src/online/protocol.cpp src/updater/json.cpp)
target_include_directories(ssf2t_online_menu_tests PRIVATE src)
target_compile_definitions(ssf2t_online_menu_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_online_menu_tests PRIVATE -Wall -Wextra)
add_dependencies(ssf2t_runtime_tests ssf2t_online_menu_tests)

add_executable(ssf2t_player_match_net_tests EXCLUDE_FROM_ALL tests/player_match_net_tests.cpp src/player_match.cpp
    src/player_match_net.cpp src/netplay/lobby_mux.cpp src/netplay/udp_transport.cpp src/online/protocol.cpp
    src/updater/json.cpp)
target_include_directories(ssf2t_player_match_net_tests PRIVATE src)
target_compile_definitions(ssf2t_player_match_net_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_player_match_net_tests PRIVATE -Wall -Wextra)
if(WIN32)
    target_link_libraries(ssf2t_player_match_net_tests PRIVATE ws2_32)
endif()
add_dependencies(ssf2t_runtime_tests ssf2t_player_match_net_tests)

add_executable(ssf2t_friend_field_tests EXCLUDE_FROM_ALL tests/friend_field_tests.cpp src/friend_code_field.cpp
    src/online/protocol.cpp src/updater/json.cpp)
target_include_directories(ssf2t_friend_field_tests PRIVATE src tests)
target_link_libraries(ssf2t_friend_field_tests PRIVATE trg::launcher)
add_dependencies(ssf2t_runtime_tests ssf2t_friend_field_tests)

if(WIN32)
    add_executable(ssf2t_clipboard_tests EXCLUDE_FROM_ALL tests/clipboard_tests.cpp src/clipboard_win32.cpp
        src/online/protocol.cpp src/updater/json.cpp)
    target_include_directories(ssf2t_clipboard_tests PRIVATE src tests)
    target_sources(ssf2t_friend_field_tests PRIVATE src/clipboard_win32.cpp)
    add_dependencies(ssf2t_runtime_tests ssf2t_clipboard_tests)
endif()

add_executable(ssf2t_achievement_tests EXCLUDE_FROM_ALL tests/achievement_tests.cpp)
target_include_directories(ssf2t_achievement_tests PRIVATE src "${SSF2T_SDK_DIR}/include")
target_compile_definitions(ssf2t_achievement_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_achievement_tests)

add_executable(ssf2t_game_files_tests EXCLUDE_FROM_ALL tests/game_files_tests.cpp src/game_files.cpp src/stfs.cpp
    src/localization/game_text.cpp src/localization/pt_br_game_text.cpp src/localization/pt_br_ui_text.cpp src/localization/ui_text.cpp)
target_include_directories(ssf2t_game_files_tests PRIVATE src)
target_compile_definitions(ssf2t_game_files_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_game_files_tests)

ssf2t_mutant_source(trial_package_accepted game_files.cpp
    "if (is_game_package && !(pkg.license_mask() & kFullLicense)) {" "if (false) {")
add_executable(ssf2t_game_files_trial_package_mutant_tests EXCLUDE_FROM_ALL tests/game_files_tests.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/mutants/trial_package_accepted/game_files.cpp" src/stfs.cpp
    src/localization/game_text.cpp src/localization/pt_br_game_text.cpp src/localization/pt_br_ui_text.cpp
    src/localization/ui_text.cpp)
target_include_directories(ssf2t_game_files_trial_package_mutant_tests PRIVATE src)
target_compile_definitions(ssf2t_game_files_trial_package_mutant_tests PRIVATE
    SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" SSF2T_EXPECT_FAILURE)
add_dependencies(ssf2t_runtime_tests ssf2t_game_files_trial_package_mutant_tests)

# Compiles the app itself, which the test suites do not include: it needs a window to run.
add_library(ssf2t_app_compile_check OBJECT EXCLUDE_FROM_ALL src/main.cpp)
target_include_directories(ssf2t_app_compile_check PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(ssf2t_app_compile_check SYSTEM PRIVATE "${SSF2T_TOML_INCLUDE_DIR}")
target_compile_definitions(ssf2t_app_compile_check PRIVATE SSF2T_PORT_VERSION="${PROJECT_VERSION}"
    SSF2T_TRG_VERSION="${SSF2T_TRG_VERSION}" SSF2T_BUILD_CONFIG="$<CONFIG>")
target_link_libraries(ssf2t_app_compile_check PRIVATE ${SSF2T_REXGLUE_LIBS} trg::launcher ${SSF2T_ONLINE_LIBS})
add_dependencies(ssf2t_game_license_tests ssf2t_app_compile_check)

# Reads the game's achievements from default.xex; skips without game\extracted.
add_executable(ssf2t_achievement_metadata_tests EXCLUDE_FROM_ALL tests/achievement_metadata_tests.cpp src/launcher_achievements.cpp src/ui_texture.cpp)
target_include_directories(ssf2t_achievement_metadata_tests PRIVATE src)
target_compile_definitions(ssf2t_achievement_metadata_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
ssf2t_link_test_runtime(ssf2t_achievement_metadata_tests)
add_dependencies(ssf2t_runtime_tests ssf2t_achievement_metadata_tests)

# The guest time base of the runtime itself.
add_executable(ssf2t_guest_clock_tests EXCLUDE_FROM_ALL tests/guest_clock_tests.cpp)
ssf2t_link_test_runtime(ssf2t_guest_clock_tests)
add_dependencies(ssf2t_runtime_tests ssf2t_guest_clock_tests)

# Runtime patch tests: the patched logic modeled in isolation, and the patch text checked for the changes it must make.
foreach(_test d3d12_transfer_short_circuit d3d12_sampler_memo shared_memory_fast_path
        gpu_draw_state_memo d3d12_async_submission gpu_register_wake)
    set(_name ssf2t_${_test}_tests)
    add_executable(${_name} EXCLUDE_FROM_ALL tests/${_test}_tests.cpp)
    target_include_directories(${_name} PRIVATE src)
    target_compile_definitions(${_name} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(${_name} PRIVATE Threads::Threads)
    ssf2t_enable_thinlto(${_name})
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# Updater logic without the runtime: versions, release JSON, SHA-256, ZIP safety, staging, jobs and rollback.
add_executable(ssf2t_update_tests EXCLUDE_FROM_ALL
    tests/update_tests.cpp
    src/updater/github_release.cpp
    src/updater/install_transaction.cpp
    src/updater/json.cpp
    src/updater/sha256.cpp
    src/updater/update_job.cpp
    src/updater/update_paths.cpp
    src/updater/update_platform.cpp
    src/updater/update_zip.cpp
    src/updater/version.cpp
    src/updater/third_party/miniz/miniz.c
)
target_include_directories(ssf2t_update_tests PRIVATE src)
target_compile_definitions(ssf2t_update_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_update_tests PRIVATE -Wall -Wextra)
add_dependencies(ssf2t_runtime_tests ssf2t_update_tests)
if(WIN32)
    target_link_libraries(ssf2t_update_tests PRIVATE shell32)

    add_executable(ssf2t_update_restart_marker WIN32 EXCLUDE_FROM_ALL tests/update_restart_marker.cpp)
    target_link_options(ssf2t_update_restart_marker PRIVATE -static)
    target_compile_options(ssf2t_update_restart_marker PRIVATE -Wall -Wextra)

    add_executable(ssf2t_update_helper_tests EXCLUDE_FROM_ALL tests/update_helper_tests.cpp)
    target_link_libraries(ssf2t_update_helper_tests PRIVATE shell32)
    target_compile_options(ssf2t_update_helper_tests PRIVATE -Wall -Wextra)
    target_compile_definitions(ssf2t_update_helper_tests PRIVATE
        SSF2T_UPDATER_EXE="$<TARGET_FILE:trg-updater>"
        SSF2T_RESTART_MARKER_EXE="$<TARGET_FILE:ssf2t_update_restart_marker>")
    add_dependencies(ssf2t_update_helper_tests trg-updater ssf2t_update_restart_marker)
    add_dependencies(ssf2t_runtime_tests ssf2t_update_helper_tests)
endif()

# The shipped settings, read from <exe dir>/ssf2t_hd_remix.toml.
add_custom_command(TARGET ssf2t_hd_remix POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/config/ssf2t_hd_remix.toml"
        "$<TARGET_FILE_DIR:ssf2t_hd_remix>"
    VERBATIM
)

add_custom_command(TARGET ssf2t_hd_remix POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:ssf2t_hd_remix>/assets/launcher"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/launcher/header-art.png"
        "$<TARGET_FILE_DIR:ssf2t_hd_remix>/assets/launcher/header-art.png"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/launcher/sponsor-heart.png"
        "$<TARGET_FILE_DIR:ssf2t_hd_remix>/assets/launcher/sponsor-heart.png"
    VERBATIM
)

# Runs on every build, so the runtime folder always holds exactly the packages this source names.
add_custom_target(ssf2t_character_packages ALL
    COMMAND ${CMAKE_COMMAND}
        "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/assets/characters"
        "-DDEST=$<TARGET_FILE_DIR:ssf2t_hd_remix>/assets/characters"
        "-DTABLE=${CMAKE_CURRENT_SOURCE_DIR}/src/character/character_packages.h"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/stage_character_packages.cmake"
    VERBATIM
)

# Logging, crash report and diagnostics tests, not part of the default build (tools/test.ps1):
#   cmake --build <dir> --target ssf2t_runtime_tests
add_executable(ssf2t_relaunch_tests EXCLUDE_FROM_ALL tests/relaunch_tests.cpp)
target_include_directories(ssf2t_relaunch_tests PRIVATE src)
target_compile_definitions(ssf2t_relaunch_tests PRIVATE SSF2T_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")
add_dependencies(ssf2t_runtime_tests ssf2t_relaunch_tests)

add_executable(ssf2t_user_data_tests EXCLUDE_FROM_ALL tests/user_data_tests.cpp src/user_data.cpp)
target_include_directories(ssf2t_user_data_tests PRIVATE src)
target_compile_definitions(ssf2t_user_data_tests PRIVATE SSF2T_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")
add_dependencies(ssf2t_runtime_tests ssf2t_user_data_tests)

# Issue #2: the file picker, from the system's dialogs to the built-in browser and the installer. `defect_dir` holds the
# changed copy of one of its sources.
if(UNIX AND NOT APPLE)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(SSF2T_TEST_DBUS QUIET IMPORTED_TARGET dbus-1)
    endif()
endif()

function(ssf2t_add_picker_suite name suite defect_dir)
    set(_src "${CMAKE_CURRENT_SOURCE_DIR}/src")
    set(_dialog "${_trg_patched_dir}/src/file_dialog.cpp" "${_trg_patched_dir}/src/file_dialog_linux.cpp")
    set(_text "${_src}/localization/game_text.cpp" "${_src}/localization/pt_br_game_text.cpp"
        "${_src}/localization/pt_br_ui_text.cpp" "${_src}/localization/ui_text.cpp")
    if(suite STREQUAL "file_dialog")
        set(_sources ${_dialog})
    elseif(suite STREQUAL "file_browser")
        set(_sources ${_dialog} "${_src}/file_browser.cpp" "${_src}/path_text.cpp" "${_src}/stfs.cpp")
    else()
        set(_sources "${_src}/file_picker.cpp" "${_src}/file_browser.cpp" "${_src}/path_text.cpp" "${_src}/stfs.cpp"
            "${_src}/game_files.cpp" ${_text})
    endif()
    set(_chosen)
    foreach(_source IN LISTS _sources)
        get_filename_component(_file "${_source}" NAME)
        if(defect_dir AND EXISTS "${defect_dir}/${_file}")
            set(_source "${defect_dir}/${_file}")
        endif()
        list(APPEND _chosen "${_source}")
    endforeach()
    add_executable(${name} EXCLUDE_FROM_ALL "tests/${suite}_tests.cpp" ${_chosen})
    target_include_directories(${name} PRIVATE src tests "${_trg_patched_dir}/include")
    target_link_libraries(${name} PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    if(suite STREQUAL "file_picker")
        target_link_libraries(${name} PRIVATE trg::launcher)
    elseif(suite STREQUAL "file_dialog" AND TARGET PkgConfig::SSF2T_TEST_DBUS)
        target_link_libraries(${name} PRIVATE PkgConfig::SSF2T_TEST_DBUS)
        target_compile_definitions(${name} PRIVATE SSF2T_TEST_PORTAL)
    endif()
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()

foreach(_suite file_dialog file_browser file_picker)
    ssf2t_add_picker_suite(ssf2t_${_suite}_tests ${_suite} "")
endforeach()

# The suite again with one defect: only `scenario` runs, and exactly the checks named after it must fail.
function(ssf2t_picker_mutant mutant suite source old new scenario)
    set(_dir "${CMAKE_CURRENT_BINARY_DIR}/mutants/picker_${mutant}")
    set(_from "${CMAKE_CURRENT_SOURCE_DIR}/src/${source}")
    if(source MATCHES "^file_dialog")
        set(_from "${_trg_patched_dir}/src/${source}")
    endif()
    file(READ "${_from}" _text)
    string(FIND "${_text}" "${old}" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "mutant ${mutant}: ${source} no longer contains: ${old}")
    endif()
    string(REPLACE "${old}" "${new}" _text "${_text}")
    file(CONFIGURE OUTPUT "${_dir}/${source}" CONTENT "${_text}" @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_from}")
    set(_name ssf2t_${suite}_${mutant}_mutant_tests)
    ssf2t_add_picker_suite(${_name} ${suite} "${_dir}")
    string(JOIN "|" _expected ${ARGN})
    target_compile_definitions(${_name} PRIVATE "SSF2T_SCENARIO=\"${scenario}\"" "SSF2T_EXPECTED_CHECKS=\"${_expected}\"")
endfunction()

ssf2t_picker_mutant(cancel_as_failure file_dialog file_dialog.cpp
    "if (result.outcome == Outcome::kSelected || result.outcome == Outcome::kCancelled) {"
    "if (result.outcome == Outcome::kSelected) {" chain
    "portal cancel does not open another picker" "zenity cancel does not open kdialog")
ssf2t_picker_mutant(failure_as_cancel file_dialog file_dialog.cpp
    "if (exit.elapsed_ms < quick_exit_ms) return {Outcome::kFailed" "if (exit.elapsed_ms < quick_exit_ms) return {Outcome::kCancelled"
    replies "a dialog that ends at once was not cancelled")
ssf2t_picker_mutant(backend_ignored file_dialog file_dialog.cpp "for (const Backend& backend : backends) {"
    "for (const Backend& backend : std::vector<Backend>()) {" chain
    "portal success stops the chain" "portal cancel does not open another picker" "portal unavailable falls back to zenity"
    "zenity cancel does not open kdialog" "zenity unavailable falls back to kdialog" "a failure falls back"
    "an invalid reply falls back" "no working backend is reported" "a cancelled chain opens nothing")
ssf2t_picker_mutant(path_corrupted file_browser file_browser.cpp "GoTo(folder_ / row(*selected_).name)"
    "GoTo(folder_ / SortKey(row(*selected_).label))" choosing
    "a Unicode name is listed" "the chosen path is exact, with spaces and accents")
ssf2t_picker_mutant(wrong_filter file_browser file_browser.cpp "(!entry.compatible && !show_all_)"
    "(entry.compatible && !show_all_)" listing
    "folders come first, then packages, in alphabetical order" "hidden files are listed on request"
    "changing a filter keeps the selection")
ssf2t_picker_mutant(incompatible_accepted file_browser file_browser.cpp "} else if (!reading.compatible) {"
    "} else if (false) {" choosing "an incompatible file is refused")
ssf2t_picker_mutant(writes_in_mount file_browser file_browser.cpp "  reading.path = path;"
    "  reading.path = path;\n  if (const char* mount = std::getenv(\"APPDIR\"); mount && path.native().starts_with(fs::path(mount).native())) std::ofstream(path / \"probe\");"
    mount "browsing writes nothing, so a read-only mount is safe")
ssf2t_picker_mutant(silent_partial file_browser file_browser.cpp "reading.partial = bool(ec);" "reading.partial = false;"
    "partial listing" "a listing cut short says so" "a device lost during the reading is reported"
    "a folder removed while it is read is not shown as complete")
if(WIN32)
    ssf2t_picker_mutant(home_in_code_page file_browser file_browser.cpp "sources.home = EnvironmentPath(\"USERPROFILE\");"
        "if (const char* home = std::getenv(\"USERPROFILE\")) sources.home = fs::path(home);" "user folder"
        "a user name outside the code page keeps its folder" "its Downloads folder is a place")
endif()
ssf2t_picker_mutant(no_fallback file_picker file_picker.cpp "else UseBuiltIn();" "else Cancel();"
    "issue 2" "issue 2: with no system dialog the launcher opens its own picker"
    "closing the picker returns to the button that opened it")
ssf2t_picker_mutant(never_delivered file_picker file_picker.cpp "path && picked) picked(*path);" "path && picked) {}"
    "issue 2" "issue 2: the chosen package reaches the installer")
ssf2t_picker_mutant(focus_lost file_picker file_picker.cpp "if (nav_was_visible_)" "if (false)"
    "issue 2" "closing the picker returns to the button that opened it")
ssf2t_picker_mutant(controller_dead file_picker file_picker.cpp " || Pressed(ImGuiKey_GamepadFaceDown)" ""
    "issue 2" "the controller opens the selected folder" "the controller confirms the selected package"
    "issue 2: the chosen package reaches the installer")
ssf2t_picker_mutant(opened_twice file_picker file_picker.cpp "if (active()) return false;" "if (false) return false;"
    waiting "a second request while the picker is open is ignored" "leaving the system dialog closes it"
    "closing the launcher closes the system dialog")

# My reports and the Bug Report page against a scripted service. Everything they share is built once; a mutant compiles only
# its suite and the one changed source, which then takes the place of the library's own.
add_library(ssf2t_report_service STATIC EXCLUDE_FROM_ALL ${SSF2T_ONLINE_SOURCES} src/path_text.cpp)
target_include_directories(ssf2t_report_service PUBLIC src tests)
target_link_libraries(ssf2t_report_service PUBLIC ${SSF2T_ONLINE_LIBS})

function(ssf2t_add_report_suite name suite)
    set(_sources "tests/${suite}_tests.cpp" ${ARGN})
    if(suite MATCHES "^(report_tracker|dump_upload)$")
        list(APPEND _sources tests/legacy_report_history/legacy_report_history.cpp)
    elseif(NOT "${ARGN}" MATCHES "bug_report_page")
        list(APPEND _sources src/bug_report_page.cpp)
    endif()
    add_executable(${name} EXCLUDE_FROM_ALL ${_sources})
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    target_link_libraries(${name} PRIVATE ssf2t_report_service)
    if(suite MATCHES "_page$")
        target_link_libraries(${name} PRIVATE trg::launcher)
    endif()
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()

ssf2t_add_report_suite(ssf2t_report_tracker_tests report_tracker)
ssf2t_add_report_suite(ssf2t_report_page_tests report_page)

# Only `scenario` runs: the unchanged suite must pass it first, then exactly the checks named after it must fail.
function(ssf2t_report_mutant mutant suite source old new scenario)
    set(_changed "${CMAKE_CURRENT_BINARY_DIR}/mutants/report_${mutant}/${source}")
    ssf2t_mutant_source("report_${mutant}" "${source}" "${old}" "${new}")
    set(_name ssf2t_${suite}_${mutant}_mutant_tests)
    ssf2t_add_report_suite(${_name} ${suite} "${_changed}")
    string(JOIN "|" _expected ${ARGN})
    target_compile_definitions(${_name} PRIVATE "SSF2T_SCENARIO=\"${scenario}\"" "SSF2T_EXPECTED_CHECKS=\"${_expected}\""
        "SSF2T_HEALTHY_SUITE=\"$<TARGET_FILE:ssf2t_${suite}_tests>\"")
    add_dependencies(${_name} ssf2t_${suite}_tests)
endfunction()

# Bug report SSF2-AMZHP5: the fight area from the settings file to the log, a crash report and a bug report. Headless.
ssf2t_defective_source(arena_log fight_area_state.h
    "return FightAreaFills(setting) " "return DEFECT(always_on) || FightAreaFills(setting) "
    "const FightAreaSettings settings = state.settings();"
    "static const FightAreaSettings first = state.settings(); const FightAreaSettings settings = DEFECT(old_settings_kept) ? first : state.settings();"
    "if (in_arena_ && view == view_" "if (!DEFECT(line_every_frame) && in_arena_ && view == view_"
    "lines.push_back(FightAreaLine(settings, view.use));"
    "lines.push_back(FightAreaLine(settings, !DEFECT(wish_as_effect) ? view.use : settings.request == FightAreaRequest::kFill ? FightAreaUse::kFill : FightAreaUse::kOriginal));"
    "lines.push_back(ArenaLine(settings, view, output));"
    "lines.push_back(ArenaLine(settings, DEFECT(old_stage_kept) && in_arena_ ? view_ : view, output));"
    "return in_arena_ && ++idle_frames_" "return !DEFECT(never_left) && in_arena_ && ++idle_frames_")
ssf2t_defective_source(arena_log settings.cpp
    "fight_area.request = ReadFightAreaRequest(value);"
    "fight_area.request = ReadFightAreaRequest(DEFECT(from_the_aspect_ratio) ? (Settings().aspect_ratio.Get() == \"16:9\" ? \"fill_16_9\" : \"original\") : value);"
    "fight_area.aspect = diagnostics.launcher_display.aspect_ratio;"
    "fight_area.aspect = DEFECT(presentation_for_aspect) ? diagnostics.launcher_display.presentation : diagnostics.launcher_display.aspect_ratio;"
    "REXLOG_INFO(\"{}\", FightAreaLine(" "if (!DEFECT(startup_line_lost)) REXLOG_INFO(\"{}\", FightAreaLine(")
ssf2t_defective_source(arena_log bug_report.cpp
    "text.ends_with(\"] \")) return true;" "text.ends_with(\"] \")) return true; if (DEFECT(new_lines_unread)) return false;"
    "if (size > kSessionHeadBytes) {" "if (size > kSessionHeadBytes && !DEFECT(only_the_start_searched)) {"
    "if (found[i].empty() ||"
    "if (DEFECT(lost_when_shortened) && kGraphicsMarks[i].ends_with(\"rea:\")) continue; if (DEFECT(other_lines_lost) && kGraphicsMarks[i].ends_with(\"PU:\")) continue; if (found[i].empty() ||"
    "ScrubText(GraphicsSummary(log.path, size, kept), private_facts)"
    "(DEFECT(not_scrubbed) ? GraphicsSummary(log.path, size, kept) : ScrubText(GraphicsSummary(log.path, size, kept), private_facts))"
    "\":\\n\" + field.value + \"\\n\";"
    "\":\\n\" + (DEFECT(preview_differs) ? field.value.substr(0, field.value.size() / 2) : field.value) + \"\\n\";")
ssf2t_defective_source(arena_log crash_report.cpp
    "field(\"fight area\", report.runtime_fight_area);" "if (!DEFECT(crash_field_lost)) field(\"fight area\", report.runtime_fight_area);")
function(ssf2t_add_arena_log_test name sources)
    add_executable(${name} EXCLUDE_FROM_ALL tests/arena_log_tests.cpp "${sources}/bug_report.cpp"
        "${sources}/crash_report.cpp" "${sources}/settings.cpp" src/crash_dump_writer.cpp src/diagnostics.cpp
        src/localization/game_text.cpp src/localization/pt_br_game_text.cpp src/localization/pt_br_ui_text.cpp
        src/localization/ui_text.cpp src/log_filter.cpp src/port_settings.cpp src/setting_access.cpp)
    target_include_directories(${name} PRIVATE "${sources}" src tests)
    target_compile_definitions(${name} PRIVATE SSF2T_PORT_VERSION="${PROJECT_VERSION}" SSF2T_BUILD_CONFIG="RelWithDebInfo")
    ssf2t_link_test_runtime(${name})
    target_link_libraries(${name} PRIVATE ssf2t_report_service trg::launcher)
    if(WIN32)
        target_link_libraries(${name} PRIVATE shell32)
    endif()
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()
ssf2t_add_arena_log_test(ssf2t_arena_log_tests "${CMAKE_CURRENT_SOURCE_DIR}/src")
ssf2t_add_arena_log_test(ssf2t_arena_log_defect_tests "${CMAKE_CURRENT_BINARY_DIR}/mutants/arena_log")
target_compile_options(ssf2t_arena_log_defect_tests PRIVATE
    "SHELL:-include \"${CMAKE_CURRENT_SOURCE_DIR}/tests/defect_switch.h\" -Wno-invalid-constexpr")

# Bug reports SSF2-EU6TA6 and SSF2-7365LS: the log the Bug Report page offers, chooses and shortens. Headless.
ssf2t_defective_source(report_log bug_report.cpp
    "if (std::ranges::any_of(kGameplayMarks, holds))"
    "if (DEFECT(old_mark_only) ? holds(\"Guest memory arena mapped\") : std::ranges::any_of(kGameplayMarks, holds))"
    "return {LogActivity::kLauncher, holds(kLauncherClosedMark)};"
    "return {DEFECT(everything_is_gameplay) ? LogActivity::kGameplay : LogActivity::kLauncher, holds(kLauncherClosedMark)};"
    "if (full && (played ||" "if (full && (DEFECT(crowded_out) || played ||"
    "return log.activity == LogActivity::kGameplay; });"
    "return log.activity == LogActivity::kGameplay && !(DEFECT(running_game_ignored) && log.role == LogRole::kCurrent); });"
    "!scan->newest && kept != logs_.end()" "!DEFECT(choice_lost) && !scan->newest && kept != logs_.end()"
    "FindCrashDump(candidate.path)" "FindCrashDump(DEFECT(dump_of_another_log) ? candidates.back().path : candidate.path)"
    "if (found[i].empty() ||"
    "if (DEFECT(refusal_lost) && kGraphicsMarks[i].ends_with(\"refused\")) continue; if (DEFECT(ending_lost) && kGraphicsMarks[i].ends_with(\"ended\")) continue; if (found[i].empty() ||"
    "\":\\n\" + field.value + \"\\n\";"
    "\":\\n\" + (DEFECT(preview_differs) ? field.value.substr(0, field.value.size() / 2) : field.value) + \"\\n\";")
function(ssf2t_add_report_log_test name bug_report)
    add_executable(${name} EXCLUDE_FROM_ALL tests/report_log_tests.cpp "${bug_report}" src/crash_report.cpp
        src/crash_dump_writer.cpp src/diagnostics.cpp src/game_license.cpp src/localization/game_text.cpp
        src/localization/pt_br_game_text.cpp src/localization/pt_br_ui_text.cpp src/localization/ui_text.cpp src/log_filter.cpp
        src/port_settings.cpp src/setting_access.cpp src/settings.cpp)
    target_include_directories(${name} PRIVATE src tests)
    target_compile_definitions(${name} PRIVATE SSF2T_PORT_VERSION="${PROJECT_VERSION}" SSF2T_BUILD_CONFIG="RelWithDebInfo")
    ssf2t_link_test_runtime(${name})
    target_link_libraries(${name} PRIVATE ssf2t_report_service trg::launcher)
    if(WIN32)
        target_link_libraries(${name} PRIVATE shell32)
    endif()
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()
ssf2t_add_report_log_test(ssf2t_report_log_tests src/bug_report.cpp)
ssf2t_add_report_log_test(ssf2t_report_log_defect_tests "${CMAKE_CURRENT_BINARY_DIR}/mutants/report_log/bug_report.cpp")
ssf2t_enable_defects(ssf2t_report_log_defect_tests)

# Bug report SSF2-7365LS: from the launcher's Connection test to Online Match in the game's own process. Headless.
ssf2t_defective_source(online_restart settings.cpp
    "for (const auto& [key, value] : values) {"
    "if (DEFECT(old_settings_dropped)) { std::error_code gone; std::filesystem::remove(player_file_, gone); file = OpenPlayerFile(player_file_); } for (const auto& [key, value] : DEFECT(test_not_saved) ? SettingValues{} : values) {")
ssf2t_defective_source(online_restart online/connection_test.cpp
    "const bool relay = f.identity_ok" "const bool relay = !DEFECT(relay_ignored) && f.identity_ok"
    "r.ready = service_ok && port_open && ("
    "r.ready = service_ok && port_open && !(DEFECT(nat_taken_for_refusal) && !f.same_mapping) && !(DEFECT(upnp_required) && !router_opened) && ("
    "\"peer: direct UDP is only proven by a match's punch; without it the match is relayed\""
    "(DEFECT(stun_taken_for_direct) ? \"peer: direct UDP works\" : \"peer: direct UDP is only proven by a match's punch; without it the match is relayed\")")
function(ssf2t_add_online_restart_test name settings connection_test)
    set(_online ${SSF2T_ONLINE_SOURCES})
    list(REMOVE_ITEM _online src/online/connection_test.cpp)
    add_executable(${name} EXCLUDE_FROM_ALL tests/online_restart_tests.cpp "${settings}" "${connection_test}"
        src/diagnostics.cpp src/path_text.cpp src/port_settings.cpp src/setting_access.cpp ${_online})
    target_include_directories(${name} PRIVATE src tests)
    target_compile_definitions(${name} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    ssf2t_link_test_runtime(${name})
    target_link_libraries(${name} PRIVATE trg::launcher ${SSF2T_ONLINE_LIBS})
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()
ssf2t_add_online_restart_test(ssf2t_online_restart_tests src/settings.cpp src/online/connection_test.cpp)
ssf2t_add_online_restart_test(ssf2t_online_restart_defect_tests "${CMAKE_CURRENT_BINARY_DIR}/mutants/online_restart/settings.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/mutants/online_restart/online/connection_test.cpp")
ssf2t_enable_defects(ssf2t_online_restart_defect_tests)

# Bug report SSF2-9VLGXF: two friends from the invite to the fight, against the local lobby. Headless.
ssf2t_defective_source(friend_match online/online_service.cpp
    "if (now >= direct_deadline_ || punch_failed) {"
    "if (!DEFECT(relay_never_chosen) && (now >= direct_deadline_ || punch_failed)) {"
    "if (match_->role != \"host\" || relay_requested_) return;"
    "if (match_->role != \"host\" || relay_requested_) return; if (DEFECT(stun_taken_for_path) && udp_setup_ == UdpSetup::kPunching && peer_->public_port) { uint32_t at = 0; (void)netplay::ParsePeerAddress(peer_->public_ip, at); SelectDirect({CandidateType::kStun, {at, peer_->public_port}}); return; }"
    "if (message.transport == \"relay\") {" "if (!DEFECT(only_one_on_relay) && message.transport == \"relay\") {"
    "++match_generation_;" "if (!DEFECT(old_session_reused)) ++match_generation_;"
    "if (match_ && match_->match == message.match_id) OnMatchEnded(message.reason);"
    "if (!DEFECT(peer_leave_ignored) && match_ && match_->match == message.match_id) OnMatchEnded(message.reason);"
    "if (!unfilled_rules_) return;" "if (DEFECT(lobby_not_found_again) || !unfilled_rules_) return;"
    "Log(\"player_match invite declined session=\" + found->ad.session);"
    "if (DEFECT(declined_invite_stays)) return; Log(\"player_match invite declined session=\" + found->ad.session);"
    "return i.ad.session == invite.ad.session;" "return !DEFECT(repeated_invite_kept) && i.ad.session == invite.ad.session;"
    "if (accepted_invite_ && accepted_invite_->session == info.session) {"
    "if (accepted_invite_ && !DEFECT(invite_used_twice) && (DEFECT(new_invite_dropped) || accepted_invite_->session == info.session)) {"
    "if (!joining_) return;" "if (DEFECT(join_outlives_lobby) || !joining_) return;"
    "if (info.session.empty() || info.session != cancelled_session_) {"
    "if (DEFECT(cancelled_match_opens) || info.session.empty() || info.session != cancelled_session_) {")
ssf2t_defective_source(friend_match netplay/session.cpp
    "return state_ == SessionState::kConnected && agreed_start_.has_value();"
    "return state_ == SessionState::kConnected && (DEFECT(starts_alone) || agreed_start_.has_value());"
    "if (config_.verify_frame_zero && frame_zero() != FrameZeroVerdict::kMatch) return false;"
    "if (!DEFECT(starts_alone) && config_.verify_frame_zero && frame_zero() != FrameZeroVerdict::kMatch) return false;"
    "negotiated_input_delay_, *agreed_start_)" "negotiated_input_delay_, agreed_start_.value_or(config_.start_frame))"
    "input.words.assign(words, words + count);" "input.words.assign(words, words + (DEFECT(inputs_not_sent) ? 0 : count));")
function(ssf2t_add_friend_match_test name service session)
    set(_sources ${SSF2T_ONLINE_SOURCES} ${SSF2T_NETPLAY_SOURCES})
    list(REMOVE_ITEM _sources src/online/online_service.cpp src/netplay/session.cpp)
    list(REMOVE_DUPLICATES _sources)
    add_executable(${name} EXCLUDE_FROM_ALL tests/friend_match_tests.cpp "${service}" "${session}"
        src/player_match.cpp src/player_match_net.cpp ${_sources})
    target_include_directories(${name} PRIVATE src tests)
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    target_link_libraries(${name} PRIVATE ${SSF2T_ONLINE_LIBS})
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()
ssf2t_add_friend_match_test(ssf2t_friend_match_tests src/online/online_service.cpp src/netplay/session.cpp)
ssf2t_add_friend_match_test(ssf2t_friend_match_defect_tests "${CMAKE_CURRENT_BINARY_DIR}/mutants/friend_match/online/online_service.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/mutants/friend_match/netplay/session.cpp")
ssf2t_enable_defects(ssf2t_friend_match_defect_tests)

ssf2t_defective_source(friend_invite online/online_service.cpp
    "if (invited_.empty() || joining_) return accepted_invite_;"
    "if (DEFECT(crossed_invites_lost) || invited_.empty() || joining_) return accepted_invite_;"
    "if (!match_ || Reserved()) return;" "if (!match_ || (!DEFECT(reserved_match_left) && Reserved())) return;"
    "if (match_ && match_->match == info.match) return;"
    "if (!DEFECT(match_opens_twice) && match_ && match_->match == info.match) return;"
    "kept_invites_.insert(kept_invites_.end(), invites_.begin(), invites_.end());"
    "if (!DEFECT(invite_lost_on_reconnect)) kept_invites_.insert(kept_invites_.end(), invites_.begin(), invites_.end());"
    "return kept.id == id;" "return !DEFECT(declined_invite_returns) && kept.id == id;"
    "if (request.purpose == Purpose::kPlayerMatchJoin && !request.abandoned) queued_join_ = request.player;"
    "if (!DEFECT(join_lost_with_connection) && request.purpose == Purpose::kPlayerMatchJoin && !request.abandoned) queued_join_ = request.player;"
    "if (pending.abandoned) {" "if (!DEFECT(old_lobby_answers) && pending.abandoned) {"
    "if (message.code == \"busy\" && unopened_leaves_ > pending.unopened_leaves) {"
    "if (!DEFECT(busy_is_final) && message.code == \"busy\" && unopened_leaves_ > pending.unopened_leaves) {"
    "if (unsent_leave_.empty()) return;" "if (DEFECT(seat_never_left) || unsent_leave_.empty()) return;"
    "message.reason != \"expired\" &&" "(DEFECT(accepted_invite_expires) || message.reason != \"expired\") &&"
    "if (now_ < invite.until) return false;" "if (DEFECT(expired_invite_accepted) || now_ < invite.until) return false;"
    "return i.id == message.invite_id;"
    "return i.id == message.invite_id || (DEFECT(old_answer_ends_new_invite) && i.ad.session == message.session);"
    "if (match_ && match_->match == message.match_id) OnMatchEnded(message.reason);"
    "if (match_ && (DEFECT(old_event_ends_new_match) || match_->match == message.match_id)) OnMatchEnded(message.reason);"
    "[link](std::vector<uint8_t>&& frame) {"
    "[link, kept = DEFECT(connection_outlives_player) ? channel_ : nullptr](std::vector<uint8_t>&& frame) {"
    "if (!state.match) return false;" "if (DEFECT(match_not_recovered) || !state.match) return false;"
    "local_secret_, run_, ++connections_});" "local_secret_, DEFECT(run_not_named) ? std::string() : run_, ++connections_});"
    "if (std::exchange(unsent_cancel_, false)) Send(" "if (std::exchange(unsent_cancel_, false) && !DEFECT(closed_room_returns)) Send("
    "if (from.empty() || joining_ || match_) return;" "if (DEFECT(end_not_told) || from.empty() || joining_ || match_) return;"
    "if (message.session != hosting_session_ || !invited_.erase(message.player)) return;"
    "if (!DEFECT(old_end_told) && (message.session != hosting_session_ || !invited_.erase(message.player))) return;")
function(ssf2t_add_friend_invite_test name service)
    set(_sources ${SSF2T_ONLINE_SOURCES} ${SSF2T_NETPLAY_SOURCES})
    list(REMOVE_ITEM _sources src/online/online_service.cpp)
    list(REMOVE_DUPLICATES _sources)
    add_executable(${name} EXCLUDE_FROM_ALL tests/friend_invite_tests.cpp "${service}"
        src/player_match.cpp src/player_match_net.cpp ${_sources})
    target_include_directories(${name} PRIVATE src tests)
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    target_link_libraries(${name} PRIVATE ${SSF2T_ONLINE_LIBS})
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()
ssf2t_add_friend_invite_test(ssf2t_friend_invite_tests src/online/online_service.cpp)
ssf2t_add_friend_invite_test(ssf2t_friend_invite_defect_tests "${CMAKE_CURRENT_BINARY_DIR}/mutants/friend_invite/online/online_service.cpp")
ssf2t_enable_defects(ssf2t_friend_invite_defect_tests)

# The test instances of tools/online-instances: what each one's program decides, and its ports. Headless.
ssf2t_defective_source(local_session local_session.h
    "settings{{\"apu.mute_unfocused\", \"false\"}};"
    "settings{{\"apu.mute_unfocused\", DEFECT(focus_mutes) ? \"true\" : \"false\"}};"
    "const char* const keyboard = self.keyboard ? \"true\" : \"false\";"
    "const char* const keyboard = self.keyboard || DEFECT(keyboard_plays_too) || DEFECT(shared_controller) ? \"true\" : \"false\";"
    "{\"hid.shared_pads\", \"true\"}," "{\"hid.shared_pads\", DEFECT(shared_controller) ? \"false\" : \"true\"},"
    "{\"hid.input_keyboard_own_user\", \"false\"},"
    "{\"hid.input_keyboard_own_user\", DEFECT(shared_controller) ? \"true\" : \"false\"},"
    "const char* const background = self.keyboard ? \"false\" : \"true\";"
    "const char* const background = self.keyboard || DEFECT(lost_in_background) ? \"false\" : \"true\";"
    "return profile.is_absolute() && profile != logs && profile.parent_path() == logs.parent_path();"
    "return DEFECT(wrong_profile_accepted) || (profile.is_absolute() && profile != logs && profile.parent_path() == logs.parent_path());"
    "work.left + slot * half +" "work.left + slot * (DEFECT(window_off_display) ? 3 * half : half) +"
    "if (player.empty()) return {};" "if (player.empty() && !DEFECT(normal_play_is_local)) return {};")
ssf2t_defective_source(local_session local_session_pads.h
    "if (next == i + 1) usable.push_back(connected[i]);"
    "if (next == i + 1 || DEFECT(alike_taken)) usable.push_back(connected[i]);"
    "return (held_.empty() || !std::ranges::binary_search(usable, held_)) && Take(key);"
    "return (DEFECT(moved_to_other) || held_.empty() || !std::ranges::binary_search(usable, held_)) && Take(key);"
    "if (!claim_(key)) return false;"
    "if (!claim_(key) && !DEFECT(claim_ignored)) return false;")
add_executable(ssf2t_local_session_tests EXCLUDE_FROM_ALL tests/local_session_tests.cpp)
add_executable(ssf2t_local_session_defect_tests EXCLUDE_FROM_ALL tests/local_session_tests.cpp)
target_include_directories(ssf2t_local_session_defect_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/mutants/local_session")
ssf2t_enable_defects(ssf2t_local_session_defect_tests)
foreach(_name ssf2t_local_session_tests ssf2t_local_session_defect_tests)
    target_include_directories(${_name} PRIVATE src tests)
    target_compile_options(${_name} PRIVATE -Wall -Wextra)
    target_link_libraries(${_name} PRIVATE Threads::Threads)
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# The controller of each player, on the SDK's SDL3 driver with SDL virtual controllers.
ssf2t_defective_source(local_controller local_session_pads.cpp
    "if (!claim) return false;" "if (!claim && !DEFECT(held_claim_ignored)) return false;"
    "if (!g_owner || !g_owner->Takes(key, pads.keys)) return false;"
    "if ((!g_owner || !g_owner->Takes(key, pads.keys)) && !DEFECT(filter_lets_all)) return false;"
    "if (g_let_through.erase(id) == 0) return false;"
    "if (g_let_through.erase(id) == 0 || DEFECT(removal_hidden)) return false;"
    "g_claim.reset();" "if (!DEFECT(claim_kept)) g_claim.reset();")
add_executable(ssf2t_local_controller_tests EXCLUDE_FROM_ALL tests/local_controller_tests.cpp
    src/local_session_pads.cpp src/online/instance.cpp)
add_executable(ssf2t_local_controller_defect_tests EXCLUDE_FROM_ALL tests/local_controller_tests.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/mutants/local_controller/local_session_pads.cpp" src/online/instance.cpp)
target_include_directories(ssf2t_local_controller_defect_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/mutants/local_session")
ssf2t_enable_defects(ssf2t_local_controller_defect_tests)
foreach(_name ssf2t_local_controller_tests ssf2t_local_controller_defect_tests)
    target_include_directories(${_name} PRIVATE src tests)
    ssf2t_link_test_runtime(${_name})
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# The same controllers up to the fighter, on both recompiled images.
if(SSF2T_TITLE_UPDATE_IMAGE_BUILT)
    add_executable(ssf2t_local_play_tests EXCLUDE_FROM_ALL tests/local_play_tests.cpp src/guest_image.cpp
        src/local_session_pads.cpp src/online/instance.cpp)
    target_include_directories(ssf2t_local_play_tests PRIVATE src tests)
    target_compile_definitions(ssf2t_local_play_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        SSF2T_TITLE_UPDATE_IMAGE=1)
    ssf2t_link_test_runtime(ssf2t_local_play_tests)
    target_link_libraries(ssf2t_local_play_tests PRIVATE ${SSF2T_GUEST_IMAGES})
    ssf2t_enable_thinlto(ssf2t_local_play_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_local_play_tests)
endif()

# What a player's program holds, when another one takes its place: real processes. Headless.
ssf2t_defective_source(local_handover local_session_pads.h
    "if (self) ReleaseClaim();" "if (self && !DEFECT(controller_kept)) ReleaseClaim();"
    "if (self && !started) StartPads(*self);" "if (self && !started && !DEFECT(controller_lost)) StartPads(*self);")
ssf2t_defective_source(local_handover online/instance.cpp
    "attempt < attempts && !lock" "attempt < (DEFECT(does_not_wait) ? 1 : attempts) && !lock")
function(ssf2t_add_local_handover_test name instance)
    add_executable(${name} EXCLUDE_FROM_ALL tests/local_handover_tests.cpp "${instance}" src/active_log.cpp
        src/local_session_pads.cpp src/log_filter.cpp src/log_path.cpp src/netplay/udp_transport.cpp src/path_text.cpp
        src/port_settings.cpp src/relaunch.cpp src/session_log.cpp src/setting_access.cpp)
    target_include_directories(${name} PRIVATE ${ARGN} src tests)
    ssf2t_link_test_runtime(${name})
    if(WIN32)
        target_link_libraries(${name} PRIVATE ws2_32)
    endif()
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()
ssf2t_add_local_handover_test(ssf2t_local_handover_tests src/online/instance.cpp)
ssf2t_add_local_handover_test(ssf2t_local_handover_defect_tests
    "${CMAKE_CURRENT_BINARY_DIR}/mutants/local_handover/online/instance.cpp" "${CMAKE_CURRENT_BINARY_DIR}/mutants/local_handover")
ssf2t_enable_defects(ssf2t_local_handover_defect_tests)

ssf2t_defective_source(instance_port local_session.h
    "return self && socket.Open({0}, loopback_only);"
    "return !DEFECT(spare_port_off) && (self || DEFECT(normal_takes_spare)) && socket.Open({0}, loopback_only);")
ssf2t_defective_source(instance_port netplay/udp_transport.cpp
    "setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof exclusive);"
    "if (!DEFECT(port_shared)) setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof exclusive);"
    "bound_port_ = ntohs(bound.sin_port);" "bound_port_ = DEFECT(wrong_port_told) ? port : ntohs(bound.sin_port);"
    "CloseNative(static_cast<NativeSocket>(socket_));"
    "if (!DEFECT(port_kept)) CloseNative(static_cast<NativeSocket>(socket_));")
function(ssf2t_add_instance_port_test name transport)
    add_executable(${name} EXCLUDE_FROM_ALL tests/instance_port_tests.cpp "${transport}" src/netplay/online_game_socket.cpp
        src/netplay/relay_frame.cpp)
    target_include_directories(${name} PRIVATE src tests)
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    target_link_libraries(${name} PRIVATE Threads::Threads $<$<BOOL:${WIN32}>:ws2_32>)
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()
ssf2t_add_instance_port_test(ssf2t_instance_port_tests src/netplay/udp_transport.cpp)
ssf2t_add_instance_port_test(ssf2t_instance_port_defect_tests
    "${CMAKE_CURRENT_BINARY_DIR}/mutants/instance_port/netplay/udp_transport.cpp")
target_include_directories(ssf2t_instance_port_defect_tests BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/mutants/instance_port")
ssf2t_enable_defects(ssf2t_instance_port_defect_tests)

# The launcher's updater, the real one on a release of this PC: normal play checks, a test instance never creates it.
ssf2t_defective_source(local_updater launcher_updater.h
    "if (session.session || !session.problem.empty()) return nullptr;"
    "if (DEFECT(normal_updater_disabled) || (!DEFECT(local_updater_enabled) && (session.session || !session.problem.empty()))) return nullptr;")
foreach(_name ssf2t_local_updater_tests ssf2t_local_updater_defect_tests)
    add_executable(${_name} EXCLUDE_FROM_ALL tests/local_updater_tests.cpp
        src/updater/github_release.cpp src/updater/json.cpp src/updater/sha256.cpp src/updater/update_controller.cpp
        src/updater/update_job.cpp src/updater/update_paths.cpp src/updater/update_platform.cpp src/updater/update_zip.cpp
        src/updater/version.cpp src/updater/third_party/miniz/miniz.c)
    if(_name MATCHES defect)
        target_include_directories(${_name} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/mutants/local_updater")
        ssf2t_enable_defects(${_name})
    endif()
    target_include_directories(${_name} PRIVATE src tests)
    target_link_libraries(${_name} PRIVATE trg::launcher $<$<BOOL:${WIN32}>:shell32>)
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# From v0.4.0 to this version: the updater of this tree and the one v0.4.0 shipped (tests/public_updater). Headless.
set(SSF2T_UPDATE_WAY_SOURCES update_config.cpp updater/github_release.cpp updater/install_transaction.cpp updater/json.cpp
    updater/sha256.cpp updater/update_controller.cpp updater/update_job.cpp updater/update_paths.cpp
    updater/update_platform.cpp updater/update_zip.cpp updater/version.cpp)
ssf2t_defective_source(version_update updater/version.cpp
    "return left.minor < right.minor ? -1 : 1;"
    "return (DEFECT(numbers_compared_as_text) ? std::to_string(left.minor) < std::to_string(right.minor) : left.minor < right.minor) ? -1 : 1;")
ssf2t_defective_source(version_update updater/update_controller.cpp
    "if (actual != expected) {" "if (!DEFECT(damaged_package_accepted) && actual != expected) {")
ssf2t_defective_source(version_update updater/install_transaction.cpp
    "if (IsProtectedRelativePath(normalized)) {" "if (!DEFECT(player_files_replaced) && IsProtectedRelativePath(normalized)) {"
    "outcome.error = failure;" "outcome.error = failure; if (DEFECT(failed_update_left_half)) installed.clear();")
ssf2t_defective_source(version_update retired_runtime.h
    "if (trg::update::Sha256FileHex(file, unreadable) != hash) continue;"
    "if (!DEFECT(player_file_removed) && trg::update::Sha256FileHex(file, unreadable) != hash) continue;")
ssf2t_defective_source(version_update port_version.h
    "numbers[1] >= 50" "numbers[1] >= 50 || DEFECT(old_versions_shortened)")
function(ssf2t_add_update_way_test name version)
    set(_sources)
    foreach(_source IN LISTS SSF2T_UPDATE_WAY_SOURCES)
        foreach(_root IN LISTS ARGN ITEMS "${CMAKE_CURRENT_SOURCE_DIR}/src")
            if(EXISTS "${_root}/${_source}")
                list(APPEND _sources "${_root}/${_source}")
                break()
            endif()
        endforeach()
    endforeach()
    add_executable(${name} EXCLUDE_FROM_ALL tests/version_update_tests.cpp ${_sources} src/updater/third_party/miniz/miniz.c)
    target_include_directories(${name} PRIVATE ${ARGN} src tests)
    target_compile_definitions(${name} PRIVATE SSF2T_PORT_VERSION="${version}" SSF2T_NEXT_VERSION="${PROJECT_VERSION}")
    target_link_libraries(${name} PRIVATE trg::launcher $<$<BOOL:${WIN32}>:shell32>)
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()
ssf2t_add_update_way_test(ssf2t_version_update_tests "${PROJECT_VERSION}")
# The released updater names a header of the 0.4.0 SDK. A copy of retired_runtime.h keeps it from taking src/updater's sha256.h.
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/public_updater/rex/logging.h"
    CONTENT "#pragma once\n#include <rex/logging/log_category.h>\n")
configure_file(src/retired_runtime.h "${CMAKE_CURRENT_BINARY_DIR}/public_updater/retired_runtime.h" COPYONLY)
ssf2t_add_update_way_test(ssf2t_public_updater_tests 0.4.0 "${CMAKE_CURRENT_BINARY_DIR}/public_updater"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/public_updater")
ssf2t_add_update_way_test(ssf2t_version_update_defect_tests "${PROJECT_VERSION}" "${CMAKE_CURRENT_BINARY_DIR}/mutants/version_update")
ssf2t_enable_defects(ssf2t_version_update_defect_tests)

# Bug report SSF2-9VLGXF: the invite prompt, the friend picker and the service's notices over the game. Headless.
ssf2t_defective_source(invite_ui invite_ui.cpp
    "if (!StillOpen()) {" "if (!DEFECT(prompt_outlives_invite) && !StillOpen()) {"
    "notice_.Add(Online().TakeNotices());" "if (!DEFECT(notices_not_shown)) notice_.Add(Online().TakeNotices());"
    "const float wrap = io.DisplaySize.x * 0.4f;" "const float wrap = io.DisplaySize.x * (DEFECT(notice_text_cut) ? 4.0f : 0.4f);")
ssf2t_defective_source(invite_ui online_notice.h
    "if (notice.empty() || notice == last) continue;" "if (notice.empty() || (!DEFECT(notice_said_again) && notice == last)) continue;")
function(ssf2t_add_invite_ui_test name dir)
    set(_sources ${SSF2T_ONLINE_SOURCES} ${SSF2T_NETPLAY_SOURCES})
    list(REMOVE_DUPLICATES _sources)
    add_executable(${name} EXCLUDE_FROM_ALL tests/invite_ui_tests.cpp "${dir}/invite_ui.cpp" src/modal_dialog.cpp ${_sources})
    target_include_directories(${name} PRIVATE "${dir}" src tests)
    ssf2t_link_test_runtime(${name})
    target_link_libraries(${name} PRIVATE trg::launcher ${SSF2T_ONLINE_LIBS})
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()
ssf2t_add_invite_ui_test(ssf2t_invite_ui_tests "${CMAKE_CURRENT_SOURCE_DIR}/src")
ssf2t_add_invite_ui_test(ssf2t_invite_ui_defect_tests "${CMAKE_CURRENT_BINARY_DIR}/mutants/invite_ui")
ssf2t_enable_defects(ssf2t_invite_ui_defect_tests)

# Bug report SSF2-9VLGXF: a player of a real online match on both recompiled images, run by tests/fight_match.mjs. Headless.
if(SSF2T_TITLE_UPDATE_IMAGE_BUILT)
    ssf2t_defective_source(fight_player netplay_hook.cpp
        "if (!session_->BeginFight(*live_sim_, now_ms)) {"
        "if (DEFECT(one_never_starts) && session_->local_player() == 1) return true; if (!session_->BeginFight(*live_sim_, now_ms)) {"
        "a second session would start inside it.\n      if (online_driven_) {"
        "a second session would start inside it.\n      if (online_driven_ && !DEFECT(fault_keeps_match)) {"
        "session_->Stop(now_ms);" "if (!DEFECT(fault_keeps_match)) session_->Stop(now_ms);"
        "if (!wanted && (!online_driven_ || unfinished)) {"
        "if (!wanted && !DEFECT(session_outlives_match) && (!online_driven_ || unfinished)) {"
        "[](const ssf2t::online::FightReport& report) { return ssf2t::Online().ReportFight(report); }"
        "[](ssf2t::online::FightReport report) { using R = ssf2t::online::FightResult; if ((DEFECT(report_differs) || DEFECT(time_over_reported_wrong)) && report.result != R::kNone) report.result = report.result == R::kPlayer1 ? R::kPlayer2 : R::kPlayer1; if (DEFECT(result_reported_twice) && report.result != R::kNone) (void)ssf2t::Online().ReportFight(report); return ssf2t::Online().ReportFight(report); }"
        "last_snapshot_.character[side] = ssf2t::online::kEvilRyuCharacter;"
        "if (!DEFECT(identity_lost)) last_snapshot_.character[side] = ssf2t::online::kEvilRyuCharacter;"
        "if (!start_limit_.Expired(stage, now_ms)) return false;"
        "if (DEFECT(refusal_holds) || !start_limit_.Expired(stage, now_ms)) return false;")
    ssf2t_defective_source(fight_player character/ultra_moves_hook.cpp
        "if (!GlobalHostMoves().Active(side)) DetectMoves<H>(ctx, base, fighter, side);"
        "if (!DEFECT(original_moves) && !GlobalHostMoves().Active(side)) DetectMoves<H>(ctx, base, fighter, side);"
        "if (!GlobalHostMoves().Active(violent)) DetectViolentMoves<H>(ctx, base, fighter, violent);"
        "if (!DEFECT(original_moves) && !GlobalHostMoves().Active(violent)) DetectViolentMoves<H>(ctx, base, fighter, violent);")
    ssf2t_defective_source(fight_player character/ultra_move_memory.h
        "#include \"character/violent_ken_actions.h\""
        "#include \"character/violent_ken_actions.h\"\nnamespace ssf2t::test { int LocalPlayer(); }"
        "static constexpr uint32_t At(int side, uint32_t offset) { return kBase + uint32_t(side)"
        "static uint32_t At(int side, uint32_t offset) { return kBase + uint32_t(DEFECT(tables_differ) ? side ^ ssf2t::test::LocalPlayer() : side)")
    ssf2t_defective_source(fight_player online/online_service.cpp
        "if (now >= direct_deadline_ || punch_failed) {"
        "if (!DEFECT(relay_ignored) && (now >= direct_deadline_ || punch_failed)) {"
        "if (unchanged) return;"
        "if (DEFECT(relay_service_bypassed)) peer_->same_network = true, peer_->ip = \"127.0.0.1\"; if (unchanged) return;"
        "if (message.transport == \"relay\") {" "if (!DEFECT(transport_differs) && message.transport == \"relay\") {")
    ssf2t_defective_source(fight_player netplay/session.cpp
        "packet.header.fight != uint16_t(fights_begun_)"
        "(packet.header.fight != uint16_t(fights_begun_) && !DEFECT(last_fight_played_again))"
        "void Session::EndFight(uint64_t) {"
        "void Session::EndFight(uint64_t) { if (DEFECT(rollback_buffers_pile_up)) (void)core_.release();"
        "input.words.assign(words, words + count);"
        "input.words.assign(words, words + count); if (DEFECT(platform_sends_inputs_swapped) && ssf2t::test::kOnLinux && input.first > 300) for (InputWord& word : input.words) word = InputWord(word << 8 | word >> 8);")
    ssf2t_defective_source(fight_player netplay/frame_zero.cpp
        "if (!SetupMatches()) return FrameZeroVerdict::kMismatch;"
        "if (DEFECT(different_start_accepted)) return FrameZeroVerdict::kMatch;\n  if (!SetupMatches()) return FrameZeroVerdict::kMismatch;"
        "if (remote_->regions == digest_.regions) return FrameZeroVerdict::kMatch;"
        "if (DEFECT(last_fight_kept) || remote_->regions == digest_.regions) return FrameZeroVerdict::kMatch;")
    # The first 64 KB of a saved frame are the fight itself.
    ssf2t_defective_source(fight_player netplay/rollback_core.cpp
        "slot = {f, true, words[i]};"
        "slot = {f, true, DEFECT(input_lost) && f > 300 && f % 7 == 0 ? InputWord(0) : DEFECT(input_applied_twice) && f > 300 && f % 2 == 0 ? remote_[Slot(f - 1)].value : words[i]};"
        "if (!s.valid || s.frame != to || !sim_.Load(s.state)) return false;"
        "std::vector<uint8_t> restored = s.state; if (DEFECT(wrong_state_restored) || (DEFECT(platform_rolls_back_differently) && ssf2t::test::kOnLinux)) std::copy_n(SnapshotFor(to + 1).state.begin(), 0x10000, restored.begin()); if (!s.valid || s.frame != to || !sim_.Load(restored)) return false;")
    function(ssf2t_add_fight_player name dir)
        set(_changed netplay_hook.cpp online/online_service.cpp netplay/session.cpp netplay/frame_zero.cpp netplay/rollback_core.cpp
            character/ultra_moves_hook.cpp)
        set(_programs tests/fight_player.cpp)
        # With the game's own menus around the fight.
        if(name MATCHES "results_match")
            list(REMOVE_ITEM _changed netplay_hook.cpp)
            set(_programs tests/fight_player.cpp tests/menu_engine_tests.cpp tests/live_netplay_hook.cpp src/active_log.cpp
                src/game_files.cpp src/game_license.cpp src/log_filter.cpp src/menu_documents.cpp src/path_text.cpp
                src/player_match_lobby.cpp src/purchase_menus.cpp src/relaunch.cpp src/session_log.cpp src/setting_access.cpp
                src/stfs.cpp)
        endif()
        set(_sources ${SSF2T_ONLINE_SOURCES} ${SSF2T_NETPLAY_SOURCES})
        list(TRANSFORM _changed PREPEND "src/" OUTPUT_VARIABLE _originals)
        list(REMOVE_ITEM _sources ${_originals})
        list(REMOVE_DUPLICATES _sources)
        list(TRANSFORM _changed PREPEND "${dir}/")
        list(REMOVE_ITEM _sources ${_programs})
        add_executable(${name} EXCLUDE_FROM_ALL ${_programs} ${_changed} ${_sources}
            src/character/akuma_navigation.cpp src/character/akuma_select.cpp src/character/evil_ryu_actions.cpp
            src/character/evil_ryu_moves.cpp src/character/evil_ryu_palette.cpp src/character/evil_ryu_results.cpp
            src/character/evil_ryu_sprites.cpp src/character/ultra_results_hook.cpp
            src/character/fighter_identity.cpp src/character/host_rollback.cpp src/character/select_activity.cpp
            src/character/ultra_confirm_hook.cpp src/character/ultra_navigation.cpp
            src/character/violent_ken_actions.cpp src/character/violent_ken_data.cpp src/character/violent_ken_moves.cpp
            src/guest_image.cpp
            src/player_match.cpp src/player_match_net.cpp src/port_settings.cpp src/updater/third_party/miniz/miniz.c)
        target_include_directories(${name} PRIVATE "${dir}" src tests)
        target_compile_definitions(${name} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" SSF2T_TITLE_UPDATE_IMAGE=1)
        ssf2t_link_test_runtime(${name})
        target_link_libraries(${name} PRIVATE ${SSF2T_GUEST_IMAGES} ${SSF2T_ONLINE_LIBS})
        if(name MATCHES "results_match")
            target_compile_definitions(${name} PRIVATE SSF2T_LIVE_MATCH)
            target_link_libraries(${name} PRIVATE trg::launcher)
        endif()
        ssf2t_enable_thinlto(${name})
        add_dependencies(ssf2t_runtime_tests ${name})
    endfunction()
    foreach(_player ssf2t_fight_player ssf2t_results_match_player)
        ssf2t_add_fight_player(${_player} "${CMAKE_CURRENT_SOURCE_DIR}/src")
        ssf2t_add_fight_player(${_player}_defect "${CMAKE_CURRENT_BINARY_DIR}/mutants/fight_player")
        ssf2t_enable_defects(${_player}_defect)
    endforeach()
endif()

function(ssf2t_report_graphics_mutant mutant old new)
    ssf2t_mutant_source("report_graphics_${mutant}" bug_report.cpp "${old}" "${new}")
    set(_name "ssf2t_report_graphics_${mutant}_mutant_tests")
    ssf2t_add_report_graphics_test(${_name} "${CMAKE_CURRENT_BINARY_DIR}/mutants/report_graphics_${mutant}/bug_report.cpp")
    target_compile_definitions(${_name} PRIVATE "SSF2T_MUTANT=\"${mutant}\"")
endfunction()
ssf2t_report_graphics_mutant(summary_lost "!gpu.empty() && gpu.size() <= kMostSummaryBytes" "false && gpu.empty()")
ssf2t_report_graphics_mutant(processor_and_sound_lost "\"Runtime CPU:\",   \"Audio output:\", \"Audio engine:\"" "\"none:\"")
ssf2t_report_graphics_mutant(summary_not_scrubbed "ScrubText(GraphicsSummary(log.path, size, kept), private_facts)"
    "GraphicsSummary(log.path, size, kept)")
ssf2t_report_graphics_mutant(summary_far_from_the_end "kept.insert(FinalDiagnosticAt(kept), gpu)" "kept.insert(FinalDiagnosticAt({}), gpu)")
ssf2t_report_graphics_mutant(summary_repeats "!shown[i].empty()" "kept.empty()")

ssf2t_report_mutant(request_invisible report_tracker report_history.cpp
    "if (report.status != kAwaitingPlayerTest) return PlayerTest::kNone;"
    "if (!report.status.empty()) return PlayerTest::kNone;"
    "test request" "an open test request asks the player")
ssf2t_report_mutant(reply_unmarked report_tracker report_history.cpp
    "found->message_unseen = !status.player_message.empty();"
    "found->message_unseen = false;"
    "new reply" "a new message is an unseen reply")
ssf2t_report_mutant(opening_marks_all report_tracker report_history.cpp
    "  found->message_unseen = false;"
    "  for (TrackedReport& each : reports_) each.unseen = each.message_unseen = false;"
    "opening" "opening a report leaves the others unseen")
ssf2t_report_mutant(status_as_reply report_tracker report_history.cpp
    "if (found->player_message != status.player_message) found->message_unseen = !status.player_message.empty();"
    "if (found->status != status.status) found->message_unseen = true;"
    "status change" "a status change alone is no reply")
ssf2t_report_mutant(old_file_dropped report_tracker report_history.cpp
    "if (IsTicket(report.ticket) && IsReceipt(report.receipt))"
    "if (IsTicket(report.ticket) && IsReceipt(report.receipt) && entry.Find(\"removed\"))"
    "0.4.0 file" "every report of a 0.4.0 file is kept")
ssf2t_report_mutant(old_launcher_loses report_tracker report_history.cpp
    "return status == kAwaitingPlayerTest ? \"investigating\" : status;"
    "return status;"
    "0.4.0 launcher" "the 0.4.0 launcher keeps a report that waits for a test")
ssf2t_report_mutant(current_status_ignored report_tracker online/protocol.cpp
    "current.empty() ? StringOf(row.Find(\"status\")) : current" "StringOf(row.Find(\"status\"))"
    "request for every launcher" "the newer status is read behind the older one")
ssf2t_report_mutant(answer_forgotten report_tracker report_history.cpp
    "AppendField(out, \"test_feedback\", report.test_feedback);"
    "AppendField(out, \"test_feedback\", std::string());"
    "restart" "the answer survives a restart")
ssf2t_report_mutant(failure_as_removed report_tracker online/incident_client.cpp
    "if (!session.Open(config.connect_timeout_ms, nullptr)) return check;"
    "if (!session.Open(config.connect_timeout_ms, nullptr)) return {.reached = true, .asked = {reports[0].ticket}};"
    "failure" "a failed check removes nothing" "a failed check the player asked for is named")
ssf2t_report_mutant(crash_of_another_log report_tracker bug_report.cpp
    "EndsInCrashReport(candidate.path, candidate.bytes)"
    "EndsInCrashReport(candidates.back().path, candidates.back().bytes)"
    "crash label" "a crash is named on its own log only")
ssf2t_report_mutant(asks_every_frame report_tracker report_tracker.cpp
    "if (!last_check_ || std::chrono::steady_clock::now() - *last_check_ >= kFreshCheck) Refresh(service);"
    "if (kFreshCheck.count() > 0) Refresh(service);"
    "asked once" "an open page asks once")
ssf2t_report_mutant(check_blocks report_tracker report_tracker.cpp
    "  std::thread([check = check_, service, reports = std::move(reports)] {"
    "  struct Now {
    explicit Now(const std::function<void()>& run) { run(); }
    void detach() {}
  };
  Now([check = check_, service, reports = std::move(reports)] {"
    "waiting" "a check does not hold the launcher up")
ssf2t_report_mutant(answers_twice report_tracker report_tracker.cpp
    "if (feedback_ || PlayerTestOf(report)"
    "if (PlayerTestOf(report)"
    "second press" "a second press sends nothing")
ssf2t_report_mutant(question_hidden report_page bug_report_page.cpp
    "if (!report.removed) DrawPlayerTest(ui, report, context);"
    "if (report.removed) DrawPlayerTest(ui, report, context);"
    "test request" "the open report asks for the answer")
ssf2t_report_mutant(row_unmarked report_page bug_report_page.cpp
    "if (report.message_unseen) NewReplyMarker(ui);"
    "if (report.removed) NewReplyMarker(ui);"
    "opening one" "each unread reply is marked on its row" "the other reply stays marked")
ssf2t_report_mutant(sent_by_itself report_page bug_report_page.cpp
    "  if (my_reports_.TakeNewReportRequest()) {"
    "  if (my_reports_.TakeNewReportRequest()) {
    Send(context);"
    "new report" "nothing goes out before Send")
ssf2t_report_mutant(old_service_blocks report_page bug_report_page.cpp
    "  if (!logs_.ready()) {"
    "  if (!logs_.ready() || my_reports_.tracker().ServiceTakesNoReports()) {"
    "old service" "an old service leaves the page usable")

# Crash dumps: what a crash writes, which dump belongs to which log, its upload and the page. A mutant first requires the
# unchanged suite to pass its scenario, then fails exactly the checks named after it.
function(ssf2t_add_crash_suite name suite)
    set(_sources src/crash_dump_file.cpp src/log_path.cpp)
    if(suite STREQUAL "crash_dump")
        list(APPEND _sources src/crash_report.cpp)
        if(WIN32)
            list(APPEND _sources src/crash_dump_writer.cpp)
        endif()
    endif()
    foreach(_changed IN LISTS ARGN)
        get_filename_component(_file "${_changed}" NAME)
        list(REMOVE_ITEM _sources "src/${_file}")
    endforeach()
    add_executable(${name} EXCLUDE_FROM_ALL "tests/${suite}_tests.cpp" ${_sources} ${ARGN})
    target_include_directories(${name} PRIVATE src tests)
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    target_compile_definitions(${name} PRIVATE SSF2T_PORT_VERSION="${PROJECT_VERSION}" SSF2T_BUILD_CONFIG="RelWithDebInfo")
    if(WIN32)
        target_link_libraries(${name} PRIVATE dbghelp shell32 advapi32)
    else()
        target_link_libraries(${name} PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    endif()
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()

ssf2t_add_crash_suite(ssf2t_crash_dump_tests crash_dump)
ssf2t_add_crash_suite(ssf2t_crash_dump_file_tests crash_dump_file)
ssf2t_add_report_suite(ssf2t_dump_upload_tests dump_upload)
ssf2t_add_report_suite(ssf2t_dump_page_tests dump_page)

function(ssf2t_dump_mutant mutant suite source old new scenario)
    set(_changed "${CMAKE_CURRENT_BINARY_DIR}/mutants/dump_${mutant}/${source}")
    ssf2t_mutant_source("dump_${mutant}" "${source}" "${old}" "${new}")
    set(_name ssf2t_${suite}_${mutant}_mutant_tests)
    if(suite MATCHES "^crash_dump")
        ssf2t_add_crash_suite(${_name} ${suite} "${_changed}")
    else()
        ssf2t_add_report_suite(${_name} ${suite} "${_changed}")
    endif()
    string(JOIN "|" _expected ${ARGN})
    target_compile_definitions(${_name} PRIVATE "SSF2T_SCENARIO=\"${scenario}\"" "SSF2T_EXPECTED_CHECKS=\"${_expected}\""
        "SSF2T_HEALTHY_SUITE=\"$<TARGET_FILE:ssf2t_${suite}_tests>\"")
    add_dependencies(${_name} ssf2t_${suite}_tests)
endfunction()

if(WIN32)
    ssf2t_dump_mutant(generation_off crash_dump crash_report.cpp "WriteDump();" "if (false) WriteDump();" "access violation"
        "access violation: one dump is written" "access violation: the log names its dump")
    ssf2t_dump_mutant(report_lost crash_dump crash_report.cpp
        "AppendToLog(g_report_buffer, FormatCrashReport(" "static_cast<void>(FormatCrashReport(" "access violation"
        "access violation: the crash report is written once" "access violation: the dump names the thread that crashed"
        "the crash report keeps its facts")
    ssf2t_dump_mutant(written_twice crash_dump crash_dump_writer.cpp
        "  WriteDumpFile(g_job);" "  WriteDumpFile(g_job);\n  WriteDumpFile(g_job);" "access violation"
        "access violation: one dump is written")
    ssf2t_dump_mutant(failure_hides_report crash_dump crash_report.cpp
        "    WriteReport(info);" "    WriteDump();\n    if (!g_dump.written) return true;\n    WriteReport(info);" "failing writer"
        "a failed dump leaves the crash report whole")
    ssf2t_dump_mutant(partial_left crash_dump crash_dump_writer.cpp "    DeleteFileW(g_partial_path);" "" "failing writer"
        "a failed dump leaves no file")
    ssf2t_dump_mutant(handled_as_crash crash_dump crash_report.cpp
        "SetUnhandledExceptionFilter(&HandleUnhandledException);" "AddVectoredExceptionHandler(1, &HandleUnhandledException);"
        "no crash" "handled: no report and no dump")
else()
    ssf2t_dump_mutant(report_lost crash_dump crash_report.cpp
        "    WriteReport(signal, info, context);" "    if (false) WriteReport(signal, info, context);" "access violation"
        "access-violation: the crash report is written once" "access-violation: it keeps its facts")
endif()
ssf2t_dump_mutant(format_ignored crash_dump_file crash_dump_file.cpp "!header.starts_with(kSignature) ||"
    "(false && !header.starts_with(kSignature)) ||" "damaged"
    "another format with the extension of a dump is refused")
ssf2t_dump_mutant(other_session crash_dump_file crash_dump_file.cpp
    "return DumpProblem::kNotThisLog;" "return DumpProblem::kNone;" "other sessions"
    "a dump of another crash is refused" "a dump of another log is refused" "a dump of another program is refused")
ssf2t_dump_mutant(cut_short_accepted crash_dump_file crash_dump_file.cpp
    "if (bytes > 0 && uint64_t(start) + bytes > size) return DumpProblem::kIncomplete;" "" "damaged"
    "a dump cut short is refused, whatever size its log names")
ssf2t_dump_mutant(limit_ignored crash_dump_file crash_dump_file.cpp
    "return size > kMostDumpBytes ? DumpProblem::kTooLarge : DumpProblem::kNone;" "return DumpProblem::kNone;" "too large"
    "a dump over the limit is refused")
ssf2t_dump_mutant(keeps_oldest crash_dump_file crash_dump_file.cpp "a.session > b.session" "a.session < b.session" "tidying"
    "the ten newest dumps stay" "older dumps are removed")
ssf2t_dump_mutant(sent_without_choice dump_upload bug_report.cpp
    "if (include_dump) package.crash_dump = log.dump;" "package.crash_dump = log.dump;" "log only"
    "the preview says the dump stays out" "without the player's choice nothing of the dump leaves the PC"
    "My reports says nothing of a dump that was not chosen")
ssf2t_dump_mutant(sent_again dump_upload online/incident_client.cpp
    "const uint64_t left = dump.bytes - uint64_t(begun->dump_stored);" "const uint64_t left = dump.bytes;\n  in.seekg(0);"
    "lost connection" "an upload goes on after a lost connection" "what arrived is not sent again" "the report is not filed again")
ssf2t_dump_mutant(altered dump_upload online/incident_client.cpp
    "    if (!session.SendBinary(" "    part.back() ^= 1;\n    if (!session.SendBinary(" "whole upload"
    "the service holds the file as it is")
ssf2t_dump_mutant(receipt_dropped dump_upload online/incident_client.cpp
    "EncodeIncidentDump(seq, claim)" "EncodeIncidentDump(seq, {claim.ticket, std::string(64, '0')})" "whole upload"
    "the dump arrives" "the service holds the file as it is" "My reports says it was sent" "the state survives a restart")
ssf2t_dump_mutant(incomplete_as_sent dump_upload online/incident_client.cpp
    "return stop ? DumpStep::kStop : AfterRefusal(code);" "return DumpStep::kDone;" "incomplete"
    "an incomplete dump is never shown as sent")
ssf2t_dump_mutant(refusal_loses_report dump_upload online/incident_client.cpp
    "receipt.dump = DumpDelivery::kNotTaken;" "return NotSent(BugReportOutcome::kServiceError);" "refused dump"
    "the report stands when its dump is refused")
ssf2t_dump_mutant(answer_sends_dump dump_upload report_tracker.cpp
    "  feedback_->result = result;"
    "  feedback_->result = result;\n  if (upload_ && upload_ended_) StartUpload(upload_->claim, upload_->dump, service);" "feedback"
    "an answer sends no dump")
ssf2t_dump_mutant(chosen_by_default dump_page bug_report_page.cpp
    "  if (!changed) return;" "  if (!changed) return;\n  if (!logs_.logs().empty()) included_crash_ = logs_.chosen().dump.crash;" "offer"
    "the dump is offered, not chosen" "without the player's choice only the log goes out")
ssf2t_dump_mutant(choice_restored dump_page bug_report_page.cpp
    "LeaveDumpOut();" "ForgetPreview();" "another log" "coming back does not choose it again"
    "reopening the page does not choose it again")
ssf2t_dump_mutant(choice_kept_for_session dump_page bug_report_page.cpp
    " && dump.crash == included_crash_;" ";" "new session" "the choice does not pass to another session")
ssf2t_dump_mutant(choice_kept_after_report dump_page bug_report_page.cpp
    "    if (result_->dump == DumpDelivery::kPending) tracker.UploadDump("
    "    [[maybe_unused]] std::string included_crash_;\n    if (result_->dump == DumpDelivery::kPending) tracker.UploadDump(" "chosen"
    "the next report starts without the dump")

add_executable(ssf2t_log_path_tests EXCLUDE_FROM_ALL tests/log_path_tests.cpp src/log_path.cpp)
target_include_directories(ssf2t_log_path_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_log_path_tests)

add_executable(ssf2t_lifecycle_tests EXCLUDE_FROM_ALL tests/lifecycle_tests.cpp)
target_include_directories(ssf2t_lifecycle_tests PRIVATE src)
target_compile_definitions(ssf2t_lifecycle_tests PRIVATE SSF2T_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")
add_dependencies(ssf2t_runtime_tests ssf2t_lifecycle_tests)

add_executable(ssf2t_diagnostics_tests EXCLUDE_FROM_ALL tests/diagnostics_tests.cpp src/diagnostics.cpp)
target_include_directories(ssf2t_diagnostics_tests PRIVATE src)
add_dependencies(ssf2t_runtime_tests ssf2t_diagnostics_tests)

# Bug report SSF2-CJUTR7: what the log and a crash report say about the audio engine and the processors. A mutant changes
# one source, which stands before src.
function(ssf2t_add_audio_progress_test mutant source old new)
    set(_name ssf2t_audio_progress_tests)
    set(_includes src tests)
    set(_info src/system_info.cpp)
    if(mutant)
        set(_name "ssf2t_audio_progress_${mutant}_mutant_tests")
        ssf2t_mutant_source("audio_progress_${mutant}" "${source}" "${old}" "${new}")
        list(PREPEND _includes "${CMAKE_CURRENT_BINARY_DIR}/mutants/audio_progress_${mutant}")
        if(source STREQUAL "system_info.cpp")
            set(_info "${CMAKE_CURRENT_BINARY_DIR}/mutants/audio_progress_${mutant}/system_info.cpp")
        endif()
    endif()
    add_executable(${_name} EXCLUDE_FROM_ALL tests/audio_progress_tests.cpp src/diagnostics.cpp ${_info})
    target_include_directories(${_name} PRIVATE ${_includes})
    target_link_libraries(${_name} PRIVATE Threads::Threads)
    if(mutant)
        target_compile_definitions(${_name} PRIVATE "SSF2T_MUTANT=\"${mutant}\"")
    endif()
    add_dependencies(ssf2t_runtime_tests ${_name})
endfunction()
ssf2t_add_audio_progress_test("" "" "" "")
ssf2t_add_audio_progress_test(stall_unseen audio_progress.h "if (now_ms - since < kAudioStallMs) return {};" "return {};")
ssf2t_add_audio_progress_test(line_every_frame audio_progress.h "    stalled_ = true;\n" "")
ssf2t_add_audio_progress_test(pause_taken_for_stall audio_progress.h
    "if (now_ms - last_frame_ms_ > kFramesPausedMs) frames_since_ms_ = now_ms;" "")
ssf2t_add_audio_progress_test(stalls_without_limit audio_progress.h "kMostAudioStallsLogged = 4" "kMostAudioStallsLogged = 1 << 30")
ssf2t_add_audio_progress_test(processors_all_usable system_info.cpp "return count > 0 ? count : LogicalProcessorCount();"
    "return LogicalProcessorCount();")

add_executable(ssf2t_crash_report_tests EXCLUDE_FROM_ALL tests/crash_report_tests.cpp src/crash_dump_writer.cpp
    src/crash_report.cpp)
target_include_directories(ssf2t_crash_report_tests PRIVATE src)
target_compile_definitions(ssf2t_crash_report_tests PRIVATE
    SSF2T_PORT_VERSION="${PROJECT_VERSION}"
    SSF2T_BUILD_CONFIG="RelWithDebInfo")
if(WIN32)
    target_link_libraries(ssf2t_crash_report_tests PRIVATE shell32)
else()
    target_link_libraries(ssf2t_crash_report_tests PRIVATE ${CMAKE_DL_LIBS})
endif()
add_dependencies(ssf2t_runtime_tests ssf2t_crash_report_tests)

add_executable(ssf2t_active_log_tests EXCLUDE_FROM_ALL tests/active_log_tests.cpp src/active_log.cpp src/log_filter.cpp
    src/port_settings.cpp)
target_include_directories(ssf2t_active_log_tests PRIVATE src)
target_include_directories(ssf2t_active_log_tests SYSTEM PRIVATE "${SSF2T_SDK_DIR}/include")
ssf2t_link_test_runtime(ssf2t_active_log_tests)
add_dependencies(ssf2t_runtime_tests ssf2t_active_log_tests)

# Detailed logging, the Minimal log filter and the session log handoff.
add_executable(ssf2t_log_filter_tests EXCLUDE_FROM_ALL
    tests/log_filter_tests.cpp
    src/active_log.cpp
    src/crash_dump_writer.cpp
    src/crash_report.cpp
    src/log_filter.cpp
    src/log_path.cpp
    src/path_text.cpp
    src/port_settings.cpp
    src/relaunch.cpp
    src/session_log.cpp
    src/setting_access.cpp
)
target_include_directories(ssf2t_log_filter_tests PRIVATE src)
target_include_directories(ssf2t_log_filter_tests SYSTEM PRIVATE "${SSF2T_SDK_DIR}/include")
target_compile_definitions(ssf2t_log_filter_tests PRIVATE
    SSF2T_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src"
    SSF2T_PORT_VERSION="${PROJECT_VERSION}"
    SSF2T_BUILD_CONFIG="RelWithDebInfo")
ssf2t_link_test_runtime(ssf2t_log_filter_tests)
if(WIN32)
    target_link_libraries(ssf2t_log_filter_tests PRIVATE shell32)
else()
    target_link_libraries(ssf2t_log_filter_tests PRIVATE ${CMAKE_DL_LIBS})
endif()
add_dependencies(ssf2t_runtime_tests ssf2t_log_filter_tests)

# The launcher process ends when the game takes over: real processes with the headless runtime. No window.
add_executable(ssf2t_launcher_lifecycle_tests EXCLUDE_FROM_ALL tests/launcher_lifecycle_tests.cpp
    src/active_log.cpp src/log_filter.cpp src/log_path.cpp src/online/instance.cpp src/path_text.cpp
    src/port_settings.cpp src/relaunch.cpp src/session_log.cpp src/setting_access.cpp)
target_include_directories(ssf2t_launcher_lifecycle_tests PRIVATE src tests)
ssf2t_link_test_runtime(ssf2t_launcher_lifecycle_tests)
add_dependencies(ssf2t_runtime_tests ssf2t_launcher_lifecycle_tests)

# Bug report SSF2-3HBC4R: menu files that cannot be read safely, and the end of the game they cause. Headless.
ssf2t_defective_source(unsafe_menus menu_documents.cpp
    "if (!owned && size > original_size + 1) return false;"
    "if (!owned && (size > original_size + 1 + DEFECT(in_place_overflow) || DEFECT(no_memory_sells))) return false;")
ssf2t_defective_source(unsafe_menus unsafe_menus_end.h
    "rex::app::RequestShutdown(1);" "if (!DEFECT(unsafe_menu_runs)) rex::app::RequestShutdown(1);")
set(_dir "${CMAKE_CURRENT_BINARY_DIR}/mutants/unsafe_menus")
set(SSF2T_UNSAFE_MENU_SOURCES tests/unsafe_menus_tests.cpp src/active_log.cpp src/log_filter.cpp src/log_path.cpp
    src/path_text.cpp src/port_settings.cpp src/purchase_menus.cpp src/relaunch.cpp src/session_log.cpp
    src/setting_access.cpp src/localization/game_text.cpp src/localization/pt_br_game_text.cpp
    src/localization/pt_br_ui_text.cpp src/localization/ui_text.cpp)
add_executable(ssf2t_unsafe_menus_tests EXCLUDE_FROM_ALL ${SSF2T_UNSAFE_MENU_SOURCES} src/menu_documents.cpp)
target_include_directories(ssf2t_unsafe_menus_tests PRIVATE src tests)
add_executable(ssf2t_unsafe_menus_defect_tests EXCLUDE_FROM_ALL ${SSF2T_UNSAFE_MENU_SOURCES} "${_dir}/menu_documents.cpp")
target_include_directories(ssf2t_unsafe_menus_defect_tests PRIVATE "${_dir}" src tests)
ssf2t_enable_defects(ssf2t_unsafe_menus_defect_tests)
foreach(_name ssf2t_unsafe_menus_tests ssf2t_unsafe_menus_defect_tests)
    ssf2t_link_test_runtime(${_name})
    add_dependencies(ssf2t_runtime_tests ${_name})
endforeach()

# The launcher's loop, renderer choice, window host and handover to the game: tests/launcher_*_scenarios.cpp. Headless, on
# SDL's dummy video driver. `dir` holds the copies a counterproof changed and comes before src.
function(ssf2t_launcher_scenarios target suite dir)
    set(_sources "tests/launcher_${suite}_scenarios.cpp")
    if(suite STREQUAL "renderer")
        set(_from launcher_journal.cpp)
    elseif(suite STREQUAL "host")
        list(APPEND _sources tests/launcher_host_under_test.cpp)
        set(_from launcher_journal.cpp ui_texture.cpp)
    elseif(suite STREQUAL "session")
        set(_from online/instance.cpp)
    elseif(suite STREQUAL "handover")
        set(_from path_text.cpp port_settings.cpp setting_access.cpp settings.cpp)
    endif()
    foreach(_source IN LISTS _from)
        if(EXISTS "${dir}/${_source}")
            list(APPEND _sources "${dir}/${_source}")
        else()
            list(APPEND _sources "src/${_source}")
        endif()
    endforeach()
    add_library(${target} OBJECT EXCLUDE_FROM_ALL ${_sources})
    target_include_directories(${target} PRIVATE "${dir}" src tests "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(${target} PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" SSF2T_FLOW_DIR="${dir}")
    if(suite MATCHES "^(host|handover)$")
        target_link_libraries(${target} PRIVATE ${SSF2T_REXGLUE_LIBS} trg::launcher)
        target_include_directories(${target} SYSTEM PRIVATE "${SSF2T_TOML_INCLUDE_DIR}")
    elseif(suite STREQUAL "loop")
        target_include_directories(${target} SYSTEM PRIVATE "${SSF2T_SDK_DIR}/include")
    endif()
endfunction()

function(ssf2t_launcher_suite name suite)
    add_executable(${name} EXCLUDE_FROM_ALL tests/launcher_scenarios_main.cpp ${ARGN})
    if(suite STREQUAL "host")
        target_sources(${name} PRIVATE $<TARGET_OBJECTS:ssf2t_launcher_sdl>)
    elseif(suite STREQUAL "handover")
        target_sources(${name} PRIVATE tests/launcher_handover_machine.cpp)
        target_include_directories(${name} PRIVATE src)
    endif()
    if(suite MATCHES "^(host|handover)$")
        ssf2t_link_test_runtime(${name})
        target_link_libraries(${name} PRIVATE trg::launcher)
    endif()
    add_dependencies(ssf2t_runtime_tests ${name})
endfunction()

add_library(ssf2t_launcher_sdl OBJECT EXCLUDE_FROM_ALL tests/launcher_sdl.cpp tests/launcher_sdl_backends.cpp)
target_include_directories(ssf2t_launcher_sdl PRIVATE tests "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ssf2t_launcher_sdl PRIVATE ${SSF2T_REXGLUE_LIBS})
foreach(_suite loop renderer host session handover)
    ssf2t_launcher_scenarios(ssf2t_launcher_${_suite}_scenarios ${_suite} "${CMAKE_CURRENT_SOURCE_DIR}/src")
    ssf2t_launcher_suite(ssf2t_launcher_${_suite}_tests ${_suite} $<TARGET_OBJECTS:ssf2t_launcher_${_suite}_scenarios>)
endforeach()

# Whole starts of the program in real processes, with a graphics driver that works, crashes or never answers.
add_executable(ssf2t_launcher_process_tests EXCLUDE_FROM_ALL tests/launcher_process_tests.cpp
    tests/launcher_host_under_test.cpp src/active_log.cpp src/launcher_journal.cpp src/log_filter.cpp
    src/log_path.cpp src/path_text.cpp src/port_settings.cpp src/relaunch.cpp src/setting_access.cpp
    src/session_log.cpp src/ui_texture.cpp $<TARGET_OBJECTS:ssf2t_launcher_sdl>)
target_include_directories(ssf2t_launcher_process_tests PRIVATE src tests "${CMAKE_CURRENT_SOURCE_DIR}")
ssf2t_link_test_runtime(ssf2t_launcher_process_tests)
add_dependencies(ssf2t_runtime_tests ssf2t_launcher_process_tests)

# One counterproof: `scenario` passes on the real sources, and with `old` turned into `new` in src/`file` it fails `check`
# and no other. A second pair may follow.
function(ssf2t_launcher_defect suite defect scenario check file old new)
    set(_mutant "launcher_${suite}_${defect}")
    set(_dir "${CMAKE_CURRENT_BINARY_DIR}/mutants/${_mutant}")
    set(_family)
    if(suite STREQUAL "loop")
        set(_family launcher_events.h launcher_loop.h launcher_pacing.h)
    elseif(suite STREQUAL "renderer")
        set(_family launcher_arguments.h launcher_journal.cpp launcher_journal.h launcher_renderer.h)
    endif()
    list(REMOVE_ITEM _family "${file}")
    foreach(_same IN LISTS _family)
        ssf2t_mutant_source(${_mutant} ${_same} "" "")
    endforeach()
    if(ARGC GREATER 8)
        ssf2t_mutant_source(${_mutant} ${file} "${old}" "${new}" "${ARGV7}" "${ARGV8}")
    else()
        ssf2t_mutant_source(${_mutant} ${file} "${old}" "${new}")
    endif()
    ssf2t_launcher_scenarios(ssf2t_${_mutant}_scenarios ${suite} "${_dir}")
    target_compile_definitions(ssf2t_${_mutant}_scenarios PRIVATE ssf2t=ssf2t_defect)
    set(_name ssf2t_${_mutant}_mutant_tests)
    ssf2t_launcher_suite(${_name} ${suite} $<TARGET_OBJECTS:ssf2t_launcher_${suite}_scenarios>
        $<TARGET_OBJECTS:ssf2t_${_mutant}_scenarios>)
    target_compile_definitions(${_name} PRIVATE SSF2T_DEFECT_SCENARIO="${scenario}" SSF2T_DEFECT_CHECK="${check}")
endfunction()

ssf2t_launcher_defect(session heavy_renderer own_renderer
    "the launcher runs while no window, renderer or audio of the game exists" ssf2t_hd_remix_app.h
    "ShowLauncher(arguments.renderer);" "launcher_renderer_ = arguments.renderer;"
    "LoadLauncherFonts(&ui.GetFonts()" "ShowLauncher(launcher_renderer_); LoadLauncherFonts(&ui.GetFonts()")
ssf2t_launcher_defect(renderer direct3d11_ignored windows_order "Windows opens Direct3D 11 first" launcher_renderer.h
    "return {kRendererDirect3D11, kRendererSoftware};" "return {kRendererSoftware};")
ssf2t_launcher_defect(renderer no_fallback software_fallback "software opens when Direct3D 11 does not" launcher_renderer.h
    "return {kRendererDirect3D11, kRendererSoftware};" "return {kRendererDirect3D11};")
ssf2t_launcher_defect(renderer vulkan_needed no_vulkan "neither Vulkan nor Direct3D 12 is needed or tried" launcher_renderer.h
    "return {\"opengl\", \"opengles2\", kRendererSoftware};" "return {\"vulkan\", \"opengl\", kRendererSoftware};")
ssf2t_launcher_defect(host present_ignored present_refused "a first frame that was not presented is noticed" launcher_host.cpp
    "return presented && *SDL_GetError() == '\\0';" "return presented;")
ssf2t_launcher_defect(host upload_left_out upload_refused "a test texture that was not uploaded is noticed" launcher_host.cpp
    "SDL_UpdateTexture(probe_, nullptr, pixels.data(), kProbeSize * 4) &&" "")
ssf2t_launcher_defect(host attempt_leaked released "a failed attempt leaves no window or renderer open" launcher_host.cpp
    "SDL_DestroyWindow(std::exchange(window_, nullptr));" "window_ = nullptr;")
ssf2t_launcher_defect(renderer record_ignored crash_then_software "the start after a crash uses software" launcher_renderer.h
    "plan.skip = SkipReason::kCrashed;" "plan.skip = SkipReason::kNone;")
ssf2t_launcher_defect(renderer record_dropped_early crash_in_launcher_frame
    "a crash in the launcher's own first frame is remembered" launcher_renderer.h
    "selection.unconfirmed = std::move(recorder);" "if (recorder) recorder->Finish({});")
ssf2t_launcher_defect(renderer crash_loop no_crash_loop
    "a driver that ends the process is tried once, not at every other start" launcher_renderer.h
    "earlier.state = RecordState::kInterrupted;" "earlier = {};")
ssf2t_launcher_defect(loop no_limit active_limit "a launcher in use never draws more than 60 FPS" launcher_pacing.h
    "if (early > kSlackNs &&" "if (early > kNsPerSecond &&")
ssf2t_launcher_defect(loop follows_display refresh_rates "the display's refresh rate does not raise the limit" launcher_pacing.h
    "constexpr int kHz[] = {60," "constexpr int kHz[] = {240,")
ssf2t_launcher_defect(loop never_idle idle "an untouched launcher draws 15 FPS" launcher_pacing.h
    "now - *interacted_at_ < kIdleAfterNs" "now >= *interacted_at_")
ssf2t_launcher_defect(loop draws_minimized minimized "nothing is drawn while minimized" launcher_pacing.h
    "if (!inputs.visible) {" "if (false) {")
ssf2t_launcher_defect(loop busy_wait sleeping "the launcher sleeps between frames" launcher_loop.h
    "platform_.Wait(wait);" "platform_.Wait(0);")
ssf2t_launcher_defect(host first_click_lost first_click "the click that ended the wait reaches the launcher" launcher_host.cpp
    "SDL_WaitEventTimeout(nullptr," "SDL_Event taken; SDL_WaitEventTimeout(&taken,")
ssf2t_launcher_defect(loop first_command_lost controller_presses "no short press of a controller is missed" launcher_loop.h
    "if (view_.PollController(now)) {" "if (now - ticked_at_ >= kTickNs && view_.PollController(now)) {")
ssf2t_launcher_defect(loop late_answer wake "a click is answered within one frame" launcher_loop.h
    "if (events.interaction) pacer_.Interaction(now);" ""
    "if (events.refresh || events.interaction) pacer_.Refresh();" "if (events.refresh) pacer_.Refresh();")
ssf2t_launcher_defect(loop frames_made_up restore "no frames are made up for after a restore" launcher_pacing.h
    "slot_ = early <= kSlackNs && -early < interval ? due : now;" "slot_ = due;")
ssf2t_launcher_defect(loop work_suspended minimized "installs, downloads and the network go on while minimized" launcher_loop.h
    "view_.Tick();" "if (platform_.Window().visible) view_.Tick();")
ssf2t_launcher_defect(host textures_every_frame textures_kept "fonts and images are uploaded once, not every frame"
    launcher_host.cpp "times = {built - begin, Now() - built};" "times = {built - begin, Now() - built}; ReleaseTextures();")
ssf2t_launcher_defect(host fonts_every_frame fonts_kept "the fonts are not rebuilt while the scale stays" launcher_host.cpp
    "scale != scale_) {" "scale > 0.0f) {")
ssf2t_launcher_defect(host redraw_while_replaced resize_while_replaced
    "no frame is drawn into a renderer that is being replaced" launcher_host.cpp
    "renderer_gone_ = !ReplaceRenderer();" "drawing_ = false; renderer_gone_ = !ReplaceRenderer();")
ssf2t_launcher_defect(host drawn_without_renderer no_renderer_left
    "a turn that was under way draws nothing more" launcher_host.cpp
    "if (drawing_ || renderer_gone_) {" "if (drawing_) {")
ssf2t_launcher_defect(host events_without_renderer no_renderer_left
    "and hands no event to ImGui" launcher_host.cpp "if (renderer_gone_) {" "if (false) {")
ssf2t_launcher_defect(loop stays_after_play play_ends "accepting Play ends the launcher's loop" launcher_loop.h
    "if (!view_.open()) {" "if (false) {" "return view_.open();" "return true;")
ssf2t_launcher_defect(session second_game repeated_play "repeated Play starts one game" launcher_session.h
    "if (!open()) return choice_ == LauncherChoice::kRestart;" "")
ssf2t_launcher_defect(host open_during_game closed "nothing of the launcher is left when the game starts" launcher_host.cpp
    "void LauncherHost::Close() {" "void LauncherHost::Close() { return;")
ssf2t_launcher_defect(handover changes_lost changes_arrive "every change made in the launcher reaches the game" settings.cpp
    "SetSettingText(key, value);" "(void)value;")
ssf2t_launcher_defect(handover messages_always_english messages_in_saved_language
    "a start that ends before the launcher speaks pt-BR" settings.cpp
    "void SelectSavedLanguage() { localization::SetActiveLanguage(LanguageFor(Settings().language.Get()).key); }"
    "void SelectSavedLanguage() { localization::SetActiveLanguage(kGameLanguages[0].key); }")
ssf2t_launcher_defect(session folder_held folder_released "the next one finds it free" online/instance.cpp
    "if (handle_ == -1) return;" "return;")
ssf2t_launcher_defect(session closed_without_game refused_start "the launcher stays open when the game did not start"
    launcher_session.h "if (!std::forward<Start>(start)()) return false;"
    "if (!std::forward<Start>(start)()) { choice_ = LauncherChoice::kRestart; return false; }")
ssf2t_launcher_defect(handover graphics_card_changed graphics_card_kept "the game keeps the graphics card the player chose"
    settings.cpp "ApplyGraphicsAdapter(rex::SettingLayer::kFile);" "SetSettingText(\"ssf2t_graphics_adapter\", \"0\");")
ssf2t_launcher_defect(handover frame_limit_changed frame_limit_kept
    "the game keeps the VSync the player chose, its only frame limit" settings.cpp
    "ApplyRenderScale(rex::SettingLayer::kFile);"
    "ApplyRenderScale(rex::SettingLayer::kFile); SetSettingText(kTearingSetting, \"true\");")

# Both recompiled game images are in the one executable and the build keeps them current. Static, headless.
add_executable(ssf2t_guest_build_tests EXCLUDE_FROM_ALL tests/guest_build_tests.cpp)
target_compile_definitions(ssf2t_guest_build_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_guest_build_tests)

# Both game images have the same features: every per-build table and hook has its counterpart, and against the real
# images in gamenalysis every address pair names the same code or data and every fingerprint matches its own image.
add_executable(ssf2t_guest_parity_tests EXCLUDE_FROM_ALL tests/guest_parity_tests.cpp src/updater/sha256.cpp
    src/updater/update_paths.cpp)
target_include_directories(ssf2t_guest_parity_tests PRIVATE src)
target_compile_definitions(ssf2t_guest_parity_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_guest_parity_tests PRIVATE -Wall -Wextra)
add_dependencies(ssf2t_runtime_tests ssf2t_guest_parity_tests)

# Every wire format is byte-identical on every platform and to the online service: tests/wire-vectors.txt.
set(_wire_sources ${SSF2T_NETPLAY_SOURCES})
foreach(_online_source IN LISTS SSF2T_ONLINE_SOURCES)
    if(NOT _online_source IN_LIST _wire_sources)
        list(APPEND _wire_sources ${_online_source})
    endif()
endforeach()
add_executable(ssf2t_wire_parity_tests EXCLUDE_FROM_ALL tests/wire_parity_tests.cpp ${_wire_sources})
target_include_directories(ssf2t_wire_parity_tests PRIVATE src)
target_compile_definitions(ssf2t_wire_parity_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_wire_parity_tests PRIVATE -Wall -Wextra)
target_link_libraries(ssf2t_wire_parity_tests PRIVATE ${SSF2T_ONLINE_LIBS})
add_dependencies(ssf2t_runtime_tests ssf2t_wire_parity_tests)

# Windows and Linux offer the same features: platform pairs, build lists, packaging and version. Static.
add_executable(ssf2t_platform_parity_tests EXCLUDE_FROM_ALL tests/platform_parity_tests.cpp)
target_compile_definitions(ssf2t_platform_parity_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_platform_parity_tests PRIVATE -Wall -Wextra)
add_dependencies(ssf2t_runtime_tests ssf2t_platform_parity_tests)

# Every supported game build and platform exposes the same features (src/feature_parity.h). Static, headless.
add_executable(ssf2t_global_feature_parity_tests EXCLUDE_FROM_ALL tests/global_feature_parity_tests.cpp)
target_include_directories(ssf2t_global_feature_parity_tests PRIVATE src tests)
target_compile_definitions(ssf2t_global_feature_parity_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_global_feature_parity_tests PRIVATE -Wall -Wextra)
add_dependencies(ssf2t_runtime_tests ssf2t_global_feature_parity_tests)

# Each guest address the port uses names the same code or data in both recompiled images. Static, headless.
add_executable(ssf2t_hook_equivalence_tests EXCLUDE_FROM_ALL tests/hook_equivalence_tests.cpp)
target_include_directories(ssf2t_hook_equivalence_tests PRIVATE src tests)
target_compile_definitions(ssf2t_hook_equivalence_tests PRIVATE SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(ssf2t_hook_equivalence_tests PRIVATE -Wall -Wextra)
add_dependencies(ssf2t_runtime_tests ssf2t_hook_equivalence_tests)

# A development build without the Title Update image: the base game alone is ready, a Title Update never is.
add_executable(ssf2t_game_files_base_only_tests EXCLUDE_FROM_ALL tests/game_files_base_only_tests.cpp src/game_files.cpp src/stfs.cpp
    src/localization/game_text.cpp src/localization/pt_br_game_text.cpp src/localization/pt_br_ui_text.cpp src/localization/ui_text.cpp)
target_include_directories(ssf2t_game_files_base_only_tests PRIVATE src)
target_compile_definitions(ssf2t_game_files_base_only_tests PRIVATE SSF2T_TITLE_UPDATE_IMAGE=0
    SSF2T_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(ssf2t_runtime_tests ssf2t_game_files_base_only_tests)

# AppImage paths and the Linux self-updater, run against real folders. Headless: the "restarted" program is a script.
if(UNIX AND NOT APPLE)
    ssf2t_defective_source(linux_appimage updater/update_platform.cpp
        "error = \"Cannot write the updated AppImage next to the installed one.\";"
        "error = \"Cannot write the updated AppImage next to the installed one.\"; if (DEFECT(partial_update_left)) std::filesystem::copy_file(downloaded, temporary, ec);"
        "EnvironmentOutsideMount(environ, std::getenv(\"APPDIR\"))"
        "EnvironmentOutsideMount(environ, DEFECT(old_mount_kept) ? nullptr : std::getenv(\"APPDIR\"))"
        "mkdir(folder.c_str(), S_IRWXU)" "mkdir(folder.c_str(), DEFECT(open_update_folder) ? 0755 : S_IRWXU)")
    add_executable(ssf2t_linux_appimage_tests EXCLUDE_FROM_ALL tests/linux_appimage_tests.cpp src/updater/update_platform.cpp)
    add_executable(ssf2t_linux_appimage_defect_tests EXCLUDE_FROM_ALL tests/linux_appimage_tests.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/mutants/linux_appimage/updater/update_platform.cpp")
    foreach(_name ssf2t_linux_appimage_tests ssf2t_linux_appimage_defect_tests)
        target_sources(${_name} PRIVATE src/log_path.cpp src/port_folder.cpp src/user_data.cpp
            src/updater/sha256.cpp src/updater/update_paths.cpp)
        target_include_directories(${_name} PRIVATE src tests)
        target_include_directories(${_name} SYSTEM PRIVATE "${SSF2T_SDK_DIR}/include" "${_trg_dir}/include")
        target_compile_definitions(${_name} PRIVATE SSF2T_PORT_VERSION="${PROJECT_VERSION}" SSF2T_BUILD_CONFIG="RelWithDebInfo")
        target_link_libraries(${_name} PRIVATE trg::launcher Threads::Threads ${CMAKE_DL_LIBS})
        ssf2t_link_test_runtime(${_name})
        add_dependencies(ssf2t_runtime_tests ${_name})
    endforeach()
    ssf2t_enable_defects(ssf2t_linux_appimage_defect_tests)
endif()

# The Linux clipboard against SDL's offscreen video driver.
if(UNIX AND NOT APPLE)
    add_executable(ssf2t_clipboard_sdl_tests EXCLUDE_FROM_ALL tests/clipboard_sdl_tests.cpp src/clipboard_sdl.cpp)
    target_include_directories(ssf2t_clipboard_sdl_tests PRIVATE src)
    target_include_directories(ssf2t_clipboard_sdl_tests SYSTEM PRIVATE "${SSF2T_SDK_DIR}/include")
    ssf2t_link_test_runtime(ssf2t_clipboard_sdl_tests)
    add_dependencies(ssf2t_runtime_tests ssf2t_clipboard_sdl_tests)

    ssf2t_defective_source(notice_window notice_window.cpp
        "if (pads.PressedNow(event.gbutton)) return;"
        "if (!DEFECT(no_controller) && pads.PressedNow(event.gbutton)) return;"
        "pads.Open(event.gdevice.which);" "if (!DEFECT(late_controller_ignored)) pads.Open(event.gdevice.which);"
        "press.timestamp >= pad->second.opened + kHeldButtonNs"
        "(DEFECT(held_button_closes) || press.timestamp >= pad->second.opened + kHeldButtonNs)"
        "if (event.window.windowID == id) return;"
        "if (DEFECT(any_window_closes) || event.window.windowID == id) return;")
    foreach(_notice_test ssf2t_notice_window_tests ssf2t_notice_window_defect_tests)
        set(_notice_source src/notice_window.cpp)
        if(_notice_test MATCHES "defect")
            set(_notice_source "${CMAKE_CURRENT_BINARY_DIR}/mutants/notice_window/notice_window.cpp")
        endif()
        add_executable(${_notice_test} EXCLUDE_FROM_ALL tests/notice_window_tests.cpp "${_notice_source}")
        target_include_directories(${_notice_test} PRIVATE src tests)
        target_include_directories(${_notice_test} SYSTEM PRIVATE "${SSF2T_SDK_DIR}/include")
        ssf2t_link_test_runtime(${_notice_test})
        add_dependencies(ssf2t_runtime_tests ${_notice_test})
    endforeach()
    ssf2t_enable_defects(ssf2t_notice_window_defect_tests)
endif()

# Suites that link program sources which show text through Tr().
foreach(_localized_test ssf2t_clipboard_tests ssf2t_friend_field_tests ssf2t_online_menu_tests
        ssf2t_player_match_net_tests ssf2t_player_match_tests ssf2t_player_match_online_off_mutant_tests
        ssf2t_keyboard_tests ssf2t_online_connection_tests
        ssf2t_online_identity_tests ssf2t_online_protocol_tests ssf2t_online_rendezvous_tests ssf2t_online_service_tests
        ssf2t_online_service_defect_tests ssf2t_online_identity_defect_tests)
    if(TARGET ${_localized_test})
        target_sources(${_localized_test} PRIVATE
            src/localization/game_text.cpp src/localization/pt_br_game_text.cpp src/localization/pt_br_ui_text.cpp src/localization/ui_text.cpp)
    endif()
endforeach()
