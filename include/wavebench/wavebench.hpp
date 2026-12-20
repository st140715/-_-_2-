#pragma once

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace wavebench {

class error : public std::runtime_error {
public:
    explicit error(const std::string& msg) : std::runtime_error(msg) {}
};

class config_error : public error {
public:
    explicit config_error(const std::string& msg) : error(msg) {}
};

class numerics_error : public error {
public:
    numerics_error(std::size_t region, std::size_t step, std::size_t i, std::size_t j)
        : error("Numerical instability (NaN/Inf) at step " + std::to_string(step) +
                ", region " + std::to_string(region) +
                ", node (" + std::to_string(i) + ", " + std::to_string(j) + ")"),
          region_(region), step_(step), i_(i), j_(j) {}

    std::size_t region() const noexcept { return region_; }
    std::size_t step() const noexcept { return step_; }
    std::size_t node_i() const noexcept { return i_; }
    std::size_t node_j() const noexcept { return j_; }

private:
    std::size_t region_;
    std::size_t step_;
    std::size_t i_;
    std::size_t j_;
};

enum class boundary_type {
    fixed = 0,      // T = 0: жёсткая заделка (u = 0 на границе)
    reflective = 1, // T = 1: отражающие края (du/dn = 0)
    periodic = 2    // T = 2: периодические края (тор)
};

using field_fn = std::function<double(double x, double y)>;
using fault_hook_fn =
    std::function<void(std::size_t step, std::size_t region_id, std::vector<double>& next_layer)>;

struct config {
    std::size_t grid_w = 256;
    std::size_t grid_h = 256;
    double rho = 0.5;
    double gamma = 0.0; // H = 0 (вариант v = 5)
    boundary_type boundary = boundary_type::periodic; // T = 2 (вариант v = 5)

    std::size_t num_threads = 4; // W = 0: фиксированно 4 потока
    std::size_t blocks_x = 0;    // G = 1: разбиение на блоки (0 = авто по числу потоков)
    std::size_t blocks_y = 0;

    std::size_t snapshot_interval = 8; // K = 8 (вариант v = 5); 0 = выкл.
    std::filesystem::path snapshot_dir = ".";

    field_fn initial;
    field_fn initial_prev;
    fault_hook_fn fault_hook; // для теста 12 (инъекция NaN)
};

class bench {
public:
    explicit bench(config cfg);
    ~bench();

    bench(const bench&) = delete;
    bench& operator=(const bench&) = delete;
    bench(bench&&) = delete;
    bench& operator=(bench&&) = delete;

    // Блокирующий многопоточный прогон до исчерпания max_steps,
    // вызова stop() из другого потока или возникновения numerics_error.
    void run(std::size_t max_steps);

    // Кооперативный останов из другого потока (контракт C5):
    // устанавливает атомарный флаг, текущий шаг завершается штатно на барьере.
    void stop() noexcept;

    // Запись текущего кадра в бинарный файл WBCH (доступно только вне активного run()).
    void snapshot(const std::filesystem::path& file) const;

    // Доступ к текущему слою поля (доступно только вне активного run()).
    const std::vector<double>& field() const;
    std::size_t steps_done() const noexcept;

    struct metrics {
        std::size_t steps = 0;
        std::size_t threads = 0;
        double initial_energy = 0.0;
        double final_energy = 0.0;
    };

    metrics stats() const;

private:
    config cfg_;
    std::size_t steps_done_ = 0;
    std::vector<double> u_prev_;
    std::vector<double> u_curr_;
    std::vector<double> u_next_;

    // Атомарные флаги синхронизации состояния стенда (контракты C3, C5, C6):
    // - running_: защищает от одновременного вызова run(), а также от чтения field()/snapshot()
    //   во время активных вычислений (контракт C6).
    // - stop_requested_: флаг кнопки stop(), проверяется на барьере в конце каждого шага (C5).
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_requested_{false};
};

} // namespace wavebench