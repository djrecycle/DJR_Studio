#include "SampleTools.h"
#include "TimeStretch.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

namespace djr::SampleTools
{

namespace
{
    bool isValid(const juce::AudioBuffer<float>& audio, int first, int length)
    {
        return length > 0 && first >= 0 && first + length <= audio.getNumSamples() && audio.getNumChannels() > 0;
    }

    /** Below this an average is rounding, not an offset: -80 dB. */
    constexpr double dcThreshold = 1.0e-4;

    /** A click is a jump in the wave's second difference this many times its
        level around it, and over an absolute floor so quiet noise never is. */
    constexpr float clickRatio = 10.0f;
    constexpr float clickFloor = 0.01f;
    /** How far around a sample its "level around it" is measured. */
    constexpr double clickContextSeconds = 0.010;
    /** Longer than this, a jump is a sound - a drum's attack - not a click. */
    constexpr double longestClickSeconds = 0.002;
    /** Flagged samples this close together are one click. */
    constexpr int clickJoinGap = 3;

    struct Span
    {
        int start = 0;  ///< first sample to redraw
        int end = 0;    ///< last sample to redraw
    };

    /** The clicks in one channel of [first, first + length), as the samples
        to draw over - each with a clean sample either side to draw from. */
    std::vector<Span> clicksIn(const float* x, int first, int length, double sampleRate)
    {
        std::vector<Span> spans;
        const auto end = first + length;

        if (length < 16 || sampleRate <= 0.0)
            return spans;

        // The second difference: next to nothing on a wave, large where one
        // sample breaks from those either side of it. A jump at k shows at
        // k, k + 1 and k + 2.
        std::vector<float> residual(static_cast<size_t>(length), 0.0f);

        for (int n = first + 2; n < end; ++n)
            residual[static_cast<size_t>(n - first)] = std::abs(x[n] - 2.0f * x[n - 1] + x[n - 2]);

        std::vector<double> sums(static_cast<size_t>(length) + 1, 0.0);

        for (int i = 0; i < length; ++i)
            sums[static_cast<size_t>(i) + 1] = sums[static_cast<size_t>(i)] + residual[static_cast<size_t>(i)];

        const auto half = juce::jmax(8, static_cast<int>(clickContextSeconds * sampleRate * 0.5));
        const auto longest = juce::jmax(4, static_cast<int>(longestClickSeconds * sampleRate));
        const auto flagged = [&] (int i)
        {
            const auto from = juce::jmax(0, i - half);
            const auto to = juce::jmin(length, i + half + 1);
            const auto level = static_cast<float>((sums[static_cast<size_t>(to)] - sums[static_cast<size_t>(from)]) / (to - from));
            return residual[static_cast<size_t>(i)] > clickRatio * level + clickFloor;
        };

        for (int i = 2; i < length;)
        {
            if (! flagged(i))
            {
                ++i;
                continue;
            }

            auto last = i;

            for (int j = i + 1; j < length && j <= last + clickJoinGap; ++j)
                if (flagged(j))
                    last = j;

            // The jump began a sample before the first sign of it, and its
            // last sign is two samples after it ended.
            Span span { first + i - 1, first + last };
            i = last + 1;

            if (span.end - span.start + 1 > longest)
                continue;

            // A clean sample either side, inside the stretch, to draw between.
            if (span.start - 2 < first || span.end + 2 >= end)
                continue;

            spans.push_back(span);
        }

        return spans;
    }

    /** Redraws [span.start, span.end] as a curve from the sample before it to
        the one after, leaving each at the slope the wave had there. */
    void redraw(float* x, const Span& span)
    {
        const auto a = span.start - 1;
        const auto b = span.end + 1;
        const auto steps = static_cast<float>(b - a);
        const auto p0 = x[a];
        const auto p1 = x[b];
        const auto m0 = (x[a] - x[a - 1]) * steps;
        const auto m1 = (x[b + 1] - x[b]) * steps;

        for (int n = span.start; n <= span.end; ++n)
        {
            const auto t = static_cast<float>(n - a) / steps;
            const auto t2 = t * t;
            const auto t3 = t2 * t;
            x[n] = (2.0f * t3 - 3.0f * t2 + 1.0f) * p0 + (t3 - 2.0f * t2 + t) * m0 + (-2.0f * t3 + 3.0f * t2) * p1
                 + (t3 - t2) * m1;
        }
    }
}

void amplify(juce::AudioBuffer<float>& audio, int first, int length, float gainDb)
{
    if (isValid(audio, first, length))
        audio.applyGain(first, length, juce::Decibels::decibelsToGain(gainDb, -1000.0f));
}

void fade(juce::AudioBuffer<float>& audio, int first, int length, bool fadeIn, FadeShape shape)
{
    if (! isValid(audio, first, length))
        return;

    const auto last = static_cast<float>(juce::jmax(1, length - 1));

    for (int i = 0; i < length; ++i)
    {
        // 0 at the silent end, 1 at the full one.
        auto t = static_cast<float>(i) / last;

        if (! fadeIn)
            t = 1.0f - t;

        const auto gain = shape == FadeShape::linear ? t : 0.5f - 0.5f * std::cos(juce::MathConstants<float>::pi * t);

        for (int channel = 0; channel < audio.getNumChannels(); ++channel)
            audio.setSample(channel, first + i, audio.getSample(channel, first + i) * gain);
    }
}

float envelopeAt(const Envelope& envelope, double position, float fallback)
{
    if (envelope.empty())
        return fallback;

    if (position <= envelope.front().first)
        return envelope.front().second;

    for (size_t i = 1; i < envelope.size(); ++i)
    {
        if (position <= envelope[i].first)
        {
            const auto span = envelope[i].first - envelope[i - 1].first;

            if (span <= 0.0)
                return envelope[i].second;

            const auto t = static_cast<float>((position - envelope[i - 1].first) / span);
            return envelope[i - 1].second + (envelope[i].second - envelope[i - 1].second) * t;
        }
    }

    return envelope.back().second;
}

bool envelopeChanges(const Envelope& envelope, float neutral)
{
    for (const auto& point : envelope)
        if (std::abs(point.second - neutral) > 1.0e-4f)
            return true;

    return false;
}

void applyEnvelope(juce::AudioBuffer<float>& audio, int first, int length, const Envelope& volume, const Envelope& pan)
{
    if (! isValid(audio, first, length))
        return;

    const auto last = static_cast<double>(juce::jmax(1, length - 1));
    const auto stereo = audio.getNumChannels() >= 2;

    for (int i = 0; i < length; ++i)
    {
        const auto position = static_cast<double>(i) / last;
        const auto gain = juce::jmax(0.0f, envelopeAt(volume, position, 1.0f));
        auto left = gain;
        auto right = gain;

        if (stereo)
        {
            const auto place = juce::jlimit(-1.0f, 1.0f, envelopeAt(pan, position, 0.0f));
            const auto turnDown = std::cos(std::abs(place) * juce::MathConstants<float>::halfPi);

            if (place > 0.0f)
                left *= turnDown;
            else if (place < 0.0f)
                right *= turnDown;
        }

        audio.setSample(0, first + i, audio.getSample(0, first + i) * left);

        if (stereo)
            audio.setSample(1, first + i, audio.getSample(1, first + i) * right);

        for (int channel = 2; channel < audio.getNumChannels(); ++channel)
            audio.setSample(channel, first + i, audio.getSample(channel, first + i) * gain);
    }
}

namespace
{
    double average(const juce::AudioBuffer<float>& audio, int channel, int first, int length)
    {
        const auto* x = audio.getReadPointer(channel);
        double sum = 0.0;

        for (int i = first; i < first + length; ++i)
            sum += x[i];

        return sum / length;
    }
}

bool hasDcOffset(const juce::AudioBuffer<float>& audio, int first, int length)
{
    if (! isValid(audio, first, length))
        return false;

    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        if (std::abs(average(audio, channel, first, length)) > dcThreshold)
            return true;

    return false;
}

void removeDcOffset(juce::AudioBuffer<float>& audio, int first, int length)
{
    if (! isValid(audio, first, length))
        return;

    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
    {
        const auto offset = static_cast<float>(average(audio, channel, first, length));
        auto* x = audio.getWritePointer(channel);

        for (int i = first; i < first + length; ++i)
            x[i] -= offset;
    }
}

int findClicks(const juce::AudioBuffer<float>& audio, int first, int length, double sampleRate)
{
    if (! isValid(audio, first, length))
        return 0;

    auto count = 0;

    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        count += static_cast<int>(clicksIn(audio.getReadPointer(channel), first, length, sampleRate).size());

    return count;
}

int removeClicks(juce::AudioBuffer<float>& audio, int first, int length, double sampleRate)
{
    if (! isValid(audio, first, length))
        return 0;

    auto count = 0;

    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
    {
        // Found before any is redrawn, so one repair never hides the next.
        auto* x = audio.getWritePointer(channel);
        const auto spans = clicksIn(x, first, length, sampleRate);

        for (const auto& span : spans)
            redraw(x, span);

        count += static_cast<int>(spans.size());
    }

    return count;
}

bool channelsDiffer(const juce::AudioBuffer<float>& audio, int first, int length)
{
    if (! isValid(audio, first, length) || audio.getNumChannels() < 2)
        return false;

    const auto* left = audio.getReadPointer(0);
    const auto* right = audio.getReadPointer(1);

    for (int i = first; i < first + length; ++i)
        if (std::abs(left[i] - right[i]) > 1.0e-7f)
            return true;

    return false;
}

void swapChannels(juce::AudioBuffer<float>& audio, int first, int length)
{
    if (! isValid(audio, first, length) || audio.getNumChannels() < 2)
        return;

    auto* left = audio.getWritePointer(0);
    auto* right = audio.getWritePointer(1);

    for (int i = first; i < first + length; ++i)
        std::swap(left[i], right[i]);
}

void mixToMono(juce::AudioBuffer<float>& audio, int first, int length)
{
    const auto channels = audio.getNumChannels();

    if (! isValid(audio, first, length) || channels < 2)
        return;

    for (int i = first; i < first + length; ++i)
    {
        auto sum = 0.0f;

        for (int channel = 0; channel < channels; ++channel)
            sum += audio.getSample(channel, i);

        for (int channel = 0; channel < channels; ++channel)
            audio.setSample(channel, i, sum / static_cast<float>(channels));
    }
}

void fillNoise(juce::AudioBuffer<float>& audio, int first, int length, float levelDb, NoiseColour colour, juce::int64 seed)
{
    if (! isValid(audio, first, length))
        return;

    // One generator for the whole fill, channel after channel: the same seed
    // gives the same noise, and the channels are not copies of each other.
    juce::Random random(seed);
    auto peak = 0.0f;

    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
    {
        auto* x = audio.getWritePointer(channel);
        // Pink: white noise through a bank of one-pole low-passes, each an
        // octave or two apart, whose sum falls 3 dB an octave.
        float b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;

        for (int i = first; i < first + length; ++i)
        {
            const auto white = random.nextFloat() * 2.0f - 1.0f;
            auto value = white;

            if (colour == NoiseColour::pink)
            {
                b0 = 0.99886f * b0 + white * 0.0555179f;
                b1 = 0.99332f * b1 + white * 0.0750759f;
                b2 = 0.96900f * b2 + white * 0.1538520f;
                b3 = 0.86650f * b3 + white * 0.3104856f;
                b4 = 0.55000f * b4 + white * 0.5329522f;
                b5 = -0.7616f * b5 - white * 0.0168980f;
                value = b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362f;
                b6 = white * 0.115926f;
            }

            x[i] = value;
            peak = juce::jmax(peak, std::abs(value));
        }
    }

    // Its loudest sample at the level asked for, whichever colour it is.
    if (peak > 0.0f)
        audio.applyGain(first, length, juce::Decibels::decibelsToGain(levelDb, -1000.0f) / peak);
}

namespace
{
    using Complex = std::complex<float>;

    /** In-place radix-2 FFT; the size is a power of two. */
    void transform(std::vector<Complex>& data, bool inverse)
    {
        const auto n = data.size();

        for (size_t i = 1, j = 0; i < n; ++i)
        {
            auto bit = n >> 1;

            for (; j & bit; bit >>= 1)
                j ^= bit;

            j ^= bit;

            if (i < j)
                std::swap(data[i], data[j]);
        }

        for (size_t length = 2; length <= n; length <<= 1)
        {
            const auto angle = (inverse ? 2.0f : -2.0f) * juce::MathConstants<float>::pi / static_cast<float>(length);
            const Complex step(std::cos(angle), std::sin(angle));

            for (size_t start = 0; start < n; start += length)
            {
                Complex twiddle(1.0f, 0.0f);

                for (size_t k = 0; k < length / 2; ++k)
                {
                    const auto even = data[start + k];
                    const auto odd = data[start + k + length / 2] * twiddle;
                    data[start + k] = even + odd;
                    data[start + k + length / 2] = even - odd;
                    twiddle *= step;
                }
            }
        }

        if (inverse)
            for (auto& value : data)
                value /= static_cast<float>(n);
    }

    std::vector<float> hannWindow(int size)
    {
        std::vector<float> window(static_cast<size_t>(size));

        for (int i = 0; i < size; ++i)
            window[static_cast<size_t>(i)] = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * static_cast<float>(i) / static_cast<float>(size));

        return window;
    }
}

std::vector<float> averageSpectrum(const juce::AudioBuffer<float>& audio, int first, int length)
{
    constexpr auto size = spectrumFrameSize;

    if (length < size || first < 0 || first + length > audio.getNumSamples() || audio.getNumChannels() == 0)
        return {};

    const auto window = hannWindow(size);
    const auto frames = juce::jlimit(1, 60, (length - size) / (size / 2) + 1);
    const auto span = length - size;
    std::vector<float> sum(size / 2 + 1, 0.0f);
    std::vector<Complex> frame(size);

    for (int f = 0; f < frames; ++f)
    {
        const auto at = first + (frames > 1 ? static_cast<int>(static_cast<juce::int64>(span) * f / (frames - 1)) : 0);

        for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        {
            const auto* data = audio.getReadPointer(channel);

            for (int i = 0; i < size; ++i)
                frame[static_cast<size_t>(i)] = Complex(data[at + i] * window[static_cast<size_t>(i)], 0.0f);

            transform(frame, false);

            for (size_t k = 0; k < sum.size(); ++k)
                sum[k] += std::abs(frame[k]);
        }
    }

    const auto scale = 1.0f / static_cast<float>(frames * audio.getNumChannels());

    for (auto& value : sum)
        value *= scale;

    return sum;
}

void noiseGate(juce::AudioBuffer<float>& audio, int first, int length, float thresholdDb, float rangeDb, double sampleRate)
{
    if (! isValid(audio, first, length) || sampleRate <= 0.0)
        return;

    const auto threshold = juce::Decibels::decibelsToGain(thresholdDb);
    const auto closedGain = juce::Decibels::decibelsToGain(-std::abs(rangeDb));
    const auto attack = 1.0f - std::exp(-1.0f / static_cast<float>(0.002 * sampleRate));
    const auto release = 1.0f - std::exp(-1.0f / static_cast<float>(0.120 * sampleRate));
    const auto hold = static_cast<int>(0.030 * sampleRate);
    // The level is looked at a little ahead, so the gate is open before a hit lands.
    const auto lookAhead = static_cast<int>(0.002 * sampleRate);
    auto gain = closedGain;
    auto sinceLoud = hold + 1;

    for (int i = 0; i < length; ++i)
    {
        auto level = 0.0f;
        const auto probe = juce::jmin(length - 1, i + lookAhead);

        for (int channel = 0; channel < audio.getNumChannels(); ++channel)
            level = juce::jmax(level, std::abs(audio.getSample(channel, first + probe)));

        sinceLoud = level >= threshold ? 0 : sinceLoud + 1;
        const auto target = sinceLoud <= hold ? 1.0f : closedGain;
        gain += (target - gain) * (target > gain ? attack : release);

        for (int channel = 0; channel < audio.getNumChannels(); ++channel)
            audio.setSample(channel, first + i, audio.getSample(channel, first + i) * gain);
    }
}

void reduceNoise(juce::AudioBuffer<float>& audio, int first, int length, const std::vector<float>& profile, float reductionDb)
{
    constexpr auto size = spectrumFrameSize;
    constexpr auto hop = size / 4;

    if (! isValid(audio, first, length) || length < size || profile.size() != static_cast<size_t>(size / 2 + 1))
        return;

    const auto window = hannWindow(size);
    const auto floorGain = juce::Decibels::decibelsToGain(-std::abs(reductionDb));
    // Hann analysis and synthesis at a quarter hop add up to 1.5.
    const auto norm = 1.0f / 1.5f;
    juce::AudioBuffer<float> out(audio.getNumChannels(), length);
    out.clear();
    std::vector<Complex> frame(size);

    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
    {
        const auto* data = audio.getReadPointer(channel) + first;
        auto* result = out.getWritePointer(channel);

        // The last frame is padded: the tail is part of the sound too.
        for (int at = -(size - hop); at < length; at += hop)
        {
            for (int i = 0; i < size; ++i)
            {
                const auto index = at + i;
                const auto sample = index >= 0 && index < length ? data[index] : 0.0f;
                frame[static_cast<size_t>(i)] = Complex(sample * window[static_cast<size_t>(i)], 0.0f);
            }

            transform(frame, false);

            for (size_t k = 0; k <= static_cast<size_t>(size / 2); ++k)
            {
                const auto magnitude = std::abs(frame[k]);
                // Subtract a little more than the average noise: it varies around it.
                const auto kept = magnitude > 1.0e-9f ? juce::jmax(floorGain, 1.0f - 1.5f * profile[k] / magnitude) : floorGain;
                frame[k] *= kept;

                if (k > 0 && k < static_cast<size_t>(size / 2))
                    frame[static_cast<size_t>(size) - k] = std::conj(frame[k]);
            }

            transform(frame, true);

            for (int i = 0; i < size; ++i)
            {
                const auto index = at + i;

                if (index >= 0 && index < length)
                    result[index] += frame[static_cast<size_t>(i)].real() * window[static_cast<size_t>(i)] * norm;
            }
        }
    }

    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        audio.copyFrom(channel, first, out, channel, 0, length);
}

juce::AudioBuffer<float> stretchTime(const juce::AudioBuffer<float>& audio, double factor)
{
    if (factor <= 0.0 || audio.getNumSamples() == 0 || juce::approximatelyEqual(factor, 1.0))
        return audio;

    return TimeStretch::process(audio, 1.0 / factor);
}

juce::AudioBuffer<float> shiftPitch(const juce::AudioBuffer<float>& audio, double semitones)
{
    const auto length = audio.getNumSamples();

    if (length == 0 || std::abs(semitones) < 1.0e-4)
        return audio;

    const auto ratio = std::pow(2.0, semitones / 12.0);

    // Read faster for higher: shorter and higher. The nominal rates only
    // carry the ratio between them.
    const auto moved = resample(audio, ratio * 1000.0, 1000.0);
    auto back = TimeStretch::process(moved, static_cast<double>(moved.getNumSamples()) / length);

    // To the sample, whatever the stretcher rounded to.
    if (back.getNumSamples() != length)
        back.setSize(back.getNumChannels(), length, true, true, false);

    return back;
}

juce::AudioBuffer<float> resample(const juce::AudioBuffer<float>& audio, double fromRate, double toRate)
{
    if (fromRate <= 0.0 || toRate <= 0.0 || juce::approximatelyEqual(fromRate, toRate) || audio.getNumSamples() == 0)
        return audio;

    const auto ratio = fromRate / toRate;
    const auto outLength = juce::jmax(1, static_cast<int>(std::ceil(audio.getNumSamples() / ratio)));
    juce::AudioBuffer<float> out(audio.getNumChannels(), outLength);
    out.clear();

    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
    {
        // The interpolator reads ahead of where it writes; padded with the
        // silence that follows the audio, so the last samples come out too.
        std::vector<float> padded(static_cast<size_t>(audio.getNumSamples()) + 64, 0.0f);
        std::copy(audio.getReadPointer(channel), audio.getReadPointer(channel) + audio.getNumSamples(), padded.begin());

        juce::WindowedSincInterpolator interpolator;
        interpolator.process(ratio, padded.data(), out.getWritePointer(channel), outLength,
                             static_cast<int>(padded.size()), 0);
    }

    return out;
}

void normaliseTo(juce::AudioBuffer<float>& audio, float peakDb)
{
    const auto peak = audio.getMagnitude(0, audio.getNumSamples());

    if (peak > 0.0f)
        audio.applyGain(juce::Decibels::decibelsToGain(peakDb) / peak);
}

juce::String writeAudioFile(const juce::AudioBuffer<float>& audio, double sampleRate, const juce::File& file,
                            juce::AudioFormatManager& formats, int bitDepth)
{
    auto* format = formats.findFormatForFileExtension(file.getFileExtension());

    if (format == nullptr)
        return TRANS("Nothing here can write ") + file.getFileExtension() + TRANS(" files.");

    if (audio.getNumSamples() <= 0 || audio.getNumChannels() <= 0)
        return TRANS("There is no audio to write.");

    if (! file.getParentDirectory().createDirectory())
        return TRANS("Cannot write to that folder.");

    // The depth asked for, or the nearest the format has below it - a FLAC
    // cannot hold 32 bit float, and 24 is what it can come closest with.
    const auto depths = format->getPossibleBitDepths();
    auto depth = depths.isEmpty() ? 16 : depths[0];

    for (const auto available : depths)
        if (available <= bitDepth)
            depth = juce::jmax(depth, available);

    juce::TemporaryFile temporary(file);
    std::unique_ptr<juce::FileOutputStream> stream(temporary.getFile().createOutputStream());

    if (stream == nullptr)
        return TRANS("Cannot write to that file.");

    std::unique_ptr<juce::AudioFormatWriter> writer(
        format->createWriterFor(stream.get(), sampleRate, static_cast<unsigned int>(audio.getNumChannels()),
                                depth, {}, depths.isEmpty() ? juce::jmax(0, format->getQualityOptions().size() - 3) : 0));

    if (writer == nullptr)
        return TRANS("That format cannot be written at this rate or depth.");

    stream.release();

    if (! writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()))
        return TRANS("Writing the file failed.");

    writer.reset();

    // Written beside it first and moved over only once whole: a failed
    // export never leaves half a file where a good one was.
    if (! temporary.overwriteTargetFileWithTemporary())
        return TRANS("The file could not be put in place.");

    return {};
}

} // namespace djr::SampleTools
