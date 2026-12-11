#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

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

    /** The strongest periodicity between 40 Hz and 2 kHz.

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

    /** Slowest and fastest the tempo search will answer with. Outside this the
        result is folded in half or doubled, which is the honest way to handle a
        pattern that is the same at both.
    */
    constexpr double minimumBpm = 60.0;
    constexpr double maximumBpm = 200.0;
}

} // namespace djr
