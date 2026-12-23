#include "AudioAnalysis.h"

#include <algorithm>
#include <array>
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
    /** How much audio the frequency is measured over once the note is known:
        three quarters of a second at 44.1 kHz, enough cycles of a low note for
        its peak in the spectrum to be narrow. */
    constexpr int pitchRefineSamples = 32768;

    /** Magnitude of `samples` at `hertz`, by a direct sum (one frequency, so
        no FFT): the samples are already windowed. */
    double magnitudeAt(const std::vector<double>& samples, double hertz, double sampleRate)
    {
        const auto step = juce::MathConstants<double>::twoPi * hertz / sampleRate;
        const auto stepCos = std::cos(step);
        const auto stepSin = std::sin(step);
        auto phaseCos = 1.0;
        auto phaseSin = 0.0;
        auto re = 0.0;
        auto im = 0.0;

        for (const auto sample : samples)
        {
            re += sample * phaseCos;
            im -= sample * phaseSin;
            const auto nextCos = phaseCos * stepCos - phaseSin * stepSin;
            phaseSin = phaseSin * stepCos + phaseCos * stepSin;
            phaseCos = nextCos;
        }

        return std::sqrt(re * re + im * im);
    }

    /** The fundamental's own peak in the spectrum, within 60 cents of
        `estimate`, or `estimate` itself when that peak is not there.

        Autocorrelation finds the right note but weighs the upper partials by
        the square of their number when placing its peak, and on a real
        instrument those partials sit a little sharp of exact multiples (a
        piano's +5 to +25 cents by the seventh). That is enough to read a note
        that is in tune 20 to 30 cents sharp. The fundamental alone is not
        pulled, so where it is strong enough to measure, it is measured.
    */
    double refineFrequency(const std::vector<float>& mono, int start, double estimate, double sampleRate)
    {
        const auto length = juce::jmin(pitchRefineSamples, static_cast<int>(mono.size()) - start);

        if (length < pitchWindowSamples || estimate <= 0.0)
            return estimate;

        std::vector<double> windowed(static_cast<size_t>(length));

        for (int i = 0; i < length; ++i)
        {
            const auto hann = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * i / (length - 1));
            windowed[static_cast<size_t>(i)] = hann * mono[static_cast<size_t>(start + i)];
        }

        constexpr int reach = 60;
        std::array<double, 2 * reach + 1> magnitudes {};
        auto best = 0;

        for (int cents = -reach; cents <= reach; ++cents)
        {
            const auto index = static_cast<size_t>(cents + reach);
            magnitudes[index] = magnitudeAt(windowed, estimate * std::pow(2.0, cents / 1200.0), sampleRate);

            if (magnitudes[index] > magnitudes[static_cast<size_t>(best)])
                best = static_cast<int>(index);
        }

        // A missing or faint fundamental - a bass heard through its harmonics,
        // a note an octave out - has no peak of its own here to measure, and
        // the edge of the range is not a peak.
        auto strongest = 0.0;

        for (int partial = 1; partial <= 4; ++partial)
            strongest = juce::jmax(strongest, magnitudeAt(windowed, estimate * partial, sampleRate));

        if (best == 0 || best == 2 * reach || magnitudes[static_cast<size_t>(best)] < 0.25 * strongest)
            return estimate;

        const auto before = std::log(magnitudes[static_cast<size_t>(best - 1)]);
        const auto at = std::log(magnitudes[static_cast<size_t>(best)]);
        const auto after = std::log(magnitudes[static_cast<size_t>(best + 1)]);
        const auto curve = before - 2.0 * at + after;
        const auto shift = curve < -1.0e-12 ? juce::jlimit(-0.5, 0.5, 0.5 * (before - after) / curve) : 0.0;

        return estimate * std::pow(2.0, (best - reach + shift) / 1200.0);
    }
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

    const auto minLag = juce::jmax(2, static_cast<int>(sampleRate / 4400.0));
    const auto maxLag = juce::jmin(window / 2, static_cast<int>(sampleRate / 40.0));

    if (maxLag <= minLag)
        return result;

    const auto scoreAt = [&] (int lag)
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
        return lagEnergy > 1.0e-12 ? correlation / std::sqrt(energy * lagEnergy) : 0.0;
    };

    std::vector<double> scores(static_cast<size_t>(maxLag + 2), 0.0);
    auto highest = 0.0;

    // Every wave correlates well with itself a sample later; that slope says
    // nothing about pitch and would set the bar for real peaks too high. The
    // search starts where the score first drops below zero, i.e. after the
    // first quarter period or so.
    //
    // That is looked for from the shortest lag, not from the highest note's.
    // A high note - G6 is 28 samples at 44.1 kHz - can still be on its way up
    // to its first peak at the highest note's lag, and only drop below zero
    // after it: starting there skipped the peak and read G6 to B6 an octave
    // low. Every lag is scored, so the highest note's lag has a neighbour to
    // rise out of and can be a peak itself.
    auto searchFrom = 0;

    for (int lag = 1; lag <= maxLag; ++lag)
    {
        const auto score = scoreAt(lag);
        scores[static_cast<size_t>(lag)] = score;

        if (searchFrom == 0 && score < 0.0)
            searchFrom = lag;

        if (searchFrom > 0 && lag >= minLag)
            highest = juce::jmax(highest, score);
    }

    if (searchFrom == 0)
        return result;

    if (highest < 0.3)
        return result;

    // The first peak that is nearly as strong as the strongest, not the
    // strongest itself. A wave repeats after one period and again after two,
    // and when the period is not a whole number of samples two periods can
    // land closer to one and score higher: a high note then reads an octave
    // low.
    auto bestLag = 0;
    auto bestScore = 0.0;

    // A peak has to rise out of something: the slope down from a very short
    // lag, which every wave starts with, is not one, and the long end of the
    // range is not a peak whatever it scores.
    for (int lag = juce::jmax(minLag, searchFrom); lag < maxLag; ++lag)
    {
        const auto score = scores[static_cast<size_t>(lag)];
        const auto before = scores[static_cast<size_t>(lag - 1)];
        const auto after = scores[static_cast<size_t>(lag + 1)];

        if (score >= 0.9 * highest && score > before && score >= after)
        {
            bestLag = lag;
            bestScore = score;
            break;
        }
    }

    if (bestLag <= 0)
        return result;

    // A whole number of samples is a coarse ruler for a high note - at 440 Hz
    // it reads 441, four cents sharp for a note that is dead on - so the peak
    // is placed between samples from its two neighbours.
    auto exactLag = static_cast<double>(bestLag);

    if (bestLag > 1 && bestLag < maxLag)
    {
        const auto before = scoreAt(bestLag - 1);
        const auto after = scoreAt(bestLag + 1);
        const auto curve = before - 2.0 * bestScore + after;

        if (curve < -1.0e-12)
            exactLag += juce::jlimit(-0.5, 0.5, 0.5 * (before - after) / curve);
    }

    result.frequencyHz = refineFrequency(mono, start, sampleRate / exactLag, sampleRate);
    result.confidence = juce::jlimit(0.0, 1.0, bestScore);

    const auto exact = 69.0 + 12.0 * std::log2(result.frequencyHz / 440.0);
    result.midiNote = juce::jlimit(0, 127, static_cast<int>(std::lround(exact)));
    result.centsOff = (exact - result.midiNote) * 100.0;

    return result;
}

int AudioAnalysis::BeatGrid::countBeats(double numSamples) const noexcept
{
    if (! isValid() || numSamples <= firstBeatSamples)
        return 0;

    return 1 + static_cast<int>(std::floor((numSamples - firstBeatSamples) / beatLengthSamples - 1.0e-9));
}

namespace
{
    /** How finely the onset envelope is cut. Five milliseconds puts a beat
        within a couple of milliseconds of where it was heard, and a minute of
        audio into twelve thousand numbers.
    */
    constexpr double beatHopSeconds = 0.005;
    constexpr double beatMinimumSeconds = 4.0;
    constexpr double beatMaximumSeconds = 600.0;
    /** The stretch the first, coarse search listens to. */
    constexpr double beatFirstWindowSeconds = 30.0;

    /** How much louder and how much brighter each hop is than the one before,
        added, smoothed a little. Brighter because a kick is mostly low and a
        snare mostly not, and a beat is whichever of them lands.
    */
    std::vector<double> onsetEnvelope(const std::vector<float>& mono, int hop)
    {
        const auto hops = static_cast<int>(mono.size()) / hop;
        std::vector<double> loud(static_cast<size_t>(hops), 0.0), bright(static_cast<size_t>(hops), 0.0);

        for (int h = 0; h < hops; ++h)
        {
            auto energy = 0.0, change = 0.0;

            for (int i = h * hop; i < (h + 1) * hop; ++i)
            {
                const auto sample = static_cast<double>(mono[static_cast<size_t>(i)]);
                const auto step = i > 0 ? sample - static_cast<double>(mono[static_cast<size_t>(i - 1)]) : 0.0;
                energy += sample * sample;
                change += step * step;
            }

            loud[static_cast<size_t>(h)] = energy / hop;
            bright[static_cast<size_t>(h)] = change / hop;
        }

        // Compressed like hearing is, against what is loud for this audio:
        // a kick and a hi-hat then count in the same range, and a noise floor
        // counts for nothing.
        const auto compress = [] (std::vector<double>& values)
        {
            auto sorted = values;
            const auto at = sorted.size() * 95 / 100;
            std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(at), sorted.end());
            const auto peak = *std::max_element(values.begin(), values.end());
            const auto reference = juce::jmax(sorted[at], 0.01 * peak, 1.0e-12);

            for (auto& value : values)
                value = std::log1p(100.0 * value / reference);
        };

        compress(loud);
        compress(bright);

        std::vector<double> raw(static_cast<size_t>(hops), 0.0);

        for (int h = 1; h < hops; ++h)
            raw[static_cast<size_t>(h)] = juce::jmax(0.0, loud[static_cast<size_t>(h)] - loud[static_cast<size_t>(h - 1)])
                                        + juce::jmax(0.0, bright[static_cast<size_t>(h)] - bright[static_cast<size_t>(h - 1)]);

        auto smooth = raw;

        for (int h = 1; h + 1 < hops; ++h)
            smooth[static_cast<size_t>(h)] = 0.25 * raw[static_cast<size_t>(h - 1)] + 0.5 * raw[static_cast<size_t>(h)]
                                           + 0.25 * raw[static_cast<size_t>(h + 1)];

        return smooth;
    }

    /** The average onset strength at evenly spaced beats `period` hops apart
        from `phase`, within the first `window` hops. */
    double combMean(const std::vector<double>& envelope, int window, double period, double phase)
    {
        auto sum = 0.0;
        auto count = 0;
        const auto limit = static_cast<double>(window - 1);

        for (auto k = 0;; ++k)
        {
            const auto x = phase + k * period;

            if (x >= limit)
                break;

            const auto i = static_cast<size_t>(x);
            const auto fraction = x - static_cast<double>(i);
            sum += envelope[i] * (1.0 - fraction) + envelope[i + 1] * fraction;
            ++count;
        }

        return count > 0 ? sum / count : 0.0;
    }

    struct BeatFit
    {
        double bpm = 0.0;
        double phase = 0.0;
        double score = 0.0;
    };

    /** Mild pull towards the tempi music mostly has, for when two answers an
        octave apart explain the onsets equally well. */
    double tempoPrior(double bpm)
    {
        const auto octaves = std::log2(bpm / 120.0);
        return std::exp(-0.5 * octaves * octaves);
    }

    double wrapPhase(double phase, double period)
    {
        phase = std::fmod(phase, period);
        return phase < 0.0 ? phase + period : phase;
    }

    /** The best phase for a tempo, trying `phaseStep` hops at a time across
        `from` to `to`. */
    BeatFit bestPhase(const std::vector<double>& envelope, int window, double bpm, double hopSeconds,
                      double from, double to, double phaseStep)
    {
        const auto period = 60.0 / (bpm * hopSeconds);
        BeatFit best;
        best.bpm = bpm;
        best.score = -1.0;

        for (auto phase = from; phase <= to + 1.0e-9; phase += phaseStep)
        {
            const auto wrapped = wrapPhase(phase, period);
            const auto score = combMean(envelope, window, period, wrapped);

            if (score > best.score)
            {
                best.score = score;
                best.phase = wrapped;
            }
        }

        return best;
    }
}

AudioAnalysis::PitchTrack AudioAnalysis::trackPitch(const juce::AudioBuffer<float>& audio, int numSamples, double sampleRate,
                                                    const Progress& progress, bool followPitch)
{
    PitchTrack track;
    const auto length = juce::jlimit(0, audio.getNumSamples(), numSamples);

    if (sampleRate <= 0.0 || length < static_cast<int>(sampleRate * 0.1) || audio.getNumChannels() <= 0)
        return track;

    // A copy at about 11 kHz: a note's period is still a few dozen samples and
    // the work per frame is a sixteenth of what the full rate would cost. Mixed
    // and lowered in one pass, so a long song is never held at full rate twice.
    const auto step = juce::jmax(1, juce::roundToInt(sampleRate / 11025.0));
    const auto rate = sampleRate / step;
    const auto channels = audio.getNumChannels();
    std::vector<const float*> sources;

    for (int channel = 0; channel < channels; ++channel)
        sources.push_back(audio.getReadPointer(channel));

    std::vector<float> low(static_cast<size_t>(length / step));

    for (size_t i = 0; i < low.size(); ++i)
    {
        auto sum = 0.0f;

        for (int k = 0; k < step; ++k)
        {
            const auto index = static_cast<int>(i) * step + k;
            auto mono = 0.0f;

            for (const auto* source : sources)
                mono += source[index] / static_cast<float>(channels);

            sum += mono;
        }

        low[i] = sum / static_cast<float>(step);
    }

    const auto window = 768;
    const auto hop = juce::jmax(1, juce::roundToInt(rate * 0.010));
    const auto minLag = juce::jmax(3, static_cast<int>(rate / 1200.0));
    const auto maxLag = juce::jmin(window / 2, static_cast<int>(rate / 60.0));
    const auto frames = (static_cast<int>(low.size()) - window) / hop;

    if (frames < 8 || maxLag <= minLag)
        return track;

    track.frameSamples = static_cast<double>(hop) * step;
    track.firstFrameSamples = window / 4.0 * step;
    track.level.resize(static_cast<size_t>(frames));
    track.pitch.assign(static_cast<size_t>(frames), -1.0f);

    for (int f = 0; f < frames; ++f)
    {
        const auto* x = low.data() + static_cast<size_t>(f) * static_cast<size_t>(hop);
        auto energy = 0.0;

        for (int i = 0; i < window; ++i)
            energy += static_cast<double>(x[i]) * x[i];

        track.level[static_cast<size_t>(f)] = static_cast<float>(std::sqrt(energy / window));
        track.loudest = juce::jmax(track.loudest, track.level[static_cast<size_t>(f)]);
    }

    if (! followPitch || track.loudest <= 1.0e-5f)
        return track;

    // Quieter than this is not a note: 36 dB under the loudest, and never hiss.
    const auto floorLevel = juce::jmax(track.loudest * 0.016f, 1.0e-4f);
    std::vector<double> score(static_cast<size_t>(maxLag + 2));
    std::vector<float> raw(static_cast<size_t>(frames), -1.0f);

    for (int f = 0; f < frames; ++f)
    {
        // Now and then, not every frame: asking costs little, but a song has
        // twenty thousand of them.
        if (progress && (f & 255) == 0 && ! progress(static_cast<double>(f) / frames))
            return {};

        if (track.level[static_cast<size_t>(f)] < floorLevel)
            continue;

        const auto* x = low.data() + static_cast<size_t>(f) * static_cast<size_t>(hop);
        const auto half = window / 2;
        auto energyHead = 0.0;

        for (int i = 0; i < half; ++i)
            energyHead += static_cast<double>(x[i]) * x[i];

        auto best = 0.0;

        for (int lag = minLag; lag <= maxLag; ++lag)
        {
            auto correlation = 0.0, energyLag = 0.0;

            for (int i = 0; i < half; ++i)
            {
                correlation += static_cast<double>(x[i]) * x[i + lag];
                energyLag += static_cast<double>(x[i + lag]) * x[i + lag];
            }

            const auto value = energyHead > 1.0e-12 && energyLag > 1.0e-12 ? correlation / std::sqrt(energyHead * energyLag) : 0.0;
            score[static_cast<size_t>(lag)] = value;
            best = juce::jmax(best, value);
        }

        if (best < 0.7)
            continue;

        // The shortest lag that is nearly as good as the best, and a peak: a
        // note also correlates with itself at twice its period, and that is
        // the octave error to stay clear of.
        auto chosen = 0;

        for (int lag = minLag + 1; lag < maxLag; ++lag)
        {
            const auto here = score[static_cast<size_t>(lag)];

            if (here >= 0.9 * best && here >= score[static_cast<size_t>(lag - 1)] && here > score[static_cast<size_t>(lag + 1)])
            {
                chosen = lag;
                break;
            }
        }

        if (chosen == 0)
            continue;

        // A parabola through the peak and its neighbours: a lag between two
        // samples, which at a thousand hertz is the difference of a semitone.
        const auto a = score[static_cast<size_t>(chosen - 1)], b = score[static_cast<size_t>(chosen)], c = score[static_cast<size_t>(chosen + 1)];
        const auto denominator = a - 2.0 * b + c;
        const auto shift = std::abs(denominator) > 1.0e-9 ? 0.5 * (a - c) / denominator : 0.0;
        const auto frequency = rate / (chosen + juce::jlimit(-0.5, 0.5, shift));
        raw[static_cast<size_t>(f)] = static_cast<float>(69.0 + 12.0 * std::log2(frequency / 440.0));
    }

    // Median of five, so one stray frame does not split a note.
    track.pitch = raw;

    for (int f = 2; f + 2 < frames; ++f)
    {
        std::vector<float> near;

        for (int k = -2; k <= 2; ++k)
            if (raw[static_cast<size_t>(f + k)] >= 0.0f)
                near.push_back(raw[static_cast<size_t>(f + k)]);

        if (raw[static_cast<size_t>(f)] >= 0.0f && near.size() >= 3)
        {
            std::nth_element(near.begin(), near.begin() + static_cast<std::ptrdiff_t>(near.size() / 2), near.end());
            track.pitch[static_cast<size_t>(f)] = near[near.size() / 2];
        }
    }

    if (progress)
        progress(1.0);

    return track;
}

std::vector<AudioAnalysis::NoteSpan> AudioAnalysis::segmentNotes(const PitchTrack& track)
{
    std::vector<NoteSpan> spans;
    const auto frames = track.size();

    if (frames < 8 || static_cast<int>(track.pitch.size()) != frames || track.loudest <= 1.0e-5f)
        return spans;

    // Where a note goes is judged on the pitch held steady over a tenth of a
    // second either side: a vibrato swings past a semitone's edge and back
    // within that, a new note stays there. The median keeps a real step sharp.
    std::vector<float> steady(track.pitch);

    for (int f = 0; f < frames; ++f)
    {
        if (track.pitch[static_cast<size_t>(f)] < 0.0f)
            continue;

        std::vector<float> near;

        for (int k = juce::jmax(0, f - 5); k <= juce::jmin(frames - 1, f + 5); ++k)
            if (track.pitch[static_cast<size_t>(k)] >= 0.0f)
                near.push_back(track.pitch[static_cast<size_t>(k)]);

        std::nth_element(near.begin(), near.begin() + static_cast<std::ptrdiff_t>(near.size() / 2), near.end());
        steady[static_cast<size_t>(f)] = near[near.size() / 2];
    }

    std::vector<float> pitches, deviants;
    auto startFrame = -1;
    auto peakLevel = 0.0f;
    auto peakFrame = -1;
    auto gapRun = 0;

    const auto close = [&] (int endFrame)
    {
        if (startFrame >= 0)
        {
            const auto frameCount = endFrame - startFrame;

            if (frameCount >= 6 && ! pitches.empty())
            {
                std::nth_element(pitches.begin(), pitches.begin() + static_cast<std::ptrdiff_t>(pitches.size() / 2), pitches.end());
                spans.push_back({ startFrame, frameCount, pitches[pitches.size() / 2], peakLevel });
            }
        }

        startFrame = -1;
        pitches.clear();
        deviants.clear();
        peakLevel = 0.0f;
        peakFrame = -1;
    };

    const auto begin = [&] (int frame, float pitch, float level)
    {
        startFrame = frame;
        pitches = { pitch };
        deviants.clear();
        peakLevel = level;
        peakFrame = frame;
    };

    for (int f = 0; f < frames; ++f)
    {
        const auto pitch = track.pitch[static_cast<size_t>(f)];
        const auto held = steady[static_cast<size_t>(f)];
        const auto level = track.level[static_cast<size_t>(f)];

        if (pitch < 0.0f)
        {
            // Three frames with nothing pitched end it; fewer are a dropout.
            if (startFrame >= 0 && ++gapRun >= 3)
                close(f - gapRun + 1);

            continue;
        }

        gapRun = 0;

        if (startFrame < 0)
        {
            begin(f, pitch, level);
            continue;
        }

        auto now = pitches;
        std::nth_element(now.begin(), now.begin() + static_cast<std::ptrdiff_t>(now.size() / 2), now.end());
        const auto centre = now[now.size() / 2];

        // The same key struck again: the level climbs well above what it had
        // fallen to while the pitch stays. Compared with the lowest of the last
        // six frames, since the frame's own window smears the rise over seventy
        // milliseconds - and only once it has fallen from the note's peak: a
        // note that is still swelling in, as a sung one does, has not been
        // struck twice.
        auto lowest = level;
        auto lowestFrame = f;

        for (int k = 1; k <= 6 && f - k >= 0; ++k)
        {
            if (track.level[static_cast<size_t>(f - k)] < lowest)
            {
                lowest = track.level[static_cast<size_t>(f - k)];
                lowestFrame = f - k;
            }
        }

        if (std::abs(held - centre) <= 0.75f && lowest > 0.0f && level > 1.6f * lowest && f - startFrame > 8
            && lowestFrame > peakFrame)
        {
            // The rise is seen about four frames before the strike itself.
            const auto at = juce::jmin(frames - 1, f + 3);
            close(at);
            begin(at, pitch, level);
            continue;
        }

        if (std::abs(held - centre) > 0.75f)
        {
            deviants.push_back(pitch);

            // Three frames away from where the note was: a new note began at
            // the first of them.
            if (deviants.size() >= 3)
            {
                const auto from = f - static_cast<int>(deviants.size()) + 1;
                const auto moved = deviants;
                close(from);
                startFrame = from;
                pitches = moved;
                deviants.clear();
                peakLevel = level;
                peakFrame = f;
            }

            continue;
        }

        // Back on pitch: whatever strayed was noise inside the note.
        pitches.insert(pitches.end(), deviants.begin(), deviants.end());
        deviants.clear();
        pitches.push_back(pitch);

        if (level > peakLevel)
        {
            peakLevel = level;
            peakFrame = f;
        }
    }

    close(frames);
    return spans;
}

std::vector<AudioAnalysis::Note> AudioAnalysis::detectNotes(const juce::AudioBuffer<float>& audio, int numSamples,
                                                            double sampleRate)
{
    std::vector<Note> notes;
    const auto track = trackPitch(audio, numSamples, sampleRate);

    for (const auto& span : segmentNotes(track))
    {
        Note note;
        note.startSamples = track.timeOfFrame(span.firstFrame);
        note.lengthSamples = span.numFrames * track.frameSamples;
        note.midi = juce::jlimit(0, 127, juce::roundToInt(span.pitch));
        note.velocity = juce::jlimit(0.3f, 1.0f, 0.3f + 0.7f * (span.peakLevel / track.loudest));
        notes.push_back(note);
    }

    return notes;
}

std::vector<double> AudioAnalysis::detectSlices(const juce::AudioBuffer<float>& audio, int numSamples, double sampleRate,
                                                double sensitivity)
{
    std::vector<double> onsets;
    const auto length = juce::jlimit(0, audio.getNumSamples(), numSamples);
    const auto hop = juce::jmax(1, juce::roundToInt(beatHopSeconds * sampleRate));

    if (sampleRate <= 0.0 || length < hop * 8)
        return onsets;

    const auto envelope = onsetEnvelope(toMono(audio, length), hop);
    const auto count = static_cast<int>(envelope.size());
    const auto peak = *std::max_element(envelope.begin(), envelope.end());

    if (count < 8 || peak <= 0.0)
        return onsets;

    const auto eagerness = juce::jlimit(0.0, 1.0, sensitivity);
    // Standard deviations above the surroundings a peak has to stand.
    const auto spread = 3.0 - 2.2 * eagerness;
    // And never less than this share of the loudest onset: a noise floor
    // that wobbles is not a hit, however quiet its surroundings.
    const auto floorLevel = peak * (0.30 - 0.22 * eagerness);
    const auto window = juce::jmax(2, juce::roundToInt(0.5 / beatHopSeconds));
    const auto minimumGap = juce::jmax(1, juce::roundToInt(0.06 / beatHopSeconds));
    auto lastHop = -minimumGap;

    for (int h = 1; h + 1 < count; ++h)
    {
        const auto value = envelope[static_cast<size_t>(h)];

        if (value < envelope[static_cast<size_t>(h - 1)] || value <= envelope[static_cast<size_t>(h + 1)] || value < floorLevel)
            continue;

        const auto from = juce::jmax(0, h - window);
        const auto to = juce::jmin(count, h + window + 1);
        auto sum = 0.0, squares = 0.0;

        for (int i = from; i < to; ++i)
        {
            sum += envelope[static_cast<size_t>(i)];
            squares += envelope[static_cast<size_t>(i)] * envelope[static_cast<size_t>(i)];
        }

        const auto n = static_cast<double>(to - from);
        const auto mean = sum / n;
        const auto deviation = std::sqrt(juce::jmax(0.0, squares / n - mean * mean));

        if (value < mean + spread * deviation)
            continue;

        // The onset began a hop before the envelope peaked.
        const auto position = static_cast<double>(juce::jmax(0, h - 1)) * hop;

        if (h - lastHop < minimumGap)
        {
            // Two peaks too close: the louder one is the hit.
            if (! onsets.empty() && value > envelope[static_cast<size_t>(lastHop)])
            {
                onsets.back() = position;
                lastHop = h;
            }

            continue;
        }

        onsets.push_back(position);
        lastHop = h;
    }

    // The very start is not an onset worth listing.
    if (! onsets.empty() && onsets.front() < hop * 2.0)
        onsets.erase(onsets.begin());

    return onsets;
}

AudioAnalysis::BeatGrid AudioAnalysis::detectBeats(const juce::AudioBuffer<float>& audio,
                                                   int numSamples,
                                                   double sampleRate)
{
    BeatGrid result;

    if (sampleRate <= 0.0)
        return result;

    const auto length = juce::jmin(juce::jlimit(0, audio.getNumSamples(), numSamples),
                                   static_cast<int>(beatMaximumSeconds * sampleRate));
    const auto hop = juce::jmax(1, juce::roundToInt(sampleRate * beatHopSeconds));
    const auto hopSeconds = hop / sampleRate;

    if (length < static_cast<int>(beatMinimumSeconds * sampleRate))
        return result;

    const auto fullEnvelope = onsetEnvelope(toMono(audio, length), hop);
    const auto fullHops = static_cast<int>(fullEnvelope.size());

    const auto meanOf = [] (const std::vector<double>& values, int window)
    {
        auto sum = 0.0;

        for (int h = 0; h < window; ++h)
            sum += values[static_cast<size_t>(h)];

        return sum / juce::jmax(1, window);
    };

    // Nothing rose above the floor anywhere: nothing to keep time with.
    if (meanOf(fullEnvelope, fullHops) <= 1.0e-6)
        return result;

    // The coarse search: every tempo, a twentieth of a BPM apart, over half a
    // minute. Fine enough to land inside the narrow peak that thirty seconds
    // of beats makes, and cheap enough to try every one.
    const auto firstWindow = juce::jmin(fullHops, static_cast<int>(beatFirstWindowSeconds / hopSeconds));

    const auto coarseSearch = [&] (int start)
    {
        const std::vector<double> slice(fullEnvelope.begin() + start, fullEnvelope.begin() + start + firstWindow);
        const auto sliceBaseline = meanOf(slice, firstWindow);
        BeatFit found;
        auto gainFound = 0.0;

        for (auto bpm = minimumBpm; bpm <= maximumBpm + 1.0e-9; bpm += 0.05)
        {
            const auto period = 60.0 / (bpm * hopSeconds);
            const auto candidate = bestPhase(slice, firstWindow, bpm, hopSeconds, 0.0, period, 1.0);
            const auto gain = tempoPrior(bpm) * juce::jmax(0.0, candidate.score - sliceBaseline);

            if (gain > gainFound)
            {
                gainFound = gain;
                found = candidate;
            }
        }

        return std::pair<BeatFit, double>(found, gainFound);
    };

    // The start is not always where the music is: a live recording opens with
    // a crowd, a song with an intro nobody counts. Half-minute stretches
    // across the audio are tried, and the grid is built from the one that
    // keeps the clearest time - the start unless something is clearly better.
    auto [fit, bestGain] = coarseSearch(0);
    auto startHop = 0;
    const auto stretches = juce::jmin(8, fullHops / juce::jmax(1, firstWindow));

    for (int k = 1; k < stretches; ++k)
    {
        const auto start = static_cast<int>(static_cast<double>(fullHops - firstWindow) * k / (stretches - 1));
        const auto [candidate, gain] = coarseSearch(start);

        if (gain > 1.25 * bestGain)
        {
            fit = candidate;
            bestGain = gain;
            startHop = start;
        }
    }

    // From the chosen stretch on, the same as ever: the rest is searched as
    // though the audio began there.
    const std::vector<double> envelope(fullEnvelope.begin() + startHop, fullEnvelope.end());
    const auto hops = static_cast<int>(envelope.size());

    auto mean = [&] (int window) { return meanOf(envelope, window); };

    if (bestGain <= 0.0)
        return result;

    // Then narrowing, over a window that doubles each time until it is all of
    // the audio: the tempo is only ever searched near where the shorter
    // stretch put it, and by the end it is pinned by every beat there is.
    auto window = firstWindow;
    auto step = 0.05;

    struct Stage
    {
        BeatFit fit;
        int window;
        double ratio;
    };

    std::vector<Stage> stages;

    for (;;)
    {
        const auto period = 60.0 / (fit.bpm * hopSeconds);
        const auto beatsInWindow = window / period;
        // How far a beat at the window's far end can move when the tempo
        // moves by the most this stage tries.
        const auto drift = 0.5 * beatsInWindow * period * (2.0 * step / fit.bpm);
        const auto phaseSpan = juce::jmin(0.5 * period, 2.0 + drift);

        BeatFit best;
        best.score = -1.0;

        for (auto bpm = fit.bpm - 2.0 * step; bpm <= fit.bpm + 2.0 * step + 1.0e-9; bpm += step / 4.0)
        {
            if (bpm < minimumBpm * 0.9 || bpm > maximumBpm * 1.1)
                continue;

            const auto found = bestPhase(envelope, window, bpm, hopSeconds,
                                         fit.phase - phaseSpan, fit.phase + phaseSpan, 0.25);

            if (found.score > best.score)
                best = found;
        }

        if (best.score < 0.0)
            return result;

        fit = best;

        // How well one steady grid explains this much of the audio. Music
        // played by people drifts: a grid that fits the first minute can
        // fall apart over four, and fitting the whole of it would then
        // report a tempo that is right nowhere.
        const auto windowMean = mean(window);
        stages.push_back({ fit, window,
                           windowMean > 1.0e-9 ? combMean(envelope, window, 60.0 / (fit.bpm * hopSeconds), fit.phase) / windowMean
                                               : 0.0 });

        step = juce::jmax(0.002, step / 4.0);

        if (window >= hops)
            break;

        window = juce::jmin(hops, window * 2);
    }

    // The longest stretch that is still nearly as well explained as the best
    // one was; for steady music that is all of it.
    auto bestRatio = 0.0;

    for (const auto& stage : stages)
        bestRatio = juce::jmax(bestRatio, stage.ratio);

    auto chosen = stages.back();

    for (auto it = stages.rbegin(); it != stages.rend(); ++it)
    {
        if (it->ratio >= 0.7 * bestRatio)
        {
            chosen = *it;
            break;
        }
    }

    fit = chosen.fit;
    const auto ratio = chosen.ratio;

    result.bpm = fit.bpm;
    result.reliableStartSamples = static_cast<double>(startHop) * hop;
    result.reliableSamples = chosen.window >= hops ? static_cast<double>(length) - result.reliableStartSamples
                                                    : static_cast<double>(chosen.window) * hop;
    result.confidence = juce::jlimit(0.0, 1.0, (ratio - 1.0) / 5.0);
    result.beatLengthSamples = 60.0 / fit.bpm * sampleRate;
    // The frame a hit lands in is a hop wide; its middle is the fairest place
    // to say it fell.
    result.firstBeatSamples = (startHop + fit.phase + 0.5) * hop;
    return result;
}

AudioAnalysis::Tempo AudioAnalysis::detectTempo(const juce::AudioBuffer<float>& audio,
                                                int numSamples,
                                                double sampleRate)
{
    const auto grid = detectBeats(audio, numSamples, sampleRate);
    Tempo result;
    result.bpm = grid.bpm;
    result.confidence = grid.confidence;
    return result;
}

juce::String AudioAnalysis::Pitch::getName() const
{
    return midiNote >= 0 ? juce::MidiMessage::getMidiNoteName(midiNote, true, true, 3) : juce::String();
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

    const auto mono = toMono(audio, numSamples);
    constexpr int frameSize = 4096;
    constexpr int maxKeyFrames = 480;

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

    // Frames from the whole of it, not only the opening: a song's first
    // half minute is often an intro or a crowd, and the key is in what is
    // played across it. The number of frames stays what a 45 second read was,
    // so a long recording is spaced out rather than slower.
    const auto totalFrames = static_cast<int>(mono.size() / frameSize);
    const auto frameStride = static_cast<size_t>(juce::jmax(1, totalFrames / maxKeyFrames));

    for (size_t start = 0; start + frameSize <= mono.size(); start += frameSize * frameStride)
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

juce::String AudioAnalysis::ChordSegment::getName() const
{
    static const char* const names[] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    return juce::String(names[((root % 12) + 12) % 12]) + (minor ? "m" : "");
}

std::vector<AudioAnalysis::ChordSegment> AudioAnalysis::detectChords(const juce::AudioBuffer<float>& audio, int numSamples,
                                                                      double sampleRate, double changePenaltyCost)
{
    std::vector<ChordSegment> segments;

    if (sampleRate <= 0.0)
        return segments;

    const auto mono = toMono(audio, juce::jmin(numSamples, static_cast<int>(sampleRate * 600.0)));
    constexpr int frameSize = 8192;

    if (static_cast<int>(mono.size()) < frameSize)
        return segments;

    // G3 to F6: above that there is little but overtones, and below it is the
    // bass, which is measured on its own further down. Counted in here as well
    // it was counted twice, and a bass on Eb under a held Bb and F still read
    // as Bb more often than not.
    constexpr int lowestNote = 55, highestNote = 89;
    const auto numFrames = static_cast<int>(mono.size() / frameSize);

    std::vector<double> window(static_cast<size_t>(frameSize));

    for (int i = 0; i < frameSize; ++i)
        window[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * i / (frameSize - 1));

    std::vector<std::array<double, 12>> chromas(static_cast<size_t>(numFrames));
    std::vector<bool> heard(static_cast<size_t>(numFrames), false);
    std::vector<double> frame(static_cast<size_t>(frameSize));

    for (int f = 0; f < numFrames; ++f)
    {
        const auto start = static_cast<size_t>(f) * frameSize;
        auto energy = 0.0;

        for (int i = 0; i < frameSize; ++i)
        {
            frame[static_cast<size_t>(i)] = mono[start + static_cast<size_t>(i)] * window[static_cast<size_t>(i)];
            energy += frame[static_cast<size_t>(i)] * frame[static_cast<size_t>(i)];
        }

        if (energy < 1.0e-6)
            continue;

        auto& chroma = chromas[static_cast<size_t>(f)];
        chroma.fill(0.0);
        auto total = 0.0;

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

            // Square-rooted twice over: a loud bass note should not drown the
            // notes above it, which are what make the chord a chord.
            const auto power = std::sqrt(std::sqrt(juce::jmax(0.0, s1 * s1 + s2 * s2 - coefficient * s1 * s2)));
            chroma[static_cast<size_t>(note % 12)] += power;
            total += power;
        }

        if (total <= 0.0)
            continue;

        for (auto& value : chroma)
            value /= total;

        heard[static_cast<size_t>(f)] = true;
    }

    // The bass, measured on its own. In a full mix the notes above it often
    // hold still - a pad, a guitar ringing the same two strings - while the
    // bass walks from root to root, and folded in with everything else those
    // held notes outvote it: Gm7 and Ebmaj9 both hold a whole Bb triad, so a
    // song moving Bb, Gm, Eb under a held Bb and F read as Bb from end to end.
    // A player tells those chords apart by the bass, so the bass gets a say in
    // the root. Its window is longer than a frame, centred on it, because the
    // low semitones are only a few hertz apart.
    //
    // Nothing above a few hundred hertz matters here, so the bass is read
    // from a copy averaged down to about 4 kHz: a tenth of the work at 44.1 or
    // 48 kHz. Averaging over a block is a filter whose nulls fall exactly on
    // the new rate's multiples, which is where anything that would fold down
    // into the bass comes from.
    constexpr int lowestBassNote = 36, highestBassNote = 54;   // C2 to F#3
    const auto decimation = juce::jmax(1, static_cast<int>(sampleRate / 4000.0));
    const auto bassRate = sampleRate / decimation;
    std::vector<double> bassMono(mono.size() / static_cast<size_t>(decimation));

    for (size_t i = 0; i < bassMono.size(); ++i)
    {
        auto sum = 0.0;
        for (int k = 0; k < decimation; ++k)
            sum += mono[i * static_cast<size_t>(decimation) + static_cast<size_t>(k)];
        bassMono[i] = sum / decimation;
    }

    const auto bassLength = juce::jmax(16, juce::roundToInt(bassRate * 0.7));
    std::vector<double> bassWindow(static_cast<size_t>(bassLength));

    for (int i = 0; i < bassLength; ++i)
        bassWindow[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * i / (bassLength - 1));

    std::vector<std::array<double, 12>> bassChromas(static_cast<size_t>(numFrames));
    std::vector<double> bassSegment(static_cast<size_t>(bassLength));

    for (int f = 0; f < numFrames; ++f)
    {
        auto& bass = bassChromas[static_cast<size_t>(f)];
        bass.fill(0.0);

        if (! heard[static_cast<size_t>(f)])
            continue;

        const auto centre = (static_cast<long long>(f) * frameSize + frameSize / 2) / decimation;
        const auto first = centre - bassLength / 2;

        for (int i = 0; i < bassLength; ++i)
        {
            const auto index = first + i;
            bassSegment[static_cast<size_t>(i)] = index >= 0 && index < static_cast<long long>(bassMono.size())
                                                      ? bassMono[static_cast<size_t>(index)] * bassWindow[static_cast<size_t>(i)]
                                                      : 0.0;
        }

        for (int note = lowestBassNote; note <= highestBassNote; ++note)
        {
            const auto frequency = 440.0 * std::pow(2.0, (note - 69) / 12.0);
            const auto coefficient = 2.0 * std::cos(2.0 * juce::MathConstants<double>::pi * frequency / bassRate);
            auto s1 = 0.0, s2 = 0.0;

            for (int i = 0; i < bassLength; ++i)
            {
                const auto s0 = bassSegment[static_cast<size_t>(i)] + coefficient * s1 - s2;
                s2 = s1;
                s1 = s0;
            }

            bass[static_cast<size_t>(note % 12)] += juce::jmax(0.0, s1 * s1 + s2 * s2 - coefficient * s1 * s2);
        }

        // Relative to the strongest bass note: what counts is which note the
        // bass is on, not how loud it is.
        const auto strongest = *std::max_element(bass.begin(), bass.end());

        if (strongest > 0.0)
            for (auto& value : bass)
                value /= strongest;
    }

    // How a triad fits the notes heard: each of the 24 as a chroma shape,
    // root, third and fifth.
    const auto triadFit = [&chromas] (int frameIndex, int chord)
    {
        const auto root = chord % 12;
        const auto third = (root + (chord >= 12 ? 3 : 4)) % 12;
        const auto fifth = (root + 7) % 12;
        const auto& chroma = chromas[static_cast<size_t>(frameIndex)];
        auto norm = 0.0;

        for (const auto value : chroma)
            norm += value * value;

        if (norm <= 0.0)
            return 0.0;

        return (chroma[static_cast<size_t>(root)] + chroma[static_cast<size_t>(third)] + chroma[static_cast<size_t>(fifth)])
               / (std::sqrt(3.0) * std::sqrt(norm));
    };

    // What the path below weighs: mostly that fit, partly whether the bass is
    // on the chord's root.
    constexpr double bassWeight = 0.35;
    const auto emission = [&triadFit, &bassChromas] (int frameIndex, int chord)
    {
        return (1.0 - bassWeight) * triadFit(frameIndex, chord)
               + bassWeight * bassChromas[static_cast<size_t>(frameIndex)][static_cast<size_t>(chord % 12)];
    };

    // A frame in which no triad is near the notes - noise, a drum fill - says
    // nothing about the chord, and neither does a silent one.
    constexpr double minimumFit = 0.62;
    const auto changePenalty = juce::jmax(0.0, changePenaltyCost);

    std::vector<int> label(static_cast<size_t>(numFrames), -1);
    std::vector<double> fit(static_cast<size_t>(numFrames), 0.0);
    int f = 0;

    while (f < numFrames)
    {
        if (! heard[static_cast<size_t>(f)])
        {
            ++f;
            continue;
        }

        auto end = f;

        while (end < numFrames && heard[static_cast<size_t>(end)])
            ++end;

        // Viterbi over this run of sound: the best path through 24 chords with
        // a price on every change.
        const auto length = end - f;
        std::vector<std::array<double, 24>> score(static_cast<size_t>(length));
        std::vector<std::array<int, 24>> from(static_cast<size_t>(length));

        for (int chord = 0; chord < 24; ++chord)
        {
            score[0][static_cast<size_t>(chord)] = emission(f, chord);
            from[0][static_cast<size_t>(chord)] = chord;
        }

        for (int t = 1; t < length; ++t)
        {
            auto bestPrevious = 0;

            for (int chord = 1; chord < 24; ++chord)
                if (score[static_cast<size_t>(t - 1)][static_cast<size_t>(chord)]
                    > score[static_cast<size_t>(t - 1)][static_cast<size_t>(bestPrevious)])
                    bestPrevious = chord;

            for (int chord = 0; chord < 24; ++chord)
            {
                const auto stay = score[static_cast<size_t>(t - 1)][static_cast<size_t>(chord)];
                const auto change = score[static_cast<size_t>(t - 1)][static_cast<size_t>(bestPrevious)] - changePenalty;
                const auto useStay = stay >= change;
                score[static_cast<size_t>(t)][static_cast<size_t>(chord)] = (useStay ? stay : change) + emission(f + t, chord);
                from[static_cast<size_t>(t)][static_cast<size_t>(chord)] = useStay ? chord : bestPrevious;
            }
        }

        auto chord = 0;

        for (int c = 1; c < 24; ++c)
            if (score[static_cast<size_t>(length - 1)][static_cast<size_t>(c)]
                > score[static_cast<size_t>(length - 1)][static_cast<size_t>(chord)])
                chord = c;

        for (int t = length - 1; t >= 0; --t)
        {
            label[static_cast<size_t>(f + t)] = chord;
            fit[static_cast<size_t>(f + t)] = triadFit(f + t, chord);
            chord = from[static_cast<size_t>(t)][static_cast<size_t>(chord)];
        }

        f = end;
    }

    for (int i = 0; i < numFrames; ++i)
        if (fit[static_cast<size_t>(i)] < minimumFit)
            label[static_cast<size_t>(i)] = -1;

    // Runs of the same chord become segments; a chord that is not a chord for
    // a moment (-1) closes the one before it without opening another.
    for (int i = 0; i < numFrames;)
    {
        if (label[static_cast<size_t>(i)] < 0)
        {
            ++i;
            continue;
        }

        auto end = i;
        auto total = 0.0;

        while (end < numFrames && label[static_cast<size_t>(end)] == label[static_cast<size_t>(i)])
        {
            total += fit[static_cast<size_t>(end)];
            ++end;
        }

        ChordSegment segment;
        segment.startSamples = static_cast<double>(i) * frameSize;
        segment.lengthSamples = static_cast<double>(end - i) * frameSize;
        segment.root = label[static_cast<size_t>(i)] % 12;
        segment.minor = label[static_cast<size_t>(i)] >= 12;
        segment.confidence = total / (end - i);

        // The same chord either side of a gap too short to be a rest is one
        // chord, not two.
        if (! segments.empty() && segments.back().root == segment.root && segments.back().minor == segment.minor
            && segment.startSamples - (segments.back().startSamples + segments.back().lengthSamples) <= 2.0 * frameSize)
        {
            auto& previous = segments.back();
            const auto weight = previous.lengthSamples + segment.lengthSamples;
            previous.confidence = (previous.confidence * previous.lengthSamples + segment.confidence * segment.lengthSamples) / weight;
            previous.lengthSamples = segment.startSamples + segment.lengthSamples - previous.startSamples;
        }
        else
        {
            segments.push_back(segment);
        }

        i = end;
    }

    // A chord under a third of a second is a flicker, not a chord.
    segments.erase(std::remove_if(segments.begin(), segments.end(),
                                  [sampleRate] (const ChordSegment& s) { return s.lengthSamples < 0.3 * sampleRate; }),
                   segments.end());

    // A frame is a sixth of a second or more, so a chord found frame by frame
    // starts up to a frame from where it really changed - audibly off the
    // beat. Chords change where the bass is struck, so each start is moved to
    // the strongest low-end hit within a frame of it: the energy below about
    // 250 Hz, every 10 ms, and how sharply it rose over the last 20 ms. With
    // no clear hit nearby - a pad changing chord over a held bass - the
    // start stays where it was.
    if (! segments.empty())
    {
        const auto smoothing = std::exp(-2.0 * juce::MathConstants<double>::pi * 250.0 / bassRate);
        std::vector<double> low(bassMono.size());
        auto first = 0.0, second = 0.0;

        for (size_t i = 0; i < bassMono.size(); ++i)
        {
            first = (1.0 - smoothing) * bassMono[i] + smoothing * first;
            second = (1.0 - smoothing) * first + smoothing * second;
            low[i] = second;
        }

        const auto hop = juce::jmax(1, juce::roundToInt(0.01 * bassRate));
        const auto span = juce::jmax(hop, juce::roundToInt(0.03 * bassRate));
        const auto numHops = static_cast<int>(low.size()) > span ? (static_cast<int>(low.size()) - span) / hop : 0;
        std::vector<double> logEnergy(static_cast<size_t>(numHops));
        std::vector<double> rise(static_cast<size_t>(numHops), 0.0);

        for (int k = 0; k < numHops; ++k)
        {
            auto energy = 0.0;
            for (int i = 0; i < span; ++i)
                energy += low[static_cast<size_t>(k * hop + i)] * low[static_cast<size_t>(k * hop + i)];

            logEnergy[static_cast<size_t>(k)] = std::log(energy + 1.0e-10);

            if (k >= 2)
                rise[static_cast<size_t>(k)] = juce::jmax(0.0, logEnergy[static_cast<size_t>(k)] - logEnergy[static_cast<size_t>(k - 2)]);
        }

        // Where hop k sits, in samples of the audio as given: its window's centre.
        const auto hitAt = [hop, span, decimation] (int k) { return (static_cast<double>(k) * hop + span / 2.0) * decimation; };
        constexpr double minimumRise = 0.5;

        for (size_t i = 0; i < segments.size(); ++i)
        {
            auto& segment = segments[i];
            const auto from = segment.startSamples - frameSize;
            const auto to = segment.startSamples + frameSize;
            auto best = -1;

            for (auto k = juce::jmax(0, static_cast<int>((from / decimation - span / 2.0) / hop));
                 k < numHops && hitAt(k) <= to; ++k)
                if (hitAt(k) >= from && (best < 0 || rise[static_cast<size_t>(k)] > rise[static_cast<size_t>(best)]))
                    best = k;

            if (best < 0 || rise[static_cast<size_t>(best)] < minimumRise)
                continue;

            const auto hit = hitAt(best);
            const auto end = segment.startSamples + segment.lengthSamples;

            // Never so far that a chord shrinks to nothing, or swallows the one before.
            if (hit >= end - frameSize / 2.0 || (i > 0 && hit <= segments[i - 1].startSamples + frameSize / 2.0))
                continue;

            if (i > 0 && hit < segments[i - 1].startSamples + segments[i - 1].lengthSamples)
                segments[i - 1].lengthSamples = hit - segments[i - 1].startSamples;

            segment.startSamples = hit;
            segment.lengthSamples = end - hit;
        }
    }

    return segments;
}

} // namespace djr
