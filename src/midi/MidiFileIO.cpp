#include "MidiFileIO.h"

#include <algorithm>
#include <limits>
#include <map>

namespace djr::MidiFileIO
{
namespace
{
    /** A note-on with no note-off anywhere after it still gets a length. */
    constexpr double danglingNoteBeats = 1.0;
    /** A note-off on the same tick as its note-on is still a note. */
    constexpr double shortestNoteBeats = 1.0 / 64.0;

    void sortNotes(juce::Array<MidiNote>& notes)
    {
        std::stable_sort(notes.begin(), notes.end(), [] (const MidiNote& a, const MidiNote& b)
        {
            return a.startBeat != b.startBeat ? a.startBeat < b.startBeat : a.pitch < b.pitch;
        });
    }

    juce::String trackNameOf(const juce::MidiMessageSequence& sequence)
    {
        for (const auto* holder : sequence)
            if (holder->message.isTrackNameEvent())
                return holder->message.getTextFromTextMetaEvent().trim();

        return {};
    }

    void readTempoAndMetre(const juce::MidiFile& file, Contents& contents)
    {
        // The earliest in any track: a type 1 file keeps them in the first one,
        // but nothing stops a writer putting them elsewhere.
        auto tempoTime = std::numeric_limits<double>::max();
        auto metreTime = std::numeric_limits<double>::max();

        for (int track = 0; track < file.getNumTracks(); ++track)
        {
            for (const auto* holder : *file.getTrack(track))
            {
                const auto& message = holder->message;
                const auto time = message.getTimeStamp();

                if (message.isTempoMetaEvent() && time < tempoTime)
                {
                    const auto secondsPerQuarter = message.getTempoSecondsPerQuarterNote();

                    if (secondsPerQuarter > 0.0)
                    {
                        tempoTime = time;
                        contents.tempoBpm = 60.0 / secondsPerQuarter;
                    }
                }
                else if (message.isTimeSignatureMetaEvent() && time < metreTime)
                {
                    int numerator = 0, denominator = 0;
                    message.getTimeSignatureInfo(numerator, denominator);

                    if (numerator > 0 && denominator > 0)
                    {
                        metreTime = time;
                        contents.numerator = numerator;
                        contents.denominator = denominator;
                    }
                }
            }
        }
    }
}

bool read(juce::InputStream& input, Contents& contents, juce::String& error)
{
    contents = {};

    juce::MidiFile file;

    if (! file.readFrom(input, true))
    {
        error = TRANS("This is not a MIDI file, or it is damaged.");
        return false;
    }

    const auto ticksPerQuarter = static_cast<int>(file.getTimeFormat());

    if (ticksPerQuarter <= 0)
    {
        error = TRANS("This MIDI file is timed in SMPTE frames rather than beats, which is not supported.");
        return false;
    }

    readTempoAndMetre(file, contents);

    for (int trackIndex = 0; trackIndex < file.getNumTracks(); ++trackIndex)
    {
        auto sequence = *file.getTrack(trackIndex);
        sequence.updateMatchedPairs();

        // Channel order as first heard, so a type 0 song keeps the order its
        // parts come in.
        std::map<int, Part> byChannel;
        juce::Array<int> channelOrder;

        for (int i = 0; i < sequence.getNumEvents(); ++i)
        {
            const auto& message = sequence.getEventPointer(i)->message;

            if (! message.isNoteOn())       // a note-on at velocity 0 is a note-off
                continue;

            const auto channel = message.getChannel();

            if (! channelOrder.contains(channel))
            {
                channelOrder.add(channel);
                byChannel[channel].channel = channel;
            }

            const auto startTick = message.getTimeStamp();
            const auto offIndex = sequence.getIndexOfMatchingKeyUp(i);

            MidiNote note;
            note.pitch = message.getNoteNumber();
            note.velocity = juce::jlimit(1, 127, static_cast<int>(message.getVelocity())) / 127.0f;
            note.startBeat = startTick / ticksPerQuarter;
            note.lengthBeats = offIndex >= 0
                                   ? juce::jmax(shortestNoteBeats,
                                                (sequence.getEventTime(offIndex) - startTick) / ticksPerQuarter)
                                   : danglingNoteBeats;

            byChannel[channel].notes.add(note);
        }

        const auto trackName = trackNameOf(sequence);

        for (const auto channel : channelOrder)
        {
            auto part = std::move(byChannel[channel]);

            // A name that already says what it is stays as it is; several
            // channels out of one named track are told apart by channel.
            if (trackName.isEmpty())
                part.name = part.isDrums() ? juce::String("Drums")
                                           : "MIDI " + juce::String(contents.parts.size() + 1);
            else if (channelOrder.size() > 1)
                part.name = trackName + " (ch " + juce::String(channel) + ")";
            else
                part.name = trackName;

            sortNotes(part.notes);
            contents.parts.add(std::move(part));
        }
    }

    if (contents.parts.isEmpty())
    {
        error = TRANS("This MIDI file has no notes in it.");
        return false;
    }

    return true;
}

bool read(const juce::File& file, Contents& contents, juce::String& error)
{
    juce::FileInputStream input(file);

    if (! input.openedOk())
    {
        error = TRANS("The file could not be opened: ") + input.getStatus().getErrorMessage();
        return false;
    }

    return read(input, contents, error);
}

juce::MidiFile build(const juce::Array<Part>& parts, double tempoBpm, int numerator, int denominator)
{
    const auto toTicks = [] (double beats)
    {
        return static_cast<double>(juce::roundToInt(juce::jmax(0.0, beats) * ticksPerQuarterNote));
    };

    juce::MidiFile file;
    file.setTicksPerQuarterNote(ticksPerQuarterNote);

    juce::MidiMessageSequence conductor;
    const auto bpm = tempoBpm > 0.0 ? tempoBpm : 120.0;
    conductor.addEvent(juce::MidiMessage::tempoMetaEvent(juce::roundToInt(60'000'000.0 / bpm)), 0.0);

    if (numerator > 0 && denominator > 0)
        conductor.addEvent(juce::MidiMessage::timeSignatureMetaEvent(numerator, denominator), 0.0);

    file.addTrack(conductor);

    for (const auto& part : parts)
    {
        juce::MidiMessageSequence sequence;
        const auto channel = juce::jlimit(1, 16, part.channel);

        if (part.name.isNotEmpty())
            sequence.addEvent(juce::MidiMessage::textMetaEvent(3, part.name), 0.0);

        auto notes = part.notes;
        sortNotes(notes);

        // Every note-off first: on a tick where one note ends and the next of
        // the same pitch starts, the sequence keeps the order events came in,
        // so the off lands before the on and does not cut the new note short.
        for (const auto& note : notes)
            if (! note.muted)
                sequence.addEvent(juce::MidiMessage::noteOff(channel, juce::jlimit(0, 127, note.pitch)),
                                  toTicks(note.startBeat + juce::jmax(shortestNoteBeats, note.lengthBeats)));

        for (const auto& note : notes)
            if (! note.muted)
                sequence.addEvent(juce::MidiMessage::noteOn(channel, juce::jlimit(0, 127, note.pitch),
                                                            static_cast<juce::uint8>(juce::jlimit(1, 127, juce::roundToInt(note.velocity * 127.0f)))),
                                  toTicks(note.startBeat));

        file.addTrack(sequence);
    }

    return file;
}

bool write(const juce::File& target, const juce::Array<Part>& parts,
           double tempoBpm, int numerator, int denominator, juce::String& error)
{
    const auto midiFile = build(parts, tempoBpm, numerator, denominator);

    // Into a file next to it first, so a failed write leaves the old one whole.
    juce::TemporaryFile temporary(target);

    {
        juce::FileOutputStream output(temporary.getFile());

        if (! output.openedOk())
        {
            error = TRANS("The file could not be written: ") + output.getStatus().getErrorMessage();
            return false;
        }

        if (! midiFile.writeTo(output, 1))
        {
            error = TRANS("The MIDI file could not be written.");
            return false;
        }

        output.flush();

        if (output.getStatus().failed())
        {
            error = TRANS("The file could not be written: ") + output.getStatus().getErrorMessage();
            return false;
        }
    }

    if (! temporary.overwriteTargetFileWithTemporary())
    {
        error = TRANS("The file could not be written: ") + target.getFullPathName();
        return false;
    }

    return true;
}

juce::Array<MidiNote> flattenPlacements(const std::vector<PatternPlacement>& placements,
                                        const std::function<juce::Array<MidiNote>(int patternIndex)>& notesOfPattern)
{
    juce::Array<MidiNote> result;

    for (const auto& placement : placements)
    {
        if (placement.muted)
            continue;

        const auto windowStart = placement.sourceOffsetBeats;
        const auto windowEnd = placement.sourceOffsetBeats + placement.lengthBeats;
        const auto shift = placement.startBeat - placement.sourceOffsetBeats;

        for (auto note : notesOfPattern(placement.patternIndex))
        {
            const auto start = note.startBeat;
            const auto end = note.startBeat + note.lengthBeats;

            if (note.muted || start >= windowEnd || end <= windowStart)
                continue;

            // Cut at the placement's edges, as playback does.
            const auto clippedStart = juce::jmax(start, windowStart);
            const auto clippedEnd = juce::jmin(end, windowEnd);

            note.startBeat = clippedStart + shift;
            note.lengthBeats = clippedEnd - clippedStart;
            note.chordGroupId = -1;
            result.add(note);
        }
    }

    sortNotes(result);
    return result;
}

} // namespace djr::MidiFileIO
