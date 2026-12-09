#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>

namespace djr
{

class MasterBus
{
public:
    /** Where the master fader starts, and where a reset puts it: 0 dB. */
    static constexpr float defaultGain = 1.0f;
    void setGain(float newGain) noexcept;
    float getGain() const noexcept;
    float getPeakLevel() const noexcept;
    /** Per-channel peak, 0 = left, 1 = right. Falls back to the summed peak. */
    float getPeakLevel(int channel) const noexcept;

    /** Where the limiter holds the peaks: just under 0 dBFS, so a mix that
        goes over is caught before an integer export or the device clips it.
    */
    static constexpr float limiterCeilingDb = -0.3f;
    static constexpr float limiterReleaseMs = 120.0f;

    /** The built-in limiter after the fader. Message thread. */
    void setLimiterEnabled(bool shouldBeOn) noexcept;
    bool isLimiterEnabled() const noexcept;
    /** The most the limiter turned the last block down by, in dB (0 or less). */
    float getLimiterReductionDb() const noexcept;

    /** The limiter's release depends on the rate. Call where process() cannot run. */
    void prepare(double sampleRate) noexcept;

    /** Fader, then - unless `limit` is false - the limiter, then the meters.
        Stem export passes false: a limiter fed one track at a time does
        something else than it does to the mix.
    */
    void process(juce::AudioBuffer<float>& buffer, bool limitOutput = true) noexcept;

    /** Starts the next block at the current gain instead of ramping in from
        the last block's. Call only where the audio thread cannot be inside
        process(), such as Mixer::prepare under its track lock.
    */
    void resetGainRamp() noexcept;

private:
    std::atomic<float> gain { defaultGain };
    std::atomic<float> peakLevel { 0.0f };
    std::atomic<float> peakLevelLeft { 0.0f };
    std::atomic<float> peakLevelRight { 0.0f };
    std::atomic<bool> limiterOn { false };
    std::atomic<float> limiterReductionDb { 0.0f };

    void limit(juce::AudioBuffer<float>& buffer) noexcept;

    /** The limiter's gain, carried from block to block: audio thread only. */
    float limiterGain = 1.0f;
    float releaseCoefficient = 0.0f;

    /** Where the last block's gain actually ended up. Only process() (audio
        thread only) touches this, so it needs no atomic.
    */
    float lastGain = defaultGain;
};

} // namespace djr
