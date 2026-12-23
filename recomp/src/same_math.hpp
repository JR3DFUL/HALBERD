// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: sines and such that come out the same on every PC, to the
// last bit. The systems' own differ in it, and in Online each PC works the
// game out for itself (online.cpp). Only +, -, *, / and square roots, which
// are exact by the standard (and are not fused: CMakeLists.txt).

#pragma once

#include <cmath>

namespace halberd::same {

namespace detail {
constexpr double kPi = 3.14159265358979323846;
inline double sin_small(double r) {  // up to pi / 4
    const double q = r * r;
    return r * (1.0 + q * (-1.0 / 6 + q * (1.0 / 120 + q * (-1.0 / 5040 + q * (1.0 / 362880 + q * (-1.0 / 39916800 + q / 6227020800.0))))));
}
inline double cos_small(double r) {
    const double q = r * r;
    return 1.0 + q * (-1.0 / 2 + q * (1.0 / 24 + q * (-1.0 / 720 + q * (1.0 / 40320 + q * (-1.0 / 3628800 + q * (1.0 / 479001600 - q / 87178291200.0))))));
}
// The angle's quarter turn (0-3) and what is left of it.
inline int quarter(double x, double& r) {
    const double k = std::floor(x * (2.0 / kPi) + 0.5);
    r = x - k * 1.57079632673412561417 - k * 6.07710050650619224932e-11;  // (pi / 2 in two parts)
    return static_cast<int>(static_cast<long long>(k) & 3);
}
inline double atan_of(double x) {  // x >= 0
    if (x > 1.0) return kPi / 2 - atan_of(1.0 / x);
    if (x > 0.41421356237309503) return kPi / 4 + (x >= 1.0 ? 0.0 : -atan_of((1.0 - x) / (1.0 + x)));
    const double q = x * x;
    double s = 0.0;
    for (int n = 25; n >= 1; n -= 2) s = s * -q + 1.0 / n;
    return x * s;
}
} // namespace detail

inline float sin(float x) {
    double r;
    const int k = detail::quarter(x, r);
    const double v = (k & 1) != 0 ? detail::cos_small(r) : detail::sin_small(r);
    return static_cast<float>((k & 2) != 0 ? -v : v);
}
inline float cos(float x) {
    double r;
    const int k = detail::quarter(x, r);
    const double v = (k & 1) != 0 ? detail::sin_small(r) : detail::cos_small(r);
    return static_cast<float>(k == 1 || k == 2 ? -v : v);
}
inline float tan(float x) {
    double r;
    const int k = detail::quarter(x, r);
    const double s = detail::sin_small(r), c = detail::cos_small(r);
    return static_cast<float>((k & 1) != 0 ? -c / s : s / c);
}
inline double atan2_of(double y, double x) {
    if (x == 0.0 && y == 0.0) return 0.0;
    const double ax = std::fabs(x), ay = std::fabs(y);
    double a = ay <= ax ? detail::atan_of(ay / ax) : detail::kPi / 2 - detail::atan_of(ax / ay);
    if (x < 0.0) a = detail::kPi - a;
    return y < 0.0 ? -a : a;
}
inline float atan2(float y, float x) { return static_cast<float>(atan2_of(y, x)); }
inline float atan(float x) { return static_cast<float>(atan2_of(x, 1.0)); }
inline float asin(float x) { return static_cast<float>(atan2_of(x, std::sqrt((1.0 - x) * (1.0 + double(x))))); }
inline float acos(float x) { return static_cast<float>(atan2_of(std::sqrt((1.0 - x) * (1.0 + double(x))), x)); }
inline float hypot(float x, float y) { return static_cast<float>(std::sqrt(double(x) * x + double(y) * y)); }

} // namespace halberd::same
