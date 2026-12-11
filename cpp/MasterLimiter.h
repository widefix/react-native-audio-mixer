#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace audiomixer {

// The master stage after the tracks are summed: +6 dB of gain, then a peak limiter with its
// ceiling at -1 dBFS. The web mixer uses the same gain, ceiling and release.
//
// The limiter looks ahead: it delays the audio by lookaheadFrames - 1 frames. Each frame's gain
// is the lowest gain any frame in the lookahead window needs, released slowly, then averaged
// over the window. So the gain is already down when a peak reaches the output, it never jumps,
// and no frame goes above the ceiling.
//
// process() runs on the audio thread. It does not allocate or take a lock.
class MasterLimiter {
public:
    static constexpr float makeupGain = 2.f;           // +6 dB
    static constexpr float ceiling = 0.89125094f;      // -1 dBFS
    static constexpr uint32_t lookaheadFrames = 72;    // 1.5 ms at 48 kHz
    static constexpr uint32_t maxChannels = 8;
    static constexpr float releaseSeconds = 0.25f;

    explicit MasterLimiter(float sampleRate = 48000) {
        setSampleRate(sampleRate);
        clear();
    }

    // Call only while the audio callback is not running.
    void setSampleRate(float sampleRate) {
        release = 1 - std::exp(-1.0 / (double(releaseSeconds) * sampleRate));
    }

    // Safe from any thread. The next process() call drops the delayed audio, so the end of the
    // old position doesn't play after a seek.
    void reset() { resetPending.store(true, std::memory_order_release); }

    // Interleaved samples, processed in place.
    void process(float *samples, uint32_t frames, uint32_t channelCount) {
        if (resetPending.exchange(false, std::memory_order_acq_rel)) clear();
        if (channelCount == 0) return;
        if (channelCount > maxChannels) {
            for (size_t i = 0; i < size_t(frames) * channelCount; ++i)
                samples[i] = std::max(-ceiling, std::min(ceiling, samples[i] * makeupGain));
            return;
        }
        for (uint32_t frame = 0; frame < frames; ++frame) {
            float *io = samples + size_t(frame) * channelCount;
            float *slot = delay + size_t(cursor) * maxChannels;
            float peak = 0;
            for (uint32_t c = 0; c < channelCount; ++c) {
                slot[c] = io[c] * makeupGain;
                peak = std::max(peak, std::abs(slot[c]));
            }
            required[cursor] = peak > ceiling ? ceiling / peak : 1.f;

            float hold = 1;
            for (uint32_t i = 0; i < lookaheadFrames; ++i) hold = std::min(hold, required[i]);
            envelope = hold < envelope ? double(hold) : envelope + (hold - envelope) * release;

            gainSum += envelope - smoothed[cursor];
            smoothed[cursor] = envelope;
            const float gain = float(gainSum / lookaheadFrames);

            cursor = (cursor + 1) % lookaheadFrames;
            // The slot after the newest frame holds the oldest one, lookaheadFrames - 1 frames back.
            const float *out = delay + size_t(cursor) * maxChannels;
            for (uint32_t c = 0; c < channelCount; ++c)
                io[c] = std::max(-ceiling, std::min(ceiling, out[c] * gain));
        }
    }

private:
    void clear() {
        std::fill_n(delay, lookaheadFrames * maxChannels, 0.f);
        std::fill_n(required, lookaheadFrames, 1.f);
        std::fill_n(smoothed, lookaheadFrames, 1.0);
        gainSum = lookaheadFrames;
        envelope = 1;
        cursor = 0;
    }

    float delay[lookaheadFrames * maxChannels];
    float required[lookaheadFrames];
    // Doubles, so the gain settles back to exactly 1 and the running sum doesn't drift.
    double smoothed[lookaheadFrames];
    double gainSum = lookaheadFrames;
    double envelope = 1;
    double release = 0;
    uint32_t cursor = 0;
    std::atomic<bool> resetPending{false};
};

}
