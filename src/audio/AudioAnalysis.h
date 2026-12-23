#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <vector>
#include <functional>

namespace djr
{

/** Reading a tempo and a pitch out of audio that is already recorded.

    Both are guesses, and the code says so: they come back with a confidence and
    with zero when nothing convincing was found. A sampler that quietly reports
    120 BPM for a field recording of rain is worse than one that reports nothing.

    Message thread only. Neither of these is cheap enough for the audio thread
    and neither needs to be: they answer a question the reader just asked.
*/
namespace AudioAnalysis
{
    struct Pitch
    {
        /** Zero when nothing periodic enough was found. */
        double frequencyHz = 0.0;
        /** The nearest MIDI note, or -1 with no pitch. */
        int midiNote = -1;
        /** How far the note is from the frequency, in cents. Useful for saying
            "A3, fourteen cents sharp" rather than pretending it is exactly A3.
        */
        double centsOff = 0.0;
        /** 0 to 1. Below about a third the answer is not worth showing. */
        double confidence = 0.0;

        /** "A3", "F#2": the note's name as the piano roll writes it, or empty
            with no pitch.
        */
        juce::String getName() const;
    };

    /** The strongest periodicity between 40 Hz and 4.4 kHz, the top of a piano.

        Autocorrelation, on a window taken from the loudest part of the audio:
        the loudest part is the part most likely to be the note, and a window
        that lands in a gap finds the pitch of silence.
    */
    Pitch detectPitch(const juce::AudioBuffer<float>& audio, int numSamples, double sampleRate);

    struct Tempo
    {
        /** Zero when the audio had no beat worth reporting. */
        double bpm = 0.0;
        double confidence = 0.0;
    };

    /** A steady tempo and where its beats fall: a regular grid laid over the
        audio, not a list of every hit that was heard.
    */
    struct BeatGrid
    {
        /** Zero when the audio had no beat worth reporting. */
        double bpm = 0.0;
        /** 0 to 1, as for the others. */
        double confidence = 0.0;
        /** Samples from the start of the audio to its first beat. */
        double firstBeatSamples = 0.0;
        /** Samples from one beat to the next. */
        double beatLengthSamples = 0.0;
        /** How much of the audio, from its start, the grid keeps time with.
            All of it for music that holds a steady tempo; less for a live
            performance that drifts. */
        double reliableSamples = 0.0;
        /** Where that stretch begins: not always at the start, when the
            audio opens with a crowd or an intro with no beat to count. */
        double reliableStartSamples = 0.0;

        bool isValid() const noexcept { return bpm > 0.0 && beatLengthSamples > 0.0; }

        /** Where beat `index` falls, in samples from the start of the audio. */
        double getBeatPosition(int index) const noexcept { return firstBeatSamples + index * beatLengthSamples; }

        /** How many beats fall inside the first `numSamples`. */
        int countBeats(double numSamples) const noexcept;
    };

    /** The tempo and the beats of the audio, good to a tenth of a BPM when the
        music keeps time.

        An onset envelope - how much louder, and how much brighter, each five
        milliseconds is than the one before - is laid against grids of evenly
        spaced beats, and the tempo and starting point that put the grid on the
        loudest onsets win. The search narrows in stages, over longer and longer
        stretches, because a tempo wrong by a twentieth of a BPM drifts a whole
        beat off over a few minutes and a coarse search alone would not see
        the song's own pulse through that.

        Only the first ten minutes are listened to. Needs four seconds of audio.
    */
    BeatGrid detectBeats(const juce::AudioBuffer<float>& audio, int numSamples, double sampleRate);

    /** Where the audio starts something new - a drum hit, a plucked note, a
        syllable: the onsets, in samples from the start, in order. For cutting
        a loop into slices.

        The same onset envelope as detectBeats, then each peak that stands
        clear of its own surroundings (a half second either side) counts, no
        two closer than 60 milliseconds. `sensitivity` 0 to 1: low keeps only
        the hits that stand out plainly, high takes in softer ones too. The
        start of the audio is not listed; the caller adds it.
    */
    std::vector<double> detectSlices(const juce::AudioBuffer<float>& audio, int numSamples, double sampleRate,
                                     double sensitivity);

    /** One note heard in a single melodic line. */
    struct Note
    {
        /** Samples from the start of the audio. */
        double startSamples = 0.0;
        double lengthSamples = 0.0;
        /** MIDI note number, 60 the middle C. */
        int midi = 60;
        /** 0.3 to 1, from how loud it was against the loudest in the audio. */
        float velocity = 0.8f;
    };

    /** The notes of a single melodic line - a voice, a bass, a lead - as
        pitch, start and length. One note at a time: chords and busy mixes
        come out as whatever the strongest pitch was, which is rarely a tune.

        The pitch is followed every ten milliseconds (a normalised
        autocorrelation on a lowered-rate copy, 60 Hz to 1.2 kHz), smoothed, and
        cut into notes where it moves by more than a semitone, where it goes
        quiet, or where the level jumps again at the same pitch. Anything
        shorter than 60 ms is dropped.
    */
    std::vector<Note> detectNotes(const juce::AudioBuffer<float>& audio, int numSamples, double sampleRate);

    /** The pitch of a single melodic line, followed frame by frame: what
        detectNotes listens to before it cuts it into notes, kept for the note
        editor, which draws it.
    */
    struct PitchTrack
    {
        /** Source samples from one frame to the next. */
        double frameSamples = 0.0;
        /** Where frame 0 is heard, in samples from the start of the audio read.
            A frame looks ahead, so it hears a note a little before the note is
            there; this puts it back where the ear puts it. */
        double firstFrameSamples = 0.0;
        /** MIDI pitch, fractional - 69.5 is a quarter tone over A4 - smoothed
            so one stray frame does not show, and below 0 where nothing was
            pitched: silence, breath, a consonant. */
        std::vector<float> pitch;
        /** How loud each frame is, as an RMS amplitude. */
        std::vector<float> level;
        float loudest = 0.0f;

        int size() const noexcept { return static_cast<int>(level.size()); }
        double timeOfFrame(int frame) const noexcept { return firstFrameSamples + frame * frameSamples; }
    };

    /** Told how far a long analysis has got, 0 to 1, now and then; answers
        false to stop it. */
    using Progress = std::function<bool(double)>;

    /** Follows the pitch every ten milliseconds: a normalised autocorrelation
        on a lowered-rate copy, 60 Hz to 1.2 kHz. Without `followPitch` only
        the level is measured, every pitch left below 0, which is all a drum
        needs and a small part of the work.

        Comes back empty when told to stop, or when the audio is too short to
        follow.
    */
    PitchTrack trackPitch(const juce::AudioBuffer<float>& audio, int numSamples, double sampleRate,
                          const Progress& progress = {}, bool followPitch = true);

    /** One note found in a PitchTrack: frames, not samples, and its pitch as
        heard - the median over the note, fractional. */
    struct NoteSpan
    {
        int firstFrame = 0;
        int numFrames = 0;
        float pitch = 0.0f;
        float peakLevel = 0.0f;
    };

    /** Cuts a track into notes where the pitch moves by more than a semitone,
        where it goes quiet, or where the level jumps again at the same pitch.
        Anything shorter than 60 ms is dropped. */
    std::vector<NoteSpan> segmentNotes(const PitchTrack& track);

    /** The tempo between 60 and 200 BPM that best explains where the onsets are.

        The same search as detectBeats, with only the tempo kept.
    */
    Tempo detectTempo(const juce::AudioBuffer<float>& audio, int numSamples, double sampleRate);

    struct Key
    {
        /** 0 for C up to 11 for B, or -1 when no key stood out. */
        int tonic = -1;
        bool minor = false;
        /** How well the notes fit the key's profile, -1 to 1. Below about
            0.5 the audio is not tonal enough to say. */
        double confidence = 0.0;

        /** "A minor", "F# major", or empty with no key. */
        juce::String getName() const;
    };

    /** The major or minor key whose profile best matches how much of each
        pitch class the audio holds.

        The energy of every semitone from C2 to B6, measured frame by frame
        over at most the first 45 seconds, is folded into twelve pitch
        classes and compared with the Krumhansl-Kessler key profiles in all
        twelve keys - the key the notes lean towards, as a listener's ear
        would. A guess, like the others: relative major and minor share their
        notes and are easy to swap.
    */
    Key detectKey(const juce::AudioBuffer<float>& audio, int numSamples, double sampleRate);


    /** One stretch of the audio that holds a single chord. */
    constexpr double defaultChordChangePenalty = 0.7;

    struct ChordSegment
    {
        /** Samples from the start of the audio. */
        double startSamples = 0.0;
        double lengthSamples = 0.0;
        /** 0 for C up to 11 for B. */
        int root = 0;
        bool minor = false;
        /** 0 to 1: how closely the notes heard match a plain triad. */
        double confidence = 0.0;

        /** "C", "F#m", "Bbm": the root, with an "m" for minor. */
        juce::String getName() const;
    };

    /** The chords of the audio, in order, one segment for each time the
        chord changes.

        The energy of each semitone is measured frame by frame, folded into
        twelve pitch classes, and held against major and minor triads in all
        twelve roots. The bass is measured on its own as well and has a say in
        the root, because the notes above it often hold still while it moves:
        over a held Bb and F, Bb - Gm - Eb would otherwise all read as Bb.
        Each chord then starts on the bass hit nearest to where it changed,
        so the marks land on the beat rather than up to a frame off it.
        The best match for every frame is then chosen with a cost for
        changing, so a passing note does not read as a new chord and a chord
        is only called changed when the notes really moved. Only major
        and minor triads are named: a seventh or a suspended chord comes out as
        the triad it most resembles. Empty when the audio is not tonal enough
        to say. Looks at no more than the first ten minutes.

        `changePenalty` is that cost of changing, in the units of the match
        score (0 to 1 a frame): low and every shift in the notes becomes a new
        chord, high and only long, clear changes do. The default suits most
        music; the editor offers a few steps either side.
    */
    std::vector<ChordSegment> detectChords(const juce::AudioBuffer<float>& audio, int numSamples, double sampleRate,
                                           double changePenalty = defaultChordChangePenalty);

    /** Slowest and fastest the tempo search will answer with. Outside this the
        result is folded in half or doubled, which is the honest way to handle a
        pattern that is the same at both.
    */
    constexpr double minimumBpm = 60.0;
    constexpr double maximumBpm = 200.0;
}

} // namespace djr
