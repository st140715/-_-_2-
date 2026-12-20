#include "wavebench/wavebench.hpp"

#include <cmath>
#include <numbers>
#include <utility>

#include "wavebench/decomposition.hpp"
#include "wavebench/scheme.hpp"
#include "wavebench/snapshot.hpp"

namespace wavebench {

bench::bench(config cfg) : cfg_(std::move(cfg)) {
    // 1. Проверка наличия функции начального отклонения мембраны u^0.
    if (!cfg_.initial) {
        throw config_error("config.initial callback must not be empty");
    }

    // 2. Проверка размеров сетки: для пятиточечного шаблона «крест» и корректных границ
    // необходимо минимум 3 узла по каждой из осей.
    if (cfg_.grid_w < 3 || cfg_.grid_h < 3) {
        throw config_error("grid dimensions must be at least 3x3");
    }

    // 3. Проверка условия устойчивости Куранта — Фридрихса — Леви (CFL, §2):
    // для двумерной явной схемы «крест» шаг по времени ограничен условием rho <= 1 / sqrt(2).
    // Используем std::numbers::sqrt2 (C++20), чтобы точное граничное значение 1/sqrt(2) проходило.
    constexpr double max_cfl = 1.0 / std::numbers::sqrt2;
    if (!std::isfinite(cfg_.rho) || cfg_.rho <= 0.0 || cfg_.rho > max_cfl) {
        throw config_error("CFL condition violated: rho must satisfy 0 < rho <= 1/sqrt(2)");
    }

    // 4. Проверка коэффициента затухания gamma (для H = 0 он равен 0.0, для H = 1 — неотрицателен).
    if (!std::isfinite(cfg_.gamma) || cfg_.gamma < 0.0) {
        throw config_error("gamma must be finite and non-negative");
    }

    // 5. Проверка числа рабочих потоков (контракт C8: любое число потоков >= 1).
    if (cfg_.num_threads == 0) {
        throw config_error("num_threads must be at least 1");
    }

    // Выделяем память под три слоя сетки (плоское хранение построчно: idx = j * grid_w + i).
    // Три буфера позволяют на каждом шаге менять указатели слоёв за O(1) через std::swap
    // без копирования массивов и без гонок чтения/записи.
    const std::size_t total_nodes = cfg_.grid_w * cfg_.grid_h;
    u_prev_.assign(total_nodes, 0.0);
    u_curr_.assign(total_nodes, 0.0);
    u_next_.assign(total_nodes, 0.0);

    // Если начальный профиль u^{-1} не задан явно, по умолчанию принимаем u^{-1} = u^0,
    // что физически соответствует нулевой начальной скорости мембраны (§2).
    const auto& prev_fn = cfg_.initial_prev ? cfg_.initial_prev : cfg_.initial;

    // Заполняем начальные слои u^0 и u^{-1}.
    // Важно (§3.1): для периодических границ (T = 2) правый край склеен с левым, поэтому
    // координата вычисляется как x = i / gw, y = j / gh; для T = 0, 1 — x = i / (gw - 1).
    for (std::size_t j = 0; j < cfg_.grid_h; ++j) {
        for (std::size_t i = 0; i < cfg_.grid_w; ++i) {
            const double x = (cfg_.boundary == boundary_type::periodic)
                                 ? static_cast<double>(i) / static_cast<double>(cfg_.grid_w)
                                 : static_cast<double>(i) / static_cast<double>(cfg_.grid_w - 1);
            const double y = (cfg_.boundary == boundary_type::periodic)
                                 ? static_cast<double>(j) / static_cast<double>(cfg_.grid_h)
                                 : static_cast<double>(j) / static_cast<double>(cfg_.grid_h - 1);

            const std::size_t idx = j * cfg_.grid_w + i;
            u_curr_[idx] = cfg_.initial(x, y);
            u_prev_[idx] = prev_fn(x, y);

            // Если при T = 0 пользовательская функция вернула ненулевое значение на краю,
            // принудительно фиксируем жёсткую заделку u = 0 на границе.
            if (cfg_.boundary == boundary_type::fixed &&
                (i == 0 || i == cfg_.grid_w - 1 || j == 0 || j == cfg_.grid_h - 1)) {
                u_curr_[idx] = 0.0;
                u_prev_[idx] = 0.0;
            }
        }
    }
}

bench::~bench() = default;

void bench::run(std::size_t max_steps) {
    // На текущем этапе (Шаг 2) запускаем расчёт всей сетки через step_region;
    // на Шаге 5 заменим этот цикл на пул потоков с барьерной синхронизацией.
    const detail::region_box full_grid{0, 0, cfg_.grid_w, 0, cfg_.grid_h};

    for (std::size_t s = 0; s < max_steps; ++s) {
        const std::size_t current_step = steps_done_ + 1;

        auto err = detail::step_region(
            full_grid,
            cfg_.grid_w,
            cfg_.grid_h,
            cfg_.rho,
            cfg_.gamma,
            cfg_.boundary,
            u_prev_,
            u_curr_,
            u_next_);

        // Вызов тестового хука инъекции сбоя (если задан в тесте 12)
        if (cfg_.fault_hook) {
            cfg_.fault_hook(current_step, full_grid.id, u_next_);
            // Повторно проверяем область на случай, если хук внедрил NaN
            for (std::size_t j = 0; j < cfg_.grid_h && !err.has_value(); ++j) {
                for (std::size_t i = 0; i < cfg_.grid_w; ++i) {
                    if (!std::isfinite(u_next_[j * cfg_.grid_w + i])) {
                        err = detail::nan_location{i, j};
                        break;
                    }
                }
            }
        }

        // Если на шаге возникла численная авария (NaN/Inf), выбрасываем numerics_error
        // с точным указанием области, номера шага и координат узла (контракт C4).
        if (err.has_value()) {
            throw numerics_error(full_grid.id, current_step, err->i, err->j);
        }

        // Сдвигаем временные слои: (n - 1) <- (n), (n) <- (n + 1).
        std::swap(u_prev_, u_curr_);
        std::swap(u_curr_, u_next_);
        ++steps_done_;
    }
}

void bench::stop() noexcept {
    // Реализуем на Шаге 6 через std::atomic<bool>
}

void bench::snapshot(const std::filesystem::path& file) const {
    detail::write_snapshot(file, cfg_.grid_w, cfg_.grid_h, steps_done_, u_curr_);
}

const std::vector<double>& bench::field() const {
    return u_curr_;
}

std::size_t bench::steps_done() const noexcept {
    return steps_done_;
}

bench::metrics bench::stats() const {
    metrics m;
    m.steps = steps_done_;
    m.threads = cfg_.num_threads;
    return m;
}

} // namespace wavebench
