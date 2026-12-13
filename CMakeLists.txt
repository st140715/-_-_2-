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

add_executable(parser_tests tests/test_parser_cases.cpp)
target_link_libraries(parser_tests PRIVATE jilog)
add_test(NAME test_top_level_kinds COMMAND parser_tests test_top_level_kinds)
add_test(NAME test_numbers_variant_a2 COMMAND parser_tests test_numbers_variant_a2)
add_test(NAME test_containers_and_whitespace COMMAND parser_tests test_containers_and_whitespace)
add_test(NAME test_strings_and_escapes COMMAND parser_tests test_strings_and_escapes)
add_test(NAME test_depth_limits COMMAND parser_tests test_depth_limits)
add_test(NAME test_variant_b0_and_c3 COMMAND parser_tests test_variant_b0_and_c3)
add_test(NAME test_roundtrip_and_equality COMMAND parser_tests test_roundtrip_and_equality)
add_test(NAME test_negative_syntax COMMAND parser_tests test_negative_syntax)
add_test(NAME test_negative_numbers_and_bounds COMMAND parser_tests test_negative_numbers_and_bounds)
add_test(NAME test_utf8_and_columns COMMAND parser_tests test_utf8_and_columns)

add_executable(fuzzer_tests tests/test_bytes_and_fuzzer.cpp)
target_link_libraries(fuzzer_tests PRIVATE jilog)
add_test(NAME test_byte_convergence COMMAND fuzzer_tests test_byte_convergence)
add_test(NAME test_mini_fuzzer COMMAND fuzzer_tests test_mini_fuzzer)
