cmake_minimum_required(VERSION 3.20)

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/StageGuestTools.cmake")

if(NOT BLINK603_GUEST_TOOLS_ISO)
    message(FATAL_ERROR "The Linux desktop package requires a Guest Tools ISO.")
endif()
string(LENGTH "${BLINK603_GUEST_TOOLS_SHA256}" hash_length)
if(NOT hash_length EQUAL 64 OR NOT BLINK603_GUEST_TOOLS_SHA256 MATCHES "^[0-9A-Fa-f]+$")
    message(FATAL_ERROR "The Linux desktop package requires the Guest Tools ISO SHA-256.")
endif()
file(STRINGS "${BLINK603_VERSION_FILE}" version LIMIT_COUNT 1)
if(NOT version MATCHES "^[A-Za-z0-9][A-Za-z0-9.+_-]*$" OR
   NOT BLINK_LINUX_ARCH MATCHES "^[A-Za-z0-9][A-Za-z0-9._-]*$")
    message(FATAL_ERROR "The Linux package requires a valid version and architecture.")
endif()

set(name "Blink603-${version}-linux-${BLINK_LINUX_ARCH}")
set(archive "${BLINK_LINUX_OUTPUT}/${name}.tar.gz")
set(staging "${BLINK_LINUX_OUTPUT}/${name}.stage")
set(bundle "${staging}/${name}")
set(project_root "${CMAKE_CURRENT_LIST_DIR}/../..")
set(legal "${bundle}/share/doc/blink603")

file(REMOVE_RECURSE "${staging}")
blink603_stage_guest_tools("${bundle}/share/blink603/guest-tools")
configure_file("${BLINK_BINARY}" "${bundle}/bin/blink603" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/README.txt" "${bundle}/README.txt" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/blink603.desktop"
               "${bundle}/share/applications/blink603.desktop" COPYONLY)
configure_file("${project_root}/assets/icons/Blink603.svg"
               "${bundle}/share/icons/hicolor/scalable/apps/blink603.svg" COPYONLY)
configure_file("${project_root}/LICENSE" "${legal}/LICENSE" COPYONLY)
configure_file("${project_root}/src/hobbit/vendor/LICENSE" "${legal}/BeBox-MIT.txt" COPYONLY)
configure_file("${project_root}/assets/fonts/Atkinson-Hyperlegible-OFL.txt"
               "${legal}/Atkinson-Hyperlegible-OFL.txt" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/THIRD-PARTY-NOTICES.md"
               "${legal}/THIRD-PARTY-NOTICES.md" COPYONLY)

file(READ "${project_root}/docs/ACKNOWLEDGEMENTS.md" acknowledgements)
string(REPLACE " · [Hobbit source provenance](../src/hobbit/README.md)" "" acknowledgements "${acknowledgements}")
string(REPLACE " · [S3 copyright notice](../src/core/s3.c)" "" acknowledgements "${acknowledgements}")
string(REPLACE " · [Glyph atlas](../assets/fonts/README.md)" "" acknowledgements "${acknowledgements}")
string(REPLACE "(../assets/fonts/Atkinson-Hyperlegible-OFL.txt)" "(Atkinson-Hyperlegible-OFL.txt)"
       acknowledgements "${acknowledgements}")
file(WRITE "${legal}/ACKNOWLEDGEMENTS.md" "${acknowledgements}")

execute_process(COMMAND "${CMAKE_COMMAND}" -E tar czf "${staging}/package.tar.gz" "${name}"
                WORKING_DIRECTORY "${staging}" COMMAND_ERROR_IS_FATAL ANY)
file(RENAME "${staging}/package.tar.gz" "${archive}")
file(REMOVE_RECURSE "${staging}")
message(STATUS "Packaged ${archive}")
