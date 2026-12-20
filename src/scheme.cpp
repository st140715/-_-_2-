#include "wavebench/scheme.hpp"

#include <cmath>

namespace wavebench::detail {

namespace {

// Вспомогательная функция чтения значения с текущего слоя u_curr с учётом краевых условий.
// Принимает знаковые индексы (long long), так как при обращении к соседям (i - 1) или (j - 1)
// на левой/нижней границе сетки индекс становится равным -1.
inline double sample_curr(
    const std::vector<double>& u_curr,
    std::size_t gw,
    std::size_t gh,
    boundary_type boundary,
    long long i,
    long long j) noexcept {

    const auto w = static_cast<long long>(gw);
    const auto h = static_cast<long long>(gh);

    if (boundary == boundary_type::periodic) {
        // Вариант T = 2: периодические края (тор).
        // Левый край (i = -1) зацикливается на правый (gw - 1), правый (i = gw) — на левый (0).
        // Двойное взятие остатка гарантирует неотрицательный результат для отрицательных i, j.
        const long long wi = ((i % w) + w) % w;
        const long long wj = ((j % h) + h) % h;
        return u_curr[static_cast<std::size_t>(wj) * gw + static_cast<std::size_t>(wi)];
    }

    if (boundary == boundary_type::reflective) {
        // Вариант T = 1: отражающие края (условие Неймана du/dn = 0).
        // Зеркальное отражение фиктивного узла относительно границы:
        // при i = -1 берётся сосед i = +1; при i = gw берётся сосед i = gw - 2.
        long long ri = i;
        long long rj = j;
        if (ri < 0) {
            ri = -ri;
        } else if (ri >= w) {
            ri = 2 * w - 2 - ri;
        }
        if (rj < 0) {
            rj = -rj;
        } else if (rj >= h) {
            rj = 2 * h - 2 - rj;
        }
        return u_curr[static_cast<std::size_t>(rj) * gw + static_cast<std::size_t>(ri)];
    }

    // Вариант T = 0: жёсткая заделка (u = 0 на границе).
    // Для всех внутренних узлов индексы (i, j) гарантированно лежат в пределах [0, gw-1] x [0, gh-1],
    // а сами граничные узлы отсекаются ещё до вызова sample_curr.
    return u_curr[static_cast<std::size_t>(j) * gw + static_cast<std::size_t>(i)];
}

} // namespace

std::optional<nan_location> step_region(
    const region_box& box,
    std::size_t gw,
    std::size_t gh,
    double rho,
    double gamma,
    boundary_type boundary,
    const std::vector<double>& u_prev,
    const std::vector<double>& u_curr,
    std::vector<double>& u_next) {

    // Предвычисляем константы шага вне двойного цикла, чтобы не умножать их в каждом узле
    // и сохранить абсолютную идентичность округления с однопоточным эталоном (oracle.hpp).
    const double rho2 = rho * rho;
    const double gamma_rho = gamma * rho;

    std::optional<nan_location> first_error = std::nullopt;

    // Проходим построчно (j — номер строки / координата Y, i — номер столбца / координата X):
    // такой порядок обращения к памяти дружелюбен к кэшу процессора (spatial locality).
    for (std::size_t j = box.y_begin; j < box.y_end; ++j) {
        for (std::size_t i = box.x_begin; i < box.x_end; ++i) {
            const std::size_t idx = j * gw + i;

            // Для жёсткой заделки (T = 0) узлы на самом периметре мембраны неподвижны (u = 0)
            // и не обновляются по разностной схеме (частая ошибка №4 в §4.2 спеки).
            if (boundary == boundary_type::fixed &&
                (i == 0 || i == gw - 1 || j == 0 || j == gh - 1)) {
                u_next[idx] = 0.0;
                continue;
            }

            const auto li = static_cast<long long>(i);
            const auto lj = static_cast<long long>(j);

            const double c = u_curr[idx]; // Значение в центре «креста» на слое n
            const double p = u_prev[idx]; // Значение в том же узле на слое (n - 1)

            // Дискретный оператор Лапласа (пятиточечный шаблон «крест»):
            // сумма четырёх ближайших соседей минус учетверённое значение в центре.
            const double laplacian =
                sample_curr(u_curr, gw, gh, boundary, li + 1, lj) +
                sample_curr(u_curr, gw, gh, boundary, li - 1, lj) +
                sample_curr(u_curr, gw, gh, boundary, li, lj + 1) +
                sample_curr(u_curr, gw, gh, boundary, li, lj - 1) - 4.0 * c;

            // Явная разностная схема волнового уравнения (§2):
            // u^{n+1} = 2*u^n - u^{n-1} + rho^2 * Lap(u^n) - gamma*rho * (u^n - u^{n-1}).
            // При H = 0 (gamma = 0) последнее слагаемое равно 0.0 и не меняет энергию системы.
            const double next_val = 2.0 * c - p + rho2 * laplacian - gamma_rho * (c - p);

            u_next[idx] = next_val;

            // Проверяем численную устойчивость (контракт C4):
            // если значение стало NaN или Inf, запоминаем координаты первого сбойного узла,
            // но продолжаем до конца области, чтобы не нарушать согласованность шага.
            if (!first_error.has_value() && !std::isfinite(next_val)) {
                first_error = nan_location{i, j};
            }
        }
    }

    return first_error;
}

} // namespace wavebench::detail
