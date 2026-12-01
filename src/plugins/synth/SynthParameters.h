#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>

namespace djr::synth
{

/** Every control the synth has.

    The order is the order a host sees, and automation lanes are saved by that
    number: new entries go at the end, and none is ever moved or removed.
*/
enum ParamIndex
{
    osc1Wave = 0, osc1Octave, osc1Semi, osc1Fine, osc1Width, osc1Level,
    osc2Wave, osc2Octave, osc2Semi, osc2Fine, osc2Width, osc2Level,
    unisonVoices, unisonDetune, unisonSpread,
    subLevel, noiseLevel,
    filterType, filterCutoff, filterResonance, filterDrive, filterEnvAmount, filterKeyTrack,
    ampAttack, ampDecay, ampSustain, ampRelease,
    modAttack, modDecay, modSustain, modRelease,
    lfo1Shape, lfo1Rate, lfo1Amount, lfo1Target,
    lfo2Shape, lfo2Rate, lfo2Amount, lfo2Target,
    voiceMode, glideTime, bendRange, velocityAmount, drift,
    chorusMix, chorusRate,
    delayTime, delayFeedback, delayMix,
    reverbSize, reverbMix,
    masterVolume,
    numParams
};

enum class Wave { sine, triangle, saw, pulse };
enum class FilterKind { low24, low12, band, high };
enum class LfoShape { sine, triangle, saw, square, random };
enum class LfoTarget { pitch, cutoff, width, volume, pan };
enum class VoiceMode { poly, mono, legato };

/** What one parameter is: its range, how its knob travels, how it is written. */
struct ParamInfo
{
    enum class Unit { plain, percent, hertz, milliseconds, cents, semitones, octaves, decibels, choice };

    /** Saved in projects and presets: never renamed. */
    const char* id;
    const char* name;
    Unit unit;
    float minimum;
    float maximum;
    float defaultValue;
    /** Where the middle of the knob lands, for the ranges the ear hears
        logarithmically. Zero for an even travel.
    */
    float centre;
    /** Whole numbers only. */
    bool stepped;
    /** The names of a choice, separated by '|'. */
    const char* choices;
};

const ParamInfo& getParamInfo(int index);
/** The parameter with this id, or -1 for one this version does not know. */
int findParam(const juce::String& id);

float toNormalised(int index, float value) noexcept;
float fromNormalised(int index, float normalised) noexcept;
/** A value the way the panel shows it: "440 Hz", "1.20 kHz", "-12 ct". */
juce::String describeValue(int index, float value);

/** One of the synth's parameters as a host sees it. */
class Parameter final : public juce::HostedAudioProcessorParameter
{
public:
    explicit Parameter(int index);

    /** In the parameter's own units. Read by the audio thread every block. */
    float get() const noexcept { return value.load(std::memory_order_relaxed); }
    void set(float newValue) noexcept;

    juce::String getParameterID() const override;
    float getValue() const override;
    void setValue(float normalised) override;
    float getDefaultValue() const override;
    juce::String getName(int maximumLength) const override;
    juce::String getLabel() const override;
    juce::String getText(float normalised, int maximumLength) const override;
    float getValueForText(const juce::String& text) const override;
    int getNumSteps() const override;
    bool isDiscrete() const override;
    juce::StringArray getAllValueStrings() const override;

private:
    const int paramIndex;
    std::atomic<float> value;
};

/** A complete sound: every parameter, in its own units. */
using Values = std::array<float, numParams>;

Values getDefaultValues();

} // namespace djr::synth
