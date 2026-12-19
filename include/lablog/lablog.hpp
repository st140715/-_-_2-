// Гарантируем однократное включение заголовочного файла при компиляции
#pragma once

// Подключаем нашу проверенную реализацию контрольной суммы Fletcher-32
#include "checksum.hpp"

// Подключаем системные заголовки POSIX для низкоуровневого ввода-вывода и вызова fsync()
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

// Подключаем стандартные заголовки C++20
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <iterator>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace lablog {

// ============================================================================
// 1. ИЕРАРХИЯ ИСКЛЮЧЕНИЙ (§3.2)
// ============================================================================

// Базовый класс всех исключений библиотеки lablog.
// Наследуется от std::runtime_error, чтобы пользователь мог ловить все ошибки одним catch.
class lablog_error : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

// Ошибка операционной системы при работе с файлами или каталогами (ошибка open/read/write/fsync/rename).
class io_error : public lablog_error {
public:
  // Формируем понятное сообщение с описанием системного кода ошибки errno
  io_error(const std::string& context, int err_code)
      : lablog_error(context + ": " + std::generic_category().message(err_code)) {}

  // Перегрузка для искусственной инъекции сбоя в тестах крахов (§6.3)
  explicit io_error(const std::string& msg) : lablog_error(msg) {}
};

// Ошибка нарушения целостности формата файла (например, неверная сигнатура "LABL" в заголовке).
class corrupt_error : public lablog_error {
public:
  using lablog_error::lablog_error;
};

// Ошибка несовместимой версии формата файла (в заголовке версия != 1).
class unknown_version : public lablog_error {
public:
  using lablog_error::lablog_error;
};

// Ошибка некорректного аргумента, переданного пользователем в методы API.
class invalid_argument : public lablog_error {
public:
  using lablog_error::lablog_error;
};

// ============================================================================
// 2. КОНФИГУРАЦИЯ, СТАТИСТИКА И РЕЗУЛЬТАТ ПРОВЕРКИ (§3.1)
// ============================================================================

// Настройки регистратора измерений
struct config {
  // Лимит оперативной памяти (в байтах) для кэша отсчётов (для алгоритма вытеснения CLOCK, M=2)
  std::size_t ram_limit = 64 * 1024;

  // --- Тестовые хуки для детерминированной симуляции сбоев питания (§6.3) ---
  // Если задано значение (не nullopt), запись в журнал аварийно прервётся (бросит io_error)
  // после записи указанного числа байтов текущей операции (симулирует обрыв хвоста).
  std::optional<std::size_t> fail_after_bytes = std::nullopt;

  // Если true — запись в файл произойдёт, но непосредственно перед fsync() будет брошен io_error.
  bool fail_before_fsync = false;
};

// Счётчики статистики работы регистратора
struct stats {
  std::size_t live_records = 0;      // Количество живых записей в журнале
  std::size_t total_entries = 0;     // Общее число прочитанных/записанных операций (record + erase)
  std::size_t truncated_tail = 0;    // Сколько байт оборванного или битого хвоста было отброшено
  std::size_t fsync_calls = 0;       // Сколько раз был вызван fsync() (при F=0 равен числу записей)
  std::size_t ram_bytes_used = 0;    // Текущий объём памяти, занятый кэшем значений
  std::size_t evictions = 0;         // Количество вытеснений из кэша по алгоритму CLOCK
};

// Результат автономной проверки целостности файлов журнала и сводки (метод verify)
struct verify_result {
  bool ok = true;                        // true, если оба файла полностью корректны до самого конца
  std::size_t valid_journal_entries = 0; // Число валидных записей в journal.bin
  std::uint64_t valid_journal_bytes = 0; // Смещение конца валидной части journal.bin
  std::string error_message;             // Описание обнаруженной проблемы (если ok == false)
};

// ============================================================================
// 3. ВНУТРЕННИЕ ВСПОМОГАТЕЛЬНЫЕ ИНСТРУМЕНТЫ (RAII FD И LITTLE-ENDIAN)
// ============================================================================

namespace detail {

// Константы заголовка файла (§4.1)
inline constexpr std::array<std::uint8_t, 4> kMagic = {'L', 'A', 'B', 'L'};
inline constexpr std::uint32_t kFormatVersion = 1;
inline constexpr std::size_t kHeaderSize = 16;

// Коды операций внутри payload (§4.2)
inline constexpr std::uint8_t kOpRecord = 0x01;
inline constexpr std::uint8_t kOpErase = 0x02;

// Записывает 32-битное беззнаковое целое в буфер в формате Little-Endian (младший байт первый)
inline void write_u32_le(std::uint8_t* dst, std::uint32_t val) noexcept {
  dst[0] = static_cast<std::uint8_t>(val & 0xFFU);
  dst[1] = static_cast<std::uint8_t>((val >> 8) & 0xFFU);
  dst[2] = static_cast<std::uint8_t>((val >> 16) & 0xFFU);
  dst[3] = static_cast<std::uint8_t>((val >> 24) & 0xFFU);
}

// Записывает 64-битное беззнаковое целое в буфер в формате Little-Endian
inline void write_u64_le(std::uint8_t* dst, std::uint64_t val) noexcept {
  for (int i = 0; i < 8; ++i) {
    dst[i] = static_cast<std::uint8_t>((val >> (8 * i)) & 0xFFULL);
  }
}

// Читает 32-битное беззнаковое целое из буфера в формате Little-Endian
[[nodiscard]] inline std::uint32_t read_u32_le(const std::uint8_t* src) noexcept {
  return static_cast<std::uint32_t>(src[0]) |
         (static_cast<std::uint32_t>(src[1]) << 8) |
         (static_cast<std::uint32_t>(src[2]) << 16) |
         (static_cast<std::uint32_t>(src[3]) << 24);
}

// Читает 64-битное беззнаковое целое из буфера в формате Little-Endian
[[nodiscard]] inline std::uint64_t read_u64_le(const std::uint8_t* src) noexcept {
  std::uint64_t result = 0;
  for (int i = 0; i < 8; ++i) {
    result |= (static_cast<std::uint64_t>(src[i]) << (8 * i));
  }
  return result;
}

// RAII-обёртка над системным файловым дескриптором POSIX (int fd).
// Гарантирует автоматическое закрытие файла в деструкторе (даже при выбросе исключения).
class unique_fd {
public:
  unique_fd() noexcept = default;
  explicit unique_fd(int fd) noexcept : fd_(fd) {}

  // Запрещаем копирование, чтобы два объекта не закрыли один и тот же дескриптор дважды
  unique_fd(const unique_fd&) = delete;
  unique_fd& operator=(const unique_fd&) = delete;

  // Разрешаем перемещение владения дескриптором
  unique_fd(unique_fd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  unique_fd& operator=(unique_fd&& other) noexcept {
    if (this != &other) {
      reset();
      fd_ = std::exchange(other.fd_, -1);
    }
    return *this;
  }

  ~unique_fd() { reset(); }

  [[nodiscard]] int get() const noexcept { return fd_; }
  [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }

  // Закрывает текущий дескриптор, если он открыт
  void reset(int new_fd = -1) noexcept {
    if (fd_ >= 0) {
      ::close(fd_);
    }
    fd_ = new_fd;
  }

private:
  int fd_ = -1;
};

// Синхронизирует каталог на диске через fsync(dir_fd) (критично после создания файла или rename)
inline void sync_directory(const std::filesystem::path& dir_path) {
  unique_fd dir_fd(::open(dir_path.c_str(), O_RDONLY | O_DIRECTORY));
  if (!dir_fd.valid()) {
    throw io_error("Не удалось открыть каталог для fsync: " + dir_path.string(), errno);
  }
  if (::fsync(dir_fd.get()) != 0) {
    throw io_error("Ошибка fsync каталога: " + dir_path.string(), errno);
  }
}

} // namespace detail

// ============================================================================
// 4. ОСНОВНОЙ КЛАСС РЕГИСТРАТОРА ИЗМЕРЕНИЙ (вариант v = 5: K=1, S=0, M=2, F=0, T=2, C=1, R=0)
// ============================================================================

class logger {
public:
  // Типы метки и отсчёта для параметра K = 1
  using label_type = std::uint64_t;
  using value_type = std::string;

  // Фабричный метод открытия или создания регистратора в указанном каталоге (§3.1)
  [[nodiscard]] static logger open(const std::filesystem::path& dir, config cfg = {}) {
    return logger(dir, std::move(cfg));
  }

  // Запрещаем копирование объекта logger (он владеет открытыми файлами на диске)
  logger(const logger&) = delete;
  logger& operator=(const logger&) = delete;

  // Разрешаем перемещение
  logger(logger&&) noexcept = default;
  logger& operator=(logger&&) noexcept = default;
  ~logger() = default;

  // Записывает или обновляет измерение (метка -> отсчёт) в энергонезависимый журнал
  void record(label_type label, std::string_view value) {
    if (value.size() > std::numeric_limits<std::uint32_t>::max()) {
      throw invalid_argument("Длина отсчёта превышает 4 ГБ");
    }

    // Формируем payload операции record (K=1):
    // [0x01 (1 байт)] + [label uint64_t (8 байт LE)] + [len uint32_t (4 байта LE)] + [байты строки]
    const std::vector<std::uint8_t> payload = encode_record_payload(label, value);
    const std::vector<std::uint8_t> frame = pack_frame(payload);

    // Запоминаем смещение, по которому эта запись ляжет в journal.bin (нужно для дочитывания с диска)
    const std::uint64_t record_offset = journal_end_offset_;

    // Дописываем фрейм в конец journal.bin и выполняем fsync (политика F=0)
    append_frame_to_journal(frame);

    // Обновляем индекс и кэш CLOCK в ОЗУ только ПОСЛЕ успешного fsync на диск
    const bool is_new = (index_.find(label) == index_.end());
    if (!is_new) {
      evict_specific_from_ram(label);
    }

    // Если этот ключ ранее был удалён в текущем журнале, новая запись перекрывает старый tombstone
    journal_tombstones_.erase(label);

    entry_meta meta;
    meta.in_summary = false;
    meta.disk_offset = record_offset;
    meta.value_size = value.size();
    index_[label] = meta;

    // Помещаем новое значение в кэш ОЗУ (если влезает в ram_limit — вытесняя старые по CLOCK)
    put_in_ram_cache(label, std::string(value));

    if (is_new) {
      ++stats_.live_records;
    }
    ++stats_.total_entries;
  }

  // Помечает измерение с указанной меткой как удалённое (пишет tombstone-запись 0x02 в журнал)
  bool erase(label_type label) {
    auto it = index_.find(label);
    const bool existed = (it != index_.end());

    // Формируем payload операции erase (9 байт): [0x02 (1 байт)] + [label uint64_t (8 байт LE)]
    std::array<std::uint8_t, 9> payload{};
    payload[0] = detail::kOpErase;
    detail::write_u64_le(payload.data() + 1, label);

    // Упаковываем фрейм R=0 и записываем на диск с fsync (политика F=0)
    const std::vector<std::uint8_t> frame = pack_frame(payload);
    append_frame_to_journal(frame);

    // Запоминаем в множестве tombstones (нужно для compact(), чтобы не воскресить запись из summary.bin)
    journal_tombstones_.insert(label);

    if (existed) {
      evict_specific_from_ram(label);
      index_.erase(it);
      --stats_.live_records;
    }
    ++stats_.total_entries;
    return existed;
  }

  // Возвращает актуальный отсчёт по метке (при вытеснении подгружает с диска по C7)
  [[nodiscard]] std::optional<value_type> read(label_type label) {
    auto it = index_.find(label);
    if (it == index_.end()) {
      return std::nullopt;
    }

    // 1. Проверяем, находится ли значение сейчас в кэше ОЗУ
    auto ram_it = ram_cache_.find(label);
    if (ram_it != ram_cache_.end()) {
      // Ставим бит обращения referenced = true ("второй шанс" для алгоритма CLOCK)
      ram_it->second.referenced = true;
      return ram_it->second.value;
    }

    // 2. Значение было вытеснено из ОЗУ -> дочитываем его с диска с помощью pread() (C7)
    std::string loaded = load_value_from_disk(it->second);

    // 3. Возвращаем прочитанное значение в кэш CLOCK (если оно помещается в ram_limit)
    put_in_ram_cache(label, loaded);
    return loaded;
  }
 // Проверяет наличие живой записи с указанной меткой
  [[nodiscard]] bool contains(label_type label) const noexcept {
    return index_.find(label) != index_.end();
  }

  // Возвращает количество живых записей
  [[nodiscard]] std::size_t size() const noexcept { return index_.size(); }

  // Возвращает true, если живых записей нет
  [[nodiscard]] bool empty() const noexcept { return index_.empty(); }

    // ==========================================================================
  // ИТЕРАТОР И ДИАПАЗОННЫЙ ПРОСМОТР ПО СТАРШИМ 32 БИТАМ МЕТКИ (S = 0, C5, C6)
  // ==========================================================================

  class iterator {
  public:
    using iterator_category = std::forward_iterator_tag;
    using difference_type = std::ptrdiff_t;
    using value_type = std::pair<label_type, logger::value_type>;
    using pointer = const value_type*;
    using reference = const value_type&;

    iterator() noexcept = default;

    iterator(logger* owner, std::vector<label_type> keys, std::size_t pos)
        : owner_(owner), keys_(std::move(keys)), pos_(pos) {
      advance_to_valid();
    }

    [[nodiscard]] reference operator*() const { return current_; }
    [[nodiscard]] pointer operator->() const { return &current_; }

    iterator& operator++() {
      if (pos_ < keys_.size()) {
        ++pos_;
        advance_to_valid();
      }
      return *this;
    }

    iterator operator++(int) {
      iterator tmp = *this;
      ++(*this);
      return tmp;
    }

    [[nodiscard]] bool operator==(const iterator& other) const noexcept {
      return owner_ == other.owner_ && pos_ == other.pos_;
    }

  private:
    // Продвигает позицию до ближайшего ещё живого ключа и подгружает его актуальное значение
    void advance_to_valid() {
      if (owner_ == nullptr) {
        return;
      }
      while (pos_ < keys_.size()) {
        auto val = owner_->read(keys_[pos_]);
        if (val.has_value()) {
          current_ = std::make_pair(keys_[pos_], std::move(*val));
          return;
        }
        ++pos_; // Ключ был удалён через erase() после создания итератора — пропускаем (C5)
      }
      // Дошли до конца снимка
      keys_.clear();
      pos_ = 0;
      owner_ = nullptr;
    }

    logger* owner_ = nullptr;
    std::vector<label_type> keys_;
    std::size_t pos_ = 0;
    value_type current_{};
  };

  // Представление диапазона для range-based for: for (const auto& [k, v] : log.range(prefix))
  class range_view {
  public:
    range_view(logger* owner, std::vector<label_type> keys)
        : owner_(owner), keys_(std::move(keys)) {}

    [[nodiscard]] iterator begin() const { return iterator(owner_, keys_, 0); }
    [[nodiscard]] iterator end() const noexcept { return iterator{}; }

  private:
    logger* owner_;
    std::vector<label_type> keys_;
  };

  // Возвращает итератор на начало отсортированной последовательности всех живых записей
  [[nodiscard]] iterator begin() {
    std::vector<label_type> snapshot;
    snapshot.reserve(index_.size());
    for (const auto& [label, _] : index_) {
      snapshot.push_back(label);
    }
    return iterator(this, std::move(snapshot), 0);
  }

  [[nodiscard]] iterator end() const noexcept { return iterator{}; }

  // Вариант S = 0: диапазонный просмотр всех записей, у которых старшие 32 бита метки равны prefix_u32
  [[nodiscard]] range_view range(std::uint32_t prefix_u32) {
    // Вычисляем границы 64-битного диапазона [prefix << 32, (prefix << 32) | 0xFFFFFFFF]
    const std::uint64_t low_key = static_cast<std::uint64_t>(prefix_u32) << 32;
    const std::uint64_t high_key = low_key | 0xFFFFFFFFULL;

    std::vector<label_type> matching;
    for (auto it = index_.lower_bound(low_key);
         it != index_.end() && it->first <= high_key; ++it) {
      matching.push_back(it->first);
    }
    return range_view(this, std::move(matching));
  }

  // Возвращает накопленную статистику
  [[nodiscard]] stats statistics() const noexcept { return stats_; }

  // Доступ к тестовой конфигурации (позволяет тестам включать инъекцию отказа на лету)
  config& mutable_config() noexcept { return cfg_; }

  // Ручное уплотнение журнала (T = 2: вызывается только явно пользователем).
  // Убирает дубликаты обновлений и лишние стирания, сохраняя tombstones для ключей из summary.bin.
  void compact() {
    const auto tmp_path = dir_ / "journal.bin.tmp";
    detail::unique_fd tmp_fd(::open(tmp_path.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644));
    if (!tmp_fd.valid()) {
      throw io_error("Не удалось создать временный файл journal.bin.tmp при compact()", errno);
    }

    // 1. Записываем 16-байтный заголовок LABL
    write_initial_header(tmp_fd);
    std::uint64_t new_offset = detail::kHeaderSize;

    // Временная карта новых смещений для записей, которые попадут в уплотнённый журнал
    std::map<label_type, std::uint64_t> new_journal_offsets;

    // 2. Записываем по одной свежей record-записи для каждого живого ключа, живущего в журнале
    for (const auto& [label, meta] : index_) {
      if (meta.in_summary) {
        continue; // Эта запись уже зафиксирована в summary.bin и не менялась в журнале
      }
      const std::string val = get_value_internal(label, meta);
      const auto payload = encode_record_payload(label, val);
      const auto frame = pack_frame(payload);
      write_all_at(tmp_fd, frame, new_offset);
      new_journal_offsets[label] = new_offset;
      new_offset += frame.size();
    }

    // 3. Сохраняем tombstone-записи (erase) для тех удалённых ключей, которые есть в summary.bin,
    //    чтобы при следующем открытии старая запись из сводки не "воскресла"
    std::set<label_type> retained_tombstones;
    for (label_type dead_label : journal_tombstones_) {
      if (summary_keys_.count(dead_label) > 0) {
        std::array<std::uint8_t, 9> payload{};
        payload[0] = detail::kOpErase;
        detail::write_u64_le(payload.data() + 1, dead_label);
        const auto frame = pack_frame(payload);
        write_all_at(tmp_fd, frame, new_offset);
        new_offset += frame.size();
        retained_tombstones.insert(dead_label);
      }
    }

    // 4. Синхронизируем новый файл на диск -> атомарно подменяем journal.bin -> синхронизируем каталог
    if (::fsync(tmp_fd.get()) != 0) {
      throw io_error("Ошибка fsync(journal.bin.tmp) при compact()", errno);
    }
    ++stats_.fsync_calls;
    tmp_fd.reset();

    std::error_code ec;
    std::filesystem::rename(tmp_path, dir_ / "journal.bin", ec);
    if (ec) {
      throw io_error("Ошибка атомарного rename при compact()", ec.value());
    }
    detail::sync_directory(dir_);

    // 5. Переоткрываем новый дескриптор journal.bin и обновляем метаданные смещений в ОЗУ
    journal_fd_.reset(::open((dir_ / "journal.bin").c_str(), O_RDWR));
    if (!journal_fd_.valid()) {
      throw io_error("Не удалось переоткрыть journal.bin после compact()", errno);
    }

    for (const auto& [label, off] : new_journal_offsets) {
      index_[label].disk_offset = off;
    }
    journal_tombstones_ = std::move(retained_tombstones);
    journal_end_offset_ = new_offset;
  }

  // Формирует отсортированный файл-сводку summary.bin и очищает journal.bin (§4.3)
  void summary() {
    const auto tmp_path = dir_ / "summary.bin.tmp";
    detail::unique_fd tmp_fd(::open(tmp_path.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644));
    if (!tmp_fd.valid()) {
      throw io_error("Не удалось создать summary.bin.tmp", errno);
    }

    // 1. Записываем 16-байтный заголовок LABL в summary.bin.tmp
    write_initial_header(tmp_fd);
    std::uint64_t sum_offset = detail::kHeaderSize;

    // 2. Записываем все живые записи в отсортированном по возрастанию uint64_t порядке (std::map уже отсортирован)
    std::map<label_type, std::uint64_t> new_summary_offsets;
    std::set<label_type> new_summary_keys;

    for (const auto& [label, meta] : index_) {
      const std::string val = get_value_internal(label, meta);
      const auto payload = encode_record_payload(label, val);
      const auto frame = pack_frame(payload);
      write_all_at(tmp_fd, frame, sum_offset);
      new_summary_offsets[label] = sum_offset;
      new_summary_keys.insert(label);
      sum_offset += frame.size();
    }

    // 3. Синхронизируем временный файл сводки -> атомарно переименовываем в summary.bin -> fsync каталога
    if (::fsync(tmp_fd.get()) != 0) {
      throw io_error("Ошибка fsync(summary.bin.tmp)", errno);
    }
    ++stats_.fsync_calls;
    tmp_fd.reset();

    std::error_code ec;
    std::filesystem::rename(tmp_path, dir_ / "summary.bin", ec);
    if (ec) {
      throw io_error("Ошибка атомарного rename(summary.bin.tmp -> summary.bin)", ec.value());
    }
    detail::sync_directory(dir_);

    // 4. Обновляем дескриптор summary.bin и переводим все метаданные на чтение из сводки
    summary_fd_.reset(::open((dir_ / "summary.bin").c_str(), O_RDONLY));
    if (!summary_fd_.valid()) {
      throw io_error("Не удалось открыть новый summary.bin", errno);
    }

    for (auto& [label, meta] : index_) {
      meta.in_summary = true;
      meta.disk_offset = new_summary_offsets[label];
    }
    summary_keys_ = std::move(new_summary_keys);
    journal_tombstones_.clear();

    // 5. Обрезаем journal.bin до 16-байтного заголовка и синхронизируем
    if (::ftruncate(journal_fd_.get(), static_cast<off_t>(detail::kHeaderSize)) != 0) {
      throw io_error("Не удалось обрезать journal.bin после создания сводки", errno);
    }
    if (::fsync(journal_fd_.get()) != 0) {
      throw io_error("Ошибка fsync(journal.bin) после обрезки", errno);
    }
    ++stats_.fsync_calls;
    journal_end_offset_ = detail::kHeaderSize;
  }
  // Автономная проверка целостности файлов journal.bin и summary.bin в каталоге
  [[nodiscard]] static verify_result verify(const std::filesystem::path& dir) {
    verify_result res;
    const auto summary_path = dir / "summary.bin";
    if (std::filesystem::exists(summary_path)) {
      verify_single_file(summary_path, res, /*is_summary=*/true);
      if (!res.ok) {
        return res;
      }
    }

    const auto journal_path = dir / "journal.bin";
    if (!std::filesystem::exists(journal_path)) {
      res.ok = false;
      res.error_message = "Файл journal.bin не найден";
      return res;
    }

    verify_single_file(journal_path, res, /*is_summary=*/false);
    return res;
  }
  private:
  // Метаданные живой записи в ОЗУ (хранятся всегда, даже когда само значение вытеснено)
  struct entry_meta {
    bool in_summary = false;        // true -> значение лежит в summary.bin, false -> в journal.bin
    std::uint64_t disk_offset = 0;  // Смещение начала фрейма (8-байтного заголовка) в файле
    std::size_t value_size = 0;     // Длина строки значения в байтах
  };

  // Элемент кэша значений в ОЗУ для алгоритма CLOCK (M = 2)
  struct cache_entry {
    std::string value;
    bool referenced = true; // Бит "второго шанса" (second chance)
  };

  // Приватный конструктор: вызывается только через фабрику logger::open()
  logger(const std::filesystem::path& dir, config cfg) : dir_(dir), cfg_(std::move(cfg)) {
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    if (ec) {
      throw io_error("Не удалось создать каталог регистратора: " + dir_.string(), ec.value());
    }

    // 1. Удаляем возможные осиротевшие временные файлы после аварийного сбоя
    std::filesystem::remove(dir_ / "summary.bin.tmp", ec);
    std::filesystem::remove(dir_ / "journal.bin.tmp", ec);

    // 2. Если существует summary.bin — сначала восстанавливаем базовый снимок из него
    const auto summary_path = dir_ / "summary.bin";
    if (std::filesystem::exists(summary_path)) {
      summary_fd_.reset(::open(summary_path.c_str(), O_RDONLY));
      if (!summary_fd_.valid()) {
        throw io_error("Не удалось открыть summary.bin", errno);
      }
      recover_from_summary();
    }

    // 3. Открываем или создаём journal.bin и накатываем журнал поверх сводки
    const auto journal_path = dir_ / "journal.bin";
    const bool existed = std::filesystem::exists(journal_path);
    journal_fd_.reset(::open(journal_path.c_str(), O_RDWR | O_CREAT, 0644));
    if (!journal_fd_.valid()) {
      throw io_error("Не удалось открыть journal.bin", errno);
    }

    if (!existed || std::filesystem::file_size(journal_path) == 0) {
      write_initial_header(journal_fd_);
      detail::sync_directory(dir_);
      journal_end_offset_ = detail::kHeaderSize;
    } else {
      recover_from_journal();
    }
  }

  // Кодирует payload операции record: [0x01][u64 label][u32 len][bytes]
  [[nodiscard]] static std::vector<std::uint8_t> encode_record_payload(
      label_type label, std::string_view value) {
    const auto val_len = static_cast<std::uint32_t>(value.size());
    std::vector<std::uint8_t> payload(1 + 8 + 4 + val_len);
    payload[0] = detail::kOpRecord;
    detail::write_u64_le(payload.data() + 1, label);
    detail::write_u32_le(payload.data() + 9, val_len);
    if (val_len > 0) {
      std::memcpy(payload.data() + 13, value.data(), val_len);
    }
    return payload;
  }

  // Записывает 16-байтный заголовок "LABL" в начало файла и вызывает fsync
  void write_initial_header(const detail::unique_fd& fd) {
    std::array<std::uint8_t, detail::kHeaderSize> header{};
    std::copy(detail::kMagic.begin(), detail::kMagic.end(), header.begin());
    detail::write_u32_le(header.data() + 4, detail::kFormatVersion);

    write_all_at(fd, header, 0);
    if (::fsync(fd.get()) != 0) {
      throw io_error("Ошибка fsync после записи заголовка", errno);
    }
    ++stats_.fsync_calls;
  }

  // Гарантированно записывает весь буфер по указанному смещению через pwrite()
  static void write_all_at(const detail::unique_fd& fd, std::span<const std::uint8_t> data,
                           std::uint64_t offset) {
    std::size_t written = 0;
    while (written < data.size()) {
      const ssize_t res = ::pwrite(fd.get(), data.data() + written, data.size() - written,
                                   static_cast<off_t>(offset + written));
      if (res < 0) {
        if (errno == EINTR) {
          continue;
        }
        throw io_error("Ошибка записи данных на диск", errno);
      }
      written += static_cast<std::size_t>(res);
    }
  }

  // Упаковывает payload во фрейм формата R=0: [u32 payload_len][u32 fletcher32(payload)][payload]
  [[nodiscard]] static std::vector<std::uint8_t> pack_frame(
      std::span<const std::uint8_t> payload) {
    const auto len = static_cast<std::uint32_t>(payload.size());
    const std::uint32_t crc = fletcher32(payload);

    std::vector<std::uint8_t> frame(8 + payload.size());
    detail::write_u32_le(frame.data(), len);
    detail::write_u32_le(frame.data() + 4, crc);
    if (!payload.empty()) {
      std::memcpy(frame.data() + 8, payload.data(), payload.size());
    }
    return frame;
  }

  // Дописывает готовый фрейм в конец journal.bin с учётом политики F=0 и хуков краша (§6.3)
  void append_frame_to_journal(std::span<const std::uint8_t> frame) {
    std::size_t bytes_to_write = frame.size();
    bool inject_partial_crash = false;

    if (cfg_.fail_after_bytes.has_value()) {
      bytes_to_write = std::min(bytes_to_write, *cfg_.fail_after_bytes);
      inject_partial_crash = true;
    }

    write_all_at(journal_fd_, frame.first(bytes_to_write), journal_end_offset_);

    if (inject_partial_crash) {
      cfg_.fail_after_bytes.reset();
      throw io_error("Инъекция отказа: имитация обрыва хвоста при записи в журнал");
    }

    if (cfg_.fail_before_fsync) {
      cfg_.fail_before_fsync = false;
      throw io_error("Инъекция отказа: имитация сбоя перед fsync()");
    }

    if (::fsync(journal_fd_.get()) != 0) {
      throw io_error("Ошибка fsync() после записи в журнал", errno);
    }
    ++stats_.fsync_calls;
    journal_end_offset_ += frame.size();
  }

  // --- Алгоритм вытеснения CLOCK (M = 2) ---

  // Удаляет конкретную метку из кэша ОЗУ (при удалении или перезаписи)
  void evict_specific_from_ram(label_type label) {
    auto it = ram_cache_.find(label);
    if (it == ram_cache_.end()) {
      return;
    }
    stats_.ram_bytes_used -= it->second.value.size();
    ram_cache_.erase(it);

    // Убираем ключ из циклического списка стрелки CLOCK и корректируем позицию clock_hand_
    auto ring_it = std::find(clock_ring_.begin(), clock_ring_.end(), label);
    if (ring_it != clock_ring_.end()) {
      const auto idx = static_cast<std::size_t>(std::distance(clock_ring_.begin(), ring_it));
      clock_ring_.erase(ring_it);
      if (clock_ring_.empty()) {
        clock_hand_ = 0;
      } else if (idx < clock_hand_) {
        --clock_hand_;
      } else if (clock_hand_ >= clock_ring_.size()) {
        clock_hand_ = 0;
      }
    }
  }

  // Помещает значение в кэш ОЗУ; при превышении cfg_.ram_limit вытесняет жертв по алгоритму CLOCK
  void put_in_ram_cache(label_type label, std::string value) {
    const std::size_t needed = value.size();
    if (needed > cfg_.ram_limit) {
      // Если одно значение само по себе больше всего лимита ОЗУ — не кэшируем его (читаем с диска)
      return;
    }

    // Освобождаем место по алгоритму CLOCK ("второй шанс"), пока не хватит памяти
    while (!clock_ring_.empty() && (stats_.ram_bytes_used + needed > cfg_.ram_limit)) {
      if (clock_hand_ >= clock_ring_.size()) {
        clock_hand_ = 0;
      }
      const label_type candidate = clock_ring_[clock_hand_];
      auto& entry = ram_cache_.at(candidate);

      if (entry.referenced) {
        // Даём второй шанс: сбрасываем бит обращения и двигаем стрелку часов дальше
        entry.referenced = false;
        clock_hand_ = (clock_hand_ + 1) % clock_ring_.size();
      } else {
        // Жертва найдена (referenced == false) -> выгружаем значение из ОЗУ!
        stats_.ram_bytes_used -= entry.value.size();
        ram_cache_.erase(candidate);
        clock_ring_.erase(clock_ring_.begin() + static_cast<std::ptrdiff_t>(clock_hand_));
        if (!clock_ring_.empty() && clock_hand_ >= clock_ring_.size()) {
          clock_hand_ = 0;
        }
        ++stats_.evictions;
      }
    }

    // Добавляем новую запись в кэш и в циклический список CLOCK
    stats_.ram_bytes_used += needed;
    ram_cache_[label] = cache_entry{std::move(value), /*referenced=*/true};
    clock_ring_.insert(clock_ring_.begin() + static_cast<std::ptrdiff_t>(clock_hand_), label);
    clock_hand_ = (clock_hand_ + 1) % clock_ring_.size();
  }

  // Дочитывает значение с диска по его метаданным (из summary.bin или journal.bin)
  [[nodiscard]] std::string load_value_from_disk(const entry_meta& meta) const {
    const detail::unique_fd& fd = meta.in_summary ? summary_fd_ : journal_fd_;
    // Смещение самой строки внутри фрейма: 8 (заголовок фрейма) + 1 (опкод) + 8 (label) + 4 (len) = 21 байт
    const std::uint64_t str_offset = meta.disk_offset + 21;
    std::string result(meta.value_size, '\0');
    if (meta.value_size > 0) {
      if (::pread(fd.get(), result.data(), meta.value_size, static_cast<off_t>(str_offset)) !=
          static_cast<ssize_t>(meta.value_size)) {
        throw io_error("Ошибка чтения вытесненного значения с диска", errno);
      }
    }
    return result;
  }

  // Внутренний помощник для compact() и summary(): берёт значение из кэша или с диска без смены CLOCK
  [[nodiscard]] std::string get_value_internal(label_type label, const entry_meta& meta) const {
    auto ram_it = ram_cache_.find(label);
    if (ram_it != ram_cache_.end()) {
      return ram_it->second.value;
    }
    return load_value_from_disk(meta);
  }

 // Восстановление базового снимка из summary.bin при открытии
  void recover_from_summary() {
    const std::uint64_t file_size = std::filesystem::file_size(dir_ / "summary.bin");
    validate_file_header(summary_fd_, file_size, "summary.bin");

    std::uint64_t offset = detail::kHeaderSize;
    while (offset < file_size) {
      if (file_size - offset < 8) {
        throw corrupt_error("Файл summary.bin обрезан в заголовке записи");
      }
      std::array<std::uint8_t, 8> frame_hdr{};
      if (::pread(summary_fd_.get(), frame_hdr.data(), 8, static_cast<off_t>(offset)) != 8) {
        throw io_error("Ошибка чтения заголовка записи из summary.bin", errno);
      }
      const std::uint32_t payload_len = detail::read_u32_le(frame_hdr.data());
      const std::uint32_t expected_crc = detail::read_u32_le(frame_hdr.data() + 4);
      if (file_size - (offset + 8) < payload_len) {
        throw corrupt_error("Файл summary.bin обрезан внутри payload");
      }

      std::vector<std::uint8_t> payload(payload_len);
      if (payload_len > 0 &&
          ::pread(summary_fd_.get(), payload.data(), payload_len, static_cast<off_t>(offset + 8)) !=
              static_cast<ssize_t>(payload_len)) {
        throw io_error("Ошибка чтения payload из summary.bin", errno);
      }
      if (fletcher32(payload) != expected_crc || payload.size() < 13 ||
          payload[0] != detail::kOpRecord) {
        throw corrupt_error("Повреждённая запись в summary.bin");
      }

      const label_type label = detail::read_u64_le(payload.data() + 1);
      const std::uint32_t str_len = detail::read_u32_le(payload.data() + 9);
      if (payload.size() != 13 + static_cast<std::size_t>(str_len)) {
        throw corrupt_error("Неверная длина строки в summary.bin");
      }

      std::string val(reinterpret_cast<const char*>(payload.data() + 13), str_len);
      entry_meta meta;
      meta.in_summary = true;
      meta.disk_offset = offset;
      meta.value_size = str_len;
      index_[label] = meta;
      summary_keys_.insert(label);
      put_in_ram_cache(label, std::move(val));

      offset += 8 + static_cast<std::uint64_t>(payload_len);
    }
    stats_.live_records = index_.size();
  }

  // Восстановление из journal.bin поверх summary.bin
  void recover_from_journal() {
    const std::uint64_t file_size = std::filesystem::file_size(dir_ / "journal.bin");
    validate_file_header(journal_fd_, file_size, "journal.bin");

    std::uint64_t offset = detail::kHeaderSize;
    while (offset < file_size) {
      if (file_size - offset < 8) {
        break;
      }
      std::array<std::uint8_t, 8> frame_hdr{};
      if (::pread(journal_fd_.get(), frame_hdr.data(), 8, static_cast<off_t>(offset)) != 8) {
        throw io_error("Ошибка чтения заголовка записи при восстановлении", errno);
      }
      const std::uint32_t payload_len = detail::read_u32_le(frame_hdr.data());
      const std::uint32_t expected_crc = detail::read_u32_le(frame_hdr.data() + 4);
      if (file_size - (offset + 8) < payload_len) {
        break;
      }

      std::vector<std::uint8_t> payload(payload_len);
      if (payload_len > 0 &&
          ::pread(journal_fd_.get(), payload.data(), payload_len, static_cast<off_t>(offset + 8)) !=
              static_cast<ssize_t>(payload_len)) {
        throw io_error("Ошибка чтения payload при восстановлении", errno);
      }
      if (fletcher32(payload) != expected_crc || !apply_recovered_payload(payload, offset)) {
        break;
      }

      offset += 8 + static_cast<std::uint64_t>(payload_len);
      ++stats_.total_entries;
    }

    if (offset < file_size) {
      stats_.truncated_tail = static_cast<std::size_t>(file_size - offset);
      if (::ftruncate(journal_fd_.get(), static_cast<off_t>(offset)) != 0) {
        throw io_error("Не удалось обрезать оборванный хвост journal.bin", errno);
      }
      if (::fsync(journal_fd_.get()) != 0) {
        throw io_error("Ошибка fsync после обрезки хвоста journal.bin", errno);
      }
      ++stats_.fsync_calls;
    }

    journal_end_offset_ = offset;
    stats_.live_records = index_.size();
  }
  [[nodiscard]] bool apply_recovered_payload(std::span<const std::uint8_t> payload,
                                             std::uint64_t frame_offset) {
    if (payload.empty()) {
      return false;
    }
    const std::uint8_t op = payload[0];
    if (op == detail::kOpRecord) {
      if (payload.size() < 13) {
        return false;
      }
      const label_type label = detail::read_u64_le(payload.data() + 1);
      const std::uint32_t str_len = detail::read_u32_le(payload.data() + 9);
      if (payload.size() != 13 + static_cast<std::size_t>(str_len)) {
        return false;
      }
      std::string val(reinterpret_cast<const char*>(payload.data() + 13), str_len);
      evict_specific_from_ram(label);
      journal_tombstones_.erase(label);
      entry_meta meta;
      meta.in_summary = false;
      meta.disk_offset = frame_offset;
      meta.value_size = str_len;
      index_[label] = meta;
      put_in_ram_cache(label, std::move(val));
      return true;
    }
    if (op == detail::kOpErase) {
      if (payload.size() != 9) {
        return false;
      }
      const label_type label = detail::read_u64_le(payload.data() + 1);
      evict_specific_from_ram(label);
      index_.erase(label);
      journal_tombstones_.insert(label);
      return true;
    }
    return false;
  }

  static void validate_file_header(const detail::unique_fd& fd, std::uint64_t file_size,
                                   std::string_view name) {
    if (file_size < detail::kHeaderSize) {
      throw corrupt_error("Файл " + std::string(name) + " повреждён: размер меньше 16 байт");
    }
    std::array<std::uint8_t, detail::kHeaderSize> header{};
    if (::pread(fd.get(), header.data(), header.size(), 0) !=
        static_cast<ssize_t>(header.size())) {
      throw io_error("Ошибка чтения заголовка " + std::string(name), errno);
    }
    if (!std::equal(detail::kMagic.begin(), detail::kMagic.end(), header.begin())) {
      throw corrupt_error("Неверная сигнатура заголовка в " + std::string(name));
    }
    const std::uint32_t ver = detail::read_u32_le(header.data() + 4);
    if (ver != detail::kFormatVersion) {
      throw unknown_version("Неизвестная версия формата в " + std::string(name) + ": " +
                            std::to_string(ver));
    }
  }

  static void verify_single_file(const std::filesystem::path& path, verify_result& res,
                                 bool is_summary) {
    detail::unique_fd fd(::open(path.c_str(), O_RDONLY));
    if (!fd.valid()) {
      res.ok = false;
      res.error_message = "Не удалось открыть " + path.filename().string();
      return;
    }
    const std::uint64_t file_size = std::filesystem::file_size(path);
    if (file_size < detail::kHeaderSize) {
      res.ok = false;
      res.error_message = "Размер " + path.filename().string() + " меньше 16 байт";
      return;
    }
    std::array<std::uint8_t, detail::kHeaderSize> header{};
    if (::pread(fd.get(), header.data(), header.size(), 0) !=
        static_cast<ssize_t>(header.size())) {
      res.ok = false;
      res.error_message = "Ошибка чтения заголовка " + path.filename().string();
      return;
    }
    if (!std::equal(detail::kMagic.begin(), detail::kMagic.end(), header.begin())) {
      res.ok = false;
      res.error_message = "Неверная магия в " + path.filename().string();
      return;
    }
    const std::uint32_t ver = detail::read_u32_le(header.data() + 4);
    if (ver != detail::kFormatVersion) {
      res.ok = false;
      res.error_message = "Неверная версия в " + path.filename().string();
      return;
    }

    std::uint64_t offset = detail::kHeaderSize;
    while (offset < file_size) {
      if (file_size - offset < 8) {
        res.ok = false;
        if (!is_summary) {
          res.valid_journal_bytes = offset;
        }
        res.error_message = "Обрыв заголовка записи в " + path.filename().string();
        return;
      }
      std::array<std::uint8_t, 8> frame_hdr{};
      if (::pread(fd.get(), frame_hdr.data(), 8, static_cast<off_t>(offset)) != 8) {
        res.ok = false;
        return;
      }
      const std::uint32_t payload_len = detail::read_u32_le(frame_hdr.data());
      const std::uint32_t expected_crc = detail::read_u32_le(frame_hdr.data() + 4);
      if (file_size - (offset + 8) < payload_len) {
        res.ok = false;
        if (!is_summary) {
          res.valid_journal_bytes = offset;
        }
        res.error_message = "Обрыв payload в " + path.filename().string();
        return;
      }
      std::vector<std::uint8_t> payload(payload_len);
      if (payload_len > 0 &&
          ::pread(fd.get(), payload.data(), payload_len, static_cast<off_t>(offset + 8)) !=
              static_cast<ssize_t>(payload_len)) {
        res.ok = false;
        return;
      }
      if (fletcher32(payload) != expected_crc) {
        res.ok = false;
        if (!is_summary) {
          res.valid_journal_bytes = offset;
        }
        res.error_message = "Ошибка CRC в " + path.filename().string();
        return;
      }
      offset += 8 + static_cast<std::uint64_t>(payload_len);
      if (!is_summary) {
        ++res.valid_journal_entries;
      }
    }
    if (!is_summary) {
      res.valid_journal_bytes = offset;
    }
  }

  std::filesystem::path dir_;
  config cfg_;
  detail::unique_fd journal_fd_;
  detail::unique_fd summary_fd_;
  std::uint64_t journal_end_offset_ = 0;

  std::map<label_type, entry_meta> index_;
  std::set<label_type> summary_keys_;
  std::set<label_type> journal_tombstones_;

  // Структуры для алгоритма вытеснения CLOCK (M = 2)
  std::map<label_type, cache_entry> ram_cache_;
  std::vector<label_type> clock_ring_;
  std::size_t clock_hand_ = 0;

  stats stats_;
};

} // namespace lablog
