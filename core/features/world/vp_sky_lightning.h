#pragma once
/* amphs sky_lightning port ( 12-14 ): stateless strike clock, unit rain owns, unit sky reads */
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace n_vp_sky_lightning {
    struct event { std::uint64_t cycle{}, seed{}; double age{-1}; };
    inline float frequency_for_interval(float interval) {
        return 60.0f / (std::isfinite(interval) ? std::clamp(interval, 1.0f, 15.0f) : 3.0f);
    }
    inline double seconds_now() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    inline event event_at(double seconds, float frequency) {
        if (!std::isfinite(seconds) || seconds < 0 || seconds > 1.0e12) return {};
        frequency = std::isfinite(frequency) ? std::clamp(frequency, 1.0f, 60.0f) : 20.0f;
        const double period = 60.0 / frequency;
        const auto cycle = static_cast<std::uint64_t>(seconds / period);
        auto seed = cycle + 0x9e3779b97f4a7c15ull;
        seed = (seed ^ (seed >> 30)) * 0xbf58476d1ce4e5b9ull;
        seed = (seed ^ (seed >> 27)) * 0x94d049bb133111ebull;
        seed ^= seed >> 31;
        const double jitter = static_cast<double>(seed & 0xffff) / 65535.0;
        const double phase = seconds - static_cast<double>(cycle) * period - (std::min)(period * (.2 + .3 * jitter), period - .72);
        return {cycle, seed, phase};
    }
    inline float intensity_at(double seconds, bool enabled, float frequency, float intensity) {
        if (!enabled) return 0;
        const auto strike = event_at(seconds, frequency);
        const auto phase = strike.age;
        const auto seed = strike.seed;
        intensity = std::isfinite(intensity) ? std::clamp(intensity, 0.0f, 3.0f) : 1.0f;
        const auto pulse = [](double age, double length) {
            if (age <= 0 || age >= length) return 0.0f;
            const double rise = std::clamp(age / .025, 0.0, 1.0);
            const double fall = 1.0 - age / length;
            return static_cast<float>(rise * fall * fall);
        };
        const float strength = .75f + static_cast<float>((seed >> 16) & 255) / 1020.0f;
        return intensity * strength * (pulse(phase, .30) + .45f * pulse(phase - .34, .24));
    }
    inline float current(bool enabled, float frequency, float intensity) {
        return intensity_at(seconds_now(), enabled, frequency, intensity);
    }
    inline std::array<float, 3> tint(std::array<float, 3> base, float flash) {
        base[0] += flash * 1.05f;
        base[1] += flash * 1.225f;
        base[2] += flash * 1.4f;
        return base;
    }
}
