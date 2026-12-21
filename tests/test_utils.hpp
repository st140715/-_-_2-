#pragma once

#include <cmath>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace test_fw {

struct test_case {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<test_case>& registry() {
    static std::vector<test_case> tests;
    return tests;
}

struct registrar {
    registrar(std::string name, std::function<void()> fn) {
        registry().push_back({std::move(name), std::move(fn)});
    }
};

inline void fail(const char* expr, const char* file, int line, const std::string& extra = "") {
    std::ostringstream oss;
    oss << file << ":" << line << ": assertion failed: " << expr;
    if (!extra.empty()) {
        oss << " (" << extra << ")";
    }
    throw std::runtime_error(oss.str());
}

inline int run_all() {
    std::size_t passed = 0;
    std::size_t failed = 0;
    for (const auto& t : registry()) {
        try {
            t.fn();
            std::cout << "[ PASS ] " << t.name << "\n";
            ++passed;
        } catch (const std::exception& e) {
            std::cerr << "[ FAIL ] " << t.name << "\n  " << e.what() << "\n";
            ++failed;
        } catch (...) {
            std::cerr << "[ FAIL ] " << t.name << "\n  unknown exception\n";
            ++failed;
        }
    }
    std::cout << "\nSummary: " << passed << " passed, " << failed << " failed.\n";
    return failed == 0 ? 0 : 1;
}

} // namespace test_fw

// Двухуровневая склейка токенов нужна для того, чтобы макрос __LINE__ успел
// раскрыться в конкретный номер строки до того, как оператор ## склеит имена.
#define TEST_CONCAT_IMPL(a, b) a##b
#define TEST_CONCAT(a, b) TEST_CONCAT_IMPL(a, b)

#define TEST_CASE(name)                                                                            \
    static void TEST_CONCAT(test_fn_, __LINE__)();                                                 \
    static ::test_fw::registrar TEST_CONCAT(test_reg_, __LINE__)(                                  \
        name, &TEST_CONCAT(test_fn_, __LINE__));                                                   \
    static void TEST_CONCAT(test_fn_, __LINE__)()

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            ::test_fw::fail(#expr, __FILE__, __LINE__);                                            \
        }                                                                                          \
    } while (false)

#define CHECK_NEAR(a, b, eps)                                                                      \
    do {                                                                                           \
        const double va_ = static_cast<double>(a);                                                 \
        const double vb_ = static_cast<double>(b);                                                 \
        if (std::isnan(va_) || std::isnan(vb_) || std::fabs(va_ - vb_) > (eps)) {                  \
            std::ostringstream oss_;                                                               \
            oss_.precision(17);                                                                    \
            oss_ << va_ << " != " << vb_ << " (eps=" << (eps) << ")";                              \
            ::test_fw::fail(#a " ~= " #b, __FILE__, __LINE__, oss_.str());                         \
        }                                                                                          \
    } while (false)

#define CHECK_THROWS_AS(expr, exc_type)                                                            \
    do {                                                                                           \
        bool caught_ = false;                                                                      \
        try {                                                                                      \
            (void)(expr);                                                                          \
        } catch (const exc_type&) {                                                                \
            caught_ = true;                                                                        \
        } catch (...) {                                                                            \
            ::test_fw::fail(#expr " throws " #exc_type, __FILE__, __LINE__, "wrong exception");    \
        }                                                                                          \
        if (!caught_) {                                                                            \
            ::test_fw::fail(#expr " throws " #exc_type, __FILE__, __LINE__, "no exception");       \
        }                                                                                          \
    } while (false)

    