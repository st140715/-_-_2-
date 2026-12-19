#include "test_utils.hpp"
#include "jilog.hpp"
#include <iostream>
#include <random>
#include <string>
#include <vector>

using namespace jilog;

// §6.2: Эталонные таблицы байтов (20 случаев: вход -> точные байты выхода или координата ошибки)
void test_byte_convergence() {
  reader r;
  writer w;

  struct valid_case {
    std::string input;
    std::string expected_bytes;
  };

  // 12 валидных случаев с ручной побайтовой проверкой (UTF-8, эскейпы, числа A=2)
  std::vector<valid_case> valid_cases = {
      {"null", "null"},
      {"true", "true"},
      {"false", "false"},
      {"0", "0"},         // Целый ноль парсится как целое число -> выводится без точки "0"
      {"-0", "0"},        // Целый минус ноль -> нормируется в целый "0"
      {"0.0", "0.0"},     // Дробный ноль (double) -> формат A=2 без нулевой экспоненты e+0
      {"-0.0", "0.0"},    // Дробный минус ноль (double) -> нормируется в "0.0"
      {"1.5", "1.5"},     // Дробное число с нулевой степенью -> теперь "1.5" вместо старого "1.5e+0"
      {"25.0", "2.5e+1"}, // Дробное число с ненулевой степенью -> экспонента e+1 сохраняется
      // é = C3 A9 в UTF-8 (правило D=0 сохраняет байты как есть)
      {"\"\xC3\xA9\"", "\"\xC3\xA9\""},
      {"\"\\u00e9\"", "\"\xC3\xA9\""},
      // ° = C2 B0 в UTF-8
      {"\"\\u00b0C\"", "\"\xC2\xB0" "C\""},
      // 😀 = F0 9F 98 80 в UTF-8 (из суррогатной пары)
      {"\"\\uD83D\\uDE00\"", "\"\xF0\x9F\x98\x80\""},
      // Управляющий символ U+0001 -> \u0001
      {"\"\\u0001\"", "\"\\u0001\""}
  };

  for (const auto& tc : valid_cases) {
    std::string out = w.dump(r.parse(tc.input));
    CHECK(out == tc.expected_bytes);
  }

  struct error_case {
    std::string input;
    std::size_t line;
    std::size_t col;
  };

  // 8 эталонных ошибочных случаев с побайтовым подсчётом кодовых позиций
  std::vector<error_case> error_cases = {
      {"[\"\xC3\xA9\", @]", 1, 7},         // é (2 байта) = 1 столбец -> '@' на 7-м столбце (ещё пробел)
      {"[\"\xF0\x9F\x98\x80\", @]", 1, 7}, // 😀 (4 байта) = 1 столбец -> '@' на 7-м столбце (ещё пробел)
      {"\"\xC3\"", 1, 2},                  // Обрезка 2-байтового UTF-8
      {"\"\xE2\x82\"", 1, 2},              // Обрезка 3-байтового UTF-8 (€)
      {"\"\xF0\x9F\x98\"", 1, 2},          // Обрезка 4-байтового UTF-8
      {"\xFF", 1, 1},                      // Недопустимый стартовый байт 0xFF
      {"\x80", 1, 1},                      // Одиночный байт продолжения 0x80
      {"{\n  a: 1,\n  b: @\n}", 3, 6}      // Многострочная координата с bare keys
  };

  for (const auto& ec : error_cases) {
    bool caught = false;
    try {
      (void)r.parse(ec.input);
    } catch (const syntax_error& e) {
      caught = true;
      CHECK(e.where().line == ec.line);
      CHECK(e.where().column == ec.col);
    }
    CHECK(caught);
  }
}

// §6.3: Мини-фаззер на 10 000 мутаций валидного ЖИ-1 под ASan/UBSan (контракт C9)
void test_mini_fuzzer() {
  std::string seed =
      "{sensor_1: \"t-04 \\u00b0C \\uD83D\\uDE00\", "
      "vals: [0, -0, 123, 4.5e-2, null, true, false], "
      "nested: {a: [1, [2, [3]]]}}";

  std::mt19937 rng(42); // Фиксированный seed для воспроизводимости
  reader r;
  writer w;

  for (int iter = 0; iter < 10000; ++iter) {
    std::string mutated = seed;
    if (!mutated.empty()) {
      int op = rng() % 4;
      std::size_t pos = rng() % mutated.size();
      if (op == 0) {
        // 1. Вырезание случайного байта
        mutated.erase(pos, 1);
      } else if (op == 1) {
        // 2. Вставка случайного байта (включая битый UTF-8 и управляющие коды)
        mutated.insert(pos, 1, static_cast<char>(rng() % 256));
      } else if (op == 2) {
        // 3. Дублирование случайного фрагмента
        std::size_t len = std::min<std::size_t>(1 + (rng() % 8), mutated.size() - pos);
        mutated.insert(pos, mutated.substr(pos, len));
      } else {
        // 4. Обрыв строки
        mutated.resize(pos);
      }
    }

    // Инвариант C9: либо корректный узел (и успешный dump), либо syntax_error. Никаких падений/утечек!
    try {
      node n = r.parse(mutated);
      std::string out = w.dump(n);
      (void)out;
    } catch (const jilog::error&) {
      // Ожидаемое исключение нашей библиотеки
    }
  }
}

int main(int argc, char** argv) {
  if (argc < 2) return 1;
  std::string name = argv[1];
  if (name == "test_byte_convergence") test_byte_convergence();
  else if (name == "test_mini_fuzzer") test_mini_fuzzer();
  else return 1;
  return 0;
}

