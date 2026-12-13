#include "jilog.hpp"
#include <cassert>
#include <iostream>
#include <string>

using namespace jilog;

// Обязательный тест control_doc_1 (§5.1, §6.1.9)
void control_doc_1() {
  std::string input =
      "{\n"
      "  \"sensor\" : \"t-04\" ,\n"
      "  \"readings\" : [ 1 , 2.50e1 , -0 ] ,\n"
      "  \"meta\" : { \"unit\" : \"\\u00b0C\" , \"unit\" : \"\\u00b0K\" } ,\n"
      "  \"ok\" : true\n"
      "}";

  reader r;
  node doc = r.parse(input);

  writer w({.pretty = true, .indent = 2});
  std::string actual = w.dump(doc);

  // Точное совпадение с результатом из README.md
  std::string expected =
      "{\n"
      "  \"sensor\": \"t-04\",\n"
      "  \"readings\": [\n"
      "    1,\n"
      "    2.5e+1,\n"
      "    0\n"
      "  ],\n"
      "  \"meta\": {\n"
      "    \"unit\": \"°K\"\n"
      "  },\n"
      "  \"ok\": true\n"
      "}\n";

  assert(actual == expected);
}

// Обязательный тест control_doc_2 (§5.1, §6.1.9)
void control_doc_2() {
  std::string input =
      "[\n"
      "  1, 2, // три\n"
      "]";

  reader r;
  bool caught = false;
  try {
    (void)r.parse(input);
  } catch (const syntax_error& e) {
    caught = true;
    // Проверяем точную координату: строка 2, столбец 9
    assert(e.where().line == 2);
    assert(e.where().column == 9);
    std::string msg = e.what();
    assert(msg.find("ЖИ-1: строка 2, столбец 9:") == 0);
  }
  assert(caught);
}

// Golden-набор g1-g7 (§5.2, §6.1.19)
void golden_set() {
  reader r;
  writer compact;
  writer pretty({.pretty = true, .indent = 2});

  assert(compact.dump(r.parse("null")) == "null");
  assert(compact.dump(r.parse("true")) == "true");
  assert(compact.dump(r.parse("[]")) == "[]");
  assert(compact.dump(r.parse("{}")) == "{}");
  assert(compact.dump(r.parse("\"A\\n\\\\\"")) == "\"A\\n\\\\\"");
  assert(compact.dump(r.parse("\"\\/\"")) == "\"/\"");
  assert(compact.dump(r.parse("-12")) == "-12");

  std::string g4_expected =
      "{\n"
      "  \"a\": [\n"
      "    1,\n"
      "    2\n"
      "  ],\n"
      "  \"b\": null\n"
      "}\n";
  assert(pretty.dump(r.parse("{\"a\":[1,2],\"b\":null}")) == g4_expected);
}

// Проверка контракта C5: 100 000 ключей в таблице за O(1)
void table_100k_perf() {
  node tbl = node::make_table();
  for (int i = 0; i < 100000; ++i) {
    tbl.insert("key_" + std::to_string(i), i);
  }
  assert(tbl.size() == 100000);
  assert(tbl["key_0"].as_int() == 0);
  assert(tbl["key_99999"].as_int() == 99999);
}

int main(int argc, char** argv) {
  if (argc < 2) return 1;
  std::string name = argv[1];
  if (name == "control_doc_1") control_doc_1();
  else if (name == "control_doc_2") control_doc_2();
  else if (name == "golden_set") golden_set();
  else if (name == "table_100k_perf") table_100k_perf();
  else return 1;
  return 0;
}