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

    struct EditedSpan
    {
        double start = 0.0, end = 0.0, shift = 0.0;
    };

    /** The shift at a source sample, semitones, ramped in and out at each
        edited note's edges. */
    double shiftAt(const std::vector<EditedSpan>& spans, double sample, double ramp)
    {
        auto shift = 0.0;

        for (const auto& span : spans)
        {
            if (sample < span.start - ramp * 0.5 || sample > span.end + ramp * 0.5)
                continue;

            const auto in = juce::jlimit(0.0, 1.0, (sample - (span.start - ramp * 0.5)) / ramp);
            const auto out = juce::jlimit(0.0, 1.0, ((span.end + ramp * 0.5) - sample) / ramp);
            shift += span.shift * juce::jmin(in, out);
        }

        return shift;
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
    const auto readFrom = static_cast<double>(map.firstSample);
    const auto readTo = static_cast<double>(map.firstSample + map.numSamples);

    // The notes that were moved, and the stretches of audio they reach.
    std::vector<EditedSpan> edited;

    for (size_t i = 0; i < map.notes.size() && i < edits.size(); ++i)
        if (! edits[i].isNeutral() && map.notes[i].isPitched())
            edited.push_back({ map.notes[i].start, map.notes[i].end(), edits[i].pitchShift });

    std::vector<std::pair<double, double>> stretches;

    for (const auto& span : edited)
    {
        const auto from = juce::jmax(readFrom, span.start - margin);
        const auto to = juce::jmin(readTo, span.end + margin);

        if (! stretches.empty() && from <= stretches.back().second)
            stretches.back().second = juce::jmax(stretches.back().second, to);
        else
            stretches.emplace_back(from, to);
    }

    const auto channels = source.getNumChannels();
    const auto total = source.getNumSamples();

    for (const auto& [from, to] : stretches)
    {
        const auto first = static_cast<int>(from);
        const auto marks = findPitchMarks(source, map, first, static_cast<int>(to) - first);

        // Runs of marks a period apart: a gap - a breath, a consonant -
        // ends one, and what lies between two runs stays as it was.
        size_t runStart = 0;

        while (runStart + 2 < marks.size())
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

            // [runStart, runEnd) are one run.
            if (runEnd - runStart >= 3)
            {
                const auto runFirst = marks[runStart];
                const auto runLast = marks[runEnd - 1];
                const auto longest = static_cast<int>(std::ceil(periodFor(20.0f, rate)));
                const auto bufferStart = juce::jmax(0, static_cast<int>(runFirst) - longest);
                const auto bufferEnd = juce::jmin(total, static_cast<int>(runLast) + longest);
                const auto bufferLength = bufferEnd - bufferStart;

                juce::AudioBuffer<float> made(channels, bufferLength);
                made.clear();
                std::vector<float> weight(static_cast<size_t>(bufferLength), 0.0f);

                const auto periodAt = [&] (size_t k)
                {
                    if (k > runStart && k + 1 < runEnd)
                        return (marks[k + 1] - marks[k - 1]) * 0.5;

                    return k + 1 < runEnd ? marks[k + 1] - marks[k] : marks[k] - marks[k - 1];
                };

                // The grains, laid down at the new spacing. Each output mark
                // takes the grain whose mark is nearest in time, so the note
                // keeps its length; a higher note repeats grains, a lower one
                // skips some.
                auto placed = runFirst;
                auto nearest = runStart;

                while (placed <= runLast)
                {
                    while (nearest + 1 < runEnd && std::abs(marks[nearest + 1] - placed) < std::abs(marks[nearest] - placed))
                        ++nearest;

                    const auto period = periodAt(nearest);
                    const auto half = juce::jmax(2, static_cast<int>(std::round(period)));
                    const auto ratio = std::pow(2.0, shiftAt(edited, placed, ramp) / 12.0);
                    const auto grainCentre = static_cast<int>(marks[nearest]);
                    const auto placeCentre = static_cast<int>(std::round(placed));

                    for (int j = -half; j <= half; ++j)
                    {
                        const auto read = grainCentre + j;
                        const auto write = placeCentre + j - bufferStart;

                        if (read < 0 || read >= total || write < 0 || write >= bufferLength)
                            continue;

                        const auto window = 0.5f * (1.0f + std::cos(juce::MathConstants<float>::pi * static_cast<float>(j) / static_cast<float>(half)));

                        for (int channel = 0; channel < channels; ++channel)
                            made.addSample(channel, write, source.getSample(channel, read) * window);

                        weight[static_cast<size_t>(write)] += window;
                    }

                    placed += period / ratio;
                }

                // Into the output: evened out where the grains overlap more or
                // less than they did, and faded in and out against the source
                // - at the run's ends, and wherever the note was not moved.
                for (int i = 0; i < bufferLength; ++i)
                {
                    const auto at = bufferStart + i;

                    if (at < runFirst || at > runLast)
                        continue;

                    const auto edgeFade = juce::jmin(1.0, (at - runFirst) / blend, (runLast - at) / blend);
                    const auto moved = juce::jmin(1.0, std::abs(shiftAt(edited, at, ramp)) / 0.05);
                    const auto mix = static_cast<float>(juce::jlimit(0.0, 1.0, edgeFade) * moved);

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

            runStart = runEnd;
        }
    }

    return out;
}

//==============================================================================
bool NoteSession::hasEdits() const
{
    if (! isActive())
        return false;

    return map != nullptr ? NoteRender::changesAnything(edits) : ! savedEdits.empty();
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

    const auto addEdit = [&xml] (double start, const NoteEdit& edit)
    {
        auto* child = xml->createNewChildElement("Edit");
        child->setAttribute("start", start);
        child->setAttribute("pitch", edit.pitchShift);
    };

    if (map != nullptr)
    {
        for (size_t i = 0; i < map->notes.size() && i < edits.size(); ++i)
            if (! edits[i].isNeutral())
                addEdit(map->notes[i].start, edits[i]);
    }
    else
    {
        for (const auto& [start, edit] : savedEdits)
            addEdit(start, edit);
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
    savedEdits.clear();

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
