#pragma once

#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <utility>
#include <vector>

#include "wavebench/wavebench.hpp"

namespace wavebench::test_oracle {

struct serial_solver {
    std::size_t gw;
    std::size_t gh;
    double rho;
    double gamma;
    boundary_type boundary;

    std::vector<double> u_prev;
    std::vector<double> u_curr;
    std::vector<double> u_next;

    serial_solver(std::size_t w, std::size_t h, double r, double g, boundary_type b,
                  const field_fn& init, const field_fn& init_prev = nullptr)
        : gw(w), gh(h), rho(r), gamma(g), boundary(b),
          u_prev(w * h, 0.0), u_curr(w * h, 0.0), u_next(w * h, 0.0) {
        const auto& prev_fn = init_prev ? init_prev : init;
        for (std::size_t j = 0; j < gh; ++j) {
            for (std::size_t i = 0; i < gw; ++i) {
                const double x = (boundary == boundary_type::periodic)
                                     ? static_cast<double>(i) / static_cast<double>(gw)
                                     : static_cast<double>(i) / static_cast<double>(gw - 1);
                const double y = (boundary == boundary_type::periodic)
                                     ? static_cast<double>(j) / static_cast<double>(gh)
                                     : static_cast<double>(j) / static_cast<double>(gh - 1);
                const std::size_t idx = j * gw + i;
                u_curr[idx] = init(x, y);
                u_prev[idx] = prev_fn(x, y);
            }
        }
    }

    double at_curr(long long i, long long j) const {
        if (boundary == boundary_type::periodic) {
            const long long wi = ((i % static_cast<long long>(gw)) + static_cast<long long>(gw)) %
                                 static_cast<long long>(gw);
            const long long wj = ((j % static_cast<long long>(gh)) + static_cast<long long>(gh)) %
                                 static_cast<long long>(gh);
            return u_curr[static_cast<std::size_t>(wj) * gw + static_cast<std::size_t>(wi)];
        }
        if (boundary == boundary_type::reflective) {
            long long ri = i;
            long long rj = j;
            if (ri < 0) {
                ri = -ri;
            } else if (ri >= static_cast<long long>(gw)) {
                ri = 2 * static_cast<long long>(gw) - 2 - ri;
            }
            if (rj < 0) {
                rj = -rj;
            } else if (rj >= static_cast<long long>(gh)) {
                rj = 2 * static_cast<long long>(gh) - 2 - rj;
            }
            return u_curr[static_cast<std::size_t>(rj) * gw + static_cast<std::size_t>(ri)];
        }
        // boundary_type::fixed: граничные узлы не обновляются, внутренние берут значения с границы
        return u_curr[static_cast<std::size_t>(j) * gw + static_cast<std::size_t>(i)];
    }

    void step() {
        const double rho2 = rho * rho;
        const double gamma_rho = gamma * rho;

        for (std::size_t j = 0; j < gh; ++j) {
            for (std::size_t i = 0; i < gw; ++i) {
                const std::size_t idx = j * gw + i;
                if (boundary == boundary_type::fixed &&
                    (i == 0 || i == gw - 1 || j == 0 || j == gh - 1)) {
                    u_next[idx] = 0.0;
                    continue;
                }

                const auto li = static_cast<long long>(i);
                const auto lj = static_cast<long long>(j);

                const double c = u_curr[idx];
                const double p = u_prev[idx];
                const double laplacian =
                    at_curr(li + 1, lj) + at_curr(li - 1, lj) +
                    at_curr(li, lj + 1) + at_curr(li, lj - 1) - 4.0 * c;

                u_next[idx] = 2.0 * c - p + rho2 * laplacian - gamma_rho * (c - p);
            }
        }

        std::swap(u_prev, u_curr);
        std::swap(u_curr, u_next);
    }

    void run(std::size_t steps) {
        for (std::size_t s = 0; s < steps; ++s) {
            step();
        }
    }

    // Вычисление энергии возбуждения E^n (§2) после выполнения хотя бы 1 шага
    // (когда u_curr = u^n, u_prev = u^{n-1}, а для v = (u^{n+1} - u^{n-1}) / (2*dt) нужен шаг вперёд)
    double compute_energy() const {
        serial_solver tmp = *this;
        tmp.step(); // теперь tmp.u_curr = u^{n+1}, tmp.u_prev = u^n, this->u_prev = u^{n-1}

        const double dt = rho; // c = 1, delta = 1 => dt = rho
        double sum = 0.0;
        for (std::size_t j = 0; j < gh; ++j) {
            for (std::size_t i = 0; i < gw; ++i) {
                if (boundary == boundary_type::fixed &&
                    (i == 0 || i == gw - 1 || j == 0 || j == gh - 1)) {
                    continue;
                }
                const std::size_t idx = j * gw + i;
                const auto li = static_cast<long long>(i);
                const auto lj = static_cast<long long>(j);

                const double v = (tmp.u_curr[idx] - u_prev[idx]) / (2.0 * dt);
                const double du_x = at_curr(li + 1, lj) - at_curr(li - 1, lj);
                const double du_y = at_curr(li, lj + 1) - at_curr(li, lj - 1);

                sum += 0.5 * v * v + 0.125 * (du_x * du_x + du_y * du_y);
            }
        }
        return sum;
    }
};

} // namespace wavebench::test_oracle
