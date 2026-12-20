#pragma once

#include <cstddef>
#include <filesystem>
#include <vector>

namespace wavebench::detail {

// Записывает кадр в бинарном формате WBCH (§3.4)
void write_snapshot(
    const std::filesystem::path& file,
    std::size_t gw,
    std::size_t gh,
    std::size_t step,
    const std::vector<double>& field);

} // namespace wavebench::detail
