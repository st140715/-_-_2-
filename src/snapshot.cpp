#include "wavebench/snapshot.hpp"

namespace wavebench::detail {

void write_snapshot(
    const std::filesystem::path& /*file*/,
    std::size_t /*gw*/,
    std::size_t /*gh*/,
    std::size_t /*step*/,
    const std::vector<double>& /*field*/) {
    // Полная реализация формата WBCH будет добавлена на Шаге 8 роадмапа.
}

} // namespace wavebench::detail
