#include <cmath>
#include <numbers>

#include "oracle.hpp"
#include "test_utils.hpp"
#include "wavebench/wavebench.hpp"

using namespace wavebench;

// Обязательный тест 1: config_error при нарушении CFL, невалидных размерах сетки и отсутствии initial
TEST_CASE("1. config_error on invalid configuration") {
    const auto dummy_init = [](double x, double y) { return std::sin(x) * std::cos(y); };

    // Нарушение CFL: rho > 1 / sqrt(2)
    {
        config cfg;
        cfg.rho = 0.71; // > 0.70710678...
        cfg.initial = dummy_init;
        CHECK_THROWS_AS(bench{cfg}, config_error);
    }

    // Отрицательный или нулевой rho
    {
        config cfg;
        cfg.rho = 0.0;
        cfg.initial = dummy_init;
        CHECK_THROWS_AS(bench{cfg}, config_error);
    }

    // Невалидные размеры сетки (меньше 3 узлов по стороне)
    {
        config cfg;
        cfg.grid_w = 2;
        cfg.grid_h = 10;
        cfg.initial = dummy_init;
        CHECK_THROWS_AS(bench{cfg}, config_error);
    }

    // Отсутствует функция initial
    {
        config cfg;
        cfg.initial = nullptr;
        CHECK_THROWS_AS(bench{cfg}, config_error);
    }
}

// Обязательный тест 2: граничное значение CFL rho = 1 / sqrt(2) принимается
TEST_CASE("2. exact CFL boundary rho = 1/sqrt(2) is accepted") {
    config cfg;
    cfg.grid_w = 16;
    cfg.grid_h = 16;
    cfg.rho = 1.0 / std::numbers::sqrt2;
    cfg.num_threads = 1;
    cfg.snapshot_interval = 0;
    cfg.initial = [](double x, double y) {
        return std::sin(2.0 * std::numbers::pi * x) * std::sin(2.0 * std::numbers::pi * y);
    };

    bench b(cfg);
    b.run(5);
    CHECK(b.steps_done() == 5);
}

// Обязательный тест 3: однопоточный прогон совпадает с эталонным оракулом бит-в-бит
TEST_CASE("3. single-threaded bench matches serial oracle bit-for-bit") {
    const std::size_t gw = 16;
    const std::size_t gh = 12;
    const double rho = 0.45;
    const std::size_t steps = 50;

    auto init = [](double x, double y) {
        return 0.25 * std::sin(2.0 * std::numbers::pi * x) * std::cos(2.0 * std::numbers::pi * y);
    };

    test_oracle::serial_solver oracle(gw, gh, rho, 0.0, boundary_type::periodic, init);
    oracle.run(steps);

    config cfg;
    cfg.grid_w = gw;
    cfg.grid_h = gh;
    cfg.rho = rho;
    cfg.gamma = 0.0;
    cfg.boundary = boundary_type::periodic;
    cfg.num_threads = 1;
    cfg.blocks_x = 1;
    cfg.blocks_y = 1;
    cfg.snapshot_interval = 0;
    cfg.initial = init;

    bench b(cfg);
    b.run(steps);

    const auto& actual = b.field();
    CHECK(actual.size() == oracle.u_curr.size());
    for (std::size_t idx = 0; idx < actual.size(); ++idx) {
        CHECK(actual[idx] == oracle.u_curr[idx]); // строгое побитовое равенство
    }
}

// Обязательный тест 9: контрольный прогон КП (§4.1) для варианта v = 5 (T = 2, H = 0)
TEST_CASE("9. control run (KP) matches hand-calculated values") {
    const std::size_t gw = 12;
    const std::size_t gh = 9;

    // Для T = 2 стенд передаёт x = i / 12, y = j / 9;
    // восстанавливаем индексы i и j для точной формулы КП: 0.1 * sin(pi * i / 11) * sin(pi * j / 8)
    auto kp_init = [](double x, double y) {
        const double i = x * 12.0;
        const double j = y * 9.0;
        return 0.1 * std::sin(std::numbers::pi * i / 11.0) * std::sin(std::numbers::pi * j / 8.0);
    };

    config cfg;
    cfg.grid_w = gw;
    cfg.grid_h = gh;
    cfg.rho = 0.5;
    cfg.gamma = 0.0;
    cfg.boundary = boundary_type::periodic;
    cfg.num_threads = 1;
    cfg.snapshot_interval = 0;
    cfg.initial = kp_init;

    bench b(cfg);

    const std::size_t idx_5_4 = 4 * gw + 5;
    const std::size_t idx_0_4 = 4 * gw + 0;

    // Шаг 0 (начальный профиль)
    CHECK_NEAR(b.field()[idx_5_4], 0.098982144188093271, 1e-15);
    CHECK_NEAR(b.field()[idx_0_4], 0.0, 1e-15);

    // Шаг 1
    b.run(1);
    CHECK_NEAR(b.field()[idx_5_4], 0.093210124480616469, 1e-15);
    CHECK_NEAR(b.field()[idx_0_4], 0.0070433139210357562, 1e-15);

    // Шаг 2 (повторный вызов run(1) продолжает расчёт с текущего слоя)
    b.run(1);
    CHECK_NEAR(b.field()[idx_5_4], 0.082002673162200682, 1e-15);
    CHECK_NEAR(b.field()[idx_0_4], 0.018690321083088931, 1e-15);
}

int main() {
    return test_fw::run_all();
}
