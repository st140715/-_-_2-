#include "wavebench/decomposition.hpp"

namespace wavebench::detail {

std::vector<region_box> make_block_decomposition(
    std::size_t gw,
    std::size_t gh,
    std::size_t /*num_threads*/,
    std::size_t /*blocks_x*/,
    std::size_t /*blocks_y*/) {
    // На Шаге 2 возвращаем всю сетку как одну область;
    // на Шаге 5 заменим на полноценное 2D-разбиение на прямоугольные блоки (G = 1).
    return {region_box{0, 0, gw, 0, gh}};
}

} // namespace wavebench::detail