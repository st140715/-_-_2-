#include "jilog.hpp"
#include <cassert>
#include <cmath>
#include <iostream>
#include <sstream>
#include <string>

using namespace jilog;

// Вспомогательная проверка, что парсинг кидает syntax_error с точной координатой и шаблоном §4.8
void expect_syntax_err(std::string_view input, std::size_t exp_line, std::size_t exp_col) {
  bool caught = false;
  try {
    reader r;
    (void)r.parse(input);
  } catch (const syntax_error& e) {
    caught = true;
    assert(e.where().line == exp_line);
    assert(e.where().column == exp_col);
    std::string msg = e.what();
    std::string prefix = "ЖИ-1: строка " + std::to_string(exp_line) +
                         ", столбец " + std::to_string(exp_col) + ": ";
    assert(msg.find(prefix) == 0);
    // По §4.8 сообщение обязано содержать слово "ожидался" или "недопустим"
    assert(msg.find("ожидал") != std::string::npos ||
           msg.find("недопустим") != std::string::npos);
  }
  assert(caught);
}

// Тест 6.1.1: все 6 типов узлов на верхнем уровне + parse_stream
void test_top_level_kinds() {
  reader r;
  assert(r.parse("null").is_blank());
  assert(r.parse("true").as_flag() == true);
  assert(r.parse("false").as_flag() == false);
  assert(r.parse("42").as_int() == 42);
  assert(r.parse("\"hello\"").as_text() == "hello");
  assert(r.parse("[1, 2]").is_list());
  assert(r.parse("{\"k\": 1}").is_table());

  std::istringstream ss("{\"stream\": true}");
  assert(r.parse_stream(ss)["stream"].as_flag() == true);
}

// Тест 6.1.2 & 6.1.23: числа по правилу варианта A = 2 (целые, экспонента, -0 -> 0)
void test_numbers_variant_a2() {
  reader r;
  writer w;

  // Целые числа (включая -0 -> 0 по правилу A = 2)
  assert(r.parse("0").is_int() && r.parse("0").as_int() == 0);
  assert(r.parse("-0").is_int() && r.parse("-0").as_int() == 0);
  assert(w.dump(r.parse("-0")) == "0");
  assert(r.parse("-123").as_int() == -123);

  // Вещественные числа -> всегда в экспоненциальной форме при записи (A = 2)
  assert(!r.parse("0.5").is_int());
  assert(w.dump(r.parse("0.5")) == "5.0e-1");
  assert(w.dump(r.parse("25.0")) == "2.5e+1");
  assert(w.dump(r.parse("2.50e1")) == "2.5e+1");
  assert(w.dump(r.parse("1e+3")) == "1.0e+3");
  assert(w.dump(r.parse("1E-10")) == "1.0e-10");

  // Целое за пределами int64_t переходит в double (§4.3)
  node big = r.parse("99999999999999999999999");
  assert(!big.is_int() && big.is_number());
}

// Тест 6.1.3 & 6.1.8: пустые контейнеры, список из 1 элемента, пробелы CR LF
void test_containers_and_whitespace() {
  reader r;
  assert(r.parse(" \t\r\n [ \r\n ] \r\n ").size() == 0);
  assert(r.parse(" { } ").size() == 0);
  node single = r.parse("[\r\n  99\r\n]");
  assert(single.size() == 1 && single[0].as_int() == 99);
}

// Тест 6.1.4 & 6.1.5 & 6.1.6: эскейпы, суррогатные пары, \u0000 и LF внутри строки
void test_strings_and_escapes() {
  reader r;
  writer w;

  // Все базовые эскейпы
  node esc = r.parse("\"\\b\\f\\n\\r\\t\\\"\\\\\\/\"");
  assert(esc.as_text() == "\b\f\n\r\t\"\\/");
  // При записи '/' не эскейпится (§4.6.1)
  assert(w.dump(esc) == "\"\\b\\f\\n\\r\\t\\\"\\\\/\"");

  // \u0041 -> 'A'
  assert(r.parse("\"\\u0041\"").as_text() == "A");

  // Суррогатная пара \uD83D\uDE00 -> эмодзи 😀 (F0 9F 98 80 в UTF-8)
  node emoji = r.parse("\"\\uD83D\\uDE00\"");
  assert(emoji.as_text() == "\xF0\x9F\x98\x80");
  // По правилу D = 0 выводится как сырой UTF-8 без \uXXXX
  assert(w.dump(emoji) == "\"\xF0\x9F\x98\x80\"");

  // Нулевой байт \u0000 и перевод строки \n сохраняются при round-trip (§6.1.6)
  node nul_str = r.parse("\"a\\u0000b\\nc\"");
  assert(nul_str.as_text().size() == 5);
  assert(r.parse(w.dump(nul_str)) == nul_str);

  // Ошибки в \uXXXX: сирота, обратная пара, обрыв, \x41 (§6.1.5)
  expect_syntax_err("\"\\uD83D\"", 1, 2);       // Одиночный старший суррогат
  expect_syntax_err("\"\\uDE00\"", 1, 2);       // Одиночный младший суррогат
  expect_syntax_err("\"\\uDE00\\uD83D\"", 1, 2); // Обратный порядок суррогатов
  expect_syntax_err("\"\\u12\"", 1, 6);         // Обрыв hex-цифр
  expect_syntax_err("\"\\x41\"", 1, 2);         // Недопустимый эскейп \x
}

// Тест 6.1.7 & 5.3.10: глубина E - 1 (255) проходит, E + 1 (257) -> syntax_error
void test_depth_limits() {
  reader r; // max_depth = 256 (E = 256)

  // Глубина 256 (ровно на границе) — должна пройти
  std::string ok_str(256, '[');
  ok_str += std::string(256, ']');
  assert(r.parse(ok_str).is_list());

  // Глубина 257 (включая таблицы!) — ошибка с координатой 257-й скобки
  std::string deep_str(257, '[');
  deep_str += std::string(257, ']');
  expect_syntax_err(deep_str, 1, 257);

  // Проверка, что таблицы тоже считаются уровнем глубины (§5.3.10)
  reader r_small({.max_depth = 2});
bool caught_tbl = false;
try {
  (void)r_small.parse("{\"a\": {\"b\": {}}}");
} catch (const syntax_error& e) {
  caught_tbl = true;
  assert(e.where().line == 1 && e.where().column == 13);
}
assert(caught_tbl);
}

// Тест 6.1.17 & C = 3: дубликаты ключей (B = 0) и ключи без кавычек (bare keys)
void test_variant_b0_and_c3() {
  reader r;
  writer w;

  // B = 0: перезапись дубликата с сохранением порядка вставки (в т.ч. во вложенной таблице)
  node t = r.parse("{\"a\": {\"x\": 1, \"x\": 2}, \"a\": {\"y\": 3}, \"b\": 4}");
  assert(w.dump(t) == "{\"a\":{\"y\":3},\"b\":4}");

  // C = 3: ключи без кавычек [A-Za-z_][A-Za-z0-9_]* разрешены в таблицах
  node bare = r.parse("{sensor_1: \"ok\", _flag2: true}");
  assert(bare["sensor_1"].as_text() == "ok");
  assert(bare["_flag2"].as_flag() == true);
  // При записи ключи всегда заключаются в кавычки (§4.6)
  assert(w.dump(bare) == "{\"sensor_1\":\"ok\",\"_flag2\":true}");
}

// Тест 6.1.21 & 6.1.27: round-trip parse(dump(n)) == n и порядок ключей при ==
void test_roundtrip_and_equality() {
  reader r;
  writer w_compact;
  writer w_pretty({.pretty = true});

  node n = r.parse("{a: [1, 2.5, null, true, false, \"привет\"], b: {k: -42}}");
  assert(r.parse(w_compact.dump(n)) == n);
  assert(r.parse(w_pretty.dump(n)) == n);

  // Таблицы с разным порядком вставки ключей НЕ равны (§6.1.27)
  node t1 = r.parse("{\"a\": 1, \"b\": 2}");
  node t2 = r.parse("{\"b\": 2, \"a\": 1}");
  assert(!(t1 == t2));
}

// Тест 6.1.10 & 6.1.14 & 6.1.15: синтаксические ошибки и хвостовой мусор
void test_negative_syntax() {
  expect_syntax_err("", 1, 1);           // Пустой ввод
  expect_syntax_err("   ", 1, 4);        // Только пробелы (координата конца + 1)
  expect_syntax_err("{", 1, 2);          // Незакрытая таблица
  expect_syntax_err("[1,", 1, 4);        // Обрыв списка после запятой
  expect_syntax_err("[1,]", 1, 4);       // Висячая запятая запрещена (C = 3)
  expect_syntax_err("{\"a\":1,}", 1, 8); // Висячая запятая в таблице запрещена
  expect_syntax_err("{\"a\" 1}", 1, 6);  // Пропущено двоеточие
  expect_syntax_err("{\"a\"}", 1, 5);    // Таблица без значения ключа
  expect_syntax_err("{\"a\"::1}", 1, 6); // Два двоеточия
  expect_syntax_err("{123: 1}", 1, 2);  // Число вместо ключа (bare key не может начинаться с цифры)
  expect_syntax_err("123 456", 1, 5);    // Хвостовой мусор после валидного значения
  expect_syntax_err("NULL", 1, 1);       // Неверный регистр литерала
  expect_syntax_err("True", 1, 1);       // Неверный регистр литерала
}

// Тест 6.1.11 & 6.1.12: ошибки в числах, переполнение (overflow) и underflow
void test_negative_numbers_and_bounds() {
  expect_syntax_err("01", 1, 2);        // Ведущий ноль
  expect_syntax_err("1.", 1, 3);        // Нет цифр после точки
  expect_syntax_err(".5", 1, 1);        // Нет целой части
  expect_syntax_err("1e", 1, 3);        // Нет степени после 'e'
  expect_syntax_err("+1", 1, 1);        // Плюс перед числом запрещён
  expect_syntax_err("NaN", 1, 1);       // NaN запрещён
  expect_syntax_err("Infinity", 1, 1);  // Infinity запрещён
  expect_syntax_err("-", 1, 1);         // Одиночный минус

  // Переполнение double (1e400) -> syntax_error с координатой начала числа (§4.3)
  expect_syntax_err("  1e400", 1, 3);

  // Underflow (1e-400) -> значение 0.0, ошибки нет (§4.3)
  reader r;
  node tiny = r.parse("1e-400");
  assert(tiny.is_number() && tiny.as_double() == 0.0);
}

// Тест 6.1.13 & 4.2: обрезанный UTF-8 и счёт столбцов в кодовых позициях (не в байтах!)
void test_utf8_and_columns() {
  // 1. Обрезанный UTF-8 внутри строки
  expect_syntax_err("\"" "\xC3" "\"", 1, 2);
  // 2. Обрезанный UTF-8 вне строки
  expect_syntax_err("\xC3", 1, 1);
  // 3. Проверка столбцов в кодовых точках: "я" (D1 8F) = 1 столбец, \t = 1 столбец, \r = 0 столбцов
  expect_syntax_err("[\"" "\xD1\x8F" "\"\t, \r\n @]", 2, 2);
}

int main(int argc, char** argv) {
  if (argc < 2) return 1;
  std::string name = argv[1];
  if (name == "test_top_level_kinds") test_top_level_kinds();
  else if (name == "test_numbers_variant_a2") test_numbers_variant_a2();
  else if (name == "test_containers_and_whitespace") test_containers_and_whitespace();
  else if (name == "test_strings_and_escapes") test_strings_and_escapes();
  else if (name == "test_depth_limits") test_depth_limits();
  else if (name == "test_variant_b0_and_c3") test_variant_b0_and_c3();
  else if (name == "test_roundtrip_and_equality") test_roundtrip_and_equality();
  else if (name == "test_negative_syntax") test_negative_syntax();
  else if (name == "test_negative_numbers_and_bounds") test_negative_numbers_and_bounds();
  else if (name == "test_utf8_and_columns") test_utf8_and_columns();
  else return 1;
  return 0;
}