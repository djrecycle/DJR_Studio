#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <utility>
#include <vector>

/** The sample editor's processing tools, on a stretch of a buffer in place:
    amplify, fades, DC offset, declick, channel swap and mono, noise.

    Plain functions on samples - no clip, no undo, no threads - so an edit can
    be replayed over the original file exactly as it was first made, and each
    one tested on its own.
*/
namespace djr::SampleTools
{

/** Multiplies [first, first + length) by `gainDb` decibels. */
void amplify(juce::AudioBuffer<float>& audio, int first, int length, float gainDb);

enum class FadeShape
{
    linear,  ///< a straight ramp
    smooth   ///< an S - eases out of silence and into full level
};

/** Ramps [first, first + length) up from silence (fadeIn) or down to it. */
void fade(juce::AudioBuffer<float>& audio, int first, int length, bool fadeIn, FadeShape shape);

/** A curve over a stretch: (position, value) pairs, position 0 at the start
    of the stretch and 1 at its end, in order. Between two points the value
    runs straight; before the first and after the last it holds. Empty is
    "leave alone". */
using Envelope = std::vector<std::pair<double, float>>;

/** The curve's value at `position`, or `fallback` for an empty curve. */
float envelopeAt(const Envelope& envelope, double position, float fallback);
/** Whether the curve moves anything: a value other than `neutral` anywhere. */
bool envelopeChanges(const Envelope& envelope, float neutral);
/** Volume (a gain, 1 leaves the level) and pan (-1 left, 0 centre, 1 right)
    curves over [first, first + length). Pan turns the far side down and
    leaves the near side - a stereo balance, so a centred pan is no change at
    all; a mono buffer has nothing to pan and takes the volume alone. */
void applyEnvelope(juce::AudioBuffer<float>& audio, int first, int length, const Envelope& volume, const Envelope& pan);

/** Whether any channel's average over the stretch sits measurably off zero. */
bool hasDcOffset(const juce::AudioBuffer<float>& audio, int first, int length);
/** Moves each channel so its average over the stretch is zero. */
void removeDcOffset(juce::AudioBuffer<float>& audio, int first, int length);

/** How many clicks - a sample or a few that jump out of the wave around
    them - the stretch holds. */
int findClicks(const juce::AudioBuffer<float>& audio, int first, int length, double sampleRate);
/** Draws each click over with a curve joining the wave either side of it.
    Returns how many were repaired. */
int removeClicks(juce::AudioBuffer<float>& audio, int first, int length, double sampleRate);

/** Whether the first two channels differ anywhere in the stretch: whether a
    swap or a mono mix would change anything. */
bool channelsDiffer(const juce::AudioBuffer<float>& audio, int first, int length);
/** Left becomes right and right left. */
void swapChannels(juce::AudioBuffer<float>& audio, int first, int length);
/** Every channel becomes their average - the same sound, from the middle. */
void mixToMono(juce::AudioBuffer<float>& audio, int first, int length);

enum class NoiseColour
{
    white,  ///< equal energy at every frequency - a hiss
    pink    ///< equal energy in every octave - a softer rush
};

/** Fills the stretch with noise whose loudest sample is `levelDb`. The same
    `seed` makes the same noise, so a project replays it as it was. */
void fillNoise(juce::AudioBuffer<float>& audio, int first, int length, float levelDb, NoiseColour colour,
               juce::int64 seed);

/** The buffer at another sample rate, through a windowed sinc - for an
    export written at a rate other than the audio's own. */
juce::AudioBuffer<float> resample(const juce::AudioBuffer<float>& audio, double fromRate, double toRate);

/** Scales the whole buffer so its loudest sample sits at `peakDb`. Silence
    is left as it is. */
void normaliseTo(juce::AudioBuffer<float>& audio, float peakDb);

/** Writes the buffer to `file` in the format its extension names, at
    `bitDepth` (32 is float where the format has it) or the nearest depth the
    format can write; a format with no depths, Ogg, ignores it. Empty on
    success, else why not. */
juce::String writeAudioFile(const juce::AudioBuffer<float>& audio, double sampleRate, const juce::File& file,
                            juce::AudioFormatManager& formats, int bitDepth);

} // namespace djr::SampleTools
