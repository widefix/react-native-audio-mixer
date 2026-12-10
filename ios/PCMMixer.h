#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "../cpp/MasterLimiter.h"

namespace audiomixer {
constexpr uint32_t sampleRate = 48000;
constexpr uint32_t channels = 2;
// A long track keeps this much decoded audio. The reader stays this far behind
// the end of the ring so it never overwrites a frame the callback is playing.
constexpr uint32_t streamWindowFrames = sampleRate * 2;
constexpr uint32_t streamSafetyFrames = 8192;

// Meters follow Android's SampleSource: a buffer's peak in dB, scaled between the
// track's quietest and loudest 2048-sample chunk. Android takes 10 * log10 of the
// peak, so this does too and both platforms' meters look the same.
constexpr float meterFloorDb = -40;
constexpr size_t meterChunkSamples = 2048;

inline float MeterDb(float peak) {
    return peak > 0 ? std::max(meterFloorDb, 10 * std::log10(peak)) : meterFloorDb;
}

struct LevelRange {
    float minDb = 0, maxDb = meterFloorDb;
    void add(const float *samples, size_t count) {
        for (size_t start = 0; start < count; start += meterChunkSamples) {
            const size_t end = std::min(count, start + meterChunkSamples);
            float low = 1, high = 0;
            for (size_t i = start; i < end; ++i) {
                const float magnitude = std::abs(samples[i]);
                low = std::min(low, magnitude);
                high = std::max(high, magnitude);
            }
            minDb = std::min(minDb, MeterDb(low));
            if (high > 0) maxDb = std::max(maxDb, 10 * std::log10(high));
        }
    }
};

inline float MeterLevel(float peak, float minDb, float maxDb) {
    if (!(maxDb > minDb)) return maxDb > meterFloorDb && MeterDb(peak) >= maxDb ? 1.f : 0.f;
    return std::max(0.f, std::min(1.f, (MeterDb(peak) - minDb) / (maxDb - minDb)));
}

struct Track {
    // Full song when capacityFrames is 0. Otherwise a ring: frame F is samples[(F % capacityFrames) * channelCount].
    std::vector<float> samples;
    uint32_t channelCount = 2;
    uint32_t capacityFrames = 0;
    std::atomic<uint64_t> lengthFrames{0};
    std::atomic<uint64_t> validFrom{0};
    std::atomic<uint64_t> readyUntil{0};
    double fileSampleRate = sampleRate;
    void *audioFile = nullptr;
    std::mutex decodeLock;
    std::atomic<float> volume{1}, pan{0}, amplitude{0};
    // Set by DecodeTrack before the track reaches the mixer.
    float minDb = meterFloorDb, maxDb = 0;

    uint64_t frameCount() const {
        const uint64_t length = lengthFrames.load(std::memory_order_acquire);
        if (length) return length;
        return channelCount ? samples.size() / channelCount : 0;
    }
    // Fills decoded audio up to the playhead. The audio callback must not call this.
    void fillToward(const std::atomic<uint64_t> &playhead);
    // Moves the open file to a frame. Call only while the device is stopped.
    void seekTo(uint64_t frame);

    Track() = default;
    Track(const Track &) = delete;
    Track &operator=(const Track &) = delete;
    ~Track();
};

// The callback reads every track at one shared position. It does not allocate,
// take a lock, or read a file. A reader thread publishes frames into each ring.
struct Mixer {
    std::vector<std::shared_ptr<Track>> tracks;
    std::atomic<uint64_t> position{0};
    uint64_t length = 0;
    MasterLimiter limiter{float(sampleRate)};

    void render(float *output, uint32_t frames) {
        mix(output, frames);
        limiter.process(output, frames, channels);
    }

    // Sums the tracks at the shared position, before the master stage.
    void mix(float *output, uint32_t frames) {
        std::fill_n(output, size_t(frames) * channels, 0.0f);
        const uint64_t start = position.load();
        for (const auto &track : tracks) {
            const float volume = track->volume.load();
            const float pan = track->pan.load();
            const float left = volume * std::min(1.0f, 1 - pan);
            const float right = volume * std::min(1.0f, 1 + pan);
            const uint32_t trackChannels = track->channelCount == 1 ? 1u : 2u;
            const uint64_t songFrames = track->frameCount();
            const bool streaming = track->capacityFrames != 0;
            const uint32_t cap = streaming ? track->capacityFrames : uint32_t(std::min<uint64_t>(songFrames, 0xffffffffu));
            float peak = 0;
            if (cap != 0 && track->samples.size() >= size_t(cap) * trackChannels) {
                const uint64_t ready = streaming ? track->readyUntil.load(std::memory_order_acquire) : songFrames;
                const uint64_t from = streaming ? track->validFrom.load(std::memory_order_acquire) : 0;
                const uint64_t oldest = std::max(from, ready > cap ? ready - cap : 0);
                const uint32_t available = start < songFrames ? uint32_t(std::min<uint64_t>(frames, songFrames - start)) : 0;
                for (uint32_t i = 0; i < available; ++i) {
                    const uint64_t frame = start + i;
                    if (frame < oldest || frame >= ready) continue;
                    const size_t index = size_t(frame % cap);
                    float l, r;
                    if (trackChannels == 1) {
                        l = r = track->samples[index];
                    } else {
                        l = track->samples[index * 2];
                        r = track->samples[index * 2 + 1];
                    }
                    peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
                    output[i * channels] += l * left;
                    output[i * channels + 1] += r * right;
                }
            }
            // JS divides by the fader volume, so the meter keeps it.
            track->amplitude.store(MeterLevel(peak, track->minDb, track->maxDb) * volume);
        }
        position.store(std::min(length, start + frames));
    }
};
}
