#pragma once

#include "AudioAnalysis.h"

#include <juce_core/juce_core.h>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace djr
{

/** How the note editor reads a piece of audio. Only one line at a time is
    ever read: a chord comes out as its strongest note, never as its parts. */
enum class NoteDetection
{
    /** A voice, a bass, a lead: one pitched note at a time. */
    melodic,
    /** Tuned drums, toms, an 808: short hits that still have a pitch. Not yet. */
    percussivePitched,
    /** Drums and loops: where each hit is and how loud, no pitch. */
    percussive,
    /** A whole mix. Not yet. */
    universal
};

namespace NoteDetections
{
    juce::String getName(NoteDetection detection);
    /** What it is saved as: "melodic", "percussive"... */
    juce::String toId(NoteDetection detection);
    NoteDetection fromId(const juce::String& id, NoteDetection fallback);
    /** Whether the note editor can read audio this way yet. */
    bool isAvailable(NoteDetection detection);
}

/** The notes the note editor found in a stretch of audio, with the pitch and
    level it followed to find them - the curve drawn inside each note.

    Positions are in samples of the source the audio was read from, so they
    line up with the waveform; the track's own frames count from
    `firstSample`.
*/
struct NoteMap
{
    struct Note
    {
        /** Source samples. */
        double start = 0.0;
        double length = 0.0;
        /** MIDI pitch as sung, fractional: 69.08 is A4 eight cents sharp.
            Below 0 for a hit that has no pitch. */
        float pitch = -1.0f;
        /** 0 to 1, its loudest moment against the loudest in the audio. */
        float level = 0.0f;
        /** The frames of the track it covers. */
        int firstFrame = 0;
        int numFrames = 0;

        double end() const noexcept { return start + length; }
        bool isPitched() const noexcept { return pitch >= 0.0f; }
    };

    NoteDetection detection = NoteDetection::melodic;
    double sampleRate = 0.0;
    /** What was read: source samples [firstSample, firstSample + numSamples). */
    int firstSample = 0;
    int numSamples = 0;
    AudioAnalysis::PitchTrack track;
    std::vector<Note> notes;
    /** The key the notes lean towards, or tonic -1 when none stood out. */
    AudioAnalysis::Key key;

    /** Where frame `frame` is heard, in source samples. */
    double timeOfFrame(int frame) const noexcept { return firstSample + track.timeOfFrame(frame); }
    /** The note sounding at `sample`, or -1. */
    int noteAt(double sample) const;
};

/** Reads the notes in source samples [first, first + length) of `audio`.

    Long audio takes seconds, so `progress` is told how far it has got, 0 to
    1, and can stop it by answering false: what comes back then is null, as
    it is when there was nothing to read.
*/
std::unique_ptr<NoteMap> analyseNotes(const juce::AudioBuffer<float>& audio, int first, int length, double sampleRate,
                                      NoteDetection detection, const AudioAnalysis::Progress& progress = {});

/** analyseNotes on a thread of its own, so the window stays alive while a
    song is read.

    The audio is shared, not copied: a buffer an edit has replaced is still
    the one being read, and is kept alive until the reading is done. The
    result is handed over on the message thread, unless the job was deleted
    first, in which case nothing is called at all.
*/
class NoteAnalysisJob final : private juce::Thread
{
public:
    /** Null when it was cancelled or found nothing to read. */
    using Done = std::function<void(std::unique_ptr<NoteMap>)>;

    NoteAnalysisJob(std::shared_ptr<const juce::AudioBuffer<float>> audio, int first, int length, double sampleRate,
                    NoteDetection detection, Done onDone);
    /** Stops the reading, if it is still going, and waits for it. */
    ~NoteAnalysisJob() override;

    void start();
    /** Asks the reading to stop. Done is still called, with null. */
    void cancel();
    /** 0 to 1. */
    double getProgress() const noexcept { return progress.load(); }
    NoteDetection getDetection() const noexcept { return detection; }
    /** Seconds of audio being read. */
    double getSeconds() const noexcept { return sampleRate > 0.0 ? length / sampleRate : 0.0; }

private:
    void run() override;

    struct Handover
    {
        std::mutex lock;
        Done done;
    };

    std::shared_ptr<const juce::AudioBuffer<float>> audio;
    int first = 0, length = 0;
    double sampleRate = 0.0;
    NoteDetection detection;
    std::shared_ptr<Handover> handover;
    std::atomic<double> progress { 0.0 };
    std::atomic<bool> cancelled { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoteAnalysisJob)
};

} // namespace djr
