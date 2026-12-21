#include "wavebench/wavebench.hpp"

#include <barrier>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <numbers>
#include <optional>
#include <thread>
#include <utility>

#include "wavebench/decomposition.hpp"
#include "wavebench/scheme.hpp"
#include "wavebench/snapshot.hpp"

namespace wavebench {

namespace {

// RAII-охранник для атомарного флага running_: гарантирует, что флаг будет сброшен в false
// при любом выходе из bench::run() — как при штатном завершении, так и при исключении numerics_error.
class running_guard {
public:
    explicit running_guard(std::atomic<bool>& flag) : flag_(flag) {
        bool expected = false;
        if (!flag_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
            throw error("bench::run() is already active in another thread");
        }
    }

    ~running_guard() {
        flag_.store(false, std::memory_order_release);
    }

    running_guard(const running_guard&) = delete;
    running_guard& operator=(const running_guard&) = delete;

private:
    std::atomic<bool>& flag_;
};

// Формирует имя файла периодического снимка вида frame_0008.bin (§4, параметр K)
std::filesystem::path make_frame_path(const std::filesystem::path& dir, std::size_t step) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "frame_%04zu.bin", step);
    return dir / buf;
}

} // namespace

bench::bench(config cfg) : cfg_(std::move(cfg)) {
    if (!cfg_.initial) {
        throw config_error("config.initial callback must not be empty");
    }

    if (cfg_.grid_w < 3 || cfg_.grid_h < 3) {
        throw config_error("grid dimensions must be at least 3x3");
    }

    constexpr double max_cfl = 1.0 / std::numbers::sqrt2;
    if (!std::isfinite(cfg_.rho) || cfg_.rho <= 0.0 || cfg_.rho > max_cfl) {
        throw config_error("CFL condition violated: rho must satisfy 0 < rho <= 1/sqrt(2)");
    }

    if (!std::isfinite(cfg_.gamma) || cfg_.gamma < 0.0) {
        throw config_error("gamma must be finite and non-negative");
    }

    if (cfg_.num_threads == 0) {
        throw config_error("num_threads must be at least 1");
    }

    const std::size_t total_nodes = cfg_.grid_w * cfg_.grid_h;
    u_prev_.assign(total_nodes, 0.0);
    u_curr_.assign(total_nodes, 0.0);
    u_next_.assign(total_nodes, 0.0);

    const auto& prev_fn = cfg_.initial_prev ? cfg_.initial_prev : cfg_.initial;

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

            if (cfg_.boundary == boundary_type::fixed &&
                (i == 0 || i == cfg_.grid_w - 1 || j == 0 || j == cfg_.grid_h - 1)) {
                u_curr_[idx] = 0.0;
                u_prev_[idx] = 0.0;
            }
        }
    }
}

bench::~bench() = default;

void bench::stop() noexcept {
    // Выставляем атомарный запрос на остановку (memory_order_release).
    // Рабочие потоки проверят его в фазе завершения барьера после окончания текущего шага (C5).
    stop_requested_.store(true, std::memory_order_release);
}

void bench::run(std::size_t max_steps) {
    // Захватываем флаг активности стенда на всё время выполнения run()
    running_guard guard(running_);

    // Сбрасываем запрос stop() перед началом нового запуска (контракт C7: повторный run()
    // после остановки должен продолжать вычисления с текущего согласованного кадра).
    stop_requested_.store(false, std::memory_order_release);

    if (max_steps == 0) {
        return;
    }

    // Разбиваем сетку на прямоугольные области (вариант G = 1).
    const auto regions = detail::make_block_decomposition(
        cfg_.grid_w, cfg_.grid_h, cfg_.num_threads, cfg_.blocks_x, cfg_.blocks_y);

    const std::size_t n_threads = cfg_.num_threads;

    // Вектор для сбора информации о возможной численной аварии (NaN/Inf) от каждой области.
    // Размер равен regions.size(); каждый поток пишет только в слот своей области,
    // а чтение происходит строго в completion-функции барьера — гонки исключены.
    std::vector<std::optional<detail::nan_location>> region_errors(regions.size(), std::nullopt);
    std::optional<numerics_error> fatal_error = std::nullopt;

    // Флаг завершения эпохи вычислений: обновляется исключительно в completion-функции барьера
    // до освобождения потоков, поэтому все рабочие потоки видят согласованное решение.
    bool done = false;
    std::size_t local_steps = 0;

    // Мьютекс используется только если в тесте 12 задан пользовательский fault_hook
    std::mutex hook_mutex;

    // Барьер синхронизации между шагами (контракты C2, C3):
    // - Все n_threads потоков вычисляют свои области на слое n, записывая результат в u_next_.
    // - Когда последний поток вызывает arrive_and_wait(), выполняется completion-функция:
    //   1) проверяются ошибки NaN/Inf по всем областям (C4);
    //   2) если аварии нет, выполняется swap слоёв (u_prev_, u_curr_, u_next_) и инкремент шага;
    //   3) при необходимости сохраняется снимок кадра (строго вне параллельной фазы, §3.3);
    //   4) проверяется лимит max_steps или кооперативный флаг stop_requested_ (C5).
    auto on_step_complete = [&]() noexcept {
        const std::size_t current_step = steps_done_ + 1;

        // 1. Проверяем, не возникла ли численная авария (NaN/Inf) в какой-либо из областей (C4).
        // Идём по порядку возрастания region_id для полной детерминированности диагностики.
        for (std::size_t r = 0; r < regions.size(); ++r) {
            if (region_errors[r].has_value()) {
                fatal_error.emplace(r, current_step, region_errors[r]->i, region_errors[r]->j);
                done = true;
                return;
            }
        }

        // 2. Шаг прошёл чисто: сдвигаем указатели временных слоёв за O(1) и фиксируем шаг.
        std::swap(u_prev_, u_curr_);
        std::swap(u_curr_, u_next_);
        ++steps_done_;
        ++local_steps;

        // 3. Периодический снимок кадра каждые K шагов (§3.3, §4):
        // выполняется одним потоком на барьере между шагами, когда u_curr_ полностью согласован.
        if (cfg_.snapshot_interval > 0 && (steps_done_ % cfg_.snapshot_interval) == 0) {
            try {
                detail::write_snapshot(
                    make_frame_path(cfg_.snapshot_dir, steps_done_),
                    cfg_.grid_w,
                    cfg_.grid_h,
                    steps_done_,
                    u_curr_);
            } catch (...) {
                // В случае ошибки ввода-вывода завершаем цикл (ошибку можно обработать при snapshot())
                done = true;
                return;
            }
        }

        // 4. Проверяем критерий останова (вариант S = 0: только лимит шагов) и кнопку stop() (C5).
        if (local_steps >= max_steps || stop_requested_.load(std::memory_order_acquire)) {
            done = true;
        }
    };

    std::barrier sync_point(static_cast<std::ptrdiff_t>(n_threads), on_step_complete);

    // Функция рабочего потока: обслуживает все области с индексом r = tid, tid + n_threads, ...
    // Если областей меньше, чем потоков (контракт C8), лишние потоки не выполняют вычислений,
    // но исправно участвуют в барьере до завершения расчёта.
    auto worker_fn = [&](std::size_t tid) {
        while (!done) {
            for (std::size_t r = tid; r < regions.size(); r += n_threads) {
                const auto& box = regions[r];
                auto err = detail::step_region(
                    box,
                    cfg_.grid_w,
                    cfg_.grid_h,
                    cfg_.rho,
                    cfg_.gamma,
                    cfg_.boundary,
                    u_prev_,
                    u_curr_,
                    u_next_);

                // Поддержка тестового хука инъекции NaN (тест 12)
                if (cfg_.fault_hook) {
                    {
                        std::lock_guard<std::mutex> lock(hook_mutex);
                        cfg_.fault_hook(steps_done_ + 1, box.id, u_next_);
                    }
                    // Проверяем узлы своей области после срабатывания хука
                    for (std::size_t j = box.y_begin; j < box.y_end && !err.has_value(); ++j) {
                        for (std::size_t i = box.x_begin; i < box.x_end; ++i) {
                            if (!std::isfinite(u_next_[j * cfg_.grid_w + i])) {
                                err = detail::nan_location{i, j};
                                break;
                            }
                        }
                    }
                }

                region_errors[r] = err;
            }

            // Синхронизация на барьере: ждём завершения всех областей текущего шага (C2).
            // При последнем прибытии выполнится on_step_complete() и обновит флаг done.
            sync_point.arrive_and_wait();
        }
    };

    // Запускаем рабочие потоки (RAII-обёртка std::jthread или явный join перед выходом).
    // Используем std::vector<std::jthread> (C++20) — он автоматически вызывает join() в деструкторе,
    // гарантируя отсутствие утечек потоков и дедлоков при любых исключениях (контракт C4, §8).
    {
        std::vector<std::jthread> workers;
        workers.reserve(n_threads);
        for (std::size_t tid = 0; tid < n_threads; ++tid) {
            workers.emplace_back(worker_fn, tid);
        }
    } // Здесь деструкторы всех std::jthread гарантированно дождутся завершения потоков
// Если во время шага произошла численная авария, все потоки уже штатно завершены,
// и теперь главный поток безопасно выбрасывает numerics_error (контракт C4).
if (fatal_error.has_value()) {
throw *fatal_error;
}
}
void bench::snapshot(const std::filesystem::path& file) const {
// Контракт C6: доступ к снимку запрещён во время активного run()
if (running_.load(std::memory_order_acquire)) {
throw error("bench::snapshot() cannot be called while run() is active");
}
detail::write_snapshot(file, cfg_.grid_w, cfg_.grid_h, steps_done_, u_curr_);
}
const std::vector<double>& bench::field() const {
// Контракт C6: доступ к массиву поля запрещён во время активного run()
if (running_.load(std::memory_order_acquire)) {
throw error("bench::field() cannot be called while run() is active");
}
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