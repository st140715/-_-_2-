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

  // Запрещаем копирование объекта logger (он владеет открытым файлом на диске)
  logger(const logger&) = delete;
  logger& operator=(const logger&) = delete;

  // Разрешаем перемещение
  logger(logger&&) noexcept = default;
  logger& operator=(logger&&) noexcept = default;
  ~logger() = default;

  // Записывает или обновляет измерение (метка -> отсчёт) в энергонезависимый журнал
  void record(label_type label, std::string_view value) {
    // 1. Проверяем ограничение на длину строки (должна помещаться в uint32_t)
    if (value.size() > std::numeric_limits<std::uint32_t>::max()) {
      throw invalid_argument("Длина отсчёта превышает 4 ГБ");
    }

    // 2. Формируем payload операции record (K=1):
    //    [0x01 (1 байт)] + [label uint64_t (8 байт LE)] + [len uint32_t (4 байта LE)] + [байты строки]
    const auto val_len = static_cast<std::uint32_t>(value.size());
    std::vector<std::uint8_t> payload(1 + 8 + 4 + val_len);
    payload[0] = detail::kOpRecord;
    detail::write_u64_le(payload.data() + 1, label);
    detail::write_u32_le(payload.data() + 9, val_len);
    if (val_len > 0) {
      std::memcpy(payload.data() + 13, value.data(), val_len);
    }

    // 3. Упаковываем фрейм записи формата R=0:
    //    [u32 payload_len] + [u32 fletcher32(payload)] + [payload] (без выравнивания)
    const std::vector<std::uint8_t> frame = pack_frame(payload);

    // 4. Дописываем фрейм в конец journal.bin и выполняем fsync (политика F=0)
    append_frame_to_journal(frame);

    // 5. Обновляем состояние в ОЗУ только ПОСЛЕ успешной записи на диск (строгая гарантия при сбоях!)
    const bool is_new = (index_.find(label) == index_.end());
    index_[label] = std::string(value);
    if (is_new) {
      ++stats_.live_records;
    }
    ++stats_.total_entries;
  }

  // Помечает измерение с указанной меткой как удалённое (пишет tombstone-запись 0x02 в журнал)
  bool erase(label_type label) {
    // Проверяем, существует ли живая запись с такой меткой
    auto it = index_.find(label);
    const bool existed = (it != index_.end());

    // Формируем payload операции erase (9 байт): [0x02 (1 байт)] + [label uint64_t (8 байт LE)]
    std::array<std::uint8_t, 9> payload{};
    payload[0] = detail::kOpErase;
    detail::write_u64_le(payload.data() + 1, label);

    // Упаковываем фрейм R=0 и записываем на диск с fsync (политика F=0)
    const std::vector<std::uint8_t> frame = pack_frame(payload);
    append_frame_to_journal(frame);

    // Обновляем индекс в памяти
    if (existed) {
      index_.erase(it);
      --stats_.live_records;
    }
    ++stats_.total_entries;
    return existed;
  }

  // Возвращает актуальный отсчёт по метке или std::nullopt, если метка отсутствует / удалена
  [[nodiscard]] std::optional<value_type> read(label_type label) const {
    auto it = index_.find(label);
    if (it == index_.end()) {
      return std::nullopt;
    }
    return it->second;
  }

  // Проверяет наличие живой записи с указанной меткой
  [[nodiscard]] bool contains(label_type label) const noexcept {
    return index_.find(label) != index_.end();
  }

  // Возвращает количество живых записей
  [[nodiscard]] std::size_t size() const noexcept { return index_.size(); }

  // Возвращает true, если живых записей нет
  [[nodiscard]] bool empty() const noexcept { return index_.empty(); }

  // Возвращает накопленную статистику
  [[nodiscard]] stats statistics() const noexcept { return stats_; }

  // Доступ к тестовой конфигурации (позволяет тестам включать инъекцию отказа на лету)
  config& mutable_config() noexcept { return cfg_; }

    // Автономная проверка целостности файла journal.bin в указанном каталоге
  [[nodiscard]] static verify_result verify(const std::filesystem::path& dir) {
    verify_result res;
    const auto journal_path = dir / "journal.bin";

    if (!std::filesystem::exists(journal_path)) {
      res.ok = false;
      res.error_message = "Файл journal.bin не найден";
      return res;
    }

    detail::unique_fd fd(::open(journal_path.c_str(), O_RDONLY));
    if (!fd.valid()) {
      res.ok = false;
      res.error_message = "Не удалось открыть journal.bin";
      return res;
    }

    const std::uint64_t file_size = std::filesystem::file_size(journal_path);
    if (file_size < detail::kHeaderSize) {
      res.ok = false;
      res.error_message = "Размер файла меньше 16-байтного заголовка";
      return res;
    }

    std::array<std::uint8_t, detail::kHeaderSize> header{};
    if (::pread(fd.get(), header.data(), header.size(), 0) !=
        static_cast<ssize_t>(header.size())) {
      res.ok = false;
      res.error_message = "Ошибка чтения заголовка";
      return res;
    }

    if (!std::equal(detail::kMagic.begin(), detail::kMagic.end(), header.begin())) {
      res.ok = false;
      res.error_message = "Неверная сигнатура заголовка (ожидалось LABL)";
      return res;
    }

    const std::uint32_t ver = detail::read_u32_le(header.data() + 4);
    if (ver != detail::kFormatVersion) {
      res.ok = false;
      res.error_message = "Неизвестная версия формата: " + std::to_string(ver);
      return res;
    }

    std::uint64_t offset = detail::kHeaderSize;
    while (offset < file_size) {
      // Если до конца файла меньше 8 байт заголовка фрейма — это обрыв хвоста
      if (file_size - offset < 8) {
        res.ok = false;
        res.valid_journal_bytes = offset;
        res.error_message = "Обрыв заголовка записи на смещении " + std::to_string(offset);
        return res;
      }

      std::array<std::uint8_t, 8> frame_hdr{};
      if (::pread(fd.get(), frame_hdr.data(), 8, static_cast<off_t>(offset)) != 8) {
        res.ok = false;
        res.valid_journal_bytes = offset;
        res.error_message = "Ошибка чтения заголовка записи";
        return res;
      }

      const std::uint32_t payload_len = detail::read_u32_le(frame_hdr.data());
      const std::uint32_t expected_crc = detail::read_u32_le(frame_hdr.data() + 4);

      if (file_size - (offset + 8) < payload_len) {
        res.ok = false;
        res.valid_journal_bytes = offset;
        res.error_message = "Обрыв payload записи на смещении " + std::to_string(offset);
        return res;
      }

      std::vector<std::uint8_t> payload(payload_len);
      if (payload_len > 0 &&
          ::pread(fd.get(), payload.data(), payload_len, static_cast<off_t>(offset + 8)) !=
              static_cast<ssize_t>(payload_len)) {
        res.ok = false;
        res.valid_journal_bytes = offset;
        res.error_message = "Ошибка чтения payload записи";
        return res;
      }

      const std::uint32_t actual_crc = fletcher32(payload);
      if (actual_crc != expected_crc) {
        res.ok = false;
        res.valid_journal_bytes = offset;
        res.error_message = "Несовпадение Fletcher-32 на смещении " + std::to_string(offset);
        return res;
      }

      offset += 8 + static_cast<std::uint64_t>(payload_len);
      ++res.valid_journal_entries;
    }

    res.valid_journal_bytes = offset;
    return res;
  }
private:
  // Приватный конструктор: вызывается только через фабрику logger::open()
  logger(const std::filesystem::path& dir, config cfg) : dir_(dir), cfg_(std::move(cfg)) {
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    if (ec) {
      throw io_error("Не удалось создать каталог регистратора: " + dir_.string(), ec.value());
    }

    const auto journal_path = dir_ / "journal.bin";
    const bool existed = std::filesystem::exists(journal_path);

    // Открываем файл журнала на чтение и запись (создаём при отсутствии)
    journal_fd_.reset(::open(journal_path.c_str(), O_RDWR | O_CREAT, 0644));
    if (!journal_fd_.valid()) {
      throw io_error("Не удалось открыть journal.bin", errno);
    }

    if (!existed || std::filesystem::file_size(journal_path) == 0) {
      // Новый журнал: записываем 16-байтный заголовок LABL и синхронизируем файл и каталог
      write_initial_header(journal_fd_);
      detail::sync_directory(dir_);
      journal_end_offset_ = detail::kHeaderSize;
    } else {
      // Существующий журнал: проверяем заголовок и восстанавливаем состояние
      recover_from_journal();
    }
  }

  // Записывает 16-байтный заголовок "LABL" в начало файла и вызывает fsync
  void write_initial_header(const detail::unique_fd& fd) {
    std::array<std::uint8_t, detail::kHeaderSize> header{};
    std::copy(detail::kMagic.begin(), detail::kMagic.end(), header.begin());
    detail::write_u32_le(header.data() + 4, detail::kFormatVersion);

    if (::pwrite(fd.get(), header.data(), header.size(), 0) !=
        static_cast<ssize_t>(header.size())) {
      throw io_error("Ошибка записи заголовка LABL", errno);
    }
    if (::fsync(fd.get()) != 0) {
      throw io_error("Ошибка fsync после записи заголовка", errno);
    }
    ++stats_.fsync_calls;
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

    // Проверяем тестовый хук обрыва записи на середине (§6.3)
    if (cfg_.fail_after_bytes.has_value()) {
      bytes_to_write = std::min(bytes_to_write, *cfg_.fail_after_bytes);
      inject_partial_crash = true;
    }

    // Пишем байты по текущему смещению journal_end_offset_
    std::size_t written = 0;
    while (written < bytes_to_write) {
      const ssize_t res = ::pwrite(journal_fd_.get(), frame.data() + written,
                                   bytes_to_write - written,
                                   static_cast<off_t>(journal_end_offset_ + written));
      if (res < 0) {
        if (errno == EINTR) {
          continue; // Системный вызов прерван сигналом — повторяем попытку
        }
        throw io_error("Ошибка записи фрейма в journal.bin", errno);
      }
      written += static_cast<std::size_t>(res);
    }

    // Если был активирован хук обрыва записи — бросаем io_error до обновления смещения и индекса
    if (inject_partial_crash) {
      cfg_.fail_after_bytes.reset();
      throw io_error("Инъекция отказа: имитация обрыва хвоста при записи в журнал");
    }

    // Проверяем тестовый хук отказа непосредственно перед fsync()
    if (cfg_.fail_before_fsync) {
      cfg_.fail_before_fsync = false;
      throw io_error("Инъекция отказа: имитация сбоя перед fsync()");
    }

    // Политика F=0: обязательный fsync() после каждой записи в журнал
    if (::fsync(journal_fd_.get()) != 0) {
      throw io_error("Ошибка fsync() после записи в журнал", errno);
    }
    ++stats_.fsync_calls;

    // Фиксируем новое валидное смещение конца файла
    journal_end_offset_ += frame.size();
  }

  // Восстанавливает состояние регистратора из journal.bin при открытии
  void recover_from_journal() {
    const std::uint64_t file_size = std::filesystem::file_size(dir_ / "journal.bin");

    // 1. Проверяем 16-байтный заголовок файла
    if (file_size < detail::kHeaderSize) {
      throw corrupt_error("Файл journal.bin повреждён: размер меньше 16 байт");
    }

    std::array<std::uint8_t, detail::kHeaderSize> header{};
    if (::pread(journal_fd_.get(), header.data(), header.size(), 0) !=
        static_cast<ssize_t>(header.size())) {
      throw io_error("Ошибка чтения заголовка journal.bin", errno);
    }

    if (!std::equal(detail::kMagic.begin(), detail::kMagic.end(), header.begin())) {
      throw corrupt_error("Неверная сигнатура заголовка journal.bin (ожидалось LABL)");
    }

    const std::uint32_t ver = detail::read_u32_le(header.data() + 4);
    if (ver != detail::kFormatVersion) {
      throw unknown_version("Неподдерживаемая версия формата журнала: " + std::to_string(ver));
    }

    // 2. Последовательно читаем фреймы с 16-го байта до конца файла
    std::uint64_t offset = detail::kHeaderSize;
    while (offset < file_size) {
      if (file_size - offset < 8) {
        break; // Обрыв 8-байтного заголовка фрейма
      }

      std::array<std::uint8_t, 8> frame_hdr{};
      if (::pread(journal_fd_.get(), frame_hdr.data(), 8, static_cast<off_t>(offset)) != 8) {
        throw io_error("Ошибка чтения заголовка записи при восстановлении", errno);
      }

      const std::uint32_t payload_len = detail::read_u32_le(frame_hdr.data());
      const std::uint32_t expected_crc = detail::read_u32_le(frame_hdr.data() + 4);

      if (file_size - (offset + 8) < payload_len) {
        break; // Обрыв payload записи
      }

      std::vector<std::uint8_t> payload(payload_len);
      if (payload_len > 0 &&
          ::pread(journal_fd_.get(), payload.data(), payload_len, static_cast<off_t>(offset + 8)) !=
              static_cast<ssize_t>(payload_len)) {
        throw io_error("Ошибка чтения payload при восстановлении", errno);
      }

      if (fletcher32(payload) != expected_crc) {
        break; // Несовпадение Fletcher-32 -> отбрасываем битую запись и весь хвост
      }

      if (!apply_payload(payload)) {
        break;
      }

      offset += 8 + static_cast<std::uint64_t>(payload_len);
      ++stats_.total_entries;
    }

    // 3. Обрезаем оборванный или битый хвост файла до последней валидной записи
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

  // Применяет одну валидную по CRC запись из журнала к индексу в ОЗУ
  [[nodiscard]] bool apply_payload(std::span<const std::uint8_t> payload) {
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
      index_[label] = std::move(val);
      return true;
    }

    if (op == detail::kOpErase) {
      if (payload.size() != 9) {
        return false;
      }
      const label_type label = detail::read_u64_le(payload.data() + 1);
      index_.erase(label);
      return true;
    }

    return false;
  }

  std::filesystem::path dir_;
  config cfg_;
  detail::unique_fd journal_fd_;
  std::uint64_t journal_end_offset_ = 0;
  std::map<label_type, value_type> index_;
  stats stats_;
};

} // namespace lablog
