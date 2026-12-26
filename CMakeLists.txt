cmake_minimum_required(VERSION 3.20)
if(CMAKE_HOST_APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(_macos_target "$ENV{MACOSX_DEPLOYMENT_TARGET}")
    if(NOT _macos_target)
        set(_macos_target 12.0)
    endif()
    set(CMAKE_OSX_DEPLOYMENT_TARGET "${_macos_target}" CACHE STRING
        "Minimum macOS deployment version" FORCE)
    unset(_macos_target)
endif()
project(blink603 VERSION 0.1.0 LANGUAGES C CXX)
set(BLINK603_BUILD_NUMBER "1" CACHE STRING "Numeric macOS bundle build number")
set(BLINK603_GUEST_TOOLS_ISO "" CACHE FILEPATH "Guest Tools ISO to include in release packages")
set(BLINK603_GUEST_TOOLS_VERSION "" CACHE STRING "Version of the Guest Tools ISO")
set(BLINK603_GUEST_TOOLS_NOTICES "" CACHE FILEPATH "Distribution notices for the Guest Tools ISO")
set(BLINK603_GUEST_TOOLS_SHA256 "" CACHE STRING "Expected SHA-256 of the Guest Tools ISO")
set(BLINK603_LINUX_PACKAGE_SUFFIX "" CACHE STRING "Suffix for an alternate Linux package build")

find_package(Git QUIET)
set(version_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
add_custom_target(blink603_version
    COMMAND ${CMAKE_COMMAND}
        "-DBASE_VERSION=${PROJECT_VERSION}"
        "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DOUTPUT_DIR=${version_dir}"
        "-DGIT_EXECUTABLE=${GIT_EXECUTABLE}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BuildVersion.cmake"
    BYPRODUCTS "${version_dir}/blink603_version.h" "${version_dir}/blink603-version.txt"
    VERBATIM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# Most guest instructions cross the CPU, bus and device translation units.
# Let the compiler inline those paths when the toolchain supports IPO.
if(NOT DEFINED CMAKE_INTERPROCEDURAL_OPTIMIZATION)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT BEBOX_IPO_SUPPORTED LANGUAGES C)
    if(BEBOX_IPO_SUPPORTED)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
    endif()
endif()

add_compile_options(-Wall -Wextra -Wno-unused-parameter)
if(APPLE)
    add_compile_options(-Werror=unguarded-availability)
endif()

# ---------------------------------------------------------------------------
# Host platform
# ---------------------------------------------------------------------------
if(NOT APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "Blink603 supports macOS and Linux")
endif()

# ---------------------------------------------------------------------------
# Platform library
# ---------------------------------------------------------------------------
add_library(bebox_platform STATIC
    src/guest_link.c
    src/platform/guest_bridge.c
    src/platform/plat_posix.c
    src/platform/screenshot_clipboard.c
    src/platform/host_fault.c
    src/platform/host_ui.c
    src/platform/video_layout.c
    src/platform/input_joystick.c
    src/platform/net_nat.c
    src/platform/serial_backend.c
    src/platform/wav.c
    src/config/bebox_cfg.c
    src/config/machine_setup.c
    src/config/instances.c
    src/config/guest_tools.c
    src/disk/disk.c
    src/disk/export.c
    src/disk/bfs.c
    src/disk/early_be.c
    src/disk/cdscan.c
    src/cpu/ppc_disasm.c
    src/cpu/ppc603.c
    src/core/bus.c
    src/core/dma.c
    src/core/fdc.c
    src/core/gameport.c
    src/core/rtc.c
    src/core/kbc.c
    src/core/cs4231.c
    src/core/ne2000.c
    src/core/share.c
    src/core/share_fat16.c
    src/core/pci.c
    src/core/scsi.c
    src/core/pic.c
    src/core/irq.c
    src/core/pit.c
    src/core/machine.c
    src/core/native_state.c
    src/core/ide.c
    src/core/vga.c
    src/core/s3.c
    src/core/voodoo.c
    src/core/bbvideo.c
    src/core/uart.c
    src/core/pef.c
    src/core/pef_load.c
    src/core/pef_unpack.c
)
target_include_directories(bebox_platform PUBLIC src)
target_include_directories(bebox_platform PRIVATE "${version_dir}")
add_dependencies(bebox_platform blink603_version)
find_package(Threads REQUIRED)
target_link_libraries(bebox_platform PUBLIC Threads::Threads m)

# ---------------------------------------------------------------------------
# SDL3 provides windows, audio, and input. Builds without SDL3 retain the headless backend.
# ---------------------------------------------------------------------------
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(SDL3 QUIET IMPORTED_TARGET sdl3>=3.2)
    pkg_check_modules(SLIRP QUIET IMPORTED_TARGET slirp>=4.7)
endif()
if(SLIRP_FOUND)
    target_link_libraries(bebox_platform PUBLIC PkgConfig::SLIRP)
    target_compile_definitions(bebox_platform PUBLIC BEBOX_HAVE_SLIRP=1)
    message(STATUS "libslirp ${SLIRP_VERSION}: user-mode NAT available")
else()
    message(STATUS "libslirp not found: install libslirp development files to enable NAT")
endif()
if(SDL3_FOUND)
    message(STATUS "SDL3 ${SDL3_VERSION} found: window, audio, and input enabled")
    find_package(ZLIB REQUIRED)
    target_link_libraries(bebox_platform PUBLIC PkgConfig::SDL3 PRIVATE ZLIB::ZLIB)
    target_compile_definitions(bebox_platform PUBLIC BEBOX_HAVE_SDL3=1)
    set(_window_icon "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/Blink603.bmp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_window_icon}")
    file(READ "${_window_icon}" _icon_bytes HEX)
    string(REGEX REPLACE "(................................)" "\\1\n" _icon_bytes "${_icon_bytes}")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " _icon_bytes "${_icon_bytes}")
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/blink603_window_icon.inc"
         CONTENT "${_icon_bytes}\n" @ONLY)
    if(APPLE)
        enable_language(OBJC)
        find_library(BEBOX_APPKIT AppKit REQUIRED)
        find_library(BEBOX_CORETEXT CoreText REQUIRED)
        target_compile_definitions(bebox_platform PUBLIC BEBOX_HAVE_SYSTEM_TEXT=1)
        target_sources(bebox_platform PRIVATE src/platform/app_menu_macos.m
            src/platform/window_macos.m src/platform/file_picker_macos.m src/platform/system_text_macos.m)
        set_source_files_properties(src/platform/app_menu_macos.m src/platform/window_macos.m
            src/platform/file_picker_macos.m src/platform/system_text_macos.m
            PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        target_link_libraries(bebox_platform PRIVATE "${BEBOX_APPKIT}" "${BEBOX_CORETEXT}")
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        pkg_check_modules(PANGO QUIET IMPORTED_TARGET pangocairo)
        if(PANGO_FOUND)
            target_sources(bebox_platform PRIVATE src/platform/system_text_linux.c)
            target_compile_definitions(bebox_platform PUBLIC BEBOX_HAVE_SYSTEM_TEXT=1)
            target_link_libraries(bebox_platform PRIVATE PkgConfig::PANGO)
        else()
            message(STATUS "PangoCairo not found: building with the embedded ASCII font")
        endif()
        pkg_check_modules(X11 QUIET IMPORTED_TARGET x11)
        if(X11_FOUND)
            target_link_libraries(bebox_platform PRIVATE PkgConfig::X11)
            target_compile_definitions(bebox_platform PRIVATE BEBOX_HAVE_X11=1)
        endif()
        pkg_check_modules(GIO QUIET IMPORTED_TARGET gio-2.0>=2.52)
        if(GIO_FOUND)
            target_sources(bebox_platform PRIVATE src/platform/file_picker_portal.c)
            target_compile_definitions(bebox_platform PRIVATE BLINK603_HAVE_FILE_PORTAL=1)
            target_link_libraries(bebox_platform PRIVATE PkgConfig::GIO)
        endif()
    endif()
else()
    message(STATUS "SDL3 3.2+ not found: building the headless backend")
endif()

# ---------------------------------------------------------------------------
# Executable
# ---------------------------------------------------------------------------
add_executable(blink603
    src/main.c
    src/runtime/statistics.c
    src/runtime/session.c
    src/runtime/checkpoint.c
    src/platform/hobbit_run.c
)
target_include_directories(blink603 PRIVATE "${version_dir}")
add_dependencies(blink603 blink603_version)
include(CTest)
add_subdirectory(src/hobbit)
target_link_libraries(bebox_platform PRIVATE blink603_hobbit)
target_link_libraries(blink603 PRIVATE bebox_platform)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_custom_target(guest_tools_resources
        COMMAND ${CMAKE_COMMAND}
            "-DBLINK603_GUEST_TOOLS_ISO=${BLINK603_GUEST_TOOLS_ISO}"
            "-DBLINK603_GUEST_TOOLS_VERSION=${BLINK603_GUEST_TOOLS_VERSION}"
            "-DBLINK603_GUEST_TOOLS_NOTICES=${BLINK603_GUEST_TOOLS_NOTICES}"
            "-DBLINK603_GUEST_TOOLS_SHA256=${BLINK603_GUEST_TOOLS_SHA256}"
            "-DBLINK603_GUEST_TOOLS_DEST=$<TARGET_FILE_DIR:blink603>/share/blink603/guest-tools"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/StageGuestTools.cmake"
        DEPENDS blink603
        VERBATIM)
    if(SDL3_FOUND)
        set(_linux_arch "${CMAKE_SYSTEM_PROCESSOR}")
        if(_linux_arch MATCHES "^(amd64|AMD64)$")
            set(_linux_arch x86_64)
        elseif(_linux_arch STREQUAL "arm64")
            set(_linux_arch aarch64)
        endif()
        add_custom_target(linux_package
            COMMAND ${CMAKE_COMMAND}
                "-DBLINK_BINARY=$<TARGET_FILE:blink603>"
                "-DBLINK603_VERSION_FILE=${version_dir}/blink603-version.txt"
                "-DBLINK_LINUX_OUTPUT=$<TARGET_FILE_DIR:blink603>"
                "-DBLINK_LINUX_ARCH=${_linux_arch}${BLINK603_LINUX_PACKAGE_SUFFIX}"
                "-DBLINK603_GUEST_TOOLS_ISO=${BLINK603_GUEST_TOOLS_ISO}"
                "-DBLINK603_GUEST_TOOLS_VERSION=${BLINK603_GUEST_TOOLS_VERSION}"
                "-DBLINK603_GUEST_TOOLS_NOTICES=${BLINK603_GUEST_TOOLS_NOTICES}"
                "-DBLINK603_GUEST_TOOLS_SHA256=${BLINK603_GUEST_TOOLS_SHA256}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/Bundle.cmake"
            DEPENDS blink603
            VERBATIM)
    endif()
endif()

if(APPLE AND SDL3_FOUND AND SLIRP_FOUND)
    target_link_options(blink603 PRIVATE "LINKER:-headerpad_max_install_names")
    add_custom_target(macos_app
        COMMAND ${CMAKE_COMMAND}
            "-DBLINK_BINARY=$<TARGET_FILE:blink603>"
            "-DBLINK_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
            "-DBLINK603_BUILD_NUMBER=${BLINK603_BUILD_NUMBER}"
            "-DBLINK603_BASE_VERSION=${PROJECT_VERSION}"
            "-DBLINK603_VERSION_FILE=${version_dir}/blink603-version.txt"
            "-DBLINK_BUNDLE=$<TARGET_FILE_DIR:blink603>/Blink603.app"
            "-DBLINK603_GUEST_TOOLS_ISO=${BLINK603_GUEST_TOOLS_ISO}"
            "-DBLINK603_GUEST_TOOLS_VERSION=${BLINK603_GUEST_TOOLS_VERSION}"
            "-DBLINK603_GUEST_TOOLS_NOTICES=${BLINK603_GUEST_TOOLS_NOTICES}"
            "-DBLINK603_GUEST_TOOLS_SHA256=${BLINK603_GUEST_TOOLS_SHA256}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/packaging/macos/Bundle.cmake"
        DEPENDS blink603
        VERBATIM)
elseif(APPLE)
    add_custom_target(macos_app
        COMMAND ${CMAKE_COMMAND} -E echo "Blink603.app requires SDL3 3.2+ and libslirp 4.7+."
        COMMAND ${CMAKE_COMMAND} -E false
        VERBATIM)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
