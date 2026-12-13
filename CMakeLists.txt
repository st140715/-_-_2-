cmake_minimum_required(VERSION 3.16)
project(jilog LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Опция включения санитайзеров (требование §2 регламента курса)
option(ENABLE_SANITIZERS "Enable ASan and UBSan" OFF)
if(ENABLE_SANITIZERS)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=address,undefined)
endif()

# Наша header-only библиотека
add_library(jilog INTERFACE)
target_include_directories(jilog INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

# Тесты
enable_testing()
add_executable(unit_tests tests/test_node_writer.cpp)
target_link_libraries(unit_tests PRIVATE jilog)
add_test(NAME unit_tests COMMAND unit_tests)

add_executable(control_tests tests/test_control_docs.cpp)
target_link_libraries(control_tests PRIVATE jilog)
add_test(NAME control_doc_1 COMMAND control_tests control_doc_1)
add_test(NAME control_doc_2 COMMAND control_tests control_doc_2)
add_test(NAME golden_set COMMAND control_tests golden_set)
add_test(NAME table_100k_perf COMMAND control_tests table_100k_perf)
