#include "lablog/lablog.hpp"
#include "test_utils.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {

// Вспомогательная функция: читает все байты файла в std::vector<uint8_t>
std::vector<std::uint8_t> read_file_bytes(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  CHECK(in.is_open());
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Тест проверяет точное побайтовое совпадение файла journal.bin с КП-1 и КП-2 из §5.1 и README.md
void test_control_sequences_kp1_and_kp2() {
  const auto tmp_dir = std::filesystem::temp_directory_path() / "lablog_test_kp1_kp2";
  std::filesystem::remove_all(tmp_dir);

  {
    auto log = lablog::logger::open(tmp_dir);

    // --- КП-1: record(17, "42") в пустой журнал ---
    log.record(17, "42");
    CHECK(log.read(17) == "42");
    CHECK(log.size() == 1);

    const auto bytes_after_kp1 = read_file_bytes(tmp_dir / "journal.bin");
    // Ожидаем ровно 39 байт: 16 (заголовок) + 23 (запись 1)
    const std::vector<std::uint8_t> expected_kp1 = {
        // Заголовок LABL (16 байт)
        0x4C, 0x41, 0x42, 0x4C, 0x01, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        // Запись 1: длина 15 (0F 00 00 00) + Fletcher-32 (33 47 3A F8) + payload (15 байт)
        0x0F, 0x00, 0x00, 0x00,
        0x33, 0x47, 0x3A, 0xF8,
        0x01, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x02, 0x00, 0x00, 0x00, 0x34, 0x32};
    CHECK(bytes_after_kp1 == expected_kp1);

    // --- КП-2: следом erase(17) ---
    CHECK(log.erase(17) == true);
    CHECK(log.read(17) == std::nullopt);
    CHECK(log.empty());

    const auto bytes_after_kp2 = read_file_bytes(tmp_dir / "journal.bin");
    // Ожидаем ровно 56 байт: 39 (КП-1) + 17 (запись 2)
    std::vector<std::uint8_t> expected_kp2 = expected_kp1;
    const std::array<std::uint8_t, 17> record2 = {
        0x09, 0x00, 0x00, 0x00, // длина 9
        0x02, 0x11, 0x0A, 0x55, // Fletcher-32
        0x02, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    expected_kp2.insert(expected_kp2.end(), record2.begin(), record2.end());
    CHECK(bytes_after_kp2 == expected_kp2);
  }

  // Переоткрываем журнал и проверяем, что read(17) возвращает std::nullopt
  {
    auto reopened = lablog::logger::open(tmp_dir);
    CHECK(reopened.read(17) == std::nullopt);
    CHECK(reopened.empty());
  }

  std::filesystem::remove_all(tmp_dir);
}

// Тест проверяет восстановление после обрыва хвоста (инъекция краша на середине записи)
void test_crash_tail_truncation() {
  const auto tmp_dir = std::filesystem::temp_directory_path() / "lablog_test_crash_tail";
  std::filesystem::remove_all(tmp_dir);

  {
    auto log = lablog::logger::open(tmp_dir);
    log.record(1, "alpha");

    // Включаем обрыв записи после 10 байт (середина второго фрейма)
    log.mutable_config().fail_after_bytes = 10;
    bool threw_io = false;
    try {
      log.record(2, "beta");
    } catch (const lablog::io_error&) {
      threw_io = true;
    }
    CHECK(threw_io);
    // В ОЗУ вторая запись не должна была примениться
    CHECK(log.read(2) == std::nullopt);
  }

  // Переоткрываем после сбоя: оборванный хвост должен быть отброшен, а запись 1 — сохранена
  {
    auto recovered = lablog::logger::open(tmp_dir);
    CHECK(recovered.read(1) == "alpha");
    CHECK(recovered.read(2) == std::nullopt);
    CHECK(recovered.statistics().truncated_tail == 10);
  }

  std::filesystem::remove_all(tmp_dir);
}

} // namespace

int main() {
  test_control_sequences_kp1_and_kp2();
  test_crash_tail_truncation();
  return 0;
}