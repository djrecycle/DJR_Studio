#include "Metronome.h"

#include <cmath>

namespace djr
{

namespace
{
    /** How long one click rings for. Short enough not to blur into the next. */
    constexpr double clickSeconds = 0.045;
    constexpr double accentHz = 1600.0;
    constexpr double beatHz = 1000.0;
    constexpr float clickGain = 0.7f;
    /** Where the click's own soft limiting starts to bite. The click goes on
        top of the finished mix, past the master limiter, so it has to take care
        of itself: a high volume setting is louder, never harsher.
    */
    constexpr float clickCeiling = 0.95f;
    /** How far the envelope has fallen by the end of a click. It used to be
        -66 dB, which left a few milliseconds of tick that a loud mix covered
        entirely; at -34 dB the click is still there for most of its length.
    */
    constexpr double envelopeEnd = 0.02;
}

void Metronome::prepare(double sampleRate) noexcept
{
    preparedSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    reset();
}

void Metronome::setEnabled(bool shouldBeEnabled) noexcept
{
    enabled.store(shouldBeEnabled, std::memory_order_release);
}

bool Metronome::isEnabled() const noexcept
{
    return enabled.load(std::memory_order_acquire);
}

juce::String Metronome::getSoundName(Sound which)
{
    switch (which)
    {
        case Sound::beep:    return "Beep";
        case Sound::wood:    return "Wood block";
        case Sound::stick:   return "Stick";
        case Sound::cowbell: return "Cowbell";
    }

    return {};
}

void Metronome::setSound(Sound newSound) noexcept
{
    sound.store(juce::jlimit(0, numSounds - 1, static_cast<int>(newSound)), std::memory_order_release);
}

Metronome::Sound Metronome::getSound() const noexcept
{
    return static_cast<Sound>(sound.load(std::memory_order_acquire));
}

void Metronome::setVolume(float newVolume) noexcept
{
    volume.store(juce::jlimit(0.0f, maxVolume, std::isfinite(newVolume) ? newVolume : 1.0f), std::memory_order_release);
}

float Metronome::getVolume() const noexcept
{
    return volume.load(std::memory_order_acquire);
}

void Metronome::preview(bool accented) noexcept
{
    pendingPreview.store(accented ? 2 : 1, std::memory_order_release);
}

void Metronome::reset() noexcept
{
    remainingSamples = 0;
    envelope = 0.0;
    phase = 0.0;
}

void Metronome::trigger(bool accented) noexcept
{
    // Each sound: a tone, an optional second partial, some noise, a length.
    auto hz = accented ? accentHz : beatHz;
    auto secondRatio = 0.0;
    auto seconds = clickSeconds;
    partialLevel = 0.0f;
    noiseLevel = 0.0f;
    squareish = false;
    voiceGain = 1.0f;

    switch (getSound())
    {
        case Sound::beep:
            break;

        case Sound::wood:
            // A struck block: a high tone with an inharmonic overtone, gone fast.
            hz = accented ? 1450.0 : 1150.0;
            secondRatio = 2.76;
            partialLevel = 0.35f;
            noiseLevel = 0.12f;
            seconds = 0.035;
            voiceGain = 1.25f;
            break;

        case Sound::stick:
            // Sticks clicked together: mostly bright noise, the downbeat with a ring.
            hz = 2600.0;
            partialLevel = 0.0f;
            noiseLevel = 1.0f;
            seconds = accented ? 0.022 : 0.014;
            voiceGain = accented ? 2.25f : 1.7f;
            break;

        case Sound::cowbell:
            // The drum machine cowbell: two square-ish tones a fifth-ish apart.
            hz = accented ? 800.0 * 1.12 : 800.0;
            secondRatio = 540.0 / 800.0;
            partialLevel = 0.8f;
            squareish = true;
            seconds = 0.11;
            voiceGain = 0.55f;
            break;
    }

    phase = 0.0;
    phase2 = 0.0;
    phaseDelta = juce::MathConstants<double>::twoPi * hz / preparedSampleRate;
    phase2Delta = phaseDelta * secondRatio;
    envelope = 1.0;

    // Exponential decay that reaches near silence by the end of the click.
    const auto lengthSamples = juce::jmax(1, juce::roundToInt(seconds * preparedSampleRate));
    envelopeDecay = std::pow(envelopeEnd, 1.0 / static_cast<double>(lengthSamples));
    remainingSamples = lengthSamples;
}

void Metronome::renderInto(juce::AudioBuffer<float>& output, int startSample, int numSamples) noexcept
{
    if (remainingSamples <= 0)
        return;

    const auto count = juce::jmin(numSamples, remainingSamples);
    const auto gain = clickGain * voiceGain * volume.load(std::memory_order_relaxed);

    for (int i = 0; i < count; ++i)
    {
        auto tone = static_cast<float>(std::sin(phase));
        auto second = partialLevel > 0.0f ? static_cast<float>(std::sin(phase2)) : 0.0f;

        if (squareish)
        {
            tone = std::tanh(3.0f * tone);
            second = std::tanh(3.0f * second);
        }

        auto noise = 0.0f;

        if (noiseLevel > 0.0f)
        {
            // White noise, differentiated so it is all top end.
            noiseState = noiseState * 1664525u + 1013904223u;
            const auto white = static_cast<float>(noiseState >> 8) / 8388608.0f - 1.0f;
            noise = (white - lastNoise) * 0.5f;
            lastNoise = white;
        }

        const auto toneLevel = noiseLevel >= 1.0f ? 0.25f : 1.0f;
        const auto raw = (tone * toneLevel + second * partialLevel + noise * noiseLevel)
                       * static_cast<float>(envelope) * gain;
        const auto value = clickCeiling * std::tanh(raw / clickCeiling);
        phase2 += phase2Delta;

        for (int channel = 0; channel < output.getNumChannels(); ++channel)
            output.addSample(channel, startSample + i, value);

        phase += phaseDelta;
        envelope *= envelopeDecay;
    }

    remainingSamples -= count;
}

void Metronome::startCountIn(int beats, double tempoBpm, double beatsPerBar) noexcept
{
    // Post the settings first, then the request: the audio thread only reads
    // them once it sees a non-zero beat count.
    pendingTempoBpm.store(tempoBpm > 0.0 ? tempoBpm : 120.0, std::memory_order_release);
    pendingBeatsPerBar.store(beatsPerBar > 0.0 ? beatsPerBar : 4.0, std::memory_order_release);
    pendingCountInBeats.store(juce::jmax(0, beats), std::memory_order_release);
}

bool Metronome::isCountingIn() const noexcept
{
    return countingIn.load(std::memory_order_acquire)
        || pendingCountInBeats.load(std::memory_order_acquire) > 0;
}

void Metronome::cancelCountIn() noexcept
{
    pendingCountInBeats.store(0, std::memory_order_release);
    countingIn.store(false, std::memory_order_release);
}

bool Metronome::processCountIn(juce::AudioBuffer<float>& output) noexcept
{
    if (const auto pending = pendingCountInBeats.exchange(0, std::memory_order_acq_rel); pending > 0)
    {
        countInBeatsLeft = pending;
        countInBeatIndex = 0;
        countInBarBeats = pendingBeatsPerBar.load(std::memory_order_acquire);
        countInSamplesPerBeat = preparedSampleRate * 60.0
                              / pendingTempoBpm.load(std::memory_order_acquire);
        countInSamplesToNext = 0.0;   // click immediately on the first beat
        countingIn.store(true, std::memory_order_release);
    }

    if (! countingIn.load(std::memory_order_acquire))
        return false;

    const auto numSamples = output.getNumSamples();
    auto writtenTo = 0;

    while (writtenTo < numSamples)
    {
        if (countInSamplesToNext <= 0.0 && countInBeatsLeft > 0)
        {
            // The first beat of the count and every bar line get the accent.
            const auto isDownbeat = std::fmod(static_cast<double>(countInBeatIndex),
                                              countInBarBeats) < 1.0e-6;
            trigger(isDownbeat);

            ++countInBeatIndex;
            --countInBeatsLeft;
            countInSamplesToNext = countInSamplesPerBeat;
        }

        const auto chunk = countInBeatsLeft > 0
            ? juce::jmin(numSamples - writtenTo, juce::jmax(1, juce::roundToInt(countInSamplesToNext)))
            : numSamples - writtenTo;

        renderInto(output, writtenTo, chunk);
        writtenTo += chunk;
        countInSamplesToNext -= chunk;

        // Done once the last beat has been counted and its click has rung out.
        if (countInBeatsLeft <= 0 && remainingSamples <= 0)
        {
            countingIn.store(false, std::memory_order_release);
            break;
        }
    }

    return true;
}

void Metronome::process(juce::AudioBuffer<float>& output,
                        double startBeat,
                        double endBeat,
                        double beatsPerBar) noexcept
{
    const auto numSamples = output.getNumSamples();

    if (numSamples <= 0)
        return;

    // A count-in owns the click until it finishes, whatever the transport does.
    if (processCountIn(output))
        return;

    if (const auto asked = pendingPreview.exchange(0, std::memory_order_acq_rel); asked > 0)
        trigger(asked == 2);

    if (! isEnabled())
    {
        // Only a preview rings while it is off.
        renderInto(output, 0, numSamples);
        return;
    }

    const auto beatsInBlock = endBeat - startBeat;

    // Stopped, or moving backwards after a loop wrap: just let any tail ring out.
    if (beatsInBlock <= 0.0)
    {
        renderInto(output, 0, numSamples);
        return;
    }

    const auto samplesPerBeat = static_cast<double>(numSamples) / beatsInBlock;
    const auto bar = beatsPerBar > 0.0 ? beatsPerBar : 4.0;

    // Walk every whole beat that lands inside this block.
    auto beat = std::ceil(startBeat - 1.0e-9);
    auto writtenTo = 0;

    while (beat < endBeat - 1.0e-9)
    {
        const auto offset = juce::jlimit(0, numSamples - 1,
                                         juce::roundToInt((beat - startBeat) * samplesPerBeat));

        // Fill up to the click, then start it: a click already ringing must not
        // be cut off by the next one arriving.
        if (offset > writtenTo)
        {
            renderInto(output, writtenTo, offset - writtenTo);
            writtenTo = offset;
        }

        // The downbeat of each bar is accented.
        const auto positionInBar = std::fmod(beat, bar);
        const auto isDownbeat = positionInBar < 1.0e-6 || std::abs(positionInBar - bar) < 1.0e-6;

        trigger(isDownbeat);
        beat += 1.0;
    }

    if (writtenTo < numSamples)
        renderInto(output, writtenTo, numSamples - writtenTo);
}

} // namespace djr
