// Гарантируем однократное включение заголовка в каждую единицу трансляции
#pragma once

// Подключаем <cstdlib> для вызова std::abort() при провале проверки
#include <cstdlib>
// Подключаем <iostream> для вывода диагностического сообщения в std::cerr
#include <iostream>

// Собственный макрос проверки CHECK(cond), который работает и в Debug, и в Release (-DNDEBUG)
#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      std::cerr << "CHECK failed: " << #cond << " at " << __FILE__ << ":"      \
                << __LINE__ << '\n';                                           \
      std::abort();                                                            \
    }                                                                          \
  } while (false)
  