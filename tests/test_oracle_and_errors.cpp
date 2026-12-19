#include "lablog/lablog.hpp"
#include "test_utils.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <string>

namespace {

// Тест обработки повреждённого заголовка (corrupt_error) и чужой версии (unknown_version)
void test_corrupt_header_and_unknown_version() {
  const auto tmp_dir = std::filesystem::temp_directory_path() / "lablog_test_corrupt";
  std::filesystem::remove_all(tmp_dir);
  std::filesystem::create_directories(tmp_dir);

  // 1. Записываем неверную сигнатуру в заголовок journal.bin -> ожидаем corrupt_error
  {
    std::ofstream out(tmp_dir / "journal.bin", std::ios::binary);
    const char bad_magic[16] = {'B', 'A', 'D', '!', 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    out.write(bad_magic, 16);
  }
  bool caught_corrupt = false;
  try {
    auto log = lablog::logger::open(tmp_dir);
  } catch (const lablog::corrupt_error&) {
    caught_corrupt = true;
  }
  CHECK(caught_corrupt);

  // 2. Записываем верную сигнатуру LABL, но версию 99 -> ожидаем unknown_version
  {
    std::ofstream out(tmp_dir / "journal.bin", std::ios::binary);
    const char bad_ver[16] = {'L', 'A', 'B', 'L', 99, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    out.write(bad_ver, 16);
  }
  bool caught_version = false;
  try {
    auto log = lablog::logger::open(tmp_dir);
  } catch (const lablog::unknown_version&) {
    caught_version = true;
  }
  CHECK(caught_version);

  std::filesystem::remove_all(tmp_dir);
}

// Тест детерминированного краша непосредственно перед fsync() (§6.3)
void test_crash_before_fsync() {
  const auto tmp_dir = std::filesystem::temp_directory_path() / "lablog_test_crash_fsync";
  std::filesystem::remove_all(tmp_dir);

  {
    auto log = lablog::logger::open(tmp_dir);
    log.record(10, "committed");

    // Включаем отказ прямо перед fsync() при следующей записи
    log.mutable_config().fail_before_fsync = true;
    bool threw = false;
    try {
      log.record(20, "uncommitted");
    } catch (const lablog::io_error&) {
      threw = true;
    }
    CHECK(threw);
    CHECK(log.read(20) == std::nullopt);
  }

  // Переоткрываем и проверяем через verify(), что структура журнала цела
  const auto v = lablog::logger::verify(tmp_dir);
  CHECK(v.ok);

  std::filesystem::remove_all(tmp_dir);
}

// Модельный oracle-тест (§6.2): сравнивает поведение lablog со std::map на 500 случайных операциях
void test_model_oracle_against_std_map() {
  const auto tmp_dir = std::filesystem::temp_directory_path() / "lablog_test_oracle";
  std::filesystem::remove_all(tmp_dir);

  lablog::config cfg;
  cfg.ram_limit = 128; // Провоцируем постоянные вытеснения CLOCK
  auto log = std::make_unique<lablog::logger>(lablog::logger::open(tmp_dir, cfg));
  std::map<std::uint64_t, std::string> model;

  std::mt19937_64 rng(42);
  std::uniform_int_distribution<std::uint64_t> key_dist(0, 39);
  std::uniform_int_distribution<int> op_dist(0, 99);

  for (int step = 0; step < 500; ++step) {
    const std::uint64_t key = key_dist(rng);
    const int op = op_dist(rng);

    if (op < 55) {
      // record
      const std::string val = "val_" + std::to_string(key) + "_" + std::to_string(step);
      log->record(key, val);
      model[key] = val;
    } else if (op < 80) {
      // erase
      const bool expected = (model.erase(key) > 0);
      const bool actual = log->erase(key);
      CHECK(actual == expected);
    } else if (op < 88) {
      // ручной compact()
      log->compact();
    } else if (op < 94) {
      // сводка summary()
      log->summary();
    } else {
      // переоткрытие с диска
      log.reset();
      log = std::make_unique<lablog::logger>(lablog::logger::open(tmp_dir, cfg));
    }

    // Сверяем случайный ключ и общий размер с эталонной моделью std::map
    CHECK(log->size() == model.size());
    const std::uint64_t probe = key_dist(rng);
    auto model_it = model.find(probe);
    auto actual_val = log->read(probe);
    if (model_it == model.end()) {
      CHECK(!actual_val.has_value());
    } else {
      CHECK(actual_val.has_value() && *actual_val == model_it->second);
    }
  }

  // Финальная полная сверка через отсортированный итератор
  std::map<std::uint64_t, std::string> collected;
  for (const auto& [k, v] : *log) {
    collected[k] = v;
  }
  CHECK(collected == model);

  log.reset();
  std::filesystem::remove_all(tmp_dir);
}

} // namespace

int main() {
  test_corrupt_header_and_unknown_version();
  test_crash_before_fsync();
  test_model_oracle_against_std_map();
  return 0;
}