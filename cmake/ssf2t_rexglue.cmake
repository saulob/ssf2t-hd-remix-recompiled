# The ReXGlue SDK pinned by patches/rexglue-sdk/baseline.env. Its version selects the folder and is required exactly, so
# a build never mixes the files of two SDK releases.

set(_ssf2t_baseline "${CMAKE_CURRENT_SOURCE_DIR}/patches/rexglue-sdk/baseline.env")
file(STRINGS "${_ssf2t_baseline}" _ssf2t_version_line REGEX "^SDK_VERSION=")
string(REGEX REPLACE "^SDK_VERSION=([0-9.]+).*" "\\1" SSF2T_SDK_VERSION "${_ssf2t_version_line}")
if(NOT SSF2T_SDK_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "patches/rexglue-sdk/baseline.env names no SDK_VERSION")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_ssf2t_baseline}")

if(WIN32)
    set(_ssf2t_platform win-amd64)
else()
    set(_ssf2t_platform linux-amd64)
endif()
set(SSF2T_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/tools/rexglue/${SSF2T_SDK_VERSION}/${_ssf2t_platform}")

# A build folder configured for another SDK keeps these paths in its cache.
foreach(_dir rexglue_DIR SDL3_DIR)
    if(DEFINED ${_dir})
        cmake_path(IS_PREFIX SSF2T_SDK_DIR "${${_dir}}" NORMALIZE _is_pinned)
        if(NOT _is_pinned)
            unset(${_dir} CACHE)
        endif()
    endif()
endforeach()
list(PREPEND CMAKE_PREFIX_PATH "${SSF2T_SDK_DIR}")
find_package(rexglue ${SSF2T_SDK_VERSION} EXACT QUIET CONFIG PATHS "${SSF2T_SDK_DIR}" NO_DEFAULT_PATH)
if(NOT rexglue_FOUND)
    message(FATAL_ERROR "ReXGlue SDK ${SSF2T_SDK_VERSION} not found in ${SSF2T_SDK_DIR}: run tools/codegen.ps1 to unpack it")
endif()
cmake_path(IS_PREFIX SSF2T_SDK_DIR "${SDL3_DIR}" NORMALIZE _is_pinned)
if(NOT _is_pinned)
    message(FATAL_ERROR "SDL3 was found in ${SDL3_DIR}, outside the ReXGlue SDK ${SSF2T_SDK_VERSION}")
endif()
message(STATUS "Found ReXGlue SDK ${REXGLUE_VERSION_STRING} at ${rexglue_DIR}")

# The SDK loads these modules by name and ships no import library for them; the patched build installs the ones the
# program links (SDK_WINDOWS_PATCHED_IMPORT_LIBS).
if(WIN32)
    foreach(_module filesystem hid ui)
        set_target_properties(rex::${_module} PROPERTIES
            IMPORTED_IMPLIB_RELEASE "${SSF2T_SDK_DIR}/lib/rex${_module}.lib"
            IMPORTED_IMPLIB_RELWITHDEBINFO "${SSF2T_SDK_DIR}/lib/rex${_module}rd.lib"
            IMPORTED_IMPLIB_DEBUG "${SSF2T_SDK_DIR}/lib/rex${_module}d.lib")
    endforeach()
endif()
set(SSF2T_REXGLUE_LIBS rex::sdk rex::filesystem rex::hid rex::ui SDL3::SDL3-shared)
# Before glibc 2.34 pthread is a separate library, and a Release SDK does not link it.
find_package(Threads REQUIRED)
list(APPEND SSF2T_REXGLUE_LIBS Threads::Threads)

# Release does not use the Tracy client.
set(SSF2T_REXGLUE_STAGE_ARGS "")
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    set(SSF2T_REXGLUE_STAGE_ARGS EXCLUDE TracyClient)
endif()

set(SSF2T_TOML_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tomlplusplus/include")

# Links a test with the runtime. The tests share one folder, so only the first copies the modules into it.
function(ssf2t_link_test_runtime name)
    target_link_libraries(${name} PRIVATE ${SSF2T_REXGLUE_LIBS})
    target_include_directories(${name} SYSTEM PRIVATE "${SSF2T_TOML_INCLUDE_DIR}")
    get_property(_stager GLOBAL PROPERTY SSF2T_TEST_RUNTIME_STAGER)
    if(_stager)
        rexglue_configure_target(${name} NO_COPY)
        add_dependencies(${name} ${_stager})
    else()
        rexglue_configure_target(${name} ${SSF2T_REXGLUE_STAGE_ARGS})
        set_property(GLOBAL PROPERTY SSF2T_TEST_RUNTIME_STAGER ${name})
    endif()
endfunction()
