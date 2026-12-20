#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include "wavebench/wavebench.hpp"

namespace wavebench::detail {

// Прямоугольный блок узлов сетки [x_begin, x_end) x [y_begin, y_end).
// Используется как при разбиении сетки на области (G = 1), так и для
// расчёта всей сетки целиком в однопоточном режиме.
struct region_box {
    std::size_t id = 0;      // Порядковый номер области (нужен для диагностики numerics_error)
    std::size_t x_begin = 0; // Начальный индекс по горизонтали (включительно)
    std::size_t x_end = 0;   // Конечный индекс по горизонтали (не включительно)
    std::size_t y_begin = 0; // Начальный индекс по вертикали (включительно)
    std::size_t y_end = 0;   // Конечный индекс по вертикали (не включительно)
};

// Координаты первого узла, в котором возникла численная авария (NaN или Inf)
struct nan_location {
    std::size_t i = 0;
    std::size_t j = 0;
};

// Выполняет один шаг явной разностной схемы «крест» для узлов внутри заданной области box.
//
// Параметры:
//   box      — границы прямоугольной области узлов, за которую отвечает вызывающий поток;
//   gw, gh   — полные размеры сетки (grid_w, grid_h);
//   rho      — число Куранта (c * dt / delta);
//   gamma    — коэффициент затухания (для варианта v = 5: H = 0 => gamma = 0);
//   boundary — тип краевых условий (для варианта v = 5: T = 2 => periodic);
//   u_prev   — слой времени (n - 1), только чтение;
//   u_curr   — текущий слой времени (n), только чтение;
//   u_next   — новый слой времени (n + 1), запись ведётся строго в ячейки внутри box.
//
// Возвращает:
//   std::nullopt, если все вычисленные значения конечны (std::isfinite),
//   либо координаты (i, j) первого узла, где появился NaN или Inf (контракт C4).
std::optional<nan_location> step_region(
    const region_box& box,
    std::size_t gw,
    std::size_t gh,
    double rho,
    double gamma,
    boundary_type boundary,
    const std::vector<double>& u_prev,
    const std::vector<double>& u_curr,
    std::vector<double>& u_next);

} // namespace wavebench::detail
