#pragma once // Защита от повторного включения этого файла при компиляции (чтобы не было ошибок переопределения)

// --- Подключение стандартных библиотек C++ (STL) ---
#include <cstdint>       // Для типа std::int64_t (гарантированно 64-битное целое число по правилу A=2)
#include <cstdio>        // Для std::snprintf (перевод double в научную нотацию "2.500000e+01")
#include <istream>       // Для std::istream (чтение из файлов и потоков в parse_stream)
#include <memory>        // Для std::unique_ptr (умные указатели, чтобы безопасно хранить рекурсивные списки и таблицы)
#include <ostream>       // Для std::ostream (вывод узла через operator<< в std::cout)
#include <sstream>       // Для std::ostringstream (удобная вычитка всего потока istream в одну строку)
#include <stdexcept>     // Для стандартных исключений std::runtime_error и std::out_of_range
#include <string>        // Для хранения строк (std::string)
#include <string_view>   // Для передачи строк без лишнего копирования памяти (std::string_view)
#include <unordered_map> // Для хеш-таблицы (поиск ключа в таблице в среднем за O(1))
#include <utility>       // Для std::pair (пара ключ-значение) и std::move (перемещение без копирования)
#include <variant>       // Для std::variant (безопасное объединение, хранящее одно из 6 значений узла)
#include <vector>        // Для динамического массива (список элементов и хранение порядка ключей в таблице)

namespace jilog { // Весь код библиотеки изолирован в пространстве имён jilog по требованию спеки

// ============================================================================
// 1. КООРДИНАТЫ И ИСКЛЮЧЕНИЯ (§3.1, §4.8)
// ============================================================================

// Структура для хранения координаты в файле (счёт всегда с 1)
struct position {
  std::size_t line = 1;   // Номер строки (увеличивается только при символе '\n')
  std::size_t column = 1; // Номер столбца (считается в символах Unicode, а не в байтах!)
};

// Базовый класс всех ошибок нашей библиотеки.
// Наследуется (: public) от стандартного std::runtime_error, чтобы его можно было ловить через catch (const std::exception&)
class error : public std::runtime_error {
public:
  // explicit запрещает случайное неявное превращение строки в ошибку; передаём текст родителю
  explicit error(const std::string& msg) : std::runtime_error(msg) {}
};

// Ошибка синтаксиса файла (опечатка в ЖИ-1). Наследуется от нашего jilog::error
class syntax_error : public error {
public:
  // Формирует текст строго по шаблону спеки §4.8: "ЖИ-1: строка L, столбец C: <причина>"
  syntax_error(position pos, std::string_view reason)
      : error("ЖИ-1: строка " + std::to_string(pos.line) + ", столбец " +
              std::to_string(pos.column) + ": " + std::string(reason)),
        pos_(pos) {}

  // Возвращает координату ошибки (const — не меняет объект, noexcept — гарантированно не кидает исключений)
  position where() const noexcept { return pos_; }

private:
  position pos_; // Сохраняем координату внутри исключения
};

// Ошибка неверного типа при обращении к узлу (например, вызвали as_flag() на строке). Наследуется от jilog::error
class type_error : public error {
public:
  explicit type_error(const std::string& msg) : error(msg) {}
};

// ============================================================================
// 2. УЗЕЛ ДЕРЕВА (§3.2 Контракт C1-C6, Вариант v = 5: A=2, B=0)
// ============================================================================

class node {
public:
  // Перечисление всех 6 возможных типов узла (порядок строго соответствует типам в storage_t ниже!)
  enum class kind { blank, flag, number, text, list, table };

  using list_t = std::vector<node>; // Список — это просто динамический массив дочерних узлов

  // Структура таблицы: решает сразу две задачи из контракта C5 и C6
  struct table_t {
    std::vector<std::pair<std::string, node>> entries;    // 1. Вектор хранит пары (ключ, узел) в точном порядке вставки (C6)
    std::unordered_map<std::string, std::size_t> index;   // 2. Хеш-таблица хранит номер ячейки в векторе для поиска за O(1) (C5)

    // Сравнение двух таблиц: сравниваем векторы (учитываются и ключи, и значения, и их порядок!)
    bool operator==(const table_t& other) const {
      return entries == other.entries;
    }
  };

  // Вариант A = 2: число может быть либо целым (int64_t), либо дробным (double)
  using number_t = std::variant<std::int64_t, double>;

private:
  // std::variant — «умная коробка», которая в каждый момент хранит ровно ОДИН из 6 типов.
  // list_t и table_t завёрнуты в std::unique_ptr (умный указатель на кучу, весит 8 байт),
  // так как C++ не позволяет класть класс node внутрь самого себя напрямую (ошибка incomplete type).
  using storage_t = std::variant<
      std::nullptr_t,           // 0: blank (пусто / null)
      bool,                     // 1: flag (true / false)
      number_t,                 // 2: number (int64_t или double)
      std::string,              // 3: text (строка)
      std::unique_ptr<list_t>,  // 4: list (указатель на вектор в куче)
      std::unique_ptr<table_t>  // 5: table (указатель на таблицу в куче)
  >;

  storage_t data_{nullptr}; // По умолчанию новый узел создаётся пустым (blank)

public:
  // --- Конструкторы для удобного создания узлов из обычных типов C++ ---
  node() noexcept : data_(nullptr) {}
  node(std::nullptr_t) noexcept : data_(nullptr) {}
  node(bool b) noexcept : data_(b) {}
  node(std::int64_t n) noexcept : data_(number_t{n}) {}
  node(int n) noexcept : data_(number_t{static_cast<std::int64_t>(n)}) {} // Обычный int приводим к int64_t
  node(double n) noexcept : data_(number_t{n}) {}
  node(std::string s) noexcept : data_(std::move(s)) {} // std::move забирает строку без копирования
  node(const char* s) : data_(std::string(s)) {}

  // Фабричные методы для создания пустого списка и пустой таблицы (выделяют память через make_unique)
  static node make_list() {
    node n;
    n.data_ = std::make_unique<list_t>();
    return n;
  }

  static node make_table() {
    node n;
    n.data_ = std::make_unique<table_t>();
    return n;
  }

  // --- Конструктор глубокого копирования (Контракт C1) ---
  // Нужен, так как std::unique_ptr нельзя скопировать автоматически: мы создаём новую копию в куче
  node(const node& other) {
    if (other.is_list()) {
      data_ = std::make_unique<list_t>(*std::get<std::unique_ptr<list_t>>(other.data_)); // Копируем весь вектор в новую память
    } else if (other.is_table()) {
      data_ = std::make_unique<table_t>(*std::get<std::unique_ptr<table_t>>(other.data_)); // Копируем всю таблицу в новую память
    } else if (other.is_blank()) {
      data_ = nullptr;
    } else if (other.is_flag()) {
      data_ = std::get<bool>(other.data_);
    } else if (other.is_number()) {
      data_ = std::get<number_t>(other.data_);
    } else if (other.is_text()) {
      data_ = std::get<std::string>(other.data_);
    }
  }

  // Оператор копирующего присваивания (идиома copy-and-swap: безопасно при присваивании самому себе a = a)
  node& operator=(const node& other) {
    if (this != &other) {
      node tmp(other);          // Создаём временную глубокую копию
      *this = std::move(tmp);   // Перемещаем её в текущий объект
    }
    return *this;
  }

  // Конструктор перемещения (Контракт C1): забираем указатель себе, а старый узел оставляем валидным пустым (nullptr)
  node(node&& other) noexcept : data_(std::move(other.data_)) {
    other.data_ = nullptr;
  }

  // Оператор перемещающего присваивания
  node& operator=(node&& other) noexcept {
    if (this != &other) {
      data_ = std::move(other.data_);
      other.data_ = nullptr; // Исходный узел становится blank
    }
    return *this;
  }

  ~node() = default; // Деструктор по умолчанию: unique_ptr и variant сами корректно освободят всю память (RAII)

  // --- Методы проверки типа узла ---
  kind get_kind() const noexcept {
    return static_cast<kind>(data_.index()); // data_.index() возвращает номер активного типа в variant (от 0 до 5)
  }

  bool is_blank()  const noexcept { return get_kind() == kind::blank; }
  bool is_flag()   const noexcept { return get_kind() == kind::flag; }
  bool is_number() const noexcept { return get_kind() == kind::number; }
  bool is_text()   const noexcept { return get_kind() == kind::text; }
  bool is_list()   const noexcept { return get_kind() == kind::list; }
  bool is_table()  const noexcept { return get_kind() == kind::table; }

  // --- Типизированный доступ к значениям (при несовпадении типа кидают type_error) ---
  bool as_flag() const {
    if (!is_flag()) throw type_error("Ожидался тип flag");
    return std::get<bool>(data_);
  }

  const number_t& as_number() const {
    if (!is_number()) throw type_error("Ожидался тип number");
    return std::get<number_t>(data_);
  }

  bool is_int() const noexcept {
    return is_number() && std::holds_alternative<std::int64_t>(std::get<number_t>(data_));
  }

  std::int64_t as_int() const {
    if (!is_int()) throw type_error("Ожидалось целое число");
    return std::get<std::int64_t>(std::get<number_t>(data_));
  }

  double as_double() const {
    if (!is_number()) throw type_error("Ожидался тип number");
    const auto& num = std::get<number_t>(data_);
    if (std::holds_alternative<double>(num)) return std::get<double>(num);
    return static_cast<double>(std::get<std::int64_t>(num)); // Если лежало целое, приводим к double
  }

  const std::string& as_text() const {
    if (!is_text()) throw type_error("Ожидался тип text");
    return std::get<std::string>(data_);
  }

// --- Методы работы со списком ---
  void push_back(node item) {
    if (!is_list()) throw type_error("push_back применим только к list");
    std::get<std::unique_ptr<list_t>>(data_)->push_back(std::move(item)); // Разыменовываем unique_ptr и добавляем в вектор
  }

  std::size_t size() const {
    if (is_list()) return std::get<std::unique_ptr<list_t>>(data_)->size();
    if (is_table()) return std::get<std::unique_ptr<table_t>>(data_)->entries.size();
    throw type_error("size применим только к list или table");
  }

  const node& operator[](std::size_t idx) const {
    if (!is_list()) throw type_error("Индексация применима только к list");
    const auto& vec = *std::get<std::unique_ptr<list_t>>(data_);
    if (idx >= vec.size()) throw std::out_of_range("Индекс списка вне диапазона");
    return vec[idx];
  }

  // --- Методы работы с таблицей (Вариант B = 0: дубликат перезаписывает значение на старом месте) ---
  void insert(const std::string& key, node val) {
    if (!is_table()) throw type_error("insert применим только к table");
    auto& tbl = *std::get<std::unique_ptr<table_t>>(data_);
    auto it = tbl.index.find(key); // Ищем ключ в хеш-таблице за O(1)
    if (it == tbl.index.end()) {
      // Ключа ещё не было: запоминаем его будущий индекс и кладём в конец вектора
      tbl.index[key] = tbl.entries.size();
      tbl.entries.emplace_back(key, std::move(val));
    } else {
      // Правило B = 0: ключ уже есть — обновляем значение по старому индексу, порядок вставки сохраняется!
      tbl.entries[it->second].second = std::move(val);
    }
  }

  bool contains(const std::string& key) const {
    if (!is_table()) throw type_error("contains применим только к table");
    return std::get<std::unique_ptr<table_t>>(data_)->index.contains(key); // Метод C++20 для проверки наличия ключа
  }

  const node& operator[](const std::string& key) const {
    if (!is_table()) throw type_error("Поиск по ключу применим только к table");
    const auto& tbl = *std::get<std::unique_ptr<table_t>>(data_);
    auto it = tbl.index.find(key);
    if (it == tbl.index.end()) throw std::out_of_range("Ключ не найден: " + key);
    return tbl.entries[it->second].second; // Берём значение из вектора по индексу из map
  }

  // Прямой константный доступ к внутренним контейнерам (нужен для writer и сравнения)
  const list_t& raw_list() const { return *std::get<std::unique_ptr<list_t>>(data_); }
  const table_t& raw_table() const { return *std::get<std::unique_ptr<table_t>>(data_); }

  // --- Глубокое сравнение двух деревьев (Контракт C2) ---
  bool operator==(const node& other) const {
    if (get_kind() != other.get_kind()) return false; // Разные типы точно не равны
    switch (get_kind()) {
      case kind::blank:  return true;
      case kind::flag:   return std::get<bool>(data_) == std::get<bool>(other.data_);
      case kind::number: return std::get<number_t>(data_) == std::get<number_t>(other.data_);
      case kind::text:   return std::get<std::string>(data_) == std::get<std::string>(other.data_);
      case kind::list:   return raw_list() == other.raw_list();   // Рекурсивно сравнит все элементы вектора
      case kind::table:  return raw_table() == other.raw_table(); // Рекурсивно сравнит пары и их порядок
    }
    return false;
  }
};

// ============================================================================
// 3. ЧИТАТЕЛЬ (ЛЕКСЕР + ПАРСЕР, Вариант E = 256, A = 2, B = 0, C = 3)
// ============================================================================

class reader {
public:
  struct options {
    std::size_t max_depth = 256; // Вариант E = 256: максимальная вложенность контейнеров
  };

  reader() = default;
explicit reader(options opts) : opts_(opts) {}

  // Главный метод разбора текста в дерево узлов
  node parse(std::string_view text) {
    // TODO (Следующий этап): здесь будет лексер с подсчётом UTF-8 столбцов и рекурсивный парсер
    (void)text;
    (void)opts_;
    return node{};
  }

  // Перегрузка для чтения из любого входного потока (например, std::ifstream при чтении файла)
  node parse_stream(std::istream& in) {
    std::ostringstream ss;
    ss << in.rdbuf();       // Перекачиваем весь поток в строковый буфер
    return parse(ss.str()); // Передаём полученную строку в основной метод parse
  }

private:
  options opts_;
};

// ============================================================================
// 4. ПИСАТЕЛЬ (СЕРИАЛИЗАЦИЯ В ТЕКСТ, Вариант A = 2, D = 0)
// ============================================================================

class writer {
public:
  struct options {
    bool pretty = false;    // false = компактно в одну строку, true = с переносами и отступами
    std::size_t indent = 2; // Размер одного отступа (по спеке §4.6 — 2 пробела)
  };

  writer() = default;
explicit writer(options opts) : opts_(opts) {}

  // Превращает дерево узлов обратно в каноническую строку ЖИ-1
  std::string dump(const node& n) {
    std::string out;
    write_node(n, out, 0); // Начинаем обход с корневого узла (уровень вложенности 0)
    if (opts_.pretty) {
      out.push_back('\n'); // По §4.6 в конце отступного вывода обязан быть ровно один перевод строки LF
    }
    return out;
  }

private:
  options opts_;

  // Форматирование вещественного числа по правилу A = 2 (экспоненциальная форма без лишних нулей)
  static std::string format_double_a2(double val) {
    if (val == 0.0) {
      return "0.0e+0";
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.16e", val); // Получаем строку вида "2.5000000000000000e+01"
    std::string s(buf);

    auto e_pos = s.find('e');
    std::string mantissa = s.substr(0, e_pos);  // Часть до 'e' ("2.5000000000000000")
    std::string exp_part = s.substr(e_pos + 1); // Часть после 'e' ("+01")

    // Удаляем хвостовые нули после точки, но оставляем хотя бы одну цифру ("2.000" -> "2.0")
    auto dot_pos = mantissa.find('.');
    if (dot_pos != std::string::npos) {
      while (mantissa.size() > dot_pos + 2 && mantissa.back() == '0') {
        mantissa.pop_back();
      }
    }

    // Убираем ведущие нули в степени ("+01" -> "+1", "+00" -> "+0")
    char sign = exp_part[0];
    std::string digits = exp_part.substr(1);
    std::size_t first_non_zero = digits.find_first_not_of('0');
    if (first_non_zero == std::string::npos) {
      digits = "0";
    } else {
      digits = digits.substr(first_non_zero);
    }

    return mantissa + "e" + sign + digits;
  }

  // Запись строки с эскейпингом по правилам §4.6.1 и варианту D = 0
  static void write_string_d0(std::string_view sv, std::string& out) {
    out.push_back('"');
    const char* hex = "0123456789abcdef"; // Таблица для перевода в нижний hex
    for (unsigned char c : sv) {          // Важно: unsigned char, чтобы байты > 127 не были отрицательными
      switch (c) {
        case '"':  out += "\\\""; break; // Обязательные эскейпы по спеке
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b";  break;
        case '\f': out += "\\f";  break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
          if (c < 0x20) {
            // Остальные невидимые управляющие символы (0x00..0x1F) пишем как \u00xx
            out += "\\u00";
            out.push_back(hex[(c >> 4) & 0x0F]); // Старшие 4 бита
            out.push_back(hex[c & 0x0F]);        // Младшие 4 бита
          } else {
            // Правило D = 0: обычный текст и не-ASCII символы (UTF-8) пишем байт-в-байт как есть
            out.push_back(static_cast<char>(c));
          }
          break;
      }
    }
    out.push_back('"');
  }

  // Добавляет нужное количество пробелов для текущего уровня вложенности
  void write_indent(std::string& out, std::size_t level) const {
    out.append(level * opts_.indent, ' ');
  }

  // Рекурсивный обход дерева для превращения каждого узла в текст
  void write_node(const node& n, std::string& out, std::size_t level) {
    switch (n.get_kind()) {
      case node::kind::blank:
        out += "null";
        break;
      case node::kind::flag:
        out += n.as_flag() ? "true" : "false";
        break;
      case node::kind::number: {
        const auto& num = n.as_number();
        if (std::holds_alternative<std::int64_t>(num)) {
          out += std::to_string(std::get<std::int64_t>(num)); // Целое пишем как есть
        } else {
          out += format_double_a2(std::get<double>(num));     // Вещественное — по правилу A = 2
        }
        break;
      }
      case node::kind::text:
        write_string_d0(n.as_text(), out);
        break;
      case node::kind::list: {
        const auto& vec = n.raw_list();
        if (vec.empty()) {
          out += "[]"; // По §4.6 пустой список пишется слитно даже в pretty-режиме
          break;
        }
        out.push_back('[');
        for (std::size_t i = 0; i < vec.size(); ++i) {
          if (i > 0) out.push_back(','); // Запятая между элементами
          if (opts_.pretty) {
            out.push_back('\n');
            write_indent(out, level + 1); // Внутренние элементы сдвигаем на уровень глубже
          }
          write_node(vec[i], out, level + 1); // Рекурсивно печатаем дочерний элемент
        }
        if (opts_.pretty) {
          out.push_back('\n');
          write_indent(out, level); // Закрывающая скобка на уровне открывающей
        }
        out.push_back(']');
        break;
      }
      case node::kind::table: {
        const auto& entries = n.raw_table().entries;
        if (entries.empty()) {
          out += "{}"; // По §4.6 пустая таблица пишется слитно даже в pretty-режиме
          break;
        }
        out.push_back('{');
        for (std::size_t i = 0; i < entries.size(); ++i) {
          if (i > 0) out.push_back(',');
          if (opts_.pretty) {
            out.push_back('\n');
            write_indent(out, level + 1);
          }
          write_string_d0(entries[i].first, out); // Печатаем ключ
          out.push_back(':');
              if (opts_.pretty) out.push_back(' '); // По §4.6 после двоеточия в pretty-режиме ровно один пробел
          write_node(entries[i].second, out, level + 1); // Рекурсивно печатаем значение
        }
        if (opts_.pretty) {
          out.push_back('\n');
          write_indent(out, level);
        }
        out.push_back('}');
        break;
      }
    }
  }
};

// Перегрузка оператора << для удобного вывода узла в поток (например: std::cout << my_node;)
inline std::ostream& operator<<(std::ostream& os, const node& n) {
  return os << writer{}.dump(n); // Использует компактный режим по умолчанию (§3.1)
}

} // namespace jilog