cmake_minimum_required(VERSION 3.16)
project(kama_cache_qa VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(ENABLE_TSAN "Enable ThreadSanitizer" OFF)
option(BUILD_TESTING "Build GoogleTest unit tests" ON)

find_package(Threads REQUIRED)

add_library(cache_core STATIC
    src/http_protocol.cpp
    src/http_server.cpp
)

target_include_directories(cache_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(cache_core PUBLIC Threads::Threads)

if(MSVC)
    target_compile_options(cache_core PUBLIC /W4 /WX)
else()
    target_compile_options(cache_core PUBLIC -Wall -Wextra -Werror -Wpedantic)
endif()

if(ENABLE_ASAN AND ENABLE_TSAN)
    message(FATAL_ERROR "ENABLE_ASAN and ENABLE_TSAN cannot both be ON at the same time.")
endif()

if(ENABLE_ASAN)
    target_compile_options(cache_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer -g)
    target_link_options(cache_core PUBLIC -fsanitize=address,undefined)
endif()

if(ENABLE_TSAN)
    target_compile_options(cache_core PUBLIC -fsanitize=thread -fno-omit-frame-pointer -g)
    target_link_options(cache_core PUBLIC -fsanitize=thread)
endif()

add_executable(cache_server src/main.cpp)
target_link_libraries(cache_server PRIVATE cache_core)

add_executable(cache_bench bench/cache_bench.cpp)
target_link_libraries(cache_bench PRIVATE cache_core)

if(BUILD_TESTING)
    enable_testing()
    find_package(GTest QUIET)
    if(NOT GTest_FOUND)
        include(FetchContent)
        FetchContent_Declare(
            googletest
            URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        )
        set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
        FetchContent_MakeAvailable(googletest)
    endif()

    add_executable(cache_unit_tests
        tests/test_cache_policies.cpp
        tests/test_http_protocol.cpp
    )
    target_link_libraries(cache_unit_tests PRIVATE cache_core GTest::gtest_main)

    include(GoogleTest)
    gtest_discover_tests(cache_unit_tests)
endif()
