# Минимальная версия CMake по §2 общих правил
cmake_minimum_required(VERSION 3.16)

# Название проекта и язык C++
project(lablog LANGUAGES CXX)

# Требуем стандарт C++20 без нестандартных расширений компилятора
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Опция для включения AddressSanitizer и UndefinedBehaviorSanitizer (§2 общих правил)
option(ENABLE_SANITIZERS "Enable ASan and UBSan" OFF)

# Создаём интерфейсную библиотеку (header-only), чтобы тесты подключали include/ напрямую
add_library(lablog INTERFACE)
target_include_directories(lablog INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)

# Включаем строгие предупреждения компилятора
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(lablog INTERFACE -Wall -Wextra -Wpedantic)
endif()

# Если включена опция санитайзеров — добавляем флаги компиляции и линковки
if(ENABLE_SANITIZERS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(lablog INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(lablog INTERFACE -fsanitize=address,undefined)
endif()

# Включаем поддержку CTest
enable_testing()

# Вспомогательная функция для регистрации отдельных именованных тестов (§4.1 общих правил)
function(add_lablog_test test_name source_file)
  add_executable(${test_name} ${source_file})
  target_link_libraries(${test_name} PRIVATE lablog)
  add_test(NAME ${test_name} COMMAND ${test_name})
endfunction()

# Регистрируем тест на Fletcher-32
add_lablog_test(test_fletcher32 tests/test_fletcher32.cpp)

add_lablog_test(test_journal_and_control tests/test_journal_and_control.cpp)

add_lablog_test(test_clock_summary_compact tests/test_clock_summary_compact.cpp)

add_lablog_test(test_iterators_and_range tests/test_iterators_and_range.cpp)
add_lablog_test(test_oracle_and_errors tests/test_oracle_and_errors.cpp)