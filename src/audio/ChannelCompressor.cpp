#include "ChannelCompressor.h"

#include <cmath>

namespace djr
{

namespace
{
    /** Below this the envelope and the make-up count as gone. */
    constexpr float settledDb = 0.001f;
    /** Quietest level the detector reads; silence would be minus infinity. */
    constexpr float floorDb = -120.0f;

    float coefficientFor(float milliseconds, double sampleRate) noexcept
    {
        const auto samples = static_cast<double>(milliseconds) * 0.001 * sampleRate;
        return samples > 0.0 ? static_cast<float>(std::exp(-1.0 / samples)) : 0.0f;
    }
}

//==============================================================================
bool ChannelCompressor::Settings::operator== (const Settings& other) const noexcept
{
    return enabled == other.enabled && thresholdDb == other.thresholdDb && ratio == other.ratio
        && attackMs == other.attackMs && releaseMs == other.releaseMs && makeupDb == other.makeupDb;
}

bool ChannelCompressor::Settings::hasDefaultValues() const noexcept
{
    Settings defaults;
    defaults.enabled = enabled;
    return *this == defaults;
}

ChannelCompressor::Settings ChannelCompressor::clamped(Settings settings) noexcept
{
    settings.thresholdDb = juce::jlimit(minThresholdDb, maxThresholdDb, settings.thresholdDb);
    settings.ratio = juce::jlimit(minRatio, maxRatio, settings.ratio);
    settings.attackMs = juce::jlimit(minAttackMs, maxAttackMs, settings.attackMs);
    settings.releaseMs = juce::jlimit(minReleaseMs, maxReleaseMs, settings.releaseMs);
    settings.makeupDb = juce::jlimit(minMakeupDb, maxMakeupDb, settings.makeupDb);
    return settings;
}

//==============================================================================
void ChannelCompressor::setSettings(const Settings& newSettings) noexcept
{
    const auto settings = clamped(newSettings);

    thresholdDb.store(settings.thresholdDb, std::memory_order_relaxed);
    ratio.store(settings.ratio, std::memory_order_relaxed);
    attackMs.store(settings.attackMs, std::memory_order_relaxed);
    releaseMs.store(settings.releaseMs, std::memory_order_relaxed);
    makeupDb.store(settings.makeupDb, std::memory_order_relaxed);
    enabled.store(settings.enabled, std::memory_order_release);
}

ChannelCompressor::Settings ChannelCompressor::getSettings() const noexcept
{
    Settings settings;
    settings.enabled = enabled.load(std::memory_order_acquire);
    settings.thresholdDb = thresholdDb.load(std::memory_order_relaxed);
    settings.ratio = ratio.load(std::memory_order_relaxed);
    settings.attackMs = attackMs.load(std::memory_order_relaxed);
    settings.releaseMs = releaseMs.load(std::memory_order_relaxed);
    settings.makeupDb = makeupDb.load(std::memory_order_relaxed);
    return settings;
}

void ChannelCompressor::prepare(double newSampleRate) noexcept
{
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
    reset();
}

void ChannelCompressor::reset() noexcept
{
    envelopeDb = 0.0f;
    makeupNowDb = 0.0f;
    wasActive = false;
    gainReductionDb.store(0.0f, std::memory_order_relaxed);
}

float ChannelCompressor::getGainReductionDb() const noexcept
{
    return gainReductionDb.load(std::memory_order_relaxed);
}

float ChannelCompressor::takeInputPeakDb() noexcept
{
    return inputPeakDb.exchange(floorDb, std::memory_order_acq_rel);
}

void ChannelCompressor::setMetering(bool shouldMeasure) noexcept
{
    meteringViews.fetch_add(shouldMeasure ? 1 : -1, std::memory_order_acq_rel);
}

void ChannelCompressor::holdInputPeak(float peakDb) noexcept
{
    // A peak, not the latest block: the editor reads it a few times a second,
    // and a kick that came and went between two reads still has to show.
    auto held = inputPeakDb.load(std::memory_order_relaxed);

    while (peakDb > held && ! inputPeakDb.compare_exchange_weak(held, peakDb, std::memory_order_acq_rel))
    {
    }
}

float ChannelCompressor::staticReductionDb(const Settings& settings, float inputDb) noexcept
{
    const auto safe = clamped(settings);
    const auto slope = 1.0f - 1.0f / safe.ratio;
    const auto over = inputDb - safe.thresholdDb;

    if (2.0f * over <= -kneeDb)
        return 0.0f;

    if (2.0f * over < kneeDb)
    {
        const auto into = over + kneeDb * 0.5f;
        return slope * into * into / (2.0f * kneeDb);
    }

    return slope * over;
}

void ChannelCompressor::process(juce::AudioBuffer<float>& buffer) noexcept
{
    const auto settings = getSettings();

    const auto numChannels = buffer.getNumChannels();
    const auto numSamples = buffer.getNumSamples();

    // Off, and nothing left to fade out of: the channel passes untouched -
    // only read, for the editor's dot, while the editor is open.
    if (! settings.enabled && ! wasActive)
    {
        gainReductionDb.store(0.0f, std::memory_order_relaxed);

        if (meteringViews.load(std::memory_order_acquire) > 0)
        {
            auto loudest = 0.0f;

            for (int channel = 0; channel < numChannels; ++channel)
                loudest = juce::jmax(loudest, buffer.getMagnitude(channel, 0, numSamples));

            holdInputPeak(loudest > 0.0f ? juce::jmax(floorDb, 20.0f * std::log10(loudest)) : floorDb);
        }

        return;
    }

    // Switched off, the envelope lets go and the make-up returns to zero over
    // a few milliseconds - rather than the gain jumping back in one sample.
    const auto attack = coefficientFor(settings.enabled ? settings.attackMs : glideMs, sampleRate);
    const auto release = coefficientFor(settings.enabled ? settings.releaseMs : glideMs, sampleRate);
    const auto glide = coefficientFor(glideMs, sampleRate);
    const auto makeupTarget = settings.enabled ? settings.makeupDb : 0.0f;

    auto* const* channels = buffer.getArrayOfWritePointers();
    auto mostReduction = 0.0f;
    auto loudestIn = 0.0f;

    for (int i = 0; i < numSamples; ++i)
    {
        auto peak = 0.0f;

        for (int channel = 0; channel < numChannels; ++channel)
            peak = juce::jmax(peak, std::abs(channels[channel][i]));

        loudestIn = juce::jmax(loudestIn, peak);
        const auto wanted = settings.enabled
                              ? staticReductionDb(settings, peak > 0.0f ? juce::jmax(floorDb, 20.0f * std::log10(peak)) : floorDb)
                              : 0.0f;

        const auto coefficient = wanted > envelopeDb ? attack : release;
        envelopeDb = coefficient * envelopeDb + (1.0f - coefficient) * wanted;
        makeupNowDb = glide * makeupNowDb + (1.0f - glide) * makeupTarget;
        mostReduction = juce::jmax(mostReduction, envelopeDb);

        const auto gainDb = makeupNowDb - envelopeDb;

        if (gainDb != 0.0f)
        {
            const auto gain = std::exp(gainDb * 0.11512925464970229f);   // ln(10) / 20

            for (int channel = 0; channel < numChannels; ++channel)
                channels[channel][i] *= gain;
        }
    }

    gainReductionDb.store(mostReduction, std::memory_order_relaxed);
    holdInputPeak(loudestIn > 0.0f ? juce::jmax(floorDb, 20.0f * std::log10(loudestIn)) : floorDb);

    if (! settings.enabled && envelopeDb < settledDb && std::abs(makeupNowDb) < settledDb)
    {
        envelopeDb = 0.0f;
        makeupNowDb = 0.0f;
        wasActive = false;
        return;
    }

    wasActive = true;
}

//==============================================================================
juce::var ChannelCompressor::toVar() const
{
    const auto settings = getSettings();
    auto* object = new juce::DynamicObject();
    object->setProperty("enabled", settings.enabled);
    object->setProperty("thresholdDb", settings.thresholdDb);
    object->setProperty("ratio", settings.ratio);
    object->setProperty("attackMs", settings.attackMs);
    object->setProperty("releaseMs", settings.releaseMs);
    object->setProperty("makeupDb", settings.makeupDb);
    return juce::var(object);
}

juce::var ChannelCompressor::toVarIfTouched() const
{
    const auto settings = getSettings();
    return ! settings.enabled && settings.hasDefaultValues() ? juce::var() : toVar();
}

void ChannelCompressor::fromVar(const juce::var& state)
{
    Settings settings;

    if (auto* object = state.getDynamicObject())
    {
        const auto read = [object] (const char* key, double fallback)
        {
            return object->hasProperty(key) ? static_cast<double>(object->getProperty(key)) : fallback;
        };

        settings.enabled = object->hasProperty("enabled") && static_cast<bool>(object->getProperty("enabled"));
        settings.thresholdDb = static_cast<float>(read("thresholdDb", defaultThresholdDb));
        settings.ratio = static_cast<float>(read("ratio", defaultRatio));
        settings.attackMs = static_cast<float>(read("attackMs", defaultAttackMs));
        settings.releaseMs = static_cast<float>(read("releaseMs", defaultReleaseMs));
        settings.makeupDb = static_cast<float>(read("makeupDb", 0.0));
    }

    setSettings(settings);
}

} // namespace djr
