#include "AudioAnalysis.h"

#include <cmath>
#include <vector>

namespace djr
{

namespace
{
    /** How much audio the pitch search looks at. Long enough to hold several
        periods of a low note, short enough that the note has not changed.
    */
    constexpr int pitchWindowSamples = 8192;
    /** Hop of the energy envelope the tempo search is built on. Ten
        milliseconds is finer than any tempo needs and coarse enough to keep the
        autocorrelation small.
    */
    constexpr double envelopeHopSeconds = 0.01;

    /** Sums one channel into another buffer, or mixes both down to mono. */
    std::vector<float> toMono(const juce::AudioBuffer<float>& audio, int numSamples)
    {
        const auto length = juce::jlimit(0, audio.getNumSamples(), numSamples);
        const auto channels = juce::jmax(1, audio.getNumChannels());

        std::vector<float> mono(static_cast<size_t>(juce::jmax(0, length)), 0.0f);

        for (int channel = 0; channel < channels; ++channel)
        {
            const auto* source = audio.getReadPointer(juce::jmin(channel, audio.getNumChannels() - 1));

            for (int i = 0; i < length; ++i)
                mono[static_cast<size_t>(i)] += source[i] / static_cast<float>(channels);
        }

        return mono;
    }

    /** Start of the loudest window of `windowLength` samples. */
    int loudestWindowStart(const std::vector<float>& mono, int windowLength)
    {
        const auto total = static_cast<int>(mono.size());

        if (total <= windowLength)
            return 0;

        auto best = 0;
        auto bestEnergy = -1.0;

        // Stepped rather than slid: a window landing a few hundred samples off
        // the loudest point is still the loudest note.
        const auto step = juce::jmax(1, windowLength / 4);

        for (int start = 0; start + windowLength <= total; start += step)
        {
            auto energy = 0.0;

            for (int i = start; i < start + windowLength; ++i)
                energy += static_cast<double>(mono[static_cast<size_t>(i)]) * mono[static_cast<size_t>(i)];

            if (energy > bestEnergy)
            {
                bestEnergy = energy;
                best = start;
            }
        }

        return best;
    }
}

AudioAnalysis::Pitch AudioAnalysis::detectPitch(const juce::AudioBuffer<float>& audio,
                                                int numSamples,
                                                double sampleRate)
{
    Pitch result;

    if (sampleRate <= 0.0)
        return result;

    const auto mono = toMono(audio, numSamples);
    const auto window = juce::jmin(pitchWindowSamples, static_cast<int>(mono.size()));

    // Two periods of the lowest note we look for, or there is nothing to
    // correlate against.
    if (window < 1024)
        return result;

    const auto start = loudestWindowStart(mono, window);
    const auto* samples = mono.data() + start;

    auto energy = 0.0;

    for (int i = 0; i < window; ++i)
        energy += static_cast<double>(samples[i]) * samples[i];

    if (energy <= 1.0e-9)
        return result;

    const auto minLag = juce::jmax(2, static_cast<int>(sampleRate / 2000.0));
    const auto maxLag = juce::jmin(window / 2, static_cast<int>(sampleRate / 40.0));

    if (maxLag <= minLag)
        return result;

    auto bestLag = 0;
    auto bestScore = 0.0;

    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        auto correlation = 0.0;
        auto lagEnergy = 0.0;

        for (int i = 0; i + lag < window; ++i)
        {
            correlation += static_cast<double>(samples[i]) * samples[i + lag];
            lagEnergy += static_cast<double>(samples[i + lag]) * samples[i + lag];
        }

        // Normalised, so a lag that happens to sit in a louder stretch does not
        // win on volume alone.
        const auto score = lagEnergy > 1.0e-12 ? correlation / std::sqrt(energy * lagEnergy) : 0.0;

        if (score > bestScore)
        {
            bestScore = score;
            bestLag = lag;
        }
    }

    if (bestLag <= 0 || bestScore < 0.3)
        return result;

    result.frequencyHz = sampleRate / bestLag;
    result.confidence = juce::jlimit(0.0, 1.0, bestScore);

    const auto exact = 69.0 + 12.0 * std::log2(result.frequencyHz / 440.0);
    result.midiNote = juce::jlimit(0, 127, static_cast<int>(std::lround(exact)));
    result.centsOff = (exact - result.midiNote) * 100.0;

    return result;
}

AudioAnalysis::Tempo AudioAnalysis::detectTempo(const juce::AudioBuffer<float>& audio,
                                                int numSamples,
                                                double sampleRate)
{
    Tempo result;

    if (sampleRate <= 0.0)
        return result;

    const auto mono = toMono(audio, numSamples);
    const auto hop = juce::jmax(1, static_cast<int>(sampleRate * envelopeHopSeconds));
    const auto hops = static_cast<int>(mono.size()) / hop;

    // Fewer than four seconds of audio cannot show a tempo more than a few
    // times over, and a tempo seen twice is a coincidence.
    if (hops < static_cast<int>(4.0 / envelopeHopSeconds))
        return result;

    std::vector<double> onsets(static_cast<size_t>(hops), 0.0);
    auto previous = 0.0;

    for (int h = 0; h < hops; ++h)
    {
        auto energy = 0.0;

        for (int i = h * hop; i < (h + 1) * hop; ++i)
            energy += std::abs(static_cast<double>(mono[static_cast<size_t>(i)]));

        energy /= hop;

        // Only the rise. Energy falling away is a note ending, and note endings
        // say nothing about where the next beat is.
        onsets[static_cast<size_t>(h)] = juce::jmax(0.0, energy - previous);
        previous = energy;
    }

    auto mean = 0.0;

    for (const auto value : onsets)
        mean += value;

    mean /= juce::jmax(1, hops);

    if (mean <= 1.0e-9)
        return result;

    for (auto& value : onsets)
        value -= mean;

    const auto minLag = juce::jmax(1, static_cast<int>(60.0 / maximumBpm / envelopeHopSeconds));
    const auto maxLag = juce::jmin(hops / 2, static_cast<int>(60.0 / minimumBpm / envelopeHopSeconds));

    if (maxLag <= minLag)
        return result;

    auto bestLag = 0;
    auto bestScore = 0.0;
    auto totalScore = 0.0;

    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        auto correlation = 0.0;

        for (int h = 0; h + lag < hops; ++h)
            correlation += onsets[static_cast<size_t>(h)] * onsets[static_cast<size_t>(h + lag)];

        correlation /= (hops - lag);
        totalScore += juce::jmax(0.0, correlation);

        if (correlation > bestScore)
        {
            bestScore = correlation;
            bestLag = lag;
        }
    }

    if (bestLag <= 0 || bestScore <= 0.0)
        return result;

    result.bpm = 60.0 / (bestLag * envelopeHopSeconds);

    // How much the winner stands out from everything else that was tried. A
    // beat that is really there wins by a distance; noise scores evenly.
    const auto average = totalScore / juce::jmax(1, maxLag - minLag + 1);
    result.confidence = average > 1.0e-12
        ? juce::jlimit(0.0, 1.0, (bestScore / average - 1.0) / 4.0)
        : 0.0;

    return result;
}

juce::String AudioAnalysis::Key::getName() const
{
    if (tonic < 0)
        return {};

    static const char* const names[] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    return juce::String(names[tonic % 12]) + (minor ? " minor" : " major");
}

AudioAnalysis::Key AudioAnalysis::detectKey(const juce::AudioBuffer<float>& audio, int numSamples, double sampleRate)
{
    Key key;

    if (sampleRate <= 0.0)
        return key;

    auto mono = toMono(audio, juce::jmin(numSamples, static_cast<int>(45.0 * sampleRate)));
    constexpr int frameSize = 4096;

    if (static_cast<int>(mono.size()) < frameSize)
        return key;

    // One Goertzel filter a semitone, C2 to B6: the energy of each note,
    // without a whole spectrum to throw most of away.
    constexpr int lowestNote = 36, highestNote = 95;
    double chroma[12] = {};
    std::vector<double> window(static_cast<size_t>(frameSize));

    for (int i = 0; i < frameSize; ++i)
        window[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * i / (frameSize - 1));

    std::vector<double> frame(static_cast<size_t>(frameSize));

    for (size_t start = 0; start + frameSize <= mono.size(); start += frameSize)
    {
        auto energy = 0.0;

        for (int i = 0; i < frameSize; ++i)
        {
            frame[static_cast<size_t>(i)] = mono[start + static_cast<size_t>(i)] * window[static_cast<size_t>(i)];
            energy += frame[static_cast<size_t>(i)] * frame[static_cast<size_t>(i)];
        }

        // A silent frame says nothing about the key.
        if (energy < 1.0e-6)
            continue;

        double notes[highestNote - lowestNote + 1] = {};
        auto frameTotal = 0.0;

        for (int note = lowestNote; note <= highestNote; ++note)
        {
            const auto frequency = 440.0 * std::pow(2.0, (note - 69) / 12.0);

            if (frequency >= sampleRate * 0.45)
                break;

            const auto coefficient = 2.0 * std::cos(2.0 * juce::MathConstants<double>::pi * frequency / sampleRate);
            auto s1 = 0.0, s2 = 0.0;

            for (int i = 0; i < frameSize; ++i)
            {
                const auto s0 = frame[static_cast<size_t>(i)] + coefficient * s1 - s2;
                s2 = s1;
                s1 = s0;
            }

            const auto power = s1 * s1 + s2 * s2 - coefficient * s1 * s2;
            notes[note - lowestNote] = std::sqrt(juce::jmax(0.0, power));
            frameTotal += notes[note - lowestNote];
        }

        // Each frame counts the same, loud or quiet: the key is in which
        // notes are played, not in how hard.
        if (frameTotal <= 0.0)
            continue;

        for (int note = lowestNote; note <= highestNote; ++note)
            chroma[note % 12] += notes[note - lowestNote] / frameTotal;
    }

    static const double majorProfile[12] = { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    static const double minorProfile[12] = { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };

    const auto correlation = [&chroma] (const double* profile, int tonic)
    {
        auto meanA = 0.0, meanB = 0.0;

        for (int i = 0; i < 12; ++i)
        {
            meanA += chroma[i];
            meanB += profile[i];
        }

        meanA /= 12.0;
        meanB /= 12.0;
        auto top = 0.0, varA = 0.0, varB = 0.0;

        for (int i = 0; i < 12; ++i)
        {
            const auto a = chroma[(i + tonic) % 12] - meanA;
            const auto b = profile[i] - meanB;
            top += a * b;
            varA += a * a;
            varB += b * b;
        }

        return varA > 0.0 && varB > 0.0 ? top / std::sqrt(varA * varB) : 0.0;
    };

    auto best = -2.0;

    for (int tonic = 0; tonic < 12; ++tonic)
    {
        for (const auto minor : { false, true })
        {
            const auto r = correlation(minor ? minorProfile : majorProfile, tonic);

            if (r > best)
            {
                best = r;
                key.tonic = tonic;
                key.minor = minor;
            }
        }
    }

    key.confidence = best;

    if (best < 0.5)
        key.tonic = -1;

    return key;
}

} // namespace djr
