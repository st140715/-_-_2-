cmake_minimum_required(VERSION 3.16)
project(wavebench VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(ENABLE_TSAN "Enable ThreadSanitizer" OFF)

if(ENABLE_SANITIZERS AND ENABLE_TSAN)
    message(FATAL_ERROR "ENABLE_SANITIZERS (ASan) and ENABLE_TSAN cannot be enabled simultaneously")
endif()

add_compile_options(-Wall -Wextra -Wpedantic)

if(ENABLE_SANITIZERS)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
endif()

if(ENABLE_TSAN)
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=thread)
endif()

add_library(wavebench
    src/scheme.cpp
    src/decomposition.cpp
    src/snapshot.cpp
    src/wavebench.cpp
)

target_include_directories(wavebench PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

find_package(Threads REQUIRED)
target_link_libraries(wavebench PUBLIC Threads::Threads)

enable_testing()

add_executable(unit_tests
    tests/test_wavebench.cpp
)
target_link_libraries(unit_tests PRIVATE wavebench)
add_test(NAME unit_tests COMMAND unit_tests)
