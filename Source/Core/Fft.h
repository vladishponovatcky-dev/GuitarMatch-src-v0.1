#pragma once
#include <cmath>
#include <complex>
#include <vector>

namespace gm
{
// Простое БПФ radix-2. Возвращает квадраты модулей бинов 0..N/2.
inline void powerSpectrum (const float* x, int len, int N, std::vector<float>& out)
{
    std::vector<std::complex<float>> a ((size_t) N);
    const int L = len < N ? len : N;
    for (int i = 0; i < L; ++i)
    {
        const float w = 0.5f - 0.5f * std::cos (2.0f * 3.14159265f * (float) i / (float) (L - 1 > 0 ? L - 1 : 1));
        a[(size_t) i] = { x[i] * w, 0.0f };
    }
    for (int i = 1, j = 0; i < N; ++i)
    {
        int bit = N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap (a[(size_t) i], a[(size_t) j]);
    }
    for (int len2 = 2; len2 <= N; len2 <<= 1)
    {
        const float ang = -2.0f * 3.14159265358979f / (float) len2;
        const std::complex<float> wl (std::cos (ang), std::sin (ang));
        for (int i = 0; i < N; i += len2)
        {
            std::complex<float> w (1.0f, 0.0f);
            for (int k = 0; k < len2 / 2; ++k)
            {
                auto u = a[(size_t) (i + k)], v = a[(size_t) (i + k + len2 / 2)] * w;
                a[(size_t) (i + k)] = u + v;
                a[(size_t) (i + k + len2 / 2)] = u - v;
                w *= wl;
            }
        }
    }
    out.resize ((size_t) N / 2 + 1);
    for (int i = 0; i <= N / 2; ++i) out[(size_t) i] = std::norm (a[(size_t) i]);
}

inline int nextPow2 (int v) { int p = 1; while (p < v) p <<= 1; return p; }
}
