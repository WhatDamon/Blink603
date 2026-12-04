cmake_minimum_required(VERSION 3.20)

include(BundleUtilities)
include("${CMAKE_CURRENT_LIST_DIR}/VerifyDeploymentTarget.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/StageGuestTools.cmake")

if(NOT BLINK_DEPLOYMENT_TARGET MATCHES "^[0-9]+(\\.[0-9]+)+$")
    message(FATAL_ERROR "Set CMAKE_OSX_DEPLOYMENT_TARGET to a numeric macOS version.")
endif()
if(NOT BLINK603_BUILD_NUMBER MATCHES "^[1-9][0-9]*(\\.[0-9]+)?(\\.[0-9]+)?$")
    message(FATAL_ERROR "BLINK603_BUILD_NUMBER must be a numeric macOS bundle version.")
endif()
file(STRINGS "${BLINK603_VERSION_FILE}" BLINK603_VERSION LIMIT_COUNT 1)

set(staging "${BLINK_BUNDLE}.stage")
set(app "${staging}/Blink603.app")
set(contents "${app}/Contents")
set(frameworks "${contents}/Frameworks")
set(resources "${contents}/Resources")
file(REMOVE_RECURSE "${staging}")
file(MAKE_DIRECTORY "${contents}/MacOS" "${frameworks}" "${resources}")
configure_file("${BLINK_BINARY}" "${contents}/MacOS/blink603" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/Info.plist.in" "${contents}/Info.plist" @ONLY)
blink603_stage_guest_tools("${resources}/GuestTools")

set(project_root "${CMAKE_CURRENT_LIST_DIR}/../..")
set(legal "${resources}/Legal")
file(MAKE_DIRECTORY "${legal}")
configure_file("${project_root}/LICENSE" "${legal}/LICENSE" COPYONLY)
configure_file("${project_root}/src/hobbit/vendor/LICENSE" "${legal}/BeBox-MIT.txt" COPYONLY)
configure_file("${project_root}/assets/fonts/Atkinson-Hyperlegible-OFL.txt"
               "${legal}/Atkinson-Hyperlegible-OFL.txt" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/THIRD-PARTY-NOTICES.md"
               "${legal}/THIRD-PARTY-NOTICES.md" COPYONLY)
file(COPY "${CMAKE_CURRENT_LIST_DIR}/licenses/" DESTINATION "${legal}")
configure_file("${CMAKE_CURRENT_LIST_DIR}/glib-macos-pipe2.patch"
               "${legal}/glib-macos-pipe2.patch" COPYONLY)

# Keep the credits readable outside the source tree.
file(READ "${project_root}/docs/ACKNOWLEDGEMENTS.md" acknowledgements)
string(REPLACE " · [Hobbit source provenance](../src/hobbit/README.md)" ""
       acknowledgements "${acknowledgements}")
string(REPLACE " · [S3 copyright notice](../src/core/s3.c)" ""
       acknowledgements "${acknowledgements}")
string(REPLACE " · [Glyph atlas details](../assets/fonts/README.md)" ""
       acknowledgements "${acknowledgements}")
string(REPLACE " [Build guide](BUILD.md)" "" acknowledgements "${acknowledgements}")
string(REPLACE "(../src/hobbit/vendor/LICENSE)" "(BeBox-MIT.txt)"
       acknowledgements "${acknowledgements}")
string(REPLACE "(../assets/fonts/Atkinson-Hyperlegible-OFL.txt)" "(Atkinson-Hyperlegible-OFL.txt)"
       acknowledgements "${acknowledgements}")
file(WRITE "${legal}/ACKNOWLEDGEMENTS.md" "${acknowledgements}")

set(icon_source "${CMAKE_CURRENT_LIST_DIR}/../../assets/icons")
set(icon_info "${staging}/IconInfo.plist")
execute_process(
    COMMAND /usr/bin/xcrun actool --compile "${resources}" --platform macosx
            --minimum-deployment-target "${BLINK_DEPLOYMENT_TARGET}" --app-icon Blink603
            --output-partial-info-plist "${icon_info}" "${icon_source}/Blink603.icon"
    RESULT_VARIABLE icon_result
    OUTPUT_QUIET
    ERROR_QUIET)
if(icon_result STREQUAL "0" AND EXISTS "${icon_info}" AND EXISTS "${resources}/Assets.car")
    execute_process(
        COMMAND /usr/bin/plutil -insert CFBundleIconName -string Blink603 "${contents}/Info.plist"
        COMMAND_ERROR_IS_FATAL ANY)
else()
    # Command Line Tools and older versions of Xcode can package the static icon.
    file(REMOVE "${resources}/Assets.car")
    message(STATUS "Using the Blink603.icns fallback because actool could not compile the icon.")
endif()
if(NOT EXISTS "${resources}/Blink603.icns" OR NOT icon_result STREQUAL "0")
    configure_file("${icon_source}/Blink603.icns" "${resources}/Blink603.icns" COPYONLY)
endif()

# sdl2-compat opens SDL3 by basename next to its own dylib at runtime.
# This dependency does not appear in the Mach-O link commands.
set(runtime_libraries "")
foreach(library IN LISTS SDL2_LIBRARIES)
    if(library MATCHES "\\.dylib$" AND EXISTS "${library}")
        file(STRINGS "${library}" sdl3_loader REGEX "^@loader_path/libSDL3\\.dylib$" LIMIT_COUNT 1)
        if(sdl3_loader)
            get_filename_component(sdl2_dir "${library}" DIRECTORY)
            find_file(sdl3_dylib libSDL3.dylib HINTS "${sdl2_dir}" "${SDL3_LIBDIR}")
            if(NOT sdl3_dylib)
                message(FATAL_ERROR "sdl2-compat requires libSDL3.dylib. Install SDL3 before packaging.")
            endif()
            configure_file("${sdl3_dylib}" "${frameworks}/libSDL3.dylib" COPYONLY)
            list(APPEND runtime_libraries "${frameworks}/libSDL3.dylib")
            break()
        endif()
    endif()
endforeach()

set(BU_CHMOD_BUNDLE_ITEMS ON)
fixup_bundle("${app}" "${runtime_libraries}" "")
verify_macos_deployment_target("${app}" "${BLINK_DEPLOYMENT_TARGET}")

file(GLOB_RECURSE dylibs LIST_DIRECTORIES FALSE "${frameworks}/*.dylib")
foreach(library IN LISTS dylibs)
    if(NOT IS_SYMLINK "${library}")
        execute_process(COMMAND /usr/bin/codesign --force --sign - "${library}" COMMAND_ERROR_IS_FATAL ANY)
    endif()
endforeach()
execute_process(COMMAND /usr/bin/codesign --force --sign - "${app}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND /usr/bin/codesign --verify --deep --strict "${app}" COMMAND_ERROR_IS_FATAL ANY)

file(REMOVE_RECURSE "${BLINK_BUNDLE}")
file(RENAME "${app}" "${BLINK_BUNDLE}")
file(REMOVE_RECURSE "${staging}")
message(STATUS "Packaged ${BLINK_BUNDLE}")
