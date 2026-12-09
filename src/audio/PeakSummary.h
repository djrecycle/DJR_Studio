#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <memory>
#include <vector>

namespace djr
{

/** The loudest and quietest sample of each block of a piece of audio, so a
    waveform zoomed out over minutes of it is drawn from a few thousand values
    rather than from every sample on every repaint.

    It answers exactly what a scan of the samples would: whole blocks come
    from the summary, the ragged ends from the samples themselves.

    Audio is shared and never changed in place (an edit replaces the buffer),
    so the buffer itself says whether the summary still describes it.
*/
class PeakSummary
{
public:
    static constexpr int blockSize = 256;

    /** Summarises `audio`, unless it is the audio summarised already. */
    void update(const std::shared_ptr<const juce::AudioBuffer<float>>& audio);

    /** Lowest and highest of `numSamples` samples from `firstSample` of the
        audio last given to update(), clamped to it the way
        AudioClip::getSampleRange() clamps. False when nothing is there.
    */
    bool getRange(int channel, int firstSample, int numSamples, float& lowest, float& highest) const;

    /** How many times the audio has been summarised: for tests. */
    int getBuildCount() const noexcept { return builds; }

private:
    std::shared_ptr<const juce::AudioBuffer<float>> audio;
    std::vector<std::vector<float>> lows;
    std::vector<std::vector<float>> highs;
    int builds = 0;
};

} // namespace djr
