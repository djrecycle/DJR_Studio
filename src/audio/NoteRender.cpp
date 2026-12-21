#include "NoteRender.h"

#include <algorithm>
#include <cmath>

namespace djr
{

namespace
{
    /** How long a note takes to move from the pitch it had to the one it was
        given, either side of its edge: short enough to sound like the note
        itself moved, long enough not to click. */
    constexpr double rampSeconds = 0.02;
    /** How far past an edited note's ends the audio is re-made, so the ramps
        and the grains reaching past the note have somewhere to land. */
    constexpr double marginSeconds = 0.04;
    /** Where the re-made audio is faded into the source. */
    constexpr double blendSeconds = 0.01;
    /** How long a note's gain takes to come in and go: long enough not to
        click, short enough to stay on the note. */
    constexpr double levelRampSeconds = 0.01;

    /** The hop of the overlap-add that moves what has no pitch: short enough
        to follow a consonant, long enough to keep its colour. */
    constexpr double unvoicedHopSeconds = 0.005;

    /** Where each moment of the edited audio comes from: the notes' new
        places against their old, straight lines between, the same as the
        source before the first note and after the last that moved. */
    struct TimeMap
    {
        std::vector<double> placed, source;

        static TimeMap build(const NoteMap& map, const std::vector<NoteEdit>& edits)
        {
            TimeMap result;
            const auto readFrom = static_cast<double>(map.firstSample);
            const auto readTo = static_cast<double>(map.firstSample + map.numSamples);
            result.add(readFrom, readFrom);

            for (size_t i = 0; i < map.notes.size(); ++i)
            {
                const auto& note = map.notes[i];
                const auto edit = i < edits.size() ? edits[i] : NoteEdit {};
                result.add(NoteRender::placedStart(note, edit), note.start);
                result.add(NoteRender::placedEnd(note, edit), note.end());
            }

            result.add(readTo, readTo);
            return result;
        }

        void add(double placedAt, double sourceAt)
        {
            // Never backwards: a note pushed past its neighbour squeezes the
            // gap to nothing rather than folding time over.
            if (! placed.empty())
            {
                placedAt = juce::jmax(placedAt, placed.back());
                sourceAt = juce::jmax(sourceAt, source.back());
            }

            placed.push_back(placedAt);
            source.push_back(sourceAt);
        }

        static double follow(const std::vector<double>& from, const std::vector<double>& to, double at)
        {
            if (from.size() < 2)
                return at;

            if (at <= from.front())
                return to.front() + (at - from.front());

            if (at >= from.back())
                return to.back() + (at - from.back());

            const auto k = static_cast<size_t>(std::upper_bound(from.begin(), from.end(), at) - from.begin()) - 1;
            const auto width = from[k + 1] - from[k];

            if (width <= 0.0)
                return to[k + 1];

            return to[k] + (at - from[k]) * (to[k + 1] - to[k]) / width;
        }

        double sourceAt(double at) const { return follow(placed, source, at); }
        double placedAt(double at) const { return follow(source, placed, at); }

        /** Source samples per placed sample at `at`: 1 where nothing is stretched. */
        double slopeAt(double at) const
        {
            if (placed.size() < 2 || at < placed.front() || at >= placed.back())
                return 1.0;

            const auto k = static_cast<size_t>(std::upper_bound(placed.begin(), placed.end(), at) - placed.begin()) - 1;
            const auto width = placed[k + 1] - placed[k];
            return width > 0.0 ? (source[k + 1] - source[k]) / width : 1.0;
        }

        /** The placed stretches where the audio is not where it was. */
        std::vector<std::pair<double, double>> movedStretches() const
        {
            std::vector<std::pair<double, double>> moved;

            for (size_t k = 0; k + 1 < placed.size(); ++k)
            {
                if (std::abs(placed[k] - source[k]) < 0.5 && std::abs(placed[k + 1] - source[k + 1]) < 0.5)
                    continue;

                if (! moved.empty() && placed[k] <= moved.back().second)
                    moved.back().second = juce::jmax(moved.back().second, placed[k + 1]);
                else
                    moved.emplace_back(placed[k], placed[k + 1]);
            }

            return moved;
        }
    };

    /** The track's pitch at a source sample, fractional MIDI, or below 0. */
    float pitchAt(const NoteMap& map, double sample)
    {
        const auto& track = map.track;

        if (track.size() == 0 || track.frameSamples <= 0.0)
            return -1.0f;

        const auto frame = juce::roundToInt((sample - map.firstSample - track.firstFrameSamples) / track.frameSamples);

        if (frame < 0 || frame >= track.size())
            return -1.0f;

        return track.pitch[static_cast<size_t>(frame)];
    }

    double periodFor(float pitch, double rate)
    {
        return rate / (440.0 * std::pow(2.0, (pitch - 69.0) / 12.0));
    }

    /** A note whose pitch was changed: where it was sung, and by how much
        at each of its frames - the same all through for a note only moved,
        more and less for one whose wobble or wander was scaled. */
    struct EditedSpan
    {
        double start = 0.0, end = 0.0, shift = 0.0;
        int firstFrame = 0;
        std::vector<float> change;
        double frameSamples = 0.0, firstFrameAt = 0.0;

        double changeAt(double sample) const
        {
            if (change.empty() || frameSamples <= 0.0)
                return shift;

            // Between frame centres, in a straight line.
            const auto position = (sample - firstFrameAt) / frameSamples - 0.5 - firstFrame;
            const auto below = juce::jlimit(0, static_cast<int>(change.size()) - 1, static_cast<int>(std::floor(position)));
            const auto above = juce::jmin(static_cast<int>(change.size()) - 1, below + 1);
            const auto t = static_cast<float>(juce::jlimit(0.0, 1.0, position - below));
            return change[static_cast<size_t>(below)] + (change[static_cast<size_t>(above)] - change[static_cast<size_t>(below)]) * t;
        }
    };

    /** How far into an edited note a source sample is: 1 inside, ramped to 0
        just past its edges. */
    double presence(const EditedSpan& span, double sample, double ramp)
    {
        if (sample < span.start - ramp * 0.5 || sample > span.end + ramp * 0.5)
            return 0.0;

        const auto in = juce::jlimit(0.0, 1.0, (sample - (span.start - ramp * 0.5)) / ramp);
        const auto out = juce::jlimit(0.0, 1.0, ((span.end + ramp * 0.5) - sample) / ramp);
        return juce::jmin(in, out);
    }

    /** The shift at a source sample, semitones, ramped in and out at each
        edited note's edges. */
    double shiftAt(const std::vector<EditedSpan>& spans, double sample, double ramp)
    {
        auto shift = 0.0;

        for (const auto& span : spans)
            if (const auto weight = presence(span, sample, ramp); weight > 0.0)
                shift += span.changeAt(sample) * weight;

        return shift;
    }

    /** How much a source sample belongs to a note whose pitch was changed. */
    double changedAt(const std::vector<EditedSpan>& spans, double sample, double ramp)
    {
        auto most = 0.0;

        for (const auto& span : spans)
            most = juce::jmax(most, presence(span, sample, ramp));

        return most;
    }
}

namespace
{
    /** Each note's gain over where it now sits: what the box filter of the
        notes' factors - one inside a note, its factor; one between - makes,
        so every step becomes a ramp `rampLength` long, centred on it. */
    void applyGains(juce::AudioBuffer<float>& out, const NoteMap& map, const std::vector<NoteEdit>& edits, double rampLength)
    {
        struct Segment { double from, to, factor; };
        std::vector<Segment> segments;
        auto anyChange = false;

        for (size_t i = 0; i < map.notes.size() && i < edits.size(); ++i)
        {
            const auto from = NoteRender::placedStart(map.notes[i], edits[i]);
            const auto to = NoteRender::placedEnd(map.notes[i], edits[i]);

            if (to > from)
            {
                segments.push_back({ from, to, edits[i].levelFactor() });
                anyChange = anyChange || edits[i].changesLevel();
            }
        }

        if (! anyChange)
            return;

        std::sort(segments.begin(), segments.end(), [] (const Segment& a, const Segment& b) { return a.from < b.from; });
        const auto half = juce::jmax(1.0, rampLength * 0.5);

        // The stretches to work on: each changed note, half a ramp either side.
        std::vector<std::pair<int, int>> ranges;

        for (const auto& segment : segments)
        {
            if (std::abs(segment.factor - 1.0) < 1.0e-9)
                continue;

            const auto from = juce::jmax(0, static_cast<int>(std::floor(segment.from - half)));
            const auto to = juce::jmin(out.getNumSamples(), static_cast<int>(std::ceil(segment.to + half)) + 1);

            if (! ranges.empty() && from <= ranges.back().second)
                ranges.back().second = juce::jmax(ranges.back().second, to);
            else if (to > from)
                ranges.emplace_back(from, to);
        }

        size_t firstSegment = 0;

        for (const auto& [from, to] : ranges)
        {
            for (int at = from; at < to; ++at)
            {
                const auto windowFrom = at - half;
                const auto windowTo = at + half;

                while (firstSegment < segments.size() && segments[firstSegment].to < windowFrom - 1.0)
                    ++firstSegment;

                // The factor averaged over the window: one where no note is.
                auto sum = 0.0;
                auto covered = 0.0;

                for (auto k = firstSegment; k < segments.size() && segments[k].from < windowTo; ++k)
                {
                    const auto overlap = juce::jmin(windowTo, segments[k].to) - juce::jmax(windowFrom, segments[k].from);

                    if (overlap > 0.0)
                    {
                        sum += overlap * segments[k].factor;
                        covered += overlap;
                    }
                }

                const auto width = windowTo - windowFrom;
                const auto factor = static_cast<float>((sum + juce::jmax(0.0, width - covered)) / width);

                if (std::abs(factor - 1.0f) > 1.0e-7f)
                    for (int channel = 0; channel < out.getNumChannels(); ++channel)
                        out.setSample(channel, at, out.getSample(channel, at) * factor);
            }
        }
    }
}

bool NoteRender::changesAnything(const std::vector<NoteEdit>& edits)
{
    return std::any_of(edits.begin(), edits.end(), [] (const NoteEdit& edit) { return ! edit.isNeutral(); });
}

std::vector<double> NoteRender::findPitchMarks(const juce::AudioBuffer<float>& source, const NoteMap& map, int first, int length)
{
    std::vector<double> marks;
    const auto rate = map.sampleRate;
    first = juce::jlimit(0, source.getNumSamples(), first);
    length = juce::jlimit(0, source.getNumSamples() - first, length);

    if (rate <= 0.0 || length <= 0 || source.getNumChannels() <= 0)
        return marks;

    // The channels together: the marks are shared, so the channels move as one.
    std::vector<float> mono(static_cast<size_t>(length), 0.0f);

    for (int channel = 0; channel < source.getNumChannels(); ++channel)
    {
        const auto* samples = source.getReadPointer(channel, first);

        for (int i = 0; i < length; ++i)
            mono[static_cast<size_t>(i)] += samples[i];
    }

    const auto peakIn = [&] (double from, double to)
    {
        const auto a = juce::jlimit(0, length - 1, static_cast<int>(std::floor(from)));
        const auto b = juce::jlimit(a + 1, length, static_cast<int>(std::ceil(to)));
        auto best = a;

        for (int i = a; i < b; ++i)
            if (mono[static_cast<size_t>(i)] > mono[static_cast<size_t>(best)])
                best = i;

        return best;
    };

    const auto frameStep = juce::jmax(1.0, map.track.frameSamples * 0.5);
    auto position = 0.0;
    auto last = -1.0;

    while (position < length)
    {
        const auto pitch = pitchAt(map, first + position);

        if (pitch < 0.0f)
        {
            // Nothing pitched here: no marks, and the next pitched stretch
            // starts a run of its own.
            last = -1.0;
            position += frameStep;
            continue;
        }

        const auto period = periodFor(pitch, rate);
        double mark;

        if (last < 0.0)
        {
            // The first of a run: the strongest peak of its first period.
            mark = peakIn(position, position + period);
        }
        else
        {
            // Each next one a period on, moved onto the peak nearest there,
            // so every grain is cut at the same point of its cycle.
            const auto expected = last + period;

            if (expected >= length)
                break;

            mark = peakIn(juce::jmax(last + period * 0.5, expected - period * 0.25), expected + period * 0.25);
        }

        if (last >= 0.0 && mark <= last)
            mark = last + period;

        if (mark >= length)
            break;

        marks.push_back(first + mark);
        last = mark;
        position = mark + period;
    }

    return marks;
}

juce::AudioBuffer<float> NoteRender::render(const juce::AudioBuffer<float>& source, const NoteMap& map, const std::vector<NoteEdit>& edits)
{
    juce::AudioBuffer<float> out;
    out.makeCopyOf(source);

    const auto rate = map.sampleRate;

    if (rate <= 0.0 || ! changesAnything(edits) || source.getNumChannels() <= 0)
        return out;

    const auto ramp = rampSeconds * rate;
    const auto margin = marginSeconds * rate;
    const auto blend = blendSeconds * rate;
    const auto hop = unvoicedHopSeconds * rate;
    const auto readFrom = static_cast<double>(map.firstSample);
    const auto readTo = static_cast<double>(map.firstSample + map.numSamples);
    const auto times = TimeMap::build(map, edits);
    const auto movedTimes = times.movedStretches();

    // The notes whose pitch was moved, where they were sung.
    std::vector<EditedSpan> edited;

    for (size_t i = 0; i < map.notes.size() && i < edits.size(); ++i)
        if (edits[i].changesPitch() && map.notes[i].isPitched())
        {
            EditedSpan span;
            span.start = map.notes[i].start;
            span.end = map.notes[i].end();
            span.shift = edits[i].pitchShift;
            span.firstFrame = map.notes[i].firstFrame;
            span.frameSamples = map.track.frameSamples;
            span.firstFrameAt = map.firstSample + map.track.firstFrameSamples;

            // Frame by frame only when the curve itself changes shape.
            if (std::abs(edits[i].modulation - 1.0) >= 1.0e-6 || std::abs(edits[i].drift - 1.0) >= 1.0e-6)
            {
                const auto curve = pitchCurve(map, static_cast<int>(i), edits[i]);
                span.change.resize(curve.size());

                for (size_t f = 0; f < curve.size(); ++f)
                {
                    const auto sung = map.track.pitch[static_cast<size_t>(span.firstFrame) + f];
                    span.change[f] = curve[f] >= 0.0f && sung >= 0.0f ? curve[f] - sung : static_cast<float>(span.shift);
                }
            }

            edited.push_back(std::move(span));
        }

    // What has to be made again, in the new timing: the moved notes where they
    // now are, and every stretch where the audio is not where it was.
    std::vector<std::pair<double, double>> stretches;

    for (size_t i = 0; i < map.notes.size() && i < edits.size(); ++i)
        if (edits[i].changesPitch() && map.notes[i].isPitched())
            stretches.emplace_back(placedStart(map.notes[i], edits[i]) - margin, placedEnd(map.notes[i], edits[i]) + margin);

    for (const auto& [from, to] : movedTimes)
        stretches.emplace_back(from - margin, to + margin);

    std::sort(stretches.begin(), stretches.end());
    std::vector<std::pair<double, double>> merged;

    for (auto [from, to] : stretches)
    {
        from = juce::jmax(readFrom, from);
        to = juce::jmin(readTo, to);

        if (to <= from)
            continue;

        if (! merged.empty() && from <= merged.back().second)
            merged.back().second = juce::jmax(merged.back().second, to);
        else
            merged.emplace_back(from, to);
    }

    // How much of the re-made audio a sample takes for its timing: all of it
    // where the audio moved, none where it is where it was, faded between.
    const auto timeGate = [&] (double at)
    {
        auto gate = 0.0;

        for (const auto& [from, to] : movedTimes)
        {
            if (at >= from && at <= to)
                return 1.0;

            const auto distance = at < from ? from - at : at - to;
            gate = juce::jmax(gate, 1.0 - distance / blend);
        }

        return gate;
    };

    const auto channels = source.getNumChannels();
    const auto total = source.getNumSamples();
    const auto longest = static_cast<int>(std::ceil(periodFor(20.0f, rate)));

    for (const auto& [spanFrom, spanTo] : merged)
    {
        const auto sourceFrom = juce::jmax(0, static_cast<int>(times.sourceAt(spanFrom) - margin));
        const auto sourceTo = juce::jmin(total, static_cast<int>(times.sourceAt(spanTo) + margin) + 1);
        const auto marks = findPitchMarks(source, map, sourceFrom, sourceTo - sourceFrom);

        // Runs of marks a period apart: a gap - a breath, a consonant - ends one.
        std::vector<std::pair<size_t, size_t>> runs;

        for (size_t runStart = 0; runStart + 2 < marks.size();)
        {
            auto runEnd = runStart + 1;

            while (runEnd < marks.size())
            {
                const auto pitch = pitchAt(map, marks[runEnd - 1]);
                const auto expected = pitch >= 0.0f ? periodFor(pitch, rate) : 0.0;

                if (expected <= 0.0 || marks[runEnd] - marks[runEnd - 1] > expected * 1.8)
                    break;

                ++runEnd;
            }

            if (runEnd - runStart >= 3)
                runs.emplace_back(runStart, runEnd);

            runStart = runEnd;
        }

        const auto bufferStart = juce::jmax(0, static_cast<int>(spanFrom) - longest);
        const auto bufferEnd = juce::jmin(total, static_cast<int>(spanTo) + longest + 1);
        const auto bufferLength = bufferEnd - bufferStart;

        if (bufferLength <= 0)
            continue;

        juce::AudioBuffer<float> made(channels, bufferLength);
        made.clear();
        std::vector<float> weight(static_cast<size_t>(bufferLength), 0.0f);

        const auto addGrain = [&] (int readCentre, int placeCentre, int half)
        {
            for (int j = -half; j <= half; ++j)
            {
                const auto read = readCentre + j;
                const auto write = placeCentre + j - bufferStart;

                if (read < 0 || read >= total || write < 0 || write >= bufferLength)
                    continue;

                const auto window = 0.5f * (1.0f + std::cos(juce::MathConstants<float>::pi * static_cast<float>(j) / static_cast<float>(half)));

                for (int channel = 0; channel < channels; ++channel)
                    made.addSample(channel, write, source.getSample(channel, read) * window);

                weight[static_cast<size_t>(write)] += window;
            }
        };

        // The pitched runs: a grain a period long round each mark, laid down
        // at the new spacing where the new timing puts it. Each place takes
        // the grain whose mark is nearest to where that place came from, so a
        // stretched note repeats some and a squeezed one skips some.
        for (const auto& [runStart, runEnd] : runs)
        {
            const auto periodAt = [&] (size_t k)
            {
                if (k > runStart && k + 1 < runEnd)
                    return (marks[k + 1] - marks[k - 1]) * 0.5;

                return k + 1 < runEnd ? marks[k + 1] - marks[k] : marks[k] - marks[k - 1];
            };

            auto placed = times.placedAt(marks[runStart]);
            const auto lastPlace = times.placedAt(marks[runEnd - 1]);
            auto nearest = runStart;

            if (lastPlace < bufferStart - longest || placed > bufferEnd + longest)
                continue;

            while (placed <= lastPlace)
            {
                const auto from = times.sourceAt(placed);

                while (nearest + 1 < runEnd && std::abs(marks[nearest + 1] - from) < std::abs(marks[nearest] - from))
                    ++nearest;

                const auto period = periodAt(nearest);
                addGrain(static_cast<int>(std::round(marks[nearest])), static_cast<int>(std::round(placed)),
                         juce::jmax(2, static_cast<int>(std::round(period))));

                const auto shift = shiftAt(edited, from, ramp);

                // Unchanged here but for where it sits: the marks themselves,
                // carried, so the grains meet as they did in the source.
                if (std::abs(shift) < 1.0e-6 && std::abs(times.slopeAt(placed) - 1.0) < 1.0e-9 && nearest + 1 < runEnd)
                    placed = juce::jmax(placed + 1.0, times.placedAt(marks[nearest + 1]));
                else
                    placed += period / std::pow(2.0, shift / 12.0);
            }
        }

        // The rest - no pitch to follow - by plain overlap-add: windows a hop
        // apart that sum to one, each from where its place came from.
        const auto halfHop = juce::jmax(2, static_cast<int>(std::round(hop)));
        const auto insideRun = [&] (double at)
        {
            for (const auto& [runStart, runEnd] : runs)
                if (at > marks[runStart] && at < marks[runEnd - 1])
                    return true;

            return false;
        };

        for (auto placed = static_cast<double>(bufferStart); placed <= bufferEnd; placed += halfHop)
        {
            const auto from = times.sourceAt(placed);

            if (! insideRun(from))
                addGrain(static_cast<int>(std::round(from)), static_cast<int>(std::round(placed)), halfHop);
        }

        // Into the output: evened out where the grains overlap more or less
        // than one, and faded against the source wherever nothing moved.
        for (int at = static_cast<int>(std::ceil(spanFrom)); at <= static_cast<int>(spanTo) && at < total; ++at)
        {
            const auto i = at - bufferStart;

            if (i < 0 || i >= bufferLength)
                continue;

            const auto moved = changedAt(edited, times.sourceAt(at), ramp);
            const auto edge = juce::jmin(1.0, (at - spanFrom) / blend, (spanTo - at) / blend);
            const auto mix = static_cast<float>(juce::jlimit(0.0, 1.0, juce::jmax(moved, timeGate(at)) * edge));

            if (mix <= 0.0f)
                continue;

            const auto even = 1.0f / juce::jmax(0.5f, weight[static_cast<size_t>(i)]);

            for (int channel = 0; channel < channels; ++channel)
            {
                const auto original = source.getSample(channel, at);
                const auto remade = made.getSample(channel, i) * even;
                out.setSample(channel, at, original + (remade - original) * mix);
            }
        }
    }

    applyGains(out, map, edits, levelRampSeconds * rate);
    return out;
}

std::vector<float> NoteRender::pitchCurve(const NoteMap& map, int noteIndex, const NoteEdit& edit)
{
    if (noteIndex < 0 || noteIndex >= static_cast<int>(map.notes.size()))
        return {};

    const auto& note = map.notes[static_cast<size_t>(noteIndex)];
    const auto first = juce::jlimit(0, map.track.size(), note.firstFrame);
    const auto count = juce::jlimit(0, map.track.size() - first, note.numFrames);
    std::vector<float> curve(static_cast<size_t>(count), -1.0f);

    if (count == 0 || ! note.isPitched())
        return curve;

    // The wander: the pitch over a fifth of a second either side, its own
    // frames only, so a neighbour's pitch never leaks in.
    const auto reach = juce::jmax(1, juce::roundToInt(0.1 * map.sampleRate / juce::jmax(1.0, map.track.frameSamples)));
    const auto centre = note.pitch;

    for (int f = 0; f < count; ++f)
    {
        const auto sung = map.track.pitch[static_cast<size_t>(first + f)];

        if (sung < 0.0f)
            continue;

        auto sum = 0.0;
        auto used = 0;

        for (int k = juce::jmax(0, f - reach); k <= juce::jmin(count - 1, f + reach); ++k)
        {
            const auto pitch = map.track.pitch[static_cast<size_t>(first + k)];

            if (pitch >= 0.0f)
            {
                sum += pitch;
                ++used;
            }
        }

        const auto smooth = used > 0 ? sum / used : sung;
        const auto drift = smooth - centre;
        const auto wobble = sung - smooth;
        curve[static_cast<size_t>(f)] = static_cast<float>(centre + edit.pitchShift + drift * edit.drift + wobble * edit.modulation);
    }

    return curve;
}

double NoteRender::placedStart(const NoteMap::Note& note, const NoteEdit& edit)
{
    return note.start + edit.timeShift;
}

double NoteRender::placedEnd(const NoteMap::Note& note, const NoteEdit& edit)
{
    return note.start + edit.timeShift + note.length * edit.stretch;
}

double NoteRender::sourceTimeAt(const NoteMap& map, const std::vector<NoteEdit>& edits, double placed)
{
    return TimeMap::build(map, edits).sourceAt(placed);
}

//==============================================================================
bool NoteSession::hasEdits() const
{
    if (! isActive())
        return false;

    return map != nullptr ? NoteRender::changesAnything(edits) : hasSavedEdits();
}

bool NoteSession::hasSavedEdits() const
{
    return NoteRender::changesAnything(savedNoteEdits) || ! savedEdits.empty();
}

bool NoteSession::belongsTo(const std::shared_ptr<const juce::AudioBuffer<float>>& clipAudio) const
{
    if (! isActive() || clipAudio == nullptr)
        return false;

    return clipAudio == original || (! rendered.expired() && rendered.lock() == clipAudio);
}

void NoteSession::clear()
{
    original.reset();
    sampleRate = 0.0;
    map.reset();
    detection = NoteDetection::melodic;
    firstSample = 0;
    numSamples = 0;
    edits.clear();
    savedNotes.clear();
    savedNoteEdits.clear();
    savedEdits.clear();
    rendered.reset();
}

std::vector<NoteEdit> NoteSession::matchSavedEdits(const NoteMap& map, const std::vector<std::pair<double, NoteEdit>>& saved,
                                                   double toleranceSamples)
{
    std::vector<NoteEdit> result(map.notes.size());

    for (const auto& [start, edit] : saved)
    {
        auto best = -1;
        auto bestDistance = toleranceSamples;

        for (int i = 0; i < static_cast<int>(map.notes.size()); ++i)
        {
            const auto distance = std::abs(map.notes[static_cast<size_t>(i)].start - start);

            if (distance <= bestDistance)
            {
                best = i;
                bestDistance = distance;
            }
        }

        if (best >= 0)
            result[static_cast<size_t>(best)] = edit;
    }

    return result;
}

std::unique_ptr<juce::XmlElement> NoteSession::toXml() const
{
    auto xml = std::make_unique<juce::XmlElement>("NoteSession");
    xml->setAttribute("detection", NoteDetections::toId(detection));
    xml->setAttribute("first", firstSample);
    xml->setAttribute("length", numSamples);

    // Every note as it was left, so a split or a join survives: the pitch
    // track is read again from the audio, the notes are not.
    const auto addNote = [&xml] (const NoteMap::Note& note, const NoteEdit& edit)
    {
        auto* child = xml->createNewChildElement("Note");
        child->setAttribute("start", note.start);
        child->setAttribute("length", note.length);
        child->setAttribute("pitch", note.pitch);
        child->setAttribute("level", note.level);
        child->setAttribute("firstFrame", note.firstFrame);
        child->setAttribute("frames", note.numFrames);

        if (edit.changesPitch())
            child->setAttribute("pitchShift", edit.pitchShift);

        if (edit.changesTime())
        {
            child->setAttribute("timeShift", edit.timeShift);
            child->setAttribute("stretch", edit.stretch);
        }

        if (std::abs(edit.modulation - 1.0) >= 1.0e-6)
            child->setAttribute("modulation", edit.modulation);

        if (std::abs(edit.drift - 1.0) >= 1.0e-6)
            child->setAttribute("drift", edit.drift);

        if (std::abs(edit.gain) >= 1.0e-6)
            child->setAttribute("gain", edit.gain);

        if (edit.muted)
            child->setAttribute("muted", true);
    };

    if (map != nullptr)
    {
        for (size_t i = 0; i < map->notes.size(); ++i)
            addNote(map->notes[i], i < edits.size() ? edits[i] : NoteEdit {});
    }
    else if (! savedNotes.empty())
    {
        for (size_t i = 0; i < savedNotes.size(); ++i)
            addNote(savedNotes[i], i < savedNoteEdits.size() ? savedNoteEdits[i] : NoteEdit {});
    }
    else
    {
        for (const auto& [start, edit] : savedEdits)
        {
            auto* child = xml->createNewChildElement("Edit");
            child->setAttribute("start", start);
            child->setAttribute("pitch", edit.pitchShift);
        }
    }

    return xml;
}

void NoteSession::restoreFromXml(const juce::XmlElement& xml)
{
    detection = NoteDetections::fromId(xml.getStringAttribute("detection"), NoteDetection::melodic);
    firstSample = juce::jmax(0, xml.getIntAttribute("first"));
    numSamples = juce::jmax(0, xml.getIntAttribute("length"));
    map.reset();
    edits.clear();
    savedNotes.clear();
    savedNoteEdits.clear();
    savedEdits.clear();

    for (const auto* child : xml.getChildWithTagNameIterator("Note"))
    {
        NoteMap::Note note;
        note.start = child->getDoubleAttribute("start");
        note.length = juce::jmax(1.0, child->getDoubleAttribute("length"));
        note.pitch = static_cast<float>(child->getDoubleAttribute("pitch", -1.0));
        note.level = static_cast<float>(child->getDoubleAttribute("level"));
        note.firstFrame = juce::jmax(0, child->getIntAttribute("firstFrame"));
        note.numFrames = juce::jmax(1, child->getIntAttribute("frames", 1));

        NoteEdit edit;
        edit.pitchShift = child->getDoubleAttribute("pitchShift");
        edit.timeShift = child->getDoubleAttribute("timeShift");
        edit.stretch = juce::jlimit(0.05, 20.0, child->getDoubleAttribute("stretch", 1.0));
        edit.modulation = juce::jlimit(0.0, 2.0, child->getDoubleAttribute("modulation", 1.0));
        edit.drift = juce::jlimit(0.0, 2.0, child->getDoubleAttribute("drift", 1.0));
        edit.gain = juce::jlimit(-60.0, 24.0, child->getDoubleAttribute("gain"));
        edit.muted = child->getBoolAttribute("muted");

        savedNotes.push_back(note);
        savedNoteEdits.push_back(edit);
    }

    // Older projects: edits by where their note started.
    for (const auto* child : xml.getChildWithTagNameIterator("Edit"))
    {
        NoteEdit edit;
        edit.pitchShift = child->getDoubleAttribute("pitch");

        if (! edit.isNeutral())
            savedEdits.emplace_back(child->getDoubleAttribute("start"), edit);
    }
}

juce::String NoteSession::choiceToId(NoteKeepChoice choice)
{
    return choice == NoteKeepChoice::keepEditable ? "keep" : choice == NoteKeepChoice::applyEdits ? "apply" : "ask";
}

NoteKeepChoice NoteSession::choiceFromId(const juce::String& id)
{
    return id == "keep" ? NoteKeepChoice::keepEditable : id == "apply" ? NoteKeepChoice::applyEdits : NoteKeepChoice::ask;
}

} // namespace djr
