cmake_minimum_required(VERSION 3.20)

set(pr "$ENV{BLINK603_PR_NUMBER}")
if(NOT pr STREQUAL "" AND NOT pr MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "BLINK603_PR_NUMBER must be a positive integer.")
endif()

set(revision source)
set(dirty "")
if(GIT_EXECUTABLE AND EXISTS "${SOURCE_DIR}/.git")
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short=12 HEAD
                    WORKING_DIRECTORY "${SOURCE_DIR}"
                    OUTPUT_VARIABLE hash OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(hash MATCHES "^[0-9a-f]+$")
        set(revision "g${hash}")
        execute_process(COMMAND "${GIT_EXECUTABLE}" status --porcelain --untracked-files=no
                        WORKING_DIRECTORY "${SOURCE_DIR}"
                        OUTPUT_VARIABLE changes COMMAND_ERROR_IS_FATAL ANY)
        if(NOT changes STREQUAL "")
            set(dirty ".dirty")
        endif()
    endif()
endif()

set(metadata "${revision}${dirty}")
if(NOT pr STREQUAL "")
    set(metadata "pr.${pr}.${metadata}")
endif()
set(version "${BASE_VERSION}+${metadata}")

file(MAKE_DIRECTORY "${OUTPUT_DIR}")
file(CONFIGURE OUTPUT "${OUTPUT_DIR}/blink603_version.h"
     CONTENT "#define BLINK603_VERSION \"@version@\"\n" @ONLY)
file(CONFIGURE OUTPUT "${OUTPUT_DIR}/blink603-version.txt"
     CONTENT "@version@\n" @ONLY)
