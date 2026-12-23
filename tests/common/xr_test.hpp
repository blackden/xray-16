#pragma once

// Minimal self-contained test harness for the L0 CTest suite (M2.3 #25).
// No gtest/catch2: one header, CHECK* macros count passes/failures, xr_test::finish() maps the
// result to the process exit code (0 = all checks passed) that CTest reads.

#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>
#include <type_traits>

namespace xr_test
{
inline int g_failures = 0;
inline int g_passes = 0;

inline void report(bool ok, const char* func, const char* expr, int line, const std::string& detail = {})
{
    if (ok)
    {
        ++g_passes;
        return;
    }
    ++g_failures;
    std::cerr << "  FAIL " << func << ":" << line << ": " << expr;
    if (!detail.empty())
        std::cerr << " (" << detail << ")";
    std::cerr << "\n";
}

// Printable form of a byte string: ASCII as is, everything else as \xNN.
inline std::string escape(std::string_view s)
{
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const char c : s)
    {
        const auto b = static_cast<unsigned char>(c);
        if (b >= 0x20 && b < 0x7F && b != '\\')
            out += c;
        else
        {
            out += "\\x";
            out += hex[b >> 4];
            out += hex[b & 0xF];
        }
    }
    return out;
}

inline int finish(const char* suite)
{
    std::cout << suite << ": " << g_passes << " passed, " << g_failures << " failed\n";
    return g_failures == 0 ? 0 : 1;
}
} // namespace xr_test

#define CHECK(cond) ::xr_test::report(static_cast<bool>(cond), __func__, #cond, __LINE__)

#define CHECK_EQ(a, b)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        const auto& xr_test_a = (a);                                                                                   \
        const auto& xr_test_b = (b);                                                                                   \
        const bool xr_test_ok = xr_test_a == xr_test_b;                                                                \
        ::xr_test::report(xr_test_ok, __func__, #a " == " #b, __LINE__,                                                \
                          xr_test_ok ? std::string{} : ::xr_test::detail_of(xr_test_a, xr_test_b));                    \
    } while (false)

// Byte-exact string comparison with escaped output on mismatch. Both sides are copied into
// std::string first: binding a string_view to a temporary std::string argument would dangle.
#define CHECK_STR(a, b)                                                                                                \
    do                                                                                                                 \
    {                                                                                                                  \
        const std::string xr_test_a{std::string_view(a)};                                                              \
        const std::string xr_test_b{std::string_view(b)};                                                              \
        const bool xr_test_ok = xr_test_a == xr_test_b;                                                                \
        ::xr_test::report(xr_test_ok, __func__, #a " == " #b, __LINE__,                                                \
                          xr_test_ok ? std::string{}                                                                   \
                                     : "\"" + ::xr_test::escape(xr_test_a) + "\" vs \"" +                              \
                                           ::xr_test::escape(xr_test_b) + "\"");                                       \
    } while (false)

#define CHECK_NEAR(a, b, eps)                                                                                          \
    do                                                                                                                 \
    {                                                                                                                  \
        const double xr_test_a = static_cast<double>(a);                                                               \
        const double xr_test_b = static_cast<double>(b);                                                               \
        const double xr_test_d = xr_test_a > xr_test_b ? xr_test_a - xr_test_b : xr_test_b - xr_test_a;                \
        ::xr_test::report(xr_test_d <= (eps), __func__, #a " ~= " #b, __LINE__,                                        \
                          std::to_string(xr_test_a) + " vs " + std::to_string(xr_test_b));                             \
    } while (false)

namespace xr_test
{
template <typename A, typename B> std::string detail_of(const A& a, const B& b)
{
    if constexpr (std::is_arithmetic_v<A> && std::is_arithmetic_v<B>)
        return std::to_string(a) + " vs " + std::to_string(b);
    else
        return "values differ";
}
} // namespace xr_test
