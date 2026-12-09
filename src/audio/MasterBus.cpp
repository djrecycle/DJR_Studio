#include "MasterBus.h"

#include <cmath>

namespace djr
{

namespace
{
    constexpr float gainEpsilon = 1.0e-7f;
}

void MasterBus::setGain(float newGain) noexcept
{
    gain.store(juce::jlimit(0.0f, 2.0f, newGain), std::memory_order_release);
}

float MasterBus::getGain() const noexcept
{
    return gain.load(std::memory_order_acquire);
}

float MasterBus::getPeakLevel() const noexcept
{
    return peakLevel.load(std::memory_order_acquire);
}

float MasterBus::getPeakLevel(int channel) const noexcept
{
    if (channel == 0)
        return peakLevelLeft.load(std::memory_order_acquire);

    if (channel == 1)
        return peakLevelRight.load(std::memory_order_acquire);

    return getPeakLevel();
}

void MasterBus::resetGainRamp() noexcept
{
    lastGain = getGain();
}

void MasterBus::setLimiterEnabled(bool shouldBeOn) noexcept
{
    limiterOn.store(shouldBeOn, std::memory_order_release);
}

bool MasterBus::isLimiterEnabled() const noexcept
{
    return limiterOn.load(std::memory_order_acquire);
}

float MasterBus::getLimiterReductionDb() const noexcept
{
    return limiterReductionDb.load(std::memory_order_acquire);
}

void MasterBus::prepare(double sampleRate) noexcept
{
    const auto releaseSamples = juce::jmax(1.0, sampleRate * limiterReleaseMs / 1000.0);
    releaseCoefficient = static_cast<float>(std::exp(-1.0 / releaseSamples));
    limiterGain = 1.0f;
    limiterReductionDb.store(0.0f, std::memory_order_release);
}

void MasterBus::limit(juce::AudioBuffer<float>& buffer) noexcept
{
    // A peak limiter with no lookahead: the gain drops at once to whatever
    // keeps the sample under the ceiling, so nothing ever passes it, and comes
    // back up smoothly. No latency, which a lookahead would add to the master.
    const auto ceiling = std::pow(10.0f, limiterCeilingDb / 20.0f);
    const auto numChannels = buffer.getNumChannels();
    const auto numSamples = buffer.getNumSamples();
    auto* const* channels = buffer.getArrayOfWritePointers();
    auto lowest = 1.0f;

    if (releaseCoefficient <= 0.0f)
        prepare(44100.0);

    for (int sample = 0; sample < numSamples; ++sample)
    {
        auto peak = 0.0f;

        for (int channel = 0; channel < numChannels; ++channel)
            peak = juce::jmax(peak, std::abs(channels[channel][sample]));

        const auto wanted = peak > ceiling ? ceiling / peak : 1.0f;

        if (wanted < limiterGain)
            limiterGain = wanted;
        else
            limiterGain = wanted + (limiterGain - wanted) * releaseCoefficient;

        if (limiterGain < 1.0f)
            for (int channel = 0; channel < numChannels; ++channel)
                channels[channel][sample] *= limiterGain;

        lowest = juce::jmin(lowest, limiterGain);
    }

    // Close enough to unity is unity: the release never quite gets there.
    if (limiterGain > 0.99999f)
        limiterGain = 1.0f;

    limiterReductionDb.store(juce::Decibels::gainToDecibels(lowest, -60.0f), std::memory_order_release);
}

void MasterBus::process(juce::AudioBuffer<float>& buffer, bool limitOutput) noexcept
{
    const auto currentGain = getGain();

    // Ramped rather than a flat gain per buffer, or riding the master fader
    // during playback clicks at every block boundary.
    if (std::abs(currentGain - lastGain) < gainEpsilon)
        buffer.applyGain(currentGain);
    else
        buffer.applyGainRamp(0, buffer.getNumSamples(), lastGain, currentGain);

    lastGain = currentGain;

    if (limitOutput && isLimiterEnabled())
    {
        limit(buffer);
    }
    else
    {
        // Off, it starts again from unity rather than from wherever it was.
        limiterGain = 1.0f;
        limiterReductionDb.store(0.0f, std::memory_order_release);
    }

    float peak = 0.0f;
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        peak = juce::jmax(peak, buffer.getMagnitude(channel, 0, buffer.getNumSamples()));

    peakLevel.store(peak, std::memory_order_release);

    const auto left = buffer.getNumChannels() > 0 ? buffer.getMagnitude(0, 0, buffer.getNumSamples()) : 0.0f;
    peakLevelLeft.store(left, std::memory_order_release);
    peakLevelRight.store(buffer.getNumChannels() > 1 ? buffer.getMagnitude(1, 0, buffer.getNumSamples()) : left,
                         std::memory_order_release);
}

} // namespace djr
