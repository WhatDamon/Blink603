set(unit_tests
    audio audio_chain bbvideo bfs bfs_modslot bfs_module bootparams bus cfg
    cliwiring cpu cs4231 devwin disasm disk dma_audio ear fdc frame gameport guest_bridge guest_link guest_tools
    host_joystick ide iolog irq irqlog kbc keys machine machine_setup mailbox
    ne2000 ne2000_net nodev pci pcilog pef pef_load pef_unpack pic pit plat
    s3 scsi segment_addr serial_backend share spin tlb uart vga voodoo wav
)
foreach(name IN LISTS unit_tests)
    add_executable(test_${name} unit/test_${name}.c)
    target_link_libraries(test_${name} PRIVATE bebox_platform)
    add_test(NAME ${name} COMMAND test_${name})
endforeach()
set_tests_properties(${unit_tests} PROPERTIES LABELS unit TIMEOUT 30)
# Keep each large machine fixture on its own stack frame, including under ASan.
target_compile_options(test_machine PRIVATE -fno-inline-functions)
if(SDL3_FOUND)
    target_link_libraries(test_plat PRIVATE ZLIB::ZLIB)
endif()

add_executable(test_checkpoint unit/test_checkpoint.c ../src/runtime/checkpoint.c)
target_include_directories(test_checkpoint PRIVATE ../src)
add_test(NAME checkpoint COMMAND test_checkpoint)
set_tests_properties(checkpoint PROPERTIES LABELS unit TIMEOUT 30)

add_test(NAME audio_unavailable COMMAND test_audio --unavailable)
set_tests_properties(audio_unavailable PROPERTIES LABELS unit TIMEOUT 30
    ENVIRONMENT "SDL_AUDIO_DRIVER=blink603-test-no-driver")
set_tests_properties(host_joystick PROPERTIES SKIP_RETURN_CODE 77)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_tests_properties(audio plat PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
    set_tests_properties(kbc PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=dummy")
endif()

find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
if(NOT Python3_Interpreter_FOUND)
    message(STATUS "Python 3.8+ not found: integration tests are disabled")
    return()
endif()

add_test(NAME guest_tools_packaging
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/integration/guest_tools_packaging_test.py"
        "${CMAKE_COMMAND}" "${PROJECT_SOURCE_DIR}")
set_tests_properties(guest_tools_packaging PROPERTIES LABELS integration TIMEOUT 30)

function(blink_integration_test name script)
    add_test(NAME ${name} COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/integration/${script}_test.py"
        $<TARGET_FILE:blink603> ${ARGN})
    set_tests_properties(${name} PROPERTIES LABELS integration TIMEOUT 60 SKIP_RETURN_CODE 77)
endfunction()

blink_integration_test(cdextract cdextract $<TARGET_FILE:test_machine_setup>)
foreach(name early_be config_start dumpat hobbit native_suspend
             ne2000_io rtc share_ata vga_retrace wav_record)
    blink_integration_test(${name} ${name})
endforeach()
set_tests_properties(hobbit PROPERTIES TIMEOUT 100)

add_executable(host_fault_probe support/host_fault_probe.c)
target_link_libraries(host_fault_probe PRIVATE bebox_platform)
blink_integration_test(host_fault host_fault $<TARGET_FILE:host_fault_probe>)

blink_integration_test(serial_guest host_backends serial)
set(nat_args)
if(SLIRP_FOUND)
    blink_integration_test(nat_guest host_backends nat)
else()
    list(APPEND nat_args --no-slirp)
endif()
add_test(NAME net_nat COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/integration/nat_test.py" ${nat_args})
set_tests_properties(net_nat PROPERTIES LABELS integration TIMEOUT 60
    ENVIRONMENT "CC=${CMAKE_C_COMPILER}")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND SDL3_FOUND)
    blink_integration_test(sdl_file_picker_x11 sdl_file_picker)
    set_tests_properties(sdl_file_picker_x11 PROPERTIES LABELS "integration;x11")
    blink_integration_test(instance_manager_offline_x11 instance_manager
        --offline $<TARGET_FILE:test_machine_setup>)
    set_tests_properties(instance_manager_offline_x11 PROPERTIES
        LABELS "integration;x11" TIMEOUT 120 ENVIRONMENT "DBUS_SESSION_BUS_ADDRESS=disabled:;SDL_FILE_DIALOG_DRIVER=portal")
endif()

set(BLINK603_TEST_DISK "" CACHE FILEPATH "User-supplied installed BeOS PowerPC disk image for guest tests")
set(BLINK603_VOODOO_TEST_ISO "" CACHE FILEPATH "Full Guest Tools ISO for the Voodoo media tests")
if(BLINK603_VOODOO_TEST_ISO AND
   (NOT EXISTS "${BLINK603_VOODOO_TEST_ISO}" OR IS_DIRECTORY "${BLINK603_VOODOO_TEST_ISO}"))
    message(FATAL_ERROR "BLINK603_VOODOO_TEST_ISO must point to an existing ISO file")
endif()

set(BLINK603_DR8_TEST_DISK "" CACHE FILEPATH "Installed DR8 disk with the Metrowerks development tools")
set(BLINK603_DR8_TEST_ROM "" CACHE PATH "BeBox firmware directory for DR8")
add_executable(guest_daemon_probe EXCLUDE_FROM_ALL support/guest_daemon_probe.c)
target_link_libraries(guest_daemon_probe PRIVATE bebox_platform)
if(BLINK603_DR8_TEST_DISK AND BLINK603_DR8_TEST_ROM)
    set_target_properties(guest_daemon_probe PROPERTIES EXCLUDE_FROM_ALL FALSE)
    blink_integration_test(dr8_tools dr8_tools "${BLINK603_DR8_TEST_DISK}"
        "${BLINK603_DR8_TEST_ROM}" $<TARGET_FILE:guest_daemon_probe>)
    set_tests_properties(dr8_tools PROPERTIES LABELS "integration;media" TIMEOUT 1200)
endif()

set(BLINK603_R3_TEST_DISK "" CACHE FILEPATH "Installed BeOS R3 PowerPC disk for Direct Boot")
if(BLINK603_R3_TEST_DISK)
    if(NOT EXISTS "${BLINK603_R3_TEST_DISK}" OR IS_DIRECTORY "${BLINK603_R3_TEST_DISK}")
        message(FATAL_ERROR "BLINK603_R3_TEST_DISK must point to an existing disk image")
    endif()
    blink_integration_test(desktop_r3 desktop_boot "${BLINK603_R3_TEST_DISK}" r3)
    set_tests_properties(desktop_r3 PROPERTIES LABELS "integration;media" TIMEOUT 300)
endif()

set(BLINK603_R3_TEST_CD "" CACHE FILEPATH "BeOS R3 hybrid installation CD")
set(BLINK603_R3_TEST_ROM "" CACHE PATH "BeBox firmware directory for R3 tests")
if(BLINK603_R3_TEST_CD AND BLINK603_R3_TEST_ROM AND BLINK603_VOODOO_TEST_ISO)
    set(r3_media "${BLINK603_R3_TEST_CD}" "${BLINK603_R3_TEST_ROM}" "${BLINK603_VOODOO_TEST_ISO}")
    blink_integration_test(voodoo_r3_1tmu voodoo_r3 ${r3_media} -voodoo1tmu)
    blink_integration_test(voodoo_r3_2tmu voodoo_r3 ${r3_media} -voodoo)
    set_tests_properties(voodoo_r3_1tmu voodoo_r3_2tmu PROPERTIES
        TIMEOUT 1050 LABELS "integration;media")
endif()

function(blink_voodoo_guest_tests disk suffix release)
    blink_integration_test(voodoo_guest_clear${suffix} voodoo_guest "${disk}"
        "${BLINK603_VOODOO_TEST_ISO}" test00 -voodoo1tmu "${release}")
    blink_integration_test(voodoo_guest_texture${suffix} voodoo_guest "${disk}"
        "${BLINK603_VOODOO_TEST_ISO}" test17 -voodoo "${release}")
    set_tests_properties(voodoo_guest_clear${suffix} voodoo_guest_texture${suffix} PROPERTIES
        LABELS "integration;media" TIMEOUT 240)
    blink_integration_test(voodoo_guest_recovery${suffix} voodoo_guest "${disk}"
        "${BLINK603_VOODOO_TEST_ISO}" recovery -voodoo1tmu "${release}")
    blink_integration_test(voodoo_guest_mesa${suffix} voodoo_guest "${disk}"
        "${BLINK603_VOODOO_TEST_ISO}" teapot -voodoo "${release}")
    set_tests_properties(voodoo_guest_recovery${suffix} voodoo_guest_mesa${suffix} PROPERTIES
        LABELS "integration;media" TIMEOUT 420)
endfunction()

set(BLINK603_R4_TEST_DISK "" CACHE FILEPATH "BeOS R4 PowerPC disk for Voodoo tests")
if(BLINK603_R4_TEST_DISK AND BLINK603_VOODOO_TEST_ISO)
    blink_voodoo_guest_tests("${BLINK603_R4_TEST_DISK}" "_r4" R4)
endif()

if(BLINK603_TEST_DISK)
    if(NOT EXISTS "${BLINK603_TEST_DISK}" OR IS_DIRECTORY "${BLINK603_TEST_DISK}")
        message(FATAL_ERROR "BLINK603_TEST_DISK must point to an existing disk image")
    endif()
    blink_integration_test(partition_boot partition_boot "${BLINK603_TEST_DISK}")
    set_tests_properties(partition_boot PROPERTIES LABELS "integration;media" TIMEOUT 180)

    foreach(mode cli config suspend ide reboot ide-reboot)
        if(mode STREQUAL "cli")
            set(name desktop_boot)
        else()
            string(REPLACE "-" "_" suffix "${mode}")
            set(name desktop_${suffix})
        endif()
        blink_integration_test(${name} desktop_boot "${BLINK603_TEST_DISK}" "${mode}")
        set_tests_properties(${name} PROPERTIES LABELS "integration;media" TIMEOUT 300)
    endforeach()
    blink_integration_test(guest_share guest_share "${BLINK603_TEST_DISK}")
    set_tests_properties(guest_share PROPERTIES LABELS "integration;media" TIMEOUT 300)

    if(BLINK603_VOODOO_TEST_ISO)
        blink_voodoo_guest_tests("${BLINK603_TEST_DISK}" "" R4.5.2)
    endif()

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND SDL3_FOUND)
        foreach(name hardware_settings instance_manager)
            blink_integration_test(${name}_x11 ${name} "${BLINK603_TEST_DISK}")
            set_tests_properties(${name}_x11 PROPERTIES LABELS "integration;media;x11" TIMEOUT 180
                ENVIRONMENT "DBUS_SESSION_BUS_ADDRESS=disabled:;SDL_FILE_DIALOG_DRIVER=portal")
        endforeach()
    endif()
endif()

set(BLINK603_R503_TEST_DISK "" CACHE FILEPATH "User-supplied installed BeOS R5.0.3 PowerPC disk image")
if(BLINK603_R503_TEST_DISK)
    if(NOT EXISTS "${BLINK603_R503_TEST_DISK}" OR IS_DIRECTORY "${BLINK603_R503_TEST_DISK}")
        message(FATAL_ERROR "BLINK603_R503_TEST_DISK must point to an existing disk image")
    endif()
    blink_integration_test(desktop_r503 desktop_boot "${BLINK603_R503_TEST_DISK}" r503)
    set_tests_properties(desktop_r503 PROPERTIES LABELS "integration;media" TIMEOUT 300)
    if(BLINK603_VOODOO_TEST_ISO)
        if(BLINK603_TEST_DISK)
            set_target_properties(guest_daemon_probe PROPERTIES EXCLUDE_FROM_ALL FALSE)
            blink_integration_test(guest_daemon_r503 guest_daemon "${BLINK603_TEST_DISK}"
                "${BLINK603_R503_TEST_DISK}" "${BLINK603_VOODOO_TEST_ISO}" $<TARGET_FILE:guest_daemon_probe>)
            set_tests_properties(guest_daemon_r503 PROPERTIES LABELS "integration;media" TIMEOUT 690)
        endif()
        blink_voodoo_guest_tests("${BLINK603_R503_TEST_DISK}" "_r503" R5.0.3)
    endif()
endif()
