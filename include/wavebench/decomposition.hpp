#pragma once

#include <cstddef>
#include <vector>

#include "wavebench/scheme.hpp"

namespace wavebench::detail {

// Разбивает сетку gw x gh на прямоугольные блоки (вариант G = 1).
// Если blocks_x или blocks_y равны 0, сетка блоков подбирается автоматически
// исходя из количества потоков num_threads.
std::vector<region_box> make_block_decomposition(
    std::size_t gw,
    std::size_t gh,
    std::size_t num_threads,
    std::size_t blocks_x,
    std::size_t blocks_y);

} // namespace wavebench::detail
