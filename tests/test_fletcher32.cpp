// Подключаем нашу реализацию Fletcher-32
#include "lablog/checksum.hpp"
// Подключаем наш макрос CHECK
#include "test_utils.hpp"

// Подключаем вспомогательные контейнеры и строки для формирования тестовых буферов
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace {

// Вспомогательная функция: превращает std::string_view в std::span<const std::uint8_t>
std::span<const std::uint8_t> as_bytes(std::string_view sv) noexcept {
  return {reinterpret_cast<const std::uint8_t*>(sv.data()), sv.size()};
}

// Тест проверяет три обязательных тест-вектора Fletcher-32 из §4.5 спецификации
void test_fletcher32_spec_vectors() {
  // Пустой буфер -> обе суммы 0 -> результат 0x00000000
  CHECK(lablog::fletcher32({}) == 0x00000000U);

  // Обязательный тест-вектор 1 из §4.5: "abcde" -> 0xF04FC729
  CHECK(lablog::fletcher32(as_bytes("abcde")) == 0xF04FC729U);

  // Обязательный тест-вектор 2 из §4.5: "abcdef" -> 0x56502D2A (в тексте спеки опечатка 0x56502F2A)
  CHECK(lablog::fletcher32(as_bytes("abcdef")) == 0x56502D2AU);

  // Обязательный тест-вектор 3 из §4.5: "abcdefgh" -> 0xEBE19591
  CHECK(lablog::fletcher32(as_bytes("abcdefgh")) == 0xEBE19591U);
}

// Тест проверяет контрольные суммы payload для КП-1 и КП-2 из README.md
void test_fletcher32_control_payloads() {
  // Payload КП-1 (15 байт): record(17, "42")
  const std::array<std::uint8_t, 15> kp1_payload = {
      0x01,                                           // код операции record
      0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // метка 17 (uint64_t LE)
      0x02, 0x00, 0x00, 0x00,                         // длина строки "42" (uint32_t LE)
      0x34, 0x32                                      // байты "42"
  };
  CHECK(lablog::fletcher32(kp1_payload) == 0xF83A4733U);

  // Payload КП-2 (9 байт): erase(17)
  const std::array<std::uint8_t, 9> kp2_payload = {
      0x02,                                          // код операции erase
      0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 // метка 17 (uint64_t LE)
  };
  CHECK(lablog::fletcher32(kp2_payload) == 0x550A1102U);
}

} // namespace

int main() {
  test_fletcher32_spec_vectors();
  test_fletcher32_control_payloads();
  return 0;
}