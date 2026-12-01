#include "SynthParameters.h"

#include <cmath>

namespace djr::synth
{

namespace
{
    using Unit = ParamInfo::Unit;

    constexpr const char* waves = "Sine|Triangle|Saw|Pulse";
    constexpr const char* lfoShapes = "Sine|Triangle|Saw|Square|Random";
    constexpr const char* lfoTargets = "Pitch|Cutoff|Width|Volume|Pan";

    constexpr std::array<ParamInfo, numParams> table { {
        { "osc1.wave",    "Osc 1 Wave",    Unit::choice,    0.0f, 3.0f, 2.0f, 0.0f, true, waves },
        { "osc1.octave",  "Osc 1 Octave",  Unit::octaves,   -3.0f, 3.0f, 0.0f, 0.0f, true, nullptr },
        { "osc1.semi",    "Osc 1 Semi",    Unit::semitones, -12.0f, 12.0f, 0.0f, 0.0f, true, nullptr },
        { "osc1.fine",    "Osc 1 Fine",    Unit::cents,     -50.0f, 50.0f, 0.0f, 0.0f, false, nullptr },
        { "osc1.width",   "Osc 1 Width",   Unit::percent,   0.05f, 0.95f, 0.5f, 0.0f, false, nullptr },
        { "osc1.level",   "Osc 1 Level",   Unit::percent,   0.0f, 1.0f, 0.8f, 0.0f, false, nullptr },

        { "osc2.wave",    "Osc 2 Wave",    Unit::choice,    0.0f, 3.0f, 2.0f, 0.0f, true, waves },
        { "osc2.octave",  "Osc 2 Octave",  Unit::octaves,   -3.0f, 3.0f, 0.0f, 0.0f, true, nullptr },
        { "osc2.semi",    "Osc 2 Semi",    Unit::semitones, -12.0f, 12.0f, 0.0f, 0.0f, true, nullptr },
        { "osc2.fine",    "Osc 2 Fine",    Unit::cents,     -50.0f, 50.0f, 7.0f, 0.0f, false, nullptr },
        { "osc2.width",   "Osc 2 Width",   Unit::percent,   0.05f, 0.95f, 0.5f, 0.0f, false, nullptr },
        { "osc2.level",   "Osc 2 Level",   Unit::percent,   0.0f, 1.0f, 0.5f, 0.0f, false, nullptr },

        { "unison.voices", "Unison Voices", Unit::plain,    1.0f, 7.0f, 1.0f, 0.0f, true, nullptr },
        { "unison.detune", "Unison Detune", Unit::cents,    0.0f, 60.0f, 14.0f, 18.0f, false, nullptr },
        { "unison.spread", "Unison Spread", Unit::percent,  0.0f, 1.0f, 0.7f, 0.0f, false, nullptr },

        { "sub.level",    "Sub Level",     Unit::percent,   0.0f, 1.0f, 0.0f, 0.0f, false, nullptr },
        { "noise.level",  "Noise Level",   Unit::percent,   0.0f, 1.0f, 0.0f, 0.0f, false, nullptr },

        { "filter.type",  "Filter Type",   Unit::choice,    0.0f, 3.0f, 0.0f, 0.0f, true, "LP 24|LP 12|Band|High" },
        { "filter.cutoff", "Cutoff",       Unit::hertz,     20.0f, 20000.0f, 6000.0f, 800.0f, false, nullptr },
        { "filter.reso",  "Resonance",     Unit::percent,   0.0f, 1.0f, 0.15f, 0.0f, false, nullptr },
        { "filter.drive", "Drive",         Unit::percent,   0.0f, 1.0f, 0.0f, 0.0f, false, nullptr },
        { "filter.env",   "Filter Env",    Unit::percent,   -1.0f, 1.0f, 0.0f, 0.0f, false, nullptr },
        { "filter.key",   "Key Track",     Unit::percent,   0.0f, 1.0f, 0.3f, 0.0f, false, nullptr },

        { "amp.attack",   "Amp Attack",    Unit::milliseconds, 1.0f, 8000.0f, 4.0f, 350.0f, false, nullptr },
        { "amp.decay",    "Amp Decay",     Unit::milliseconds, 5.0f, 10000.0f, 600.0f, 700.0f, false, nullptr },
        { "amp.sustain",  "Amp Sustain",   Unit::percent,   0.0f, 1.0f, 0.8f, 0.0f, false, nullptr },
        { "amp.release",  "Amp Release",   Unit::milliseconds, 5.0f, 10000.0f, 250.0f, 700.0f, false, nullptr },

        { "mod.attack",   "Mod Attack",    Unit::milliseconds, 1.0f, 8000.0f, 2.0f, 350.0f, false, nullptr },
        { "mod.decay",    "Mod Decay",     Unit::milliseconds, 5.0f, 10000.0f, 500.0f, 700.0f, false, nullptr },
        { "mod.sustain",  "Mod Sustain",   Unit::percent,   0.0f, 1.0f, 0.0f, 0.0f, false, nullptr },
        { "mod.release",  "Mod Release",   Unit::milliseconds, 5.0f, 10000.0f, 300.0f, 700.0f, false, nullptr },

        { "lfo1.shape",   "LFO 1 Shape",   Unit::choice,    0.0f, 4.0f, 0.0f, 0.0f, true, lfoShapes },
        { "lfo1.rate",    "LFO 1 Rate",    Unit::hertz,     0.05f, 20.0f, 4.5f, 2.0f, false, nullptr },
        { "lfo1.amount",  "LFO 1 Amount",  Unit::percent,   -1.0f, 1.0f, 0.0f, 0.0f, false, nullptr },
        { "lfo1.target",  "LFO 1 Target",  Unit::choice,    0.0f, 4.0f, 0.0f, 0.0f, true, lfoTargets },

        { "lfo2.shape",   "LFO 2 Shape",   Unit::choice,    0.0f, 4.0f, 0.0f, 0.0f, true, lfoShapes },
        { "lfo2.rate",    "LFO 2 Rate",    Unit::hertz,     0.05f, 20.0f, 0.4f, 2.0f, false, nullptr },
        { "lfo2.amount",  "LFO 2 Amount",  Unit::percent,   -1.0f, 1.0f, 0.0f, 0.0f, false, nullptr },
        { "lfo2.target",  "LFO 2 Target",  Unit::choice,    0.0f, 4.0f, 1.0f, 0.0f, true, lfoTargets },

        { "voice.mode",   "Voice Mode",    Unit::choice,    0.0f, 2.0f, 0.0f, 0.0f, true, "Poly|Mono|Legato" },
        { "voice.glide",  "Glide",         Unit::milliseconds, 0.0f, 2000.0f, 0.0f, 200.0f, false, nullptr },
        { "voice.bend",   "Bend Range",    Unit::semitones, 1.0f, 24.0f, 2.0f, 0.0f, true, nullptr },
        { "voice.velocity", "Velocity",    Unit::percent,   0.0f, 1.0f, 0.7f, 0.0f, false, nullptr },
        { "voice.drift",  "Drift",         Unit::percent,   0.0f, 1.0f, 0.1f, 0.0f, false, nullptr },

        { "chorus.mix",   "Chorus Mix",    Unit::percent,   0.0f, 1.0f, 0.0f, 0.0f, false, nullptr },
        { "chorus.rate",  "Chorus Rate",   Unit::hertz,     0.05f, 5.0f, 0.6f, 0.8f, false, nullptr },

        { "delay.time",   "Delay Time",    Unit::milliseconds, 20.0f, 1500.0f, 375.0f, 350.0f, false, nullptr },
        { "delay.feedback", "Delay Feedback", Unit::percent, 0.0f, 0.92f, 0.35f, 0.0f, false, nullptr },
        { "delay.mix",    "Delay Mix",     Unit::percent,   0.0f, 1.0f, 0.0f, 0.0f, false, nullptr },

        { "reverb.size",  "Reverb Size",   Unit::percent,   0.0f, 1.0f, 0.5f, 0.0f, false, nullptr },
        { "reverb.mix",   "Reverb Mix",    Unit::percent,   0.0f, 1.0f, 0.0f, 0.0f, false, nullptr },

        { "master.volume", "Volume",       Unit::decibels,  -48.0f, 12.0f, 0.0f, -6.0f, false, nullptr },
    } };

    /** The exponent that puts `centre` in the middle of the knob's travel. */
    float skewFor(const ParamInfo& info) noexcept
    {
        if (juce::exactlyEqual(info.centre, 0.0f) && info.unit != Unit::decibels)
            return 1.0f;

        return std::log(0.5f) / std::log((info.centre - info.minimum) / (info.maximum - info.minimum));
    }

    /** Worked out once: the audio thread converts automation through these. */
    const std::array<float, numParams>& skews() noexcept
    {
        static const auto computed = []
        {
            std::array<float, numParams> result {};

            for (size_t i = 0; i < result.size(); ++i)
                result[i] = skewFor(table[i]);

            return result;
        }();

        return computed;
    }

    float clampToRange(const ParamInfo& info, float value) noexcept
    {
        // A file can hold anything, and a NaN let into the filter never leaves.
        if (! std::isfinite(value))
            return info.defaultValue;

        value = juce::jlimit(info.minimum, info.maximum, value);
        return info.stepped ? std::round(value) : value;
    }
}

const ParamInfo& getParamInfo(int index)
{
    return table[static_cast<size_t>(juce::jlimit(0, numParams - 1, index))];
}

int findParam(const juce::String& id)
{
    for (int i = 0; i < numParams; ++i)
        if (id == table[static_cast<size_t>(i)].id)
            return i;

    return -1;
}

float toNormalised(int index, float value) noexcept
{
    const auto& info = table[static_cast<size_t>(index)];
    const auto proportion = (clampToRange(info, value) - info.minimum) / (info.maximum - info.minimum);
    const auto skew = skews()[static_cast<size_t>(index)];
    return juce::approximatelyEqual(skew, 1.0f) ? proportion : std::pow(proportion, skew);
}

float fromNormalised(int index, float normalised) noexcept
{
    const auto& info = table[static_cast<size_t>(index)];
    auto proportion = juce::jlimit(0.0f, 1.0f, normalised);
    const auto skew = skews()[static_cast<size_t>(index)];

    if (! juce::approximatelyEqual(skew, 1.0f))
        proportion = std::pow(proportion, 1.0f / skew);

    return clampToRange(info, info.minimum + proportion * (info.maximum - info.minimum));
}

juce::String describeValue(int index, float value)
{
    const auto& info = getParamInfo(index);

    switch (info.unit)
    {
        case Unit::percent:
            return juce::String(juce::roundToInt(value * 100.0f)) + " %";

        case Unit::hertz:
            if (value >= 1000.0f)
                return juce::String(value / 1000.0f, 2) + " kHz";
            return juce::String(value, value < 10.0f ? 2 : 0) + " Hz";

        case Unit::milliseconds:
            if (value >= 1000.0f)
                return juce::String(value / 1000.0f, 2) + " s";
            return juce::String(value, value < 10.0f ? 1 : 0) + " ms";

        case Unit::cents:
            return juce::String(juce::roundToInt(value)) + " ct";

        case Unit::semitones:
            return juce::String(juce::roundToInt(value)) + " st";

        case Unit::octaves:
            return juce::String(value > 0.0f ? "+" : "") + juce::String(juce::roundToInt(value)) + " oct";

        case Unit::decibels:
            return juce::String(value, 1) + " dB";

        case Unit::choice:
            return juce::StringArray::fromTokens(info.choices, "|", "")[juce::roundToInt(value)];

        case Unit::plain:
            break;
    }

    return info.stepped ? juce::String(juce::roundToInt(value)) : juce::String(value, 2);
}

//==============================================================================
Parameter::Parameter(int index)
    : paramIndex(index), value(getParamInfo(index).defaultValue)
{
}

void Parameter::set(float newValue) noexcept
{
    value.store(clampToRange(getParamInfo(paramIndex), newValue), std::memory_order_relaxed);
}

juce::String Parameter::getParameterID() const { return getParamInfo(paramIndex).id; }
float Parameter::getValue() const { return toNormalised(paramIndex, get()); }
void Parameter::setValue(float normalised) { set(fromNormalised(paramIndex, normalised)); }
float Parameter::getDefaultValue() const { return toNormalised(paramIndex, getParamInfo(paramIndex).defaultValue); }

juce::String Parameter::getName(int maximumLength) const
{
    return juce::String(getParamInfo(paramIndex).name).substring(0, maximumLength);
}

// The value text carries its own unit, which changes with the value.
juce::String Parameter::getLabel() const { return {}; }

juce::String Parameter::getText(float normalised, int maximumLength) const
{
    const auto text = describeValue(paramIndex, fromNormalised(paramIndex, normalised));
    return maximumLength > 0 ? text.substring(0, maximumLength) : text;
}

float Parameter::getValueForText(const juce::String& text) const
{
    const auto& info = getParamInfo(paramIndex);

    if (info.unit == Unit::choice)
    {
        const auto index = juce::StringArray::fromTokens(info.choices, "|", "").indexOf(text.trim(), true);
        return toNormalised(paramIndex, index >= 0 ? static_cast<float>(index) : info.defaultValue);
    }

    auto typed = text.getFloatValue();

    if (info.unit == Unit::percent)
        typed /= 100.0f;
    else if (info.unit == Unit::hertz && text.containsIgnoreCase("k"))
        typed *= 1000.0f;
    else if (info.unit == Unit::milliseconds && text.containsIgnoreCase("s") && ! text.containsIgnoreCase("ms"))
        typed *= 1000.0f;

    return toNormalised(paramIndex, typed);
}

int Parameter::getNumSteps() const
{
    const auto& info = getParamInfo(paramIndex);
    return info.stepped ? juce::roundToInt(info.maximum - info.minimum) + 1
                        : juce::AudioProcessor::getDefaultNumParameterSteps();
}

bool Parameter::isDiscrete() const
{
    return getParamInfo(paramIndex).stepped;
}

juce::StringArray Parameter::getAllValueStrings() const
{
    const auto& info = getParamInfo(paramIndex);
    return info.unit == Unit::choice ? juce::StringArray::fromTokens(info.choices, "|", "") : juce::StringArray();
}

Values getDefaultValues()
{
    Values values {};

    for (size_t i = 0; i < values.size(); ++i)
        values[i] = table[i].defaultValue;

    return values;
}

} // namespace djr::synth
