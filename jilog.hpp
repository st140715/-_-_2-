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
#include <cerrno>        // Для проверки переполнения при разборе вещественных чисел (ERANGE)
#include <charconv>      // Для быстрого и строгого перевода строки в целое число std::from_chars
#include <cmath>         // Для проверки std::isinf и std::abs (границы double по §4.3)
#include <cstdlib>       // Для std::strtod (перевод строки в double с проверкой диапазона)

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

namespace detail { // Внутренние детали реализации, скрытые от пользователя

class parser_impl {
public:
  parser_impl(std::string_view text, std::size_t max_depth)
      : text_(text), max_depth_(max_depth) {}

  // Главная точка входа: разбирает весь текст и проверяет отсутствие хвостового мусора
  node parse_root() {
    skip_ws();
    if (eof()) {
      throw syntax_error(pos_, "ожидалось значение, но достигнут конец ввода");
    }
    node root = parse_value(1); // Корневой узел всегда имеет уровень глубины 1 (§4.7)
    skip_ws();
    if (!eof()) {
      throw syntax_error(pos_, "недопустимый символ после конца корневого значения");
    }
    return root;
  }

private:
  std::string_view text_; // Входной текст
  std::size_t idx_ = 0;   // Текущий индекс в БАЙТАХ
  position pos_{1, 1};    // Текущая координата в СИМВОЛАХ (строка и столбец с 1)
  std::size_t max_depth_; // Лимит глубины (по умолчанию 256)

  bool eof() const noexcept { return idx_ >= text_.size(); }

  unsigned char peek_byte() const noexcept {
    return static_cast<unsigned char>(text_[idx_]);
  }

  // Пропуск пробельных символов ЖИ-1 (§4.1: пробел, таб, \r, \n)
  void skip_ws() {
    while (!eof()) {
      unsigned char c = peek_byte();
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
        advance_ascii();
      } else {
        break;
      }
    }
  }

  // Сдвиг на 1 однобайтовый ASCII-символ с обновлением координат (§4.2)
  void advance_ascii() noexcept {
    char c = text_[idx_++];
    if (c == '\n') {
      pos_.line += 1;
      pos_.column = 1;
    } else if (c == '\r') {
      // По §4.2 символ \r не сдвигает столбец
    } else {
      pos_.column += 1;
    }
  }

  // Читает один символ UTF-8 (1..4 байта), проверяет валидность по RFC 3629 и сдвигает столбец на +1
  void advance_utf8_char(std::string& out) {
    position char_pos = pos_;
    unsigned char b0 = peek_byte();

    if (b0 < 0x80) {
      out.push_back(static_cast<char>(b0));
      advance_ascii();
      return;
    }

    std::size_t len = 0;
    std::uint32_t codepoint = 0;
    if ((b0 & 0xE0) == 0xC0) {
      len = 2;
      codepoint = b0 & 0x1F;
      if (codepoint < 0x02) throw syntax_error(char_pos, "недопустимая overlong UTF-8 последовательность");
    } else if ((b0 & 0xF0) == 0xE0) {
      len = 3;
      codepoint = b0 & 0x0F;
    } else if ((b0 & 0xF8) == 0xF0) {
      len = 4;
      codepoint = b0 & 0x07;
    } else {
      throw syntax_error(char_pos, "недопустимый стартовый байт UTF-8");
    }

    if (idx_ + len > text_.size()) {
      throw syntax_error(char_pos, "недопустимый обрыв многобайтовой последовательности UTF-8");
    }

    for (std::size_t i = 1; i < len; ++i) {
      unsigned char bi = static_cast<unsigned char>(text_[idx_ + i]);
      if ((bi & 0xC0) != 0x80) {
        throw syntax_error(char_pos, "недопустимый байт продолжения UTF-8");
      }
      codepoint = (codepoint << 6) | (bi & 0x3F);
    }

    // Проверка на overlong кодировку и запрещённые суррогаты в сыром UTF-8
    if ((len == 3 && codepoint < 0x800) || (len == 4 && codepoint < 0x10000) ||
        (codepoint >= 0xD800 && codepoint <= 0xDFFF) || codepoint > 0x10FFFF) {
      throw syntax_error(char_pos, "недопустимая кодовая точка UTF-8");
    }

    out.append(text_.substr(idx_, len));
    idx_ += len;
    pos_.column += 1; // Многобайтовый символ Unicode занимает ровно 1 столбец (§4.2)
  }

  // Переводит числовой код Unicode в байты UTF-8
  static void append_codepoint_utf8(std::uint32_t cp, std::string& out) {
    if (cp <= 0x7F) {
      out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }

  // Читает 4 hex-цифры после \u
  std::uint16_t parse_hex4(position esc_pos) {
    std::uint16_t val = 0;
    for (int i = 0; i < 4; ++i) {
      if (eof()) throw syntax_error(esc_pos, "ожидалось 4 hex-цифры в escape-последовательности");
      unsigned char c = peek_byte();
      val <<= 4;
      if (c >= '0' && c <= '9') val |= (c - '0');
      else if (c >= 'a' && c <= 'f') val |= (c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') val |= (c - 'A' + 10);
      else throw syntax_error(pos_, "недопустимая hex-цифра в \\uXXXX");
      advance_ascii();
    }
    return val;
  }

  // Разбор строки в двойных кавычках с эскейпами и суррогатными парами (§4.1)
  std::string parse_string() {
    position start_pos = pos_;
    advance_ascii(); // Пропускаем открывающую '"'
    std::string res;

    while (!eof()) {
      unsigned char c = peek_byte();
      if (c == '"') {
        advance_ascii(); // Пропускаем закрывающую '"'
        return res;
      }
      if (c < 0x20) {
        throw syntax_error(pos_, "недопустимый управляющий символ внутри строки");
      }
      if (c == '\\') {
        position esc_pos = pos_;
        advance_ascii(); // Пропускаем '\'
        if (eof()) throw syntax_error(esc_pos, "ожидался символ после '\\'");
        unsigned char esc = peek_byte();
        advance_ascii();
        switch (esc) {
          case '"':  res.push_back('"');  break;
          case '\\': res.push_back('\\'); break;
          case '/':  res.push_back('/');  break;
          case 'b':  res.push_back('\b'); break;
          case 'f':  res.push_back('\f'); break;
          case 'n':  res.push_back('\n'); break;
          case 'r':  res.push_back('\r'); break;
          case 't':  res.push_back('\t'); break;
          case 'u': {
            std::uint16_t u1 = parse_hex4(esc_pos);
            if (u1 >= 0xD800 && u1 <= 0xDBFF) {
              // Старший суррогат: следом обязан идти младший \uDC00..\uDFFF
              if (idx_ + 2 > text_.size() || text_[idx_] != '\\' || text_[idx_ + 1] != 'u') {
                throw syntax_error(esc_pos, "ожидалась вторая часть суррогатной пары \\uDC00-\\uDFFF");
              }
              advance_ascii();
              advance_ascii();
              std::uint16_t u2 = parse_hex4(esc_pos);
              if (u2 < 0xDC00 || u2 > 0xDFFF) {
                throw syntax_error(esc_pos, "недопустимый младший суррогат в паре");
              }
              std::uint32_t full_cp = 0x10000 + (((u1 - 0xD800) << 10) | (u2 - 0xDC00));
              append_codepoint_utf8(full_cp, res);
            } else if (u1 >= 0xDC00 && u1 <= 0xDFFF) {
              throw syntax_error(esc_pos, "недопустимый одиночный младший суррогат");
            } else {
              append_codepoint_utf8(u1, res);
            }
            break;
          }
          default:
            throw syntax_error(esc_pos, "недопустимая escape-последовательность");
        }
      } else {
        advance_utf8_char(res);
      }
    }
    throw syntax_error(start_pos, "ожидалась закрывающая кавычка '\"'");
  }

  // Разбор чисел по лексике §4.1 и правилам варианта A = 2 (§4.3)
  node parse_number() {
    position start_pos = pos_;
    std::size_t start_idx = idx_;
    bool is_float = false;

    // 1. Необязательный знак минус (плюс запрещён по §4.1!)
    if (!eof() && peek_byte() == '-') {
      advance_ascii();
    }

    // 2. Целая часть: либо одиночный '0', либо [1-9][0-9]* (ведущие нули вроде 01 запрещены!)
    if (eof()) {
      throw syntax_error(start_pos, "ожидалась цифра в числе");
    }
    unsigned char first_digit = peek_byte();
    if (first_digit == '0') {
      advance_ascii();
      if (!eof() && peek_byte() >= '0' && peek_byte() <= '9') {
        throw syntax_error(pos_, "недопустимый ведущий ноль в числе");
      }
    } else if (first_digit >= '1' && first_digit <= '9') {
      advance_ascii();
      while (!eof() && peek_byte() >= '0' && peek_byte() <= '9') {
        advance_ascii();
      }
    } else {
      throw syntax_error(start_pos, "ожидалась цифра в числе");
    }

    // 3. Необязательная дробная часть: '.' и минимум одна цифра
    if (!eof() && peek_byte() == '.') {
      is_float = true;
      advance_ascii();
      if (eof() || peek_byte() < '0' || peek_byte() > '9') {
        throw syntax_error(pos_, "ожидалась цифра после десятичной точки");
      }
      while (!eof() && peek_byte() >= '0' && peek_byte() <= '9') {
        advance_ascii();
      }
    }

    // 4. Необязательная экспонента: [eE] [+-]? [0-9]+
    if (!eof() && (peek_byte() == 'e' || peek_byte() == 'E')) {
      is_float = true;
      advance_ascii();
      if (!eof() && (peek_byte() == '+' || peek_byte() == '-')) {
        advance_ascii();
      }
      if (eof() || peek_byte() < '0' || peek_byte() > '9') {
        throw syntax_error(pos_, "ожидалась цифра в показателе степени");
      }
      while (!eof() && peek_byte() >= '0' && peek_byte() <= '9') {
        advance_ascii();
      }
    }

    std::string_view num_sv = text_.substr(start_idx, idx_ - start_idx);

    // Если нет точки и экспоненты — пробуем разобрать как целое int64_t (включая "-0" -> 0)
    if (!is_float) {
      std::int64_t int_val = 0;
      auto [ptr, ec] = std::from_chars(num_sv.data(), num_sv.data() + num_sv.size(), int_val);
      if (ec == std::errc() && ptr == num_sv.data() + num_sv.size()) {
        return node{int_val}; // -0 автоматически превращается в целое 0 по правилу A = 2
      }
      // Если целое не влезло в int64_t — по §4.3 трактуем его как вещественное (double)
    }

    // Разбор вещественного числа через std::strtod с проверкой переполнения (§4.3)
    std::string num_str(num_sv);
    errno = 0;
    char* end_ptr = nullptr;
    double dbl_val = std::strtod(num_str.c_str(), &end_ptr);
    if (std::isinf(dbl_val) || (errno == ERANGE && std::abs(dbl_val) > 1.0)) {
      throw syntax_error(start_pos, "недопустимое число: выход за пределы диапазона double");
    }
    return node{dbl_val}; // При underflow strtod вернёт 0.0 без ошибки (§4.3)
  }

  // Разбор ключевых слов null, true, false (строго нижний регистр по §4.1)
  node parse_keyword() {
    position start_pos = pos_;
    if (text_.substr(idx_, 4) == "null") {
      for (int i = 0; i < 4; ++i) advance_ascii();
      return node{nullptr};
    }
    if (text_.substr(idx_, 4) == "true") {
      for (int i = 0; i < 4; ++i) advance_ascii();
      return node{true};
    }
    if (text_.substr(idx_, 5) == "false") {
      for (int i = 0; i < 5; ++i) advance_ascii();
      return node{false};
    }
    throw syntax_error(start_pos, "недопустимая лексема (ожидалось значение)");
  }

  // Разбор списка [ val1, val2 ] с проверкой глубины (§4.7) и запретом висячей запятой (C = 3)
  node parse_list(std::size_t depth) {
    position open_pos = pos_;
    if (depth > max_depth_) {
      throw syntax_error(open_pos, "недопустимая глубина вложенности (превышен max_depth)");
    }
    advance_ascii(); // Пропускаем '['
    node list_node = node::make_list();

    skip_ws();
    if (eof()) throw syntax_error(pos_, "ожидалась закрывающая скобка ']'");
    if (peek_byte() == ']') {
      advance_ascii(); // Пустой список []
      return list_node;
    }

    while (true) {
      skip_ws();
      if (eof()) throw syntax_error(pos_, "ожидалось значение в списке");
      list_node.push_back(parse_value(depth + 1)); // Дочерние элементы на уровень глубже

      skip_ws();
      if (eof()) throw syntax_error(pos_, "ожидалась запятая ',' или скобка ']'");
      unsigned char c = peek_byte();
      if (c == ']') {
        advance_ascii();
        return list_node;
      }
      if (c == ',') {
        advance_ascii(); // Пропускаем ',' (висячая запятая запрещена, поэтому дальше обязан идти элемент)
      } else {
        throw syntax_error(pos_, "ожидалась запятая ',' или закрывающая скобка ']'");
      }
    }
  }

  // Разбор ключа таблицы: строка в кавычках ИЛИ ключ без кавычек [A-Za-z_][A-Za-z0-9_]* (правило C = 3)
  std::string parse_table_key() {
    if (eof()) throw syntax_error(pos_, "ожидался ключ таблицы");
    unsigned char c = peek_byte();
    if (c == '"') {
      return parse_string();
    }
    // Правило C = 3: bare key начинается с латинской буквы или '_'
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_') {
      std::string key;
      while (!eof()) {
        unsigned char ch = peek_byte();
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '_') {
          key.push_back(static_cast<char>(ch));
          advance_ascii();
        } else {
          break;
        }
      }
      return key;
    }
    throw syntax_error(pos_, "ожидался ключ таблицы (строка или идентификатор)");
  }

  // Разбор таблицы { key : val, ... } (B = 0: дубликат перезаписывает значение)
  node parse_table(std::size_t depth) {
    position open_pos = pos_;
    if (depth > max_depth_) {
      throw syntax_error(open_pos, "недопустимая глубина вложенности (превышен max_depth)");
    }
    advance_ascii(); // Пропускаем '{'
    node table_node = node::make_table();

    skip_ws();
    if (eof()) throw syntax_error(pos_, "ожидалась закрывающая скобка '}'");
    if (peek_byte() == '}') {
      advance_ascii(); // Пустая таблица {}
      return table_node;
    }

    while (true) {
      skip_ws();
      std::string key = parse_table_key();

      skip_ws();
      if (eof() || peek_byte() != ':') {
        throw syntax_error(pos_, "ожидалось двоеточие ':' после ключа таблицы");
      }
      advance_ascii(); // Пропускаем ':'

      skip_ws();
      if (eof()) throw syntax_error(pos_, "ожидалось значение после ':'");
      node val = parse_value(depth + 1);
      table_node.insert(key, std::move(val)); // Правило B = 0 реализовано внутри node::insert

      skip_ws();
      if (eof()) throw syntax_error(pos_, "ожидалась запятая ',' или скобка '}'");
      unsigned char c = peek_byte();
      if (c == '}') {
        advance_ascii();
        return table_node;
      }
      if (c == ',') {
        advance_ascii();
      } else {
        throw syntax_error(pos_, "ожидалась запятая ',' или закрывающая скобка '}'");
      }
    }
  }

  // Главный диспетчер: определяет тип следующего значения по первому символу
  node parse_value(std::size_t depth) {
    skip_ws();
    if (eof()) {
      throw syntax_error(pos_, "ожидалось значение, но достигнут конец ввода");
    }
    unsigned char c = peek_byte();
    if (c == '"') return node{parse_string()};
    if (c == '[') return parse_list(depth);
    if (c == '{') return parse_table(depth);
    if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
    if (c >= 'a' && c <= 'z') return parse_keyword();
    if (c >= 0x80) {
      // Если вне строки встретился не-ASCII байт — сначала проверяем валидность UTF-8 (§6.1.13)
      position bad_pos = pos_;
      std::string dummy;
      advance_utf8_char(dummy);
      throw syntax_error(bad_pos, "недопустимый символ вне строки");
    }
    throw syntax_error(pos_, "недопустимый символ (ожидалось значение)");
  }
};

} // namespace detail

// ============================================================================
// Публичный класс reader (обёртка над detail::parser_impl)
// ============================================================================

class reader {
public:
  struct options {
    std::size_t max_depth = 256; // Вариант E = 256
  };

  reader() = default;
  explicit reader(options opts) : opts_(opts) {}

  node parse(std::string_view text) {
    detail::parser_impl parser(text, opts_.max_depth);
    return parser.parse_root();
  }

  node parse_stream(std::istream& in) {
    std::ostringstream ss;
    ss << in.rdbuf();
    return parse(ss.str());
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

   // Форматирует число с плавающей точкой по правилу A=2 (научная запись с нормировкой экспоненты)
  static std::string format_double_a2(double val) {
    // Обрабатываем оба нуля (+0.0 и -0.0): в C++ выражение (-0.0 == 0.0) истинно.
    // По §4.4 нулевая экспонента e+0 не допускается, поэтому сразу возвращаем канонический вид "0.0".
    if (val == 0.0) {
      return "0.0";
    }

    // Выделяем стековый буфер достаточного размера для записи double в научном формате.
    char buf[64];

    // Переводим число в научную запись (вида "1.500000e+00" или "2.5e+01") с помощью std::to_chars.
    // В отличие от snprintf, std::to_chars работает быстрее и не зависит от региональной локали (точка всегда '.').
    // Примечание: если оставить 4-й аргумент (precision) пустым, C++20 выберет кратчайшее точное представление
    // (shortest round-trip), а если указать точность 16 — сохранится поведение, идентичное "%.16e".
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), val, std::chars_format::scientific, 16);

    // Формируем std::string из записанного диапазона символов [buf, ptr).
    std::string s(buf, ptr);

    // Находим позицию символа 'e', который отделяет мантиссу от показателя степени.
    const auto e_pos = s.find('e');

    // Разделяем строку на две части: мантиссу (до 'e') и экспоненту (всё, что после 'e').
    std::string mantissa = s.substr(0, e_pos);
    const std::string exp_part = s.substr(e_pos + 1);

    // Удаляем лишние хвостовые нули в дробной части мантиссы ("1.50000" -> "1.5"),
    // но оставляем хотя бы одну цифру после десятичной точки ("2.00000" -> "2.0").
    const auto dot_pos = mantissa.find('.');
    if (dot_pos != std::string::npos) {
      while (mantissa.size() > dot_pos + 2 && mantissa.back() == '0') {
        mantissa.pop_back();
      }
    }

    // Извлекаем знак экспоненты ('+' или '-') и строку цифр показателя степени.
    const char sign = exp_part[0];
    std::string digits = exp_part.substr(1);

    // Ищем первую ненулевую цифру в показателе степени, чтобы убрать ведущие нули ("01" -> "1", "00" -> "0").
    const std::size_t first_non_zero = digits.find_first_not_of('0');

    // Если все цифры в степени были нулями (например, "00" или "0"), значит экспонента равна нулю.
    // По §4.4 нулевая экспонента (e0 / e+0 / e-0) запрещена — возвращаем только мантиссу без суффикса 'e...'.
    if (first_non_zero == std::string::npos) {
      return mantissa;
    }

    // Если степень ненулевая — отбрасываем ведущие нули ("01" -> "1") и собираем итоговую строку.
    digits = digits.substr(first_non_zero);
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