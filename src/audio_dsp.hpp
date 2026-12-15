// Small, deterministic audio DSP primitives shared by playback and offline tests.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace fm {

struct LimiterStats {
    std::uint64_t frames = 0;
    std::uint64_t limited_frames = 0;
    float min_gain = 1.0f;
    float max_input_peak = 0.0f;
    double gain_sum = 0.0;

    double average_gain() const { return frames ? gain_sum / (double)frames : 1.0; }
    double max_reduction_db() const { return min_gain > 0.0f ? -20.0 * std::log10(min_gain) : 120.0; }
    double average_reduction_db() const
    {
        const double g = average_gain();
        return g > 0.0 ? -20.0 * std::log10(g) : 120.0;
    }
    double limited_percent() const { return frames ? 100.0 * (double)limited_frames / (double)frames : 0.0; }
};

// Stereo-linked peak limiter. Attack is immediate; release is deliberately short so one transient
// cannot keep the whole song attenuated for a quarter second. Use one instance at the final gain
// stage: putting another instance before a later boost creates a second, interacting gain envelope.
class PeakLimiter {
public:
    PeakLimiter(unsigned rate = 48000, float release_ms = 80.0f, float ceiling = 0.95f)
    {
        configure(rate, release_ms, ceiling);
    }

    void configure(unsigned rate, float release_ms, float ceiling)
    {
        rate_ = rate ? rate : 48000;
        release_ms_ = std::max(1.0f, release_ms);
        ceiling_ = std::clamp(ceiling, 0.01f, 1.0f);
        release_ = 1.0f - std::exp(-1000.0f / (release_ms_ * (float)rate_));
        reset();
    }

    void reset()
    {
        gain_ = 1.0f;
        stats_ = LimiterStats{};
    }

    void process_frame(float& left, float& right)
    {
        const float peak = (std::max)(std::fabs(left), std::fabs(right));
        const float wanted = peak > ceiling_ ? ceiling_ / peak : 1.0f;
        gain_ = wanted < gain_ ? wanted : gain_ + (wanted - gain_) * release_;
        left *= gain_;
        right *= gain_;

        ++stats_.frames;
        stats_.gain_sum += gain_;
        stats_.min_gain = (std::min)(stats_.min_gain, gain_);
        stats_.max_input_peak = (std::max)(stats_.max_input_peak, peak);
        if (gain_ < 0.99999f) ++stats_.limited_frames;
    }

    LimiterStats take_stats()
    {
        const LimiterStats result = stats_;
        stats_ = LimiterStats{};
        return result;
    }

    float gain() const { return gain_; }
    float ceiling() const { return ceiling_; }

private:
    unsigned rate_ = 48000;
    float release_ms_ = 80.0f;
    float ceiling_ = 0.95f;
    float release_ = 0.0f;
    float gain_ = 1.0f;
    LimiterStats stats_;
};

} // namespace fm
