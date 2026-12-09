#pragma once

#include "MidiNote.h"
#include "audio/PatternPlacement.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <functional>
#include <vector>

namespace djr::MidiFileIO
{

/** One instrument's worth of notes: what a track of a .mid file holds on one
    channel, and what one MIDI track of a project turns into on export.
*/
struct Part
{
    juce::String name;
    /** 1-16. Channel 10 is the General MIDI drum channel. */
    int channel = 1;
    juce::Array<MidiNote> notes;

    bool isDrums() const noexcept { return channel == 10; }
};

/** What a .mid file holds, in beats - a beat is a quarter note, as everywhere
    else in DJR_Studio.
*/
struct Contents
{
    /** Only the parts that have notes, in the order the file has them. */
    juce::Array<Part> parts;
    /** The file's first tempo, or 0 when it gives none. */
    double tempoBpm = 0.0;
    /** The file's first time signature, or 0/0 when it gives none. */
    int numerator = 0;
    int denominator = 0;
};

/** Reads a Standard MIDI File. A track playing on more than one channel - a
    type 0 file holds a whole song in a single track - becomes one part per
    channel, so drums and bass do not end up in the same pattern.

    Fails, with a reason, on anything that is not a MIDI file, on SMPTE timed
    files (rare, and with no beats to map onto) and on a file without notes.
*/
bool read(juce::InputStream& input, Contents& contents, juce::String& error);
bool read(const juce::File& file, Contents& contents, juce::String& error);

/** Ticks per quarter note in the files this writes. */
constexpr int ticksPerQuarterNote = 960;

/** A type 1 file: a conductor track with the tempo and time signature, then one
    track per part. Muted notes are left out - they never sound.
*/
juce::MidiFile build(const juce::Array<Part>& parts, double tempoBpm, int numerator, int denominator);
bool write(const juce::File& file, const juce::Array<Part>& parts,
           double tempoBpm, int numerator, int denominator, juce::String& error);

/** The notes a track plays in song mode, laid out on the timeline: each placement
    contributes the slice of its pattern it covers, cut at its edges, the way
    MidiTrack plays it. Muted placements and muted notes are skipped.
*/
juce::Array<MidiNote> flattenPlacements(const std::vector<PatternPlacement>& placements,
                                        const std::function<juce::Array<MidiNote>(int patternIndex)>& notesOfPattern);

} // namespace djr::MidiFileIO
