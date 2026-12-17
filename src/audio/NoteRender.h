#pragma once

#include "NoteMap.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>

namespace djr
{

/** What the note editor has done to one note. Neutral as constructed: a note
    nobody touched renders as it was sung. */
struct NoteEdit
{
    /** Semitones up (or, below 0, down), fractional: 0.26 moves a note 26
        cents. */
    double pitchShift = 0.0;

    bool isNeutral() const noexcept { return std::abs(pitchShift) < 1.0e-6; }
};

/** Plays the audio again with each note's edit applied.

    The pitch is moved by TD-PSOLA: the audio is cut into grains one period
    long, each centred on a pitch mark, and laid back down closer together for
    a higher note or further apart for a lower one. Each grain keeps its own
    shape, so the voice keeps its colour - its formants - instead of turning
    into a chipmunk, and the vibrato and drift it was sung with come along.
    Written out here rather than pulled in: the libraries that do this are GPL
    and this project is MIT.

    Only the notes that were edited are touched, a little either side of them;
    everything else is the source, sample for sample.
*/
namespace NoteRender
{
    /** One mark per period of the pitched parts of [first, first + length),
        each on that period's strongest peak, in source samples. Where the
        track heard no pitch there are none. */
    std::vector<double> findPitchMarks(const juce::AudioBuffer<float>& source, const NoteMap& map, int first, int length);

    /** The source with `edits` applied - one for each of `map`'s notes, as
        many as there are, the rest left alone. The same length and channels
        as the source. */
    juce::AudioBuffer<float> render(const juce::AudioBuffer<float>& source, const NoteMap& map, const std::vector<NoteEdit>& edits);

    /** Whether any of `edits` changes anything. */
    bool changesAnything(const std::vector<NoteEdit>& edits);
}

} // namespace djr
