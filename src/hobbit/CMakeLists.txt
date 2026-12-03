cmake_minimum_required(VERSION 3.20)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(blink603_hobbit LANGUAGES C CXX)
    include(CTest)
endif()

find_package(ZLIB REQUIRED)

set(hobbit_core vendor/src/core)
add_library(blink603_hobbit STATIC
    hobbit.cpp
    ${hobbit_core}/Log.cpp
    ${hobbit_core}/board/Scheduler.cpp
    ${hobbit_core}/bus/IoSpace.cpp
    ${hobbit_core}/bus/PhysBus.cpp
    ${hobbit_core}/hobbit/HobbitBoard.cpp
    ${hobbit_core}/hobbit/HobbitCpu.cpp
    ${hobbit_core}/hobbit/HobbitDisasm.cpp
    ${hobbit_core}/hobbit/HobbitMachine.cpp
    ${hobbit_core}/hobbit/HobbitVideo.cpp
    ${hobbit_core}/hobbit/HobbitVolume.cpp
    ${hobbit_core}/hobbit/Ncr53c94.cpp
    ${hobbit_core}/isa/Fdc82077.cpp
    ${hobbit_core}/isa/Kbc8042.cpp
    ${hobbit_core}/isa/Rtc146818.cpp
    ${hobbit_core}/isa/Uart16550.cpp
    ${hobbit_core}/pci/ScsiDevice.cpp
    ${hobbit_core}/storage/CdImage.cpp
    ${hobbit_core}/storage/Qcow2Image.cpp
    ${hobbit_core}/storage/RawImage.cpp
    ${hobbit_core}/video/VgaCore.cpp)
set_target_properties(blink603_hobbit PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
    CXX_EXTENSIONS NO)
target_include_directories(blink603_hobbit PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(blink603_hobbit PRIVATE ZLIB::ZLIB)

option(BLINK603_HOBBIT_TESTS "Build the synthetic Hobbit tests" ON)
if(BUILD_TESTING AND BLINK603_HOBBIT_TESTS)
    add_executable(blink603_hobbit_abi_tests tests/abi.c)
    target_compile_features(blink603_hobbit_abi_tests PRIVATE c_std_11)
    target_link_libraries(blink603_hobbit_abi_tests PRIVATE blink603_hobbit)
    add_test(NAME hobbit_abi COMMAND blink603_hobbit_abi_tests)

    add_executable(blink603_hobbit_core_tests tests/core.cpp)
    target_compile_features(blink603_hobbit_core_tests PRIVATE cxx_std_17)
    target_include_directories(blink603_hobbit_core_tests PRIVATE vendor/src)
    target_link_libraries(blink603_hobbit_core_tests PRIVATE blink603_hobbit)
    add_test(NAME hobbit_core COMMAND blink603_hobbit_core_tests)

    add_executable(blink603_hobbit_floppy_tests tests/floppy.cpp)
    target_compile_features(blink603_hobbit_floppy_tests PRIVATE cxx_std_17)
    target_include_directories(blink603_hobbit_floppy_tests PRIVATE vendor/src)
    target_link_libraries(blink603_hobbit_floppy_tests PRIVATE blink603_hobbit)
    add_test(NAME hobbit_floppy COMMAND blink603_hobbit_floppy_tests)

    set_tests_properties(hobbit_abi hobbit_core hobbit_floppy
        PROPERTIES LABELS unit TIMEOUT 30)
endif()
