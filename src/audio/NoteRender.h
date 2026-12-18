#pragma once

#include "NoteMap.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <memory>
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

/** What becomes of a session's note edits when the project is closed. */
enum class NoteKeepChoice
{
    /** The user is asked, track by track. */
    ask,
    /** The audio as it was sung is saved beside the project, so the notes
        can still be moved next time. */
    keepEditable,
    /** The edits become the audio, and the original is let go of. */
    applyEdits
};

/** One Audio Editor's note editing: the audio the notes were read from, kept
    untouched so every edit is rendered from it rather than from the result of
    the one before, and what has been done to each note.

    Owned by the plugin, so it outlives the editor window, and shared with
    that window while it is open. Everything is on the message thread.
*/
struct NoteSession
{
    /** The whole of the clip's audio as it was when the notes were read. */
    std::shared_ptr<const juce::AudioBuffer<float>> original;
    double sampleRate = 0.0;
    /** The notes read from `original`. Null for a session brought back from a
        project: it is read again, from `original`, the first time it is
        needed. */
    std::shared_ptr<const NoteMap> map;
    NoteDetection detection = NoteDetection::melodic;
    /** What was read: [firstSample, firstSample + numSamples) of `original`. */
    int firstSample = 0;
    int numSamples = 0;
    /** One for each of `map`'s notes. */
    std::vector<NoteEdit> edits;
    /** A brought-back session's edits until its notes are read again: where
        each edited note started, in samples, and its edit. */
    std::vector<std::pair<double, NoteEdit>> savedEdits;
    /** The clip audio the edits were rendered into. The session belongs to
        the clip while the clip still plays exactly that. */
    std::weak_ptr<const juce::AudioBuffer<float>> rendered;
    /** Not cleared with the rest: it is the project's answer, not the
        session's. */
    NoteKeepChoice keepChoice = NoteKeepChoice::ask;

    bool isActive() const noexcept { return original != nullptr; }
    /** Whether any note has been changed. */
    bool hasEdits() const;
    /** Whether this session's audio is what `clipAudio` is: the original, or
        what the edits rendered from it. */
    bool belongsTo(const std::shared_ptr<const juce::AudioBuffer<float>>& clipAudio) const;
    /** Forgets the audio and the edits - the choice stays. */
    void clear();

    /** The edits matched up again with notes read afresh from the same
        audio: each saved edit goes to the note that starts nearest it, within
        `toleranceSamples`. */
    static std::vector<NoteEdit> matchSavedEdits(const NoteMap& map, const std::vector<std::pair<double, NoteEdit>>& saved,
                                                 double toleranceSamples);

    /** <NoteSession> with how it was read and the edits, by note start. The
        audio is not in it: that goes in a file the caller names. */
    std::unique_ptr<juce::XmlElement> toXml() const;
    /** Reads back what toXml() wrote, the audio aside. */
    void restoreFromXml(const juce::XmlElement& xml);

    static juce::String choiceToId(NoteKeepChoice choice);
    static NoteKeepChoice choiceFromId(const juce::String& id);
};

} // namespace djr
