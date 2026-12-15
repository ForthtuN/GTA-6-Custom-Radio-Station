// Deterministic, offline tests for the shared peak limiter used by both playback routes.
#include "../src/audio_dsp.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>

namespace {
using fm::PeakLimiter;

bool below_ceiling_is_unchanged()
{
    PeakLimiter limiter(48000, 80.0f, 0.95f);
    for (unsigned i = 0; i < 48000; ++i) {
        const float input = 0.60f * std::sin(2.0f * 3.14159265358979323846f * 440.0f * i / 48000.0f);
        float left = input, right = -input;
        limiter.process_frame(left, right);
        if (std::fabs(left - input) > 1e-6f || std::fabs(right + input) > 1e-6f) return false;
    }
    return std::fabs(limiter.gain() - 1.0f) < 1e-7f;
}

bool one_transient_recovers_without_long_duck()
{
    PeakLimiter limiter(48000, 80.0f, 0.95f);
    constexpr unsigned transient_at = 2400;
    float max_output = 0.0f;
    float gain_after_250ms = 1.0f, gain_after_500ms = 1.0f;
    for (unsigned i = 0; i < 48000; ++i) {
        const float tone = 0.32f * std::sin(2.0f * 3.14159265358979323846f * 330.0f * i / 48000.0f);
        float left = i == transient_at ? 1.50f : tone;
        float right = i == transient_at ? 0.30f : tone * 0.5f;
        limiter.process_frame(left, right);
        max_output = (std::max)(max_output, (std::max)(std::fabs(left), std::fabs(right)));
        if (i == transient_at + 12000) gain_after_250ms = limiter.gain();
        if (i == transient_at + 24000) gain_after_500ms = limiter.gain();
    }
    const auto stats = limiter.take_stats();
    return max_output <= 0.950001f && gain_after_250ms > 0.98f && gain_after_500ms > 0.995f &&
           stats.frames == 48000 && stats.limited_frames > 0 && stats.max_reduction_db() > 3.9;
}

bool sustained_hot_material_has_stable_gain()
{
    PeakLimiter limiter(48000, 80.0f, 0.95f);
    float min_gain = 1.0f, max_gain = 0.0f, max_output = 0.0f;
    for (unsigned i = 0; i < 48000; ++i) {
        const float tone = 1.20f * std::sin(2.0f * 3.14159265358979323846f * 440.0f * i / 48000.0f);
        float left = tone, right = tone * 0.75f;
        limiter.process_frame(left, right);
        max_output = (std::max)(max_output, (std::max)(std::fabs(left), std::fabs(right)));
        if (i >= 12000) {
            min_gain = (std::min)(min_gain, limiter.gain());
            max_gain = (std::max)(max_gain, limiter.gain());
        }
    }
    return max_output <= 0.950001f && min_gain > 0.78f && max_gain - min_gain < 0.01f;
}

bool stereo_link_and_track_reset()
{
    PeakLimiter limiter(48000, 80.0f, 0.95f);
    float left = 1.50f, right = 0.25f;
    limiter.process_frame(left, right);
    if (std::fabs(left / right - 6.0f) > 1e-5f || limiter.gain() >= 1.0f) return false;
    limiter.reset();
    return std::fabs(limiter.gain() - 1.0f) < 1e-7f && limiter.take_stats().frames == 0;
}
}

int main()
{
    int failures = 0;
    const auto run = [&](const char* name, bool pass) {
        std::cout << name << ": " << (pass ? "PASS" : "FAIL") << '\n';
        failures += !pass;
    };
    run("below-ceiling material is untouched", below_ceiling_is_unchanged());
    run("single transient recovers without long duck", one_transient_recovers_without_long_duck());
    run("sustained loud material has stable gain and bounded peaks", sustained_hot_material_has_stable_gain());
    run("stereo link and per-track limiter reset", stereo_link_and_track_reset());
    return failures ? 1 : 0;
}
