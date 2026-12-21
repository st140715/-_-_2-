#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace wavebench::detail {

// Структура распарсенного бинарного снимка WBCH (§3.4)
struct snapshot_data {
    std::uint32_t version = 0;
    std::uint32_t grid_w = 0;
    std::uint32_t grid_h = 0;
    std::uint64_t step = 0;
    std::vector<double> field;
};

// Записывает кадр в бинарном формате WBCH с контрольной суммой CRC32 в конце (§3.4).
// Выбрасывает wavebench::error при невозможности открыть или записать файл.
void write_snapshot(
    const std::filesystem::path& file,
    std::size_t gw,
    std::size_t gh,
    std::size_t step,
    const std::vector<double>& field);

// Читает и валидирует бинарный снимок WBCH (проверяет magic, version, размер и CRC32).
// Выбрасывает wavebench::error при любой ошибке формата или контрольной суммы.
snapshot_data read_snapshot(const std::filesystem::path& file);

} // namespace wavebench::detail
