#include "lablog/lablog.hpp"
#include "test_utils.hpp"

#include <cstdint>
#include <filesystem>
#include <utility>
#include <vector>

namespace {

// Вспомогательная функция: собирает 64-битную метку из старших 32 бит (prefix) и младших 32 бит
constexpr std::uint64_t make_label(std::uint32_t high32, std::uint32_t low32) noexcept {
  return (static_cast<std::uint64_t>(high32) << 32) | static_cast<std::uint64_t>(low32);
}

// Тест C6: проверка отсортированного обхода всех записей (включая вытесненные из ОЗУ)
void test_sorted_iterator_c6() {
  const auto tmp_dir = std::filesystem::temp_directory_path() / "lablog_test_iter_c6";
  std::filesystem::remove_all(tmp_dir);

  lablog::config cfg;
  cfg.ram_limit = 8; // Маленький лимит ОЗУ, чтобы часть значений вытеснилась на диск
  auto log = lablog::logger::open(tmp_dir, cfg);

  // Записываем ключи вразнобой
  log.record(300, "three_hundred");
  log.record(100, "one_hundred");
  log.record(200, "two_hundred");

  std::vector<std::pair<std::uint64_t, std::string>> items;
  for (const auto& [k, v] : log) {
    items.emplace_back(k, v);
  }

  CHECK(items.size() == 3);
  CHECK(items[0] == std::make_pair(100ULL, std::string("one_hundred")));
  CHECK(items[1] == std::make_pair(200ULL, std::string("two_hundred")));
  CHECK(items[2] == std::make_pair(300ULL, std::string("three_hundred")));

  std::filesystem::remove_all(tmp_dir);
}

// Тест C5: семантика итератора при удалении и обновлении элементов во время обхода
void test_iterator_mutation_semantics_c5() {
  const auto tmp_dir = std::filesystem::temp_directory_path() / "lablog_test_iter_c5";
  std::filesystem::remove_all(tmp_dir);

  auto log = lablog::logger::open(tmp_dir);
  log.record(1, "v1");
  log.record(2, "v2");
  log.record(3, "v3");

  auto it = log.begin();
  CHECK(it != log.end());
  CHECK(it->first == 1 && it->second == "v1");

  // Удаляем ключ 2 и обновляем ключ 3 уже после создания итератора
  CHECK(log.erase(2) == true);
  log.record(3, "v3_updated");

  ++it; // Должен пропустить удалённый ключ 2 и сразу перейти к ключу 3
  CHECK(it != log.end());
  CHECK(it->first == 3);
  CHECK(it->second == "v3_updated");

  ++it;
  CHECK(it == log.end());

  std::filesystem::remove_all(tmp_dir);
}

// Тест варианта S = 0: диапазонный просмотр по совпадению старших 32 битов метки
void test_range_prefix_s0() {
  const auto tmp_dir = std::filesystem::temp_directory_path() / "lablog_test_range_s0";
  std::filesystem::remove_all(tmp_dir);

  auto log = lablog::logger::open(tmp_dir);
  const std::uint32_t sensor_a = 0x0000000A;
  const std::uint32_t sensor_b = 0x0000000B;

  log.record(make_label(sensor_a, 50), "a_50");
  log.record(make_label(sensor_a, 10), "a_10");
  log.record(make_label(sensor_b, 1), "b_1");
  log.record(make_label(sensor_a, 30), "a_30");

  std::vector<std::pair<std::uint64_t, std::string>> range_a;
  for (const auto& [k, v] : log.range(sensor_a)) {
    range_a.emplace_back(k, v);
  }

  CHECK(range_a.size() == 3);
  CHECK(range_a[0].first == make_label(sensor_a, 10) && range_a[0].second == "a_10");
  CHECK(range_a[1].first == make_label(sensor_a, 30) && range_a[1].second == "a_30");
  CHECK(range_a[2].first == make_label(sensor_a, 50) && range_a[2].second == "a_50");

  // По несуществующему префиксу диапазон должен быть пустым
  auto empty_view = log.range(0x12345678);
  CHECK(empty_view.begin() == empty_view.end());

  std::filesystem::remove_all(tmp_dir);
}

} // namespace

int main() {
  test_sorted_iterator_c6();
  test_iterator_mutation_semantics_c5();
  test_range_prefix_s0();
  return 0;
}