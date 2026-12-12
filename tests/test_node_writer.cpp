#include "jilog.hpp"
#include <cassert>
#include <iostream>

int main() {
  using namespace jilog;

  // 1. Тест создания узлов и глубокого копирования (тест 24)
  node original = node::make_table();
  original.insert("sensor", "t-04");
  original.insert("ok", true);

  node copy = original;
  copy.insert("sensor", "changed");
  assert(original["sensor"].as_text() == "t-04");
  assert(copy["sensor"].as_text() == "changed");

  // 2. Тест перемещения (тест 25, контракт C1)
  node moved = std::move(copy);
  assert(copy.is_blank());
  assert(moved["sensor"].as_text() == "changed");

  // 3. Тест правила B = 0 и порядка ключей
  node tbl = node::make_table();
  tbl.insert("first", 1);
  tbl.insert("second", 2);
  tbl.insert("first", 10);
  assert(tbl.size() == 2);
  assert(tbl["first"].as_int() == 10);

  // 4. Тест writer (pretty режим по варианту A=2, D=0)
  node root = node::make_table();
  root.insert("sensor", "t-04");
  node readings = node::make_list();
  readings.push_back(1);
  readings.push_back(25.0);
  readings.push_back(0);
  root.insert("readings", std::move(readings));
  root.insert("unit", "°K");

  writer pretty_writer({.pretty = true, .indent = 2});
  std::string dumped = pretty_writer.dump(root);

  std::string expected =
      "{\n"
      "  \"sensor\": \"t-04\",\n"
      "  \"readings\": [\n"
      "    1,\n"
      "    2.5e+1,\n"
      "    0\n"
      "  ],\n"
      "  \"unit\": \"°K\"\n"
      "}\n";
  assert(dumped == expected);

  // 5. Тест ошибок доступа (тест 26)
  bool caught = false;
  try {
    (void)root["sensor"].as_flag();
  } catch (const type_error&) {
    caught = true;
  }
  assert(caught);

  std::cout << "Все базовые тесты node и writer прошли успешно!\n";
  return 0;
}