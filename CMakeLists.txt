#
# SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
#
# SPDX-License-Identifier: MIT
#

cmake_minimum_required(VERSION 3.31)

project(marauder_cardputerzero VERSION 0.7.0 LANGUAGES C CXX)

include(CTest)
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED COMPONENTS Crypto SSL)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

# CMake configure options

# USE_DESKTOP: whether to build desktop emulator, useful when you want preview with LVGL simulator
# For instance, '-DUSE_DESKTOP=OFF' suggest building for CM0
set(USE_DESKTOP ON CACHE BOOL "Build the desktop emulator target with LVGL SDL support")
set(APP_NAME "${PROJECT_NAME}" CACHE STRING "Application name used for installed asset lookup")
set(APP_ASSETS_ROOT "" CACHE PATH "Optional runtime assets root. Expected subdirectories include fonts/")
set(APP_KEY_INPUT_DEVICE "" CACHE STRING "Optional Linux evdev keyboard/keypad device path, e.g. /dev/input/event0")
set(APP_FRAMEBUFFER_DEVICE "/dev/fb0" CACHE STRING "Linux framebuffer device path used by embedded builds")
set(APP_DRM_DEVICE "/dev/dri/card0" CACHE STRING "Linux DRM device path used when APP_USE_DRM=ON")
set(APP_DRM_CONNECTOR_ID "-1" CACHE STRING "DRM connector id used when APP_USE_DRM=ON; -1 auto-selects")
set(APP_USE_DRM OFF CACHE BOOL "Enable LVGL Linux DRM/KMS backend for embedded Linux builds")
set(CM0_ALLOW_FETCH_DEPS ON CACHE BOOL "Allow downloading missing CM0 BSP/dependencies during cross builds")
# Export compile commands
# Used for IDE IntelliSense
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL "Export compile_commands.json" FORCE)

include(FetchContent)


# lvgl - main ui framework
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_DEMOS    OFF CACHE BOOL "" FORCE)
set(LV_BUILD_CONF_PATH "${PROJECT_SOURCE_DIR}/src/config/lv_conf.h" CACHE PATH "" FORCE)

# Manually download LVGL dependencies
FetchContent_Declare(
    lvgl
    GIT_REPOSITORY https://github.com/lvgl/lvgl.git
    GIT_TAG        v9.5.0
    GIT_SHALLOW    TRUE
)
FetchContent_GetProperties(lvgl)
if(NOT lvgl_POPULATED)
    if(POLICY CMP0169)
        cmake_policy(PUSH)
        cmake_policy(SET CMP0169 OLD)
    endif()
    FetchContent_Populate(lvgl)
    if(POLICY CMP0169)
        cmake_policy(POP)
    endif()
endif()
add_subdirectory("${lvgl_SOURCE_DIR}" "${lvgl_BINARY_DIR}" EXCLUDE_FROM_ALL)
set(LVGL_SOURCE_DIR "${lvgl_SOURCE_DIR}")
get_filename_component(LVGL_INCLUDE_PARENT "${LVGL_SOURCE_DIR}" DIRECTORY)

# other misc dependencies
# desktop builds
if(USE_DESKTOP)
    message(STATUS "Configuring DESKTOP build")

    # =========================
    # PNG
    # =========================
    find_package(PNG REQUIRED)

    # =========================
    # JPEG (platform abstraction handled by package manager)
    # =========================
    find_package(JPEG REQUIRED)

    if(TARGET libjpeg-turbo::libjpeg-turbo)
        set(JPEG_TARGET libjpeg-turbo::libjpeg-turbo)
    elseif(TARGET JPEG::JPEG)
        set(JPEG_TARGET JPEG::JPEG)
    else()
        message(FATAL_ERROR "No JPEG provider found")
    endif()

    # =========================
    # Freetype
    # =========================

    find_package(Freetype REQUIRED)
    # =========================
    # SDL2
    # =========================
    find_package(SDL2 CONFIG REQUIRED)

    # =========================
    # fmt
    # =========================
    find_package(fmt CONFIG REQUIRED)

    # =========================
    # ZLIB
    # =========================
    find_package(ZLIB REQUIRED)

    # =========================
    # Link safely
    # =========================
    set(LVGL_DESKTOP_DEPS
        ZLIB::ZLIB
        PNG::PNG
        ${JPEG_TARGET}
        Freetype::Freetype
        SDL2::SDL2
    )

    foreach(dep IN LISTS LVGL_DESKTOP_DEPS)
        if(TARGET ${dep})
            target_link_libraries(lvgl PUBLIC ${dep})
        endif()
    endforeach()

    if(SDL2_FOUND AND NOT TARGET SDL2::SDL2)
        target_include_directories(lvgl PUBLIC ${SDL2_INCLUDE_DIRS})
        target_link_libraries(lvgl PUBLIC ${SDL2_LIBRARIES})
    endif()

    target_compile_definitions(lvgl PUBLIC USE_DESKTOP=1)

    if(MSVC)
        target_compile_options(lvgl PUBLIC /utf-8)
    endif()

# Cross builds
# This search individual dependencies from the BSP folder
# and add to the target
# this may not be the good way...
else()
    message(STATUS "Configuring CM0/aarch64 Linux build")

    if(NOT CM0_SDK_ROOT OR NOT EXISTS "${CM0_SDK_ROOT}")
        message(FATAL_ERROR
            "CM0 SDK sysroot not found or invalid.\n"
            "The cp0 toolchain should download the BSP before project() runs, "
            "or configure with -DCM0_SDK_ROOT=<path_to_sdk_sysroot>."
        )
    endif()

    if(CMAKE_SYSROOT)
        set(CM0_SYSROOT "${CMAKE_SYSROOT}")
    else()
        set(CM0_SYSROOT "${CM0_SDK_ROOT}")
    endif()
    if(NOT CM0_MULTIARCH)
        set(CM0_MULTIARCH "aarch64-linux-gnu")
    endif()
    message(STATUS "Using CM0 SDK root: ${CM0_SDK_ROOT}")
    message(STATUS "Using CM0 dependency root: ${CM0_SYSROOT}")

    set(CM0_INCLUDE_HINTS
        "${CM0_SYSROOT}/usr/include/${CM0_MULTIARCH}"
        "${CM0_SYSROOT}/usr/include"
        "${CM0_SYSROOT}/usr/local/include"
        "${CM0_SYSROOT}/include/${CM0_MULTIARCH}"
        "${CM0_SYSROOT}/include"
    )
    set(CM0_LIBRARY_HINTS
        "${CM0_SYSROOT}/usr/lib/${CM0_MULTIARCH}"
        "${CM0_SYSROOT}/usr/lib"
        "${CM0_SYSROOT}/usr/local/lib/${CM0_MULTIARCH}"
        "${CM0_SYSROOT}/usr/local/lib"
        "${CM0_SYSROOT}/lib/${CM0_MULTIARCH}"
        "${CM0_SYSROOT}/lib"
    )

    function(cm0_find_header out_var header_name)
        find_path(${out_var}
            NAMES ${header_name}
            HINTS ${ARGN}
            NO_DEFAULT_PATH
        )
        set(${out_var} "${${out_var}}" PARENT_SCOPE)
    endfunction()

    function(cm0_find_library out_var)
        find_library(${out_var}
            NAMES ${ARGN}
            HINTS ${CM0_LIBRARY_HINTS}
            NO_DEFAULT_PATH
        )
        set(${out_var} "${${out_var}}" PARENT_SCOPE)
    endfunction()

    function(cm0_add_imported_library target_name library_path include_dirs)
        if(NOT TARGET ${target_name})
            add_library(${target_name} UNKNOWN IMPORTED)
            set_target_properties(${target_name} PROPERTIES
                IMPORTED_LOCATION "${library_path}"
                INTERFACE_INCLUDE_DIRECTORIES "${include_dirs}"
            )
        endif()
    endfunction()

    # Display backend, DRM is optional. All lookups stay inside the BSP sysroot.
    if(APP_USE_DRM)
        cm0_find_header(DRM_XF86_INCLUDE_DIR xf86drm.h
            "${CM0_SYSROOT}/usr/include"
            "${CM0_SYSROOT}/usr/include/libdrm"
        )
        cm0_find_header(DRM_XF86_MODE_INCLUDE_DIR xf86drmMode.h
            "${CM0_SYSROOT}/usr/include"
            "${CM0_SYSROOT}/usr/include/libdrm"
        )
        cm0_find_header(DRM_MODE_INCLUDE_DIR drm.h
            "${CM0_SYSROOT}/usr/include/drm"
            "${CM0_SYSROOT}/usr/include/libdrm"
            "${CM0_SYSROOT}/usr/include"
        )
        cm0_find_library(DRM_LIBRARY drm drm.so.2)

        if(NOT DRM_XF86_INCLUDE_DIR
           OR NOT DRM_XF86_MODE_INCLUDE_DIR
           OR NOT DRM_MODE_INCLUDE_DIR
           OR NOT DRM_LIBRARY)
            message(FATAL_ERROR
                "APP_USE_DRM=ON but libdrm headers/library were not found in BSP sysroot.\n"
                "Provide them in ${CM0_SYSROOT} or disable with -DAPP_USE_DRM=OFF."
            )
        endif()
        cm0_add_imported_library(CM0::DRM "${DRM_LIBRARY}"
            "${DRM_XF86_INCLUDE_DIR};${DRM_XF86_MODE_INCLUDE_DIR};${DRM_MODE_INCLUDE_DIR}"
        )
        message(STATUS "CM0 DRM display support enabled")
    endif()

    cm0_find_header(FREETYPE_INCLUDE_DIR ft2build.h
        "${CM0_SYSROOT}/usr/include/freetype2"
        "${CM0_SYSROOT}/usr/include"
    )
    cm0_find_library(FREETYPE_LIBRARY freetype)
    if(NOT FREETYPE_INCLUDE_DIR OR NOT FREETYPE_LIBRARY)
        message(FATAL_ERROR "Missing Freetype header/library in BSP sysroot: ${CM0_SYSROOT}")
    endif()
    cm0_add_imported_library(CM0::Freetype "${FREETYPE_LIBRARY}" "${FREETYPE_INCLUDE_DIR}")

    cm0_find_header(PNG_INCLUDE_DIR png.h
        "${CM0_SYSROOT}/usr/include/libpng16"
        "${CM0_SYSROOT}/usr/include/libpng"
        "${CM0_SYSROOT}/usr/include"
    )
    cm0_find_library(PNG_LIBRARY png16 png)
    if(NOT PNG_INCLUDE_DIR OR NOT PNG_LIBRARY)
        message(FATAL_ERROR "Missing PNG header/library in BSP sysroot: ${CM0_SYSROOT}")
    endif()
    cm0_add_imported_library(CM0::PNG "${PNG_LIBRARY}" "${PNG_INCLUDE_DIR}")

    cm0_find_header(JPEG_INCLUDE_DIR jpeglib.h
        "${CM0_SYSROOT}/usr/include"
    )
    cm0_find_library(JPEG_LIBRARY jpeg)
    if(NOT JPEG_INCLUDE_DIR OR NOT JPEG_LIBRARY)
        message(FATAL_ERROR "Missing JPEG header/library in BSP sysroot: ${CM0_SYSROOT}")
    endif()
    cm0_add_imported_library(CM0::JPEG "${JPEG_LIBRARY}" "${JPEG_INCLUDE_DIR}")

    cm0_find_header(ZLIB_INCLUDE_DIR zlib.h
        "${CM0_SYSROOT}/usr/include"
    )
    cm0_find_library(ZLIB_LIBRARY z)
    if(NOT ZLIB_INCLUDE_DIR OR NOT ZLIB_LIBRARY)
        message(FATAL_ERROR "Missing ZLIB header/library in BSP sysroot: ${CM0_SYSROOT}")
    endif()
    cm0_add_imported_library(ZLIB::ZLIB "${ZLIB_LIBRARY}" "${ZLIB_INCLUDE_DIR}")

    set(CM0_MULTIARCH_INCLUDE_DIRS)
    foreach(CM0_INCLUDE_DIR IN ITEMS
            "${CM0_SYSROOT}/usr/include/${CM0_MULTIARCH}"
            "${CM0_SYSROOT}/include/${CM0_MULTIARCH}")
        if(EXISTS "${CM0_INCLUDE_DIR}/bits/timesize.h" OR EXISTS "${CM0_INCLUDE_DIR}/bits/wordsize.h")
            list(APPEND CM0_MULTIARCH_INCLUDE_DIRS "${CM0_INCLUDE_DIR}")
            message(STATUS "Found multiarch include: ${CM0_INCLUDE_DIR}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES CM0_MULTIARCH_INCLUDE_DIRS)

    cm0_find_header(FMT_INCLUDE_DIR fmt/format.h
        "${CM0_SYSROOT}/usr/include"
    )
    cm0_find_library(FMT_LIBRARY fmt libfmt.so.10 libfmt.so.10.1.0)
    if(FMT_INCLUDE_DIR AND FMT_LIBRARY)
        cm0_add_imported_library(fmt::fmt "${FMT_LIBRARY}" "${FMT_INCLUDE_DIR}")
    elseif(CM0_ALLOW_FETCH_DEPS)
        message(STATUS "Missing fmt in BSP sysroot, fetching from GitHub because CM0_ALLOW_FETCH_DEPS=ON")
        FetchContent_Declare(
            fmt
            GIT_REPOSITORY https://github.com/fmtlib/fmt.git
            GIT_TAG        10.1.1
            GIT_SHALLOW    TRUE
        )
        set(FMT_INSTALL OFF CACHE BOOL "Disable fmt install rules for app packages" FORCE)
        set(FMT_TEST OFF CACHE BOOL "Disable fmt tests" FORCE)
        set(FMT_DOC OFF CACHE BOOL "Disable fmt docs" FORCE)
        FetchContent_MakeAvailable(fmt)
        if(TARGET fmt)
            target_include_directories(fmt SYSTEM BEFORE PRIVATE ${CM0_MULTIARCH_INCLUDE_DIRS})
        endif()
        if(TARGET fmt AND NOT TARGET fmt::fmt)
            add_library(fmt::fmt ALIAS fmt)
        endif()
    else()
        message(FATAL_ERROR
            "Missing fmt header/library in BSP sysroot: ${CM0_SYSROOT}\n"
            "Install/copy fmt into the BSP, or reconfigure with -DCM0_ALLOW_FETCH_DEPS=ON."
        )
    endif()

    set_target_properties(CM0::PNG PROPERTIES INTERFACE_LINK_LIBRARIES ZLIB::ZLIB)
    set_target_properties(CM0::Freetype PROPERTIES INTERFACE_LINK_LIBRARIES "CM0::PNG;ZLIB::ZLIB")

    cm0_find_library(PTHREAD_LIBRARY pthread libpthread.so.0 libpthread.a)
    cm0_find_library(M_LIBRARY m libm.so libm.so.6 libm.a)
    if(NOT PTHREAD_LIBRARY)
        message(FATAL_ERROR "Missing pthread library in BSP sysroot: ${CM0_SYSROOT}")
    endif()
    if(NOT M_LIBRARY)
        message(FATAL_ERROR "Missing math library in BSP sysroot: ${CM0_SYSROOT}")
    endif()

    set(PLATFORM_INCLUDE_DIR ${CM0_MULTIARCH_INCLUDE_DIRS})
    set(PLATFORM_LIBS ${PTHREAD_LIBRARY} ${M_LIBRARY})

    set(LVGL_INCLUDE_DIR
        ${FREETYPE_INCLUDE_DIR}
        ${PNG_INCLUDE_DIR}
        ${JPEG_INCLUDE_DIR}
        ${ZLIB_INCLUDE_DIR}
    )
    set(LVGL_LIBS
        CM0::Freetype
        CM0::PNG
        CM0::JPEG
        ZLIB::ZLIB
    )
    if(APP_USE_DRM)
        list(APPEND LVGL_INCLUDE_DIR
            ${DRM_XF86_INCLUDE_DIR}
            ${DRM_XF86_MODE_INCLUDE_DIR}
            ${DRM_MODE_INCLUDE_DIR}
        )
        list(APPEND LVGL_LIBS CM0::DRM)
    endif()

    list(REMOVE_DUPLICATES PLATFORM_INCLUDE_DIR)
    list(REMOVE_DUPLICATES PLATFORM_LIBS)
    list(REMOVE_DUPLICATES LVGL_INCLUDE_DIR)
    list(REMOVE_DUPLICATES LVGL_LIBS)

    target_compile_definitions(lvgl
        PUBLIC
            USE_DESKTOP=0
            APP_USE_DRM=$<BOOL:${APP_USE_DRM}>
    )

    # fix: issue of compiling lvgl on gcc >= 15.0
    if (CMAKE_C_COMPILER_ID STREQUAL "GNU")
        # GCC version is available in CMAKE_C_COMPILER_VERSION
        if (CMAKE_C_COMPILER_VERSION VERSION_GREATER_EQUAL 15.0)
            target_compile_options(lvgl PRIVATE -Wno-stringop-overflow)
        endif()
    endif()

    target_include_directories(lvgl
        PUBLIC
            ${LVGL_INCLUDE_DIR}
            ${PLATFORM_INCLUDE_DIR}
    )

    target_link_libraries(lvgl
        PUBLIC
            ${LVGL_LIBS}
            ${PLATFORM_LIBS}
    )

endif()



# ====================================================
# Platform sources
# ====================================================
# Create application platform sources and static library
file(GLOB_RECURSE PLATFORM_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/*.cpp"
)

add_library(${PROJECT_NAME}_platform
    STATIC
    ${PLATFORM_SOURCES}
)

target_include_directories(${PROJECT_NAME}_platform
    PUBLIC
        ${LVGL_INCLUDE_DIR}
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform"
)

target_compile_definitions(${PROJECT_NAME}_platform
    PUBLIC
        APP_KEY_INPUT_DEVICE="${APP_KEY_INPUT_DEVICE}"
        APP_FRAMEBUFFER_DEVICE="${APP_FRAMEBUFFER_DEVICE}"
        APP_DRM_DEVICE="${APP_DRM_DEVICE}"
        APP_DRM_CONNECTOR_ID=${APP_DRM_CONNECTOR_ID}
)

target_link_libraries(${PROJECT_NAME}_platform
    PUBLIC
        lvgl
    PRIVATE
        Threads::Threads
        OpenSSL::Crypto
        OpenSSL::SSL
)

# ====================================================
# Model sources
# ====================================================
file(GLOB_RECURSE MODEL_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/model/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/model/*.cpp"
)

add_library(${PROJECT_NAME}_model
    STATIC
    ${MODEL_SOURCES}
)

target_include_directories(${PROJECT_NAME}_model
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/model"
)

# ====================================================
# View sources
# ====================================================
file(GLOB_RECURSE REACTIVE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/reactive/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/reactive/*.cpp"
)

add_library(${PROJECT_NAME}_reactive
    STATIC
    ${REACTIVE_SOURCES}
)

target_include_directories(${PROJECT_NAME}_reactive
    PUBLIC
        ${LVGL_INCLUDE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/reactive
        ${CMAKE_CURRENT_SOURCE_DIR}/src/view
)

target_link_libraries(${PROJECT_NAME}_reactive
    PUBLIC
        lvgl
)

file(GLOB_RECURSE UI_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/view/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/view/*.cpp"
)

add_library(${PROJECT_NAME}_view
    STATIC
    ${UI_SOURCES}
)

target_include_directories(${PROJECT_NAME}_view
    PUBLIC
        ${LVGL_INCLUDE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/view
        ${CMAKE_CURRENT_SOURCE_DIR}/src/view/screens
        ${CMAKE_CURRENT_SOURCE_DIR}/src/view/widgets
        ${CMAKE_CURRENT_SOURCE_DIR}/src/app
        ${CMAKE_CURRENT_SOURCE_DIR}/src/reactive
        ${CMAKE_CURRENT_SOURCE_DIR}/src/viewmodel
        ${CMAKE_CURRENT_SOURCE_DIR}/src/model
        ${CMAKE_CURRENT_SOURCE_DIR}/src/platform
)

target_link_libraries(${PROJECT_NAME}_view
    PUBLIC
        lvgl
        ${PROJECT_NAME}_reactive
        ${PROJECT_NAME}_platform
)

# ====================================================
# ViewModel sources
# ====================================================
file(GLOB_RECURSE VIEWMODEL_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/viewmodel/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/viewmodel/*.cpp"
)

add_library(${PROJECT_NAME}_viewmodel
    STATIC
    ${VIEWMODEL_SOURCES}
)

target_include_directories(${PROJECT_NAME}_viewmodel
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/viewmodel/"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/model"
        ${LVGL_INCLUDE_DIR}
)

target_link_libraries(${PROJECT_NAME}_viewmodel
    PUBLIC
        lvgl
        ${PROJECT_NAME}_reactive
        ${PROJECT_NAME}_model
        ${PROJECT_NAME}_platform
)


# ====================================================
#   Core sources
# - Application lifecycle management
# - UI screen management
# - UI asset management
# - Reactive framework based on lvgl observer mode
# - Logger based on fmt
# ====================================================
file(GLOB_RECURSE APP_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/app/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/app/*.cpp"
)

file(GLOB_RECURSE LOGGER_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/logger/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/logger/*.cpp"
)

add_library(logger STATIC
    ${LOGGER_SOURCES}
)

target_include_directories(logger PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/logger
    ${PLATFORM_INCLUDE_DIR}
)

target_link_libraries(logger
    PUBLIC
        fmt::fmt
    PRIVATE
        ${PLATFORM_LIBS}
)

add_library(${PROJECT_NAME}_core STATIC
    ${APP_SOURCES}
)

target_include_directories(${PROJECT_NAME}_core
    PUBLIC
        ${LVGL_INCLUDE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/app
        ${CMAKE_CURRENT_SOURCE_DIR}/src/logger
        ${CMAKE_CURRENT_SOURCE_DIR}/src/view/screens
        ${CMAKE_CURRENT_SOURCE_DIR}/src/view/widgets
        ${CMAKE_CURRENT_SOURCE_DIR}/src/viewmodel
        ${CMAKE_CURRENT_SOURCE_DIR}/src/model
        ${CMAKE_CURRENT_SOURCE_DIR}/src/platform
)

target_compile_definitions(${PROJECT_NAME}_core
    PUBLIC
        APP_NAME="${APP_NAME}"
        APP_CMAKE_ASSETS_ROOT="${APP_ASSETS_ROOT}"
        APP_SOURCE_ASSETS_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/assets"
        APP_FRAMEBUFFER_DEVICE="${APP_FRAMEBUFFER_DEVICE}"
        APP_DRM_DEVICE="${APP_DRM_DEVICE}"
        APP_DRM_CONNECTOR_ID=${APP_DRM_CONNECTOR_ID}
)

target_link_libraries(${PROJECT_NAME}_core
    PUBLIC
        lvgl
        logger
        ${PROJECT_NAME}_view
        ${PROJECT_NAME}_viewmodel
        ${PROJECT_NAME}_platform
)

if(USE_DESKTOP)
    target_link_libraries(${PROJECT_NAME}_core
        PRIVATE
            PNG::PNG
    )
    if(TARGET SDL2::SDL2)
        target_link_libraries(${PROJECT_NAME}_core PRIVATE SDL2::SDL2)
    else()
        target_include_directories(${PROJECT_NAME}_core PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(${PROJECT_NAME}_core PRIVATE ${SDL2_LIBRARIES})
    endif()
endif()

# ====================================================
# main
# ====================================================
add_executable(${PROJECT_NAME}
    src/main.cpp
)

target_link_libraries(${PROJECT_NAME}
    PRIVATE
        ${PROJECT_NAME}_platform
        ${PROJECT_NAME}_core
        ${PROJECT_NAME}_model
        ${PROJECT_NAME}_view
        ${PROJECT_NAME}_viewmodel
)

if(BUILD_TESTING AND USE_DESKTOP)
    add_executable(pixel_grid_font_test tests/pixel_grid_font_test.cpp)
    target_link_libraries(pixel_grid_font_test PRIVATE ${PROJECT_NAME}_core)
    add_test(NAME pixel_grid_font_test COMMAND pixel_grid_font_test)

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(expansion_usb_test tests/expansion_usb_test.cpp src/platform/expansion_usb.cpp)
        target_include_directories(expansion_usb_test PRIVATE src/platform)
        target_compile_definitions(expansion_usb_test PRIVATE USE_DESKTOP=0)
        add_test(NAME expansion_usb_test COMMAND expansion_usb_test)
    endif()
    add_executable(lan_recon_test tests/lan_recon_test.cpp
        src/platform/lan_recon.cpp src/platform/lan_service_probe.cpp src/platform/lan_names.cpp)
    target_include_directories(lan_recon_test PRIVATE src/platform)
    target_link_libraries(lan_recon_test PRIVATE Threads::Threads OpenSSL::SSL OpenSSL::Crypto)
    target_compile_definitions(lan_recon_test PRIVATE USE_DESKTOP=1)
    add_test(NAME lan_recon_test COMMAND lan_recon_test)
    add_executable(lan_tools_test tests/lan_tools_test.cpp src/platform/lan_tools.cpp
        src/platform/lan_recon.cpp src/platform/lan_service_probe.cpp src/platform/lan_names.cpp)
    target_include_directories(lan_tools_test PRIVATE src/platform)
    target_link_libraries(lan_tools_test PRIVATE Threads::Threads OpenSSL::SSL OpenSSL::Crypto)
    target_compile_definitions(lan_tools_test PRIVATE USE_DESKTOP=1)
    add_test(NAME lan_tools_test COMMAND lan_tools_test)
    add_executable(evidence_files_test tests/evidence_files_test.cpp src/platform/evidence_files.cpp)
    target_include_directories(evidence_files_test PRIVATE src/platform)
    target_compile_definitions(evidence_files_test PRIVATE USE_DESKTOP=1)
    add_test(NAME evidence_files_test COMMAND evidence_files_test)
    add_executable(lan_names_test tests/lan_names_test.cpp src/platform/lan_names.cpp)
    target_include_directories(lan_names_test PRIVATE src/platform)
    target_compile_definitions(lan_names_test PRIVATE USE_DESKTOP=1)
    add_test(NAME lan_names_test COMMAND lan_names_test)
    add_executable(cluster_pn_test tests/cluster_pn_test.cpp src/platform/cluster_pn.cpp)
    target_include_directories(cluster_pn_test PRIVATE src/platform)
    add_test(NAME cluster_pn_test COMMAND cluster_pn_test)
    add_executable(cluster_crypto_test tests/cluster_crypto_test.cpp
        src/platform/cluster_protocol.cpp src/platform/cluster_crypto.cpp)
    target_include_directories(cluster_crypto_test PRIVATE src/platform)
    target_link_libraries(cluster_crypto_test PRIVATE OpenSSL::Crypto)
    add_test(NAME cluster_crypto_test COMMAND cluster_crypto_test)
    add_executable(cluster_protocol_test tests/cluster_protocol_test.cpp
        src/platform/cluster_protocol.cpp src/platform/cluster_crypto.cpp)
    target_include_directories(cluster_protocol_test PRIVATE src/platform)
    target_link_libraries(cluster_protocol_test PRIVATE OpenSSL::Crypto)
    add_test(NAME cluster_protocol_test COMMAND cluster_protocol_test)
    add_executable(rid_broadcast_test tests/rid_broadcast_test.cpp src/platform/rid_broadcast.cpp)
    target_include_directories(rid_broadcast_test PRIVATE src/platform)
    add_test(NAME rid_broadcast_test COMMAND rid_broadcast_test)
    add_executable(cluster_core_test tests/cluster_core_test.cpp
        src/platform/cluster_protocol.cpp src/platform/cluster_crypto.cpp
        src/platform/cluster_core.cpp)
    target_include_directories(cluster_core_test PRIVATE src/platform)
    target_link_libraries(cluster_core_test PRIVATE OpenSSL::Crypto)
    add_test(NAME cluster_core_test COMMAND cluster_core_test)
    add_executable(cluster_receipts_test tests/cluster_receipts_test.cpp
        src/platform/cluster_receipts.cpp src/platform/cluster_core.cpp
        src/platform/cluster_protocol.cpp src/platform/cluster_crypto.cpp
        src/platform/gps_log.cpp)
    target_include_directories(cluster_receipts_test PRIVATE src/platform)
    target_link_libraries(cluster_receipts_test PRIVATE OpenSSL::Crypto)
    add_test(NAME cluster_receipts_test COMMAND cluster_receipts_test)
    add_executable(recon_list_test tests/recon_list_test.cpp)
    target_include_directories(recon_list_test PRIVATE src/model)
    add_test(NAME recon_list_test COMMAND recon_list_test)
    add_executable(deauth_attack_test tests/deauth_attack_test.cpp src/platform/deauth_attack.cpp)
    target_include_directories(deauth_attack_test PRIVATE src/platform)
    add_test(NAME deauth_attack_test COMMAND deauth_attack_test)
    add_executable(csa_attack_test tests/csa_attack_test.cpp src/platform/csa_attack.cpp src/platform/deauth_attack.cpp)
    target_include_directories(csa_attack_test PRIVATE src/platform)
    add_test(NAME csa_attack_test COMMAND csa_attack_test)
    add_test(NAME monitor_session_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/monitor_session_test.py)
    add_test(NAME radio_inventory_connection_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/radio_inventory_connection_test.py)
    add_test(NAME bluetooth_advertise_session_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/bluetooth_advertise_session_test.py)
    add_test(NAME bluetooth_findmy_sound_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/bluetooth_findmy_sound_test.py)
    add_test(NAME bluetooth_filtered_scan_ui_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/bluetooth_filtered_scan_ui_test.py)
    add_test(NAME bluetooth_adapter_selection_ui_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/bluetooth_adapter_selection_ui_test.py)
    add_test(NAME find_my_sound_ui_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/find_my_sound_ui_test.py)
    add_test(NAME find_my_sound_screenshot_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/find_my_sound_screenshot_test.py)
    add_executable(find_my_sound_progress_test tests/find_my_sound_progress_test.cpp)
    target_include_directories(find_my_sound_progress_test PRIVATE src/model)
    add_test(NAME find_my_sound_progress_test COMMAND find_my_sound_progress_test)
    add_executable(find_my_sound_layout_test tests/find_my_sound_layout_test.cpp)
    target_include_directories(find_my_sound_layout_test PRIVATE src/view)
    add_test(NAME find_my_sound_layout_test COMMAND find_my_sound_layout_test)
    add_executable(find_my_sound_presentation_test tests/find_my_sound_presentation_test.cpp)
    target_include_directories(find_my_sound_presentation_test PRIVATE src/view src/model)
    add_test(NAME find_my_sound_presentation_test COMMAND find_my_sound_presentation_test)
    add_test(NAME bluetooth_attack_ui_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/bluetooth_attack_ui_test.py)
    add_test(NAME raw_hci_attack_ui_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/raw_hci_attack_ui_test.py)
    add_test(NAME package_content_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/package_content_test.py)
    add_test(NAME c5_wardriver_flash_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/c5_wardriver_flash_test.py)
    add_test(NAME lan_activity_parser_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/lan_activity_parser_test.py)
    add_test(NAME sustained_attack_ui_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/sustained_attack_ui_test.py)
    add_test(NAME handshake_capture_ui_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/handshake_capture_ui_test.py)
    add_test(NAME monitor_recovery_contract_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/monitor_recovery_contract_test.py)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(radio_power_transport_test tests/radio_power_transport_test.cpp)
        target_include_directories(radio_power_transport_test PRIVATE src/platform src/model)
        target_link_libraries(radio_power_transport_test PRIVATE ${PROJECT_NAME}_platform Threads::Threads)
        add_test(NAME radio_power_transport_test COMMAND radio_power_transport_test)

        # Exercise the real Linux fork/socket cancellation drain and child-reap path.
        # Compile direct sources so the desktop platform library is not linked a second
        # time with conflicting USE_DESKTOP semantics.
        add_executable(radio_power_transport_linux_test
            tests/radio_power_transport_test.cpp
            src/platform/radio_power.cpp
            src/platform/deauth_attack.cpp
            src/platform/ble_classify.cpp
            src/platform/wireless_adapters.cpp
            src/platform/wireless_capabilities.cpp
        )
        target_include_directories(radio_power_transport_linux_test PRIVATE src/platform src/model)
        target_compile_definitions(radio_power_transport_linux_test PRIVATE USE_DESKTOP=0)
        target_link_libraries(radio_power_transport_linux_test PRIVATE Threads::Threads)
        add_test(NAME radio_power_transport_linux_test COMMAND radio_power_transport_linux_test)
    endif()
    add_executable(evil_portal_test tests/evil_portal_test.cpp src/platform/evil_portal.cpp)
    target_include_directories(evil_portal_test PRIVATE src/platform)
    target_link_libraries(evil_portal_test PRIVATE Threads::Threads)
    add_test(NAME evil_portal_test COMMAND evil_portal_test)
    add_test(NAME evil_portal_session_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/evil_portal_session_test.py)
    add_executable(karma_test tests/karma_test.cpp src/platform/karma.cpp)
    target_include_directories(karma_test PRIVATE src/platform)
    add_test(NAME karma_test COMMAND karma_test)
    add_executable(portal_storage_test tests/portal_storage_test.cpp src/platform/portal_storage.cpp)
    target_include_directories(portal_storage_test PRIVATE src/platform)
    add_test(NAME portal_storage_test COMMAND portal_storage_test)
    add_executable(wardrive_channels_test tests/wardrive_channels_test.cpp)
    target_include_directories(wardrive_channels_test PRIVATE src/platform)
    add_test(NAME wardrive_channels_test COMMAND wardrive_channels_test)
    add_executable(wardrive_plan_test tests/wardrive_plan_test.cpp)
    target_include_directories(wardrive_plan_test PRIVATE src/platform)
    add_test(NAME wardrive_plan_test COMMAND wardrive_plan_test)
    add_executable(wardrive_settings_test tests/wardrive_settings_test.cpp src/model/base_model.cpp src/model/geofence.cpp)
    target_include_directories(wardrive_settings_test PRIVATE src/model)
    add_test(NAME wardrive_settings_test COMMAND wardrive_settings_test)
    add_executable(geofence_test tests/geofence_test.cpp src/model/base_model.cpp src/model/geofence.cpp)
    target_include_directories(geofence_test PRIVATE src/model)
    add_test(NAME geofence_test COMMAND geofence_test)
    add_executable(map_projection_test tests/map_projection_test.cpp)
    target_include_directories(map_projection_test PRIVATE src/platform)
    add_test(NAME map_projection_test COMMAND map_projection_test)
    add_executable(map_packs_test tests/map_packs_test.cpp src/platform/map_packs.cpp)
    target_include_directories(map_packs_test PRIVATE src/platform)
    add_test(NAME map_packs_test COMMAND map_packs_test)
    add_executable(gps_log_test tests/gps_log_test.cpp src/platform/gps_log.cpp)
    target_include_directories(gps_log_test PRIVATE src/platform)
    add_test(NAME gps_log_test COMMAND gps_log_test)
    add_executable(wardrive_files_test tests/wardrive_files_test.cpp
        src/platform/wardrive_files.cpp src/platform/gps_log.cpp)
    target_include_directories(wardrive_files_test PRIVATE src/platform)
    target_compile_definitions(wardrive_files_test PRIVATE USE_DESKTOP=1)
    add_test(NAME wardrive_files_test COMMAND wardrive_files_test)
    add_executable(censor_text_test tests/censor_text_test.cpp src/model/censor_text.cpp)
    target_include_directories(censor_text_test PRIVATE src/model)
    add_test(NAME censor_text_test COMMAND censor_text_test)
    add_executable(censor_setting_test tests/censor_setting_test.cpp src/model/base_model.cpp src/model/geofence.cpp)
    target_include_directories(censor_setting_test PRIVATE src/model)
    add_test(NAME censor_setting_test COMMAND censor_setting_test)
    add_executable(fox_hunt_test tests/fox_hunt_test.cpp src/model/fox_hunt.cpp)
    target_include_directories(fox_hunt_test PRIVATE src/model)
    add_test(NAME fox_hunt_test COMMAND fox_hunt_test)
    add_executable(pcap_capture_test tests/pcap_capture_test.cpp src/platform/pcap_capture.cpp
        src/platform/raw_wifi.cpp src/platform/wifi_security.cpp src/platform/remote_id_wifi.cpp
        src/platform/pineapple_wifi.cpp
        src/platform/RemoteIdDecoder.cpp src/platform/RemoteIdModel.cpp)
    target_include_directories(pcap_capture_test PRIVATE src/platform)
    target_compile_definitions(pcap_capture_test PRIVATE USE_DESKTOP=1)
    add_test(NAME pcap_capture_test COMMAND pcap_capture_test)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(pcap_capture_lifecycle_test tests/pcap_capture_lifecycle_test.cpp
            src/platform/pcap_capture.cpp src/platform/raw_wifi.cpp src/platform/wifi_security.cpp
            src/platform/remote_id_wifi.cpp src/platform/pineapple_wifi.cpp
            src/platform/RemoteIdDecoder.cpp src/platform/RemoteIdModel.cpp)
        target_include_directories(pcap_capture_lifecycle_test PRIVATE src/platform)
        target_compile_definitions(pcap_capture_lifecycle_test PRIVATE USE_DESKTOP=0)
        target_link_libraries(pcap_capture_lifecycle_test PRIVATE Threads::Threads)
        add_test(NAME pcap_capture_lifecycle_test COMMAND pcap_capture_lifecycle_test)
    endif()
    add_executable(recon_session_test tests/recon_session_test.cpp src/platform/recon_session.cpp
        src/platform/pcap_capture.cpp src/platform/raw_wifi.cpp src/platform/wifi_security.cpp
        src/platform/remote_id_wifi.cpp src/platform/pineapple_wifi.cpp
        src/platform/RemoteIdDecoder.cpp src/platform/RemoteIdModel.cpp)
    target_include_directories(recon_session_test PRIVATE src/platform)
    target_compile_definitions(recon_session_test PRIVATE USE_DESKTOP=1)
    add_test(NAME recon_session_test COMMAND recon_session_test)
    add_executable(raw_wifi_test tests/raw_wifi_test.cpp src/platform/raw_wifi.cpp src/platform/wifi_security.cpp
        src/platform/remote_id_wifi.cpp src/platform/pineapple_wifi.cpp src/platform/RemoteIdDecoder.cpp src/platform/RemoteIdModel.cpp)
    target_include_directories(raw_wifi_test PRIVATE src/platform)
    add_test(NAME raw_wifi_test COMMAND raw_wifi_test)
    add_executable(passive_analyzers_test tests/passive_analyzers_test.cpp
        src/platform/pwnagotchi_wifi.cpp src/platform/raw_wifi.cpp src/platform/wifi_security.cpp
        src/platform/remote_id_wifi.cpp src/platform/pineapple_wifi.cpp
        src/platform/RemoteIdDecoder.cpp src/platform/RemoteIdModel.cpp)
    target_include_directories(passive_analyzers_test PRIVATE src/platform)
    add_test(NAME passive_analyzers_test COMMAND passive_analyzers_test)
    add_executable(remote_id_wifi_test tests/remote_id_wifi_test.cpp src/platform/remote_id_wifi.cpp
        src/platform/RemoteIdDecoder.cpp src/platform/RemoteIdModel.cpp src/platform/raw_wifi.cpp
        src/platform/wifi_security.cpp src/platform/pineapple_wifi.cpp)
    target_include_directories(remote_id_wifi_test PRIVATE src/platform)
    add_test(NAME remote_id_wifi_test COMMAND remote_id_wifi_test)
    add_executable(remote_id_channels_test tests/remote_id_channels_test.cpp)
    target_include_directories(remote_id_channels_test PRIVATE src/platform)
    add_test(NAME remote_id_channels_test COMMAND remote_id_channels_test)
    add_executable(remote_id_ble_test tests/remote_id_ble_test.cpp src/platform/remote_id_ble.cpp
        src/platform/RemoteIdDecoder.cpp src/platform/RemoteIdModel.cpp)
    target_include_directories(remote_id_ble_test PRIVATE src/platform)
    add_test(NAME remote_id_ble_test COMMAND remote_id_ble_test)
    add_executable(pineapple_wifi_test tests/pineapple_wifi_test.cpp src/platform/pineapple_wifi.cpp
        src/platform/raw_wifi.cpp src/platform/wifi_security.cpp src/platform/remote_id_wifi.cpp
        src/platform/RemoteIdDecoder.cpp src/platform/RemoteIdModel.cpp)
    target_include_directories(pineapple_wifi_test PRIVATE src/platform)
    add_test(NAME pineapple_wifi_test COMMAND pineapple_wifi_test)
    add_test(NAME gps_session_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/gps_session_test.py)
    add_test(NAME gnss_power_test COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/gnss_power_test.py)
    add_executable(wifi_security_test tests/wifi_security_test.cpp src/platform/wifi_security.cpp)
    add_executable(ble_classify_test tests/ble_classify_test.cpp src/platform/ble_classify.cpp)
    target_include_directories(ble_classify_test PRIVATE src/platform)
    add_test(NAME ble_classify_test COMMAND ble_classify_test)
    add_executable(ble_attack_payload_test
        tests/ble_attack_payload_test.cpp
        src/platform/ble_attack_payload.cpp
    )
    target_include_directories(ble_attack_payload_test PRIVATE src/platform)
    add_test(NAME ble_attack_payload_test COMMAND ble_attack_payload_test)
    add_executable(raw_hci_advertising_test
        tests/raw_hci_advertising_test.cpp
        src/platform/raw_hci_advertising.cpp
    )
    target_include_directories(raw_hci_advertising_test PRIVATE src/platform)
    target_compile_definitions(raw_hci_advertising_test PRIVATE USE_DESKTOP=1)
    add_test(NAME raw_hci_advertising_test COMMAND raw_hci_advertising_test)
    add_executable(raw_hci_attack_state_test tests/raw_hci_attack_state_test.cpp)
    target_include_directories(raw_hci_attack_state_test PRIVATE src/viewmodel src/platform)
    add_test(NAME raw_hci_attack_state_test COMMAND raw_hci_attack_state_test)
    add_test(NAME raw_hci_advertise_session_test
        COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/raw_hci_advertise_session_test.py)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(raw_hci_parent_lifecycle_test
            tests/raw_hci_parent_lifecycle_test.cpp
            src/platform/raw_hci_advertising.cpp
        )
        target_include_directories(raw_hci_parent_lifecycle_test PRIVATE src/platform)
        target_compile_definitions(raw_hci_parent_lifecycle_test PRIVATE USE_DESKTOP=0)
        add_test(NAME raw_hci_parent_lifecycle_test COMMAND raw_hci_parent_lifecycle_test)
    endif()
    target_include_directories(wifi_security_test PRIVATE src/platform)
    add_test(NAME wifi_security_test COMMAND wifi_security_test)
    add_executable(wireless_capabilities_test
        tests/wireless_capabilities_test.cpp
        src/platform/wireless_capabilities.cpp
    )
    target_include_directories(wireless_capabilities_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform"
    )
    add_test(NAME wireless_capabilities_test COMMAND wireless_capabilities_test)
    add_executable(wireless_adapters_test tests/wireless_adapters_test.cpp
        src/platform/wireless_adapters.cpp src/platform/wireless_capabilities.cpp)
    target_include_directories(wireless_adapters_test PRIVATE src/platform)
    add_test(NAME wireless_adapters_test COMMAND wireless_adapters_test)

    add_executable(wireless_scan_test
        tests/wireless_scan_test.cpp
        src/platform/wireless_scan.cpp
    )
    target_include_directories(wireless_scan_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform"
    )
    add_test(NAME wireless_scan_test COMMAND wireless_scan_test)

    add_executable(marauder_menu_test
        tests/marauder_menu_test.cpp
        src/model/marauder_menu.cpp
    )
    target_include_directories(marauder_menu_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/model"
    )
    add_test(NAME marauder_menu_test COMMAND marauder_menu_test)

    add_executable(dashboard_menu_layout_test
        tests/dashboard_menu_layout_test.cpp
        src/model/marauder_menu.cpp
    )
    target_include_directories(dashboard_menu_layout_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/model"
    )
    add_test(NAME dashboard_menu_layout_test COMMAND dashboard_menu_layout_test)
    add_test(NAME dashboard_menu_render_contract_test
        COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/dashboard_menu_render_contract_test.py)

    add_executable(shortcut_policy_test
        tests/shortcut_policy_test.cpp
    )
    target_include_directories(shortcut_policy_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/app"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/model"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/view"
    )
    add_test(NAME shortcut_policy_test COMMAND shortcut_policy_test)

    add_executable(system_info_test
        tests/system_info_test.cpp
        src/model/system_info_model.cpp
        src/viewmodel/display_format.cpp
    )
    target_include_directories(system_info_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/model"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/viewmodel"
    )
    add_test(NAME system_info_test COMMAND system_info_test)

    add_executable(key_hold_state_test tests/key_hold_state_test.cpp)
    target_include_directories(key_hold_state_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform"
    )
    add_test(NAME key_hold_state_test COMMAND key_hold_state_test)
endif()

# Package deb
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT USE_DESKTOP)
    add_executable(marauder_ble_hci_monitor src/platform/helpers/ble-hci-monitor.cc)
    set_target_properties(marauder_ble_hci_monitor PROPERTIES OUTPUT_NAME ble-hci-monitor)
endif()
include(cmake/cm0-package.cmake)
