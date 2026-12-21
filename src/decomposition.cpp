#include "wavebench/decomposition.hpp"

#include <algorithm>
#include <cmath>

namespace wavebench::detail {

std::vector<region_box> make_block_decomposition(
    std::size_t gw,
    std::size_t gh,
    std::size_t num_threads,
    std::size_t blocks_x,
    std::size_t blocks_y) {

    // Если пользователь не задал сетку блоков явно (blocks_x == 0 или blocks_y == 0),
    // подбираем прямоугольную сетку областей bx * by = num_threads, максимально близкую к квадрату.
    // Например, для варианта v = 5 (num_threads = 4) получим сетку блоков 2 x 2.
    std::size_t bx = blocks_x;
    std::size_t by = blocks_y;

    if (bx == 0 && by == 0) {
        bx = static_cast<std::size_t>(std::sqrt(static_cast<double>(num_threads)));
        while (bx > 1 && (num_threads % bx) != 0) {
            --bx;
        }
        by = num_threads / bx;
    } else if (bx == 0) {
        bx = std::max<std::size_t>(1, num_threads / by);
    } else if (by == 0) {
        by = std::max<std::size_t>(1, num_threads / bx);
    }

    // Гарантируем, что число блоков по каждой оси не превышает число узлов сетки,
    // чтобы не порождать вырожденные (пустые) области нулевой ширины или высоты.
    bx = std::clamp<std::size_t>(bx, 1, gw);
    by = std::clamp<std::size_t>(by, 1, gh);

    // Распределяем узлы по столбцам (ось X) и строкам (ось Y):
    // базовый размер блока base = gw / bx, а остаток rem = gw % bx распределяется
    // по +1 узлу первым rem блокам. Так разница в размере областей не превышает 1 столбца/строки.
    const std::size_t base_w = gw / bx;
    const std::size_t rem_w = gw % bx;

    const std::size_t base_h = gh / by;
    const std::size_t rem_h = gh % by;

    std::vector<region_box> regions;
    regions.reserve(bx * by);

    std::size_t id = 0;
    std::size_t y_cursor = 0;

    for (std::size_t ry = 0; ry < by; ++ry) {
        const std::size_t height = base_h + (ry < rem_h ? 1 : 0);
        const std::size_t y_next = y_cursor + height;

        std::size_t x_cursor = 0;
        for (std::size_t rx = 0; rx < bx; ++rx) {
            const std::size_t width = base_w + (rx < rem_w ? 1 : 0);
            const std::size_t x_next = x_cursor + width;

            regions.push_back(region_box{id++, x_cursor, x_next, y_cursor, y_next});
            x_cursor = x_next;
        }

        y_cursor = y_next;
    }

    return regions;
}

} // namespace wavebench::detail