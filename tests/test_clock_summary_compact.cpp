#include "lablog/lablog.hpp"
#include "test_utils.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace {

// Тест проверяет алгоритм вытеснения CLOCK (M=2) и дочитывание вытесненных значений с диска (C7)
void test_clock_eviction_and_disk_reload() {
  const auto tmp_dir = std::filesystem::temp_directory_path() / "lablog_test_clock";
  std::filesystem::remove_all(tmp_dir);

  // Ставим маленький лимит ОЗУ: 20 байт (поместятся только две 10-байтные строки)
  lablog::config cfg;
  cfg.ram_limit = 20;

  auto log = lablog::logger::open(tmp_dir, cfg);
  log.record(1, "aaaaaaaaaa"); // 10 байт в ОЗУ
  log.record(2, "bbbbbbbbbb"); // 10 байт в ОЗУ (итого 20 байт, лимит заполнен)
  CHECK(log.statistics().ram_bytes_used == 20);
  CHECK(log.statistics().evictions == 0);

  // Обращаемся к ключу 1 -> ставим ему бит "второго шанса" (referenced = true)
  CHECK(log.read(1) == "aaaaaaaaaa");

  // Записываем ключ 3 (10 байт) -> CLOCK должен дать второй шанс ключу 1 и вытеснить ключ 2!
  log.record(3, "cccccccccc");
  CHECK(log.statistics().evictions >= 1);
  CHECK(log.statistics().ram_bytes_used <= 20);

  // Все три ключа должны читаться без потерь (ключ 2 подгрузится с диска через pread)
  CHECK(log.read(1) == "aaaaaaaaaa");
  CHECK(log.read(2) == "bbbbbbbbbb");
  CHECK(log.read(3) == "cccccccccc");

  std::filesystem::remove_all(tmp_dir);
}

// Тест проверяет summary(), ручной compact() (T=2) и защиту от "воскрешения" удалённых ключей
void test_summary_and_compact_tombstone_safety() {
  const auto tmp_dir = std::filesystem::temp_directory_path() / "lablog_test_summary_compact";
  std::filesystem::remove_all(tmp_dir);

  {
    auto log = lablog::logger::open(tmp_dir);
    log.record(10, "ten");
    log.record(20, "twenty");
    log.record(30, "thirty");

    // Создаём сводку summary.bin: все 3 ключа уходят в сводку, journal.bin обрезается до 16 байт
    log.summary();
    CHECK(std::filesystem::exists(tmp_dir / "summary.bin"));
    CHECK(std::filesystem::file_size(tmp_dir / "journal.bin") == 16);

    // Теперь удаляем ключ 20 (пишется tombstone в journal.bin) и обновляем ключ 30 дважды
    CHECK(log.erase(20) == true);
    log.record(30, "thirty_v2");
    log.record(30, "thirty_v3");

    const auto size_before_compact = std::filesystem::file_size(tmp_dir / "journal.bin");

    // Вызываем ручное уплотнение compact() (T = 2)
    log.compact();
    const auto size_after_compact = std::filesystem::file_size(tmp_dir / "journal.bin");
    // Журнал должен уменьшиться (дубликат "thirty_v2" ушёл), но tombstone для 20 должен остаться!
    CHECK(size_after_compact < size_before_compact);
  }

  // Переоткрываем регистратор: ключ 20 НЕ должен воскреснуть из summary.bin!
  {
    auto reopened = lablog::logger::open(tmp_dir);
    CHECK(reopened.read(10) == "ten");
    CHECK(reopened.read(20) == std::nullopt);
    CHECK(reopened.read(30) == "thirty_v3");
    CHECK(reopened.size() == 2);

    // Проверяем целостность обоих файлов через verify()
    const auto v = lablog::logger::verify(tmp_dir);
    CHECK(v.ok);
  }

  std::filesystem::remove_all(tmp_dir);
}

} // namespace

int main() {
  test_clock_eviction_and_disk_reload();
  test_summary_and_compact_tombstone_safety();
  return 0;
}