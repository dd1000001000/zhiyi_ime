// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The FFT of the voice models' front ends (voice_recognizer.cc, own_voice.cc).
#ifndef CXXIME_ENGINE_VOICE_FFT_H_
#define CXXIME_ENGINE_VOICE_FFT_H_

#include <complex>
#include <cstddef>
#include <utility>
#include <vector>

namespace cxxime {
namespace voice {
namespace detail {

constexpr std::size_t kFftSize = 512;
constexpr double kPi = 3.14159265358979323846;

// In-place radix-2 FFT of kFftSize points.
inline void fft(std::vector<std::complex<double>>& a) {
    static const std::vector<std::complex<double>> twiddles = [] {
        std::vector<std::complex<double>> t(kFftSize / 2);
        for (std::size_t i = 0; i < t.size(); ++i) {
            t[i] = std::polar(1.0, -2.0 * kPi * i / kFftSize);
        }
        return t;
    }();
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (std::size_t length = 2; length <= n; length <<= 1) {
        const std::size_t step = n / length;
        for (std::size_t start = 0; start < n; start += length) {
            for (std::size_t k = 0; k < length / 2; ++k) {
                const std::complex<double> u = a[start + k];
                const std::complex<double> v = a[start + k + length / 2] * twiddles[k * step];
                a[start + k] = u + v;
                a[start + k + length / 2] = u - v;
            }
        }
    }
}

}  // namespace detail
}  // namespace voice
}  // namespace cxxime

#endif  // CXXIME_ENGINE_VOICE_FFT_H_
