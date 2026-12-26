cmake_minimum_required(VERSION 3.22)
project(quotepress VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(QUOTEPRESS_IS_TOP_LEVEL ON)
else()
    set(QUOTEPRESS_IS_TOP_LEVEL OFF)
endif()
option(QUOTEPRESS_BUILD_TESTS "Build the tests, the simulation and the benchmark" ${QUOTEPRESS_IS_TOP_LEVEL})
option(QUOTEPRESS_SANITIZE "Build the tests with the address and undefined behavior sanitizers, and asserts" OFF)
option(QUOTEPRESS_INSTALL "Install the headers and the CMake package" ${QUOTEPRESS_IS_TOP_LEVEL})

add_library(quotepress INTERFACE)
add_library(quotepress::quotepress ALIAS quotepress)
target_include_directories(quotepress INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/main/cpp>
        $<INSTALL_INTERFACE:include>)
target_compile_features(quotepress INTERFACE cxx_std_20)

if(QUOTEPRESS_INSTALL)
    include(CMakePackageConfigHelpers)
    set(PACKAGE_PATH share/cmake/quotepress)
    install(DIRECTORY src/main/cpp/ DESTINATION include FILES_MATCHING PATTERN "*.hpp")
    install(FILES LICENSE NOTICE DESTINATION share/licenses/quotepress)
    install(TARGETS quotepress EXPORT quotepressTargets)
    # There are no dependencies to find, so the targets are all that the package needs.
    install(EXPORT quotepressTargets FILE quotepressConfig.cmake NAMESPACE quotepress:: DESTINATION ${PACKAGE_PATH})
    write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/quotepressConfigVersion.cmake
            COMPATIBILITY SameMinorVersion ARCH_INDEPENDENT)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/quotepressConfigVersion.cmake DESTINATION ${PACKAGE_PATH})
endif()

if(QUOTEPRESS_BUILD_TESTS)
    set(TEST_PATH src/test/cpp/org/limitless/quotepress)
    enable_testing()
    include(FetchContent)
    FetchContent_Declare(googletest
            GIT_REPOSITORY https://github.com/google/googletest.git
            GIT_TAG        v1.16.0
            GIT_SHALLOW    TRUE)
    set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
    # As -I rather than -isystem: a GoogleTest installed in /usr/local/include would come before the latter.
    set_target_properties(gtest gtest_main PROPERTIES SYSTEM OFF INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "")
    include(GoogleTest)

    add_executable(quotepress_tests
            ${TEST_PATH}/AllMessagesTest.cpp
            ${TEST_PATH}/DrrSchedulerTest.cpp
            ${TEST_PATH}/HoldBackTest.cpp
            ${TEST_PATH}/LatestMessagesTest.cpp
            ${TEST_PATH}/OutputLimitTest.cpp
            ${TEST_PATH}/PollingTest.cpp
            ${TEST_PATH}/PopularityTest.cpp
            ${TEST_PATH}/RateLimitTest.cpp
            ${TEST_PATH}/RoundRobinTest.cpp
            ${TEST_PATH}/SchedulerTest.cpp
            ${TEST_PATH}/WheelSchedulerTest.cpp)
    target_include_directories(quotepress_tests PRIVATE src/test/cpp)
    target_link_libraries(quotepress_tests PRIVATE quotepress GTest::gtest_main)
    gtest_discover_tests(quotepress_tests)

    add_executable(quotepress_simulation ${TEST_PATH}/Simulation.cpp)
    add_executable(quotepress_book_simulation ${TEST_PATH}/BookSimulation.cpp)
    add_executable(quotepress_queue_simulation ${TEST_PATH}/QueueSimulation.cpp)
    add_executable(quotepress_warrant_simulation ${TEST_PATH}/WarrantSimulation.cpp)
    add_executable(quotepress_two_class_simulation ${TEST_PATH}/TwoClassSimulation.cpp)
    add_executable(quotepress_class_simulation ${TEST_PATH}/ClassSimulation.cpp)
    foreach(target IN ITEMS quotepress_simulation quotepress_book_simulation quotepress_queue_simulation
            quotepress_warrant_simulation quotepress_two_class_simulation quotepress_class_simulation)
        target_include_directories(${target} PRIVATE src/test/cpp)
    endforeach()
    add_executable(quotepress_example examples/prices.cpp)
    add_test(NAME example COMMAND quotepress_example)
    add_executable(quotepress_class_example examples/classes.cpp)
    add_test(NAME class_example COMMAND quotepress_class_example)
    # With made-up numbers.
    add_test(NAME measured_market
            COMMAND quotepress_simulation 1 ${CMAKE_CURRENT_SOURCE_DIR}/src/test/resources/measured.csv 20000)
    add_executable(quotepress_benchmark ${TEST_PATH}/Benchmark.cpp)
    foreach(target IN ITEMS quotepress_tests quotepress_simulation quotepress_book_simulation quotepress_queue_simulation
            quotepress_warrant_simulation quotepress_two_class_simulation quotepress_class_simulation
            quotepress_example quotepress_class_example quotepress_benchmark)
        target_link_libraries(${target} PRIVATE quotepress)
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        if(QUOTEPRESS_SANITIZE)
            target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all
                    -UNDEBUG)
            target_link_options(${target} PRIVATE -fsanitize=address,undefined)
        endif()
    endforeach()
    # GoogleTest's own headers warn with recent versions of Clang.
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag(-Wcharacter-conversion QUOTEPRESS_HAS_CHARACTER_CONVERSION)
    if(QUOTEPRESS_HAS_CHARACTER_CONVERSION)
        target_compile_options(quotepress_tests PRIVATE -Wno-character-conversion)
    endif()
endif()
