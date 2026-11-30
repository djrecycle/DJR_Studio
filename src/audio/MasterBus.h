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

    void process(juce::AudioBuffer<float>& buffer) noexcept;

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

    /** Where the last block's gain actually ended up. Only process() (audio
        thread only) touches this, so it needs no atomic.
    */
    float lastGain = defaultGain;
};

} // namespace djr
