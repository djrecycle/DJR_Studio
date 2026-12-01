#include "SynthPresets.h"

#include <algorithm>

namespace djr::synth
{

namespace
{
    constexpr const char* valuesTag = "Values";
    constexpr const char* presetTag = "DJRSynthPreset";
    constexpr const char* fileExtension = ".djrsynth";
    constexpr const char* userCategory = "User";

    constexpr auto sine = 0.0f, tri = 1.0f, saw = 2.0f, pulse = 3.0f;
    constexpr auto lp24 = 0.0f, lp12 = 1.0f, band = 2.0f, high = 3.0f;
    constexpr auto toPitch = 0.0f, toCutoff = 1.0f, toWidth = 2.0f, toVolume = 3.0f, toPan = 4.0f;
    constexpr auto mono = 1.0f, legato = 2.0f;
    constexpr auto randomShape = 4.0f, squareShape = 3.0f, triShape = 1.0f;

    /** Built from the differences to the default sound. */
    Preset make(const char* category, const char* name,
                std::initializer_list<std::pair<ParamIndex, float>> changes)
    {
        Preset preset;
        preset.category = category;
        preset.name = name;
        preset.values = getDefaultValues();

        for (const auto& [index, value] : changes)
            preset.values[static_cast<size_t>(index)] = value;

        return preset;
    }

    std::vector<Preset> buildFactoryPresets()
    {
        std::vector<Preset> list;

        list.push_back(make("Init", "Init Saw", {}));

        // Bass ---------------------------------------------------------------
        list.push_back(make("Bass", "Lo-Fi Round Bass", {
            { osc1Wave, tri }, { osc1Octave, -1 }, { osc1Level, 0.9f }, { osc2Wave, sine }, { osc2Octave, -1 },
            { osc2Level, 0.35f }, { subLevel, 0.25f }, { filterCutoff, 620 }, { filterResonance, 0.1f },
            { filterEnvAmount, 0.15f }, { modDecay, 220 }, { ampDecay, 900 }, { ampSustain, 0.65f },
            { ampRelease, 140 }, { filterDrive, 0.35f }, { drift, 0.35f }, { masterVolume, 2 } }));
        list.push_back(make("Bass", "Sub Floor", {
            { osc1Wave, sine }, { osc1Octave, -1 }, { osc1Level, 0.7f }, { osc2Level, 0 }, { subLevel, 0.55f },
            { filterCutoff, 1500 }, { filterDrive, 0.45f }, { ampAttack, 6 }, { ampRelease, 120 },
            { voiceMode, legato }, { glideTime, 60 }, { masterVolume, 5 } }));
        list.push_back(make("Bass", "Analog Pluck Bass", {
            { osc1Octave, -1 }, { osc2Wave, pulse }, { osc2Octave, -1 }, { osc2Fine, -6 }, { osc2Level, 0.6f },
            { filterCutoff, 240 }, { filterResonance, 0.35f }, { filterEnvAmount, 0.55f }, { modDecay, 260 },
            { ampDecay, 420 }, { ampSustain, 0.25f }, { ampRelease, 110 }, { filterDrive, 0.3f }, { masterVolume, 11 } }));
        list.push_back(make("Bass", "Acid Line", {
            { osc1Wave, saw }, { osc1Octave, -1 }, { osc2Level, 0 }, { filterCutoff, 260 }, { filterResonance, 0.82f },
            { filterEnvAmount, 0.5f }, { modDecay, 240 }, { filterDrive, 0.55f }, { ampDecay, 500 },
            { ampSustain, 0.6f }, { ampRelease, 60 }, { voiceMode, legato }, { glideTime, 70 }, { masterVolume, 9 } }));
        list.push_back(make("Bass", "Reese", {
            { osc1Octave, -1 }, { osc2Octave, -1 }, { osc1Fine, -14 }, { osc2Fine, 14 }, { osc2Level, 0.8f },
            { unisonVoices, 3 }, { unisonDetune, 20 }, { unisonSpread, 0.4f }, { subLevel, 0.4f },
            { filterCutoff, 900 }, { filterResonance, 0.2f }, { lfo2Rate, 0.25f }, { lfo2Amount, 0.3f },
            { lfo2Target, toCutoff }, { voiceMode, mono }, { glideTime, 40 }, { filterDrive, 0.3f }, { masterVolume, 4.5f } }));
        list.push_back(make("Bass", "Wobble", {
            { osc1Octave, -1 }, { osc2Wave, pulse }, { osc2Octave, -1 }, { osc2Level, 0.7f }, { subLevel, 0.4f },
            { filterCutoff, 420 }, { filterResonance, 0.5f }, { lfo1Rate, 3 }, { lfo1Amount, 0.6f },
            { lfo1Target, toCutoff }, { filterDrive, 0.5f }, { voiceMode, legato }, { glideTime, 50 }, { masterVolume, 5 } }));

        // Keys ---------------------------------------------------------------
        list.push_back(make("Keys", "Dusty Keys", {
            { osc1Wave, tri }, { osc1Level, 0.8f }, { osc2Wave, sine }, { osc2Octave, 1 }, { osc2Fine, 4 },
            { osc2Level, 0.22f }, { filterCutoff, 1500 }, { filterEnvAmount, 0.2f }, { modDecay, 500 },
            { ampDecay, 1600 }, { ampSustain, 0.25f }, { ampRelease, 320 }, { drift, 0.6f }, { filterDrive, 0.3f },
            { noiseLevel, 0.012f }, { lfo1Rate, 4.6f }, { lfo1Amount, 0.18f }, { lfo1Target, toVolume },
            { chorusMix, 0.35f }, { reverbMix, 0.18f }, { masterVolume, 5 } }));
        list.push_back(make("Keys", "Electric Tine", {
            { osc1Wave, sine }, { osc1Level, 0.9f }, { osc2Wave, sine }, { osc2Octave, 3 }, { osc2Level, 0.08f },
            { filterCutoff, 3200 }, { filterEnvAmount, 0.15f }, { modDecay, 350 }, { ampDecay, 2400 },
            { ampSustain, 0.1f }, { ampRelease, 380 }, { filterDrive, 0.4f }, { lfo1Rate, 5 }, { lfo1Amount, 0.35f },
            { lfo1Target, toPan }, { chorusMix, 0.25f }, { reverbMix, 0.15f }, { masterVolume, 5 } }));
        list.push_back(make("Keys", "Soft Organ", {
            { osc1Wave, sine }, { osc1Level, 0.7f }, { osc2Wave, sine }, { osc2Octave, 1 }, { osc2Semi, 7 },
            { osc2Fine, 0 }, { osc2Level, 0.28f }, { subLevel, 0.4f }, { filterCutoff, 5000 }, { ampAttack, 8 },
            { ampSustain, 1 }, { ampRelease, 80 }, { lfo1Rate, 6.2f }, { lfo1Amount, 0.07f }, { lfo1Target, toPitch },
            { chorusMix, 0.5f }, { chorusRate, 1.4f }, { reverbMix, 0.15f }, { velocityAmount, 0.2f }, { masterVolume, -4 } }));
        list.push_back(make("Keys", "Clav Bite", {
            { osc1Wave, pulse }, { osc1Width, 0.18f }, { osc2Wave, pulse }, { osc2Width, 0.82f }, { osc2Level, 0.4f },
            { osc2Octave, 1 }, { filterType, band }, { filterCutoff, 1300 }, { filterResonance, 0.25f },
            { filterEnvAmount, 0.25f }, { modDecay, 160 }, { ampDecay, 700 }, { ampSustain, 0.15f },
            { ampRelease, 90 }, { filterDrive, 0.4f }, { masterVolume, 11 } }));

        // Pad ----------------------------------------------------------------
        list.push_back(make("Pad", "Warm Tape Pad", {
            { osc2Octave, 0 }, { osc2Fine, 9 }, { osc2Level, 0.7f }, { unisonVoices, 3 }, { unisonDetune, 16 },
            { unisonSpread, 0.9f }, { filterCutoff, 900 }, { filterEnvAmount, 0.12f }, { modAttack, 900 },
            { modSustain, 0.7f }, { ampAttack, 650 }, { ampDecay, 2000 }, { ampSustain, 0.85f }, { ampRelease, 1800 },
            { drift, 0.7f }, { chorusMix, 0.45f }, { reverbMix, 0.35f }, { reverbSize, 0.7f }, { masterVolume, -2 } }));
        list.push_back(make("Pad", "Rainy Window", {
            { osc1Wave, tri }, { osc2Wave, saw }, { osc2Level, 0.35f }, { osc2Octave, 1 }, { noiseLevel, 0.05f },
            { unisonVoices, 2 }, { unisonDetune, 12 }, { filterCutoff, 750 }, { lfo2Rate, 0.12f },
            { lfo2Amount, 0.25f }, { lfo2Target, toCutoff }, { ampAttack, 1200 }, { ampSustain, 0.9f },
            { ampRelease, 2600 }, { drift, 0.8f }, { delayMix, 0.2f }, { delayTime, 520 }, { reverbMix, 0.5f },
            { reverbSize, 0.85f }, { masterVolume, -1 } }));
        list.push_back(make("Pad", "Pulse Drift", {
            { osc1Wave, pulse }, { osc2Wave, pulse }, { osc2Fine, -8 }, { osc2Level, 0.7f }, { lfo1Rate, 0.35f },
            { lfo1Amount, 0.7f }, { lfo1Target, toWidth }, { lfo1Shape, triShape }, { filterCutoff, 1600 },
            { ampAttack, 500 }, { ampRelease, 1400 }, { chorusMix, 0.4f }, { reverbMix, 0.3f }, { masterVolume, -4 } }));
        list.push_back(make("Pad", "Super Wide", {
            { unisonVoices, 7 }, { unisonDetune, 22 }, { unisonSpread, 1 }, { osc2Octave, -1 }, { osc2Level, 0.45f },
            { filterCutoff, 4200 }, { ampAttack, 180 }, { ampRelease, 900 }, { reverbMix, 0.3f }, { reverbSize, 0.7f }, { masterVolume, -1 } }));
        list.push_back(make("Pad", "Glass Choir", {
            { osc1Wave, sine }, { osc2Wave, tri }, { osc2Octave, 1 }, { osc2Level, 0.4f }, { unisonVoices, 4 },
            { unisonDetune, 18 }, { unisonSpread, 1 }, { filterType, lp12 }, { filterCutoff, 2600 },
            { ampAttack, 800 }, { ampRelease, 2200 }, { lfo1Rate, 5 }, { lfo1Amount, 0.08f }, { lfo1Target, toPitch },
            { chorusMix, 0.5f }, { reverbMix, 0.45f }, { reverbSize, 0.9f }, { masterVolume, -0.5f } }));

        // Lead ---------------------------------------------------------------
        list.push_back(make("Lead", "Smooth Solo", {
            { osc1Wave, saw }, { osc2Wave, pulse }, { osc2Fine, 5 }, { osc2Level, 0.4f }, { filterCutoff, 2200 },
            { filterResonance, 0.25f }, { filterEnvAmount, 0.15f }, { voiceMode, legato }, { glideTime, 90 },
            { lfo1Rate, 5.2f }, { lfo1Amount, 0.1f }, { lfo1Target, toPitch }, { delayMix, 0.22f }, { reverbMix, 0.18f },
            { ampRelease, 180 }, { masterVolume, 4.5f } }));
        list.push_back(make("Lead", "Super Saw Lead", {
            { unisonVoices, 7 }, { unisonDetune, 26 }, { unisonSpread, 0.9f }, { osc2Octave, 1 }, { osc2Level, 0.35f },
            { filterCutoff, 9000 }, { ampAttack, 3 }, { ampRelease, 260 }, { delayMix, 0.18f }, { reverbMix, 0.25f }, { masterVolume, 6 } }));
        list.push_back(make("Lead", "Whistle", {
            { osc1Wave, sine }, { osc1Octave, 1 }, { osc2Level, 0 }, { noiseLevel, 0.03f }, { filterCutoff, 5000 },
            { ampAttack, 40 }, { ampRelease, 160 }, { voiceMode, legato }, { glideTime, 110 }, { lfo1Rate, 5 },
            { lfo1Amount, 0.13f }, { lfo1Target, toPitch }, { delayMix, 0.25f }, { reverbMix, 0.3f }, { masterVolume, 5 } }));
        list.push_back(make("Lead", "Square Hero", {
            { osc1Wave, pulse }, { osc2Wave, pulse }, { osc2Octave, -1 }, { osc2Width, 0.3f }, { osc2Level, 0.5f },
            { filterCutoff, 3400 }, { filterResonance, 0.2f }, { filterDrive, 0.35f }, { voiceMode, mono },
            { glideTime, 45 }, { delayMix, 0.2f }, { ampRelease, 120 }, { masterVolume, 4.5f } }));

        // Pluck --------------------------------------------------------------
        list.push_back(make("Pluck", "Soft Mallet", {
            { osc1Wave, sine }, { osc2Wave, sine }, { osc2Octave, 2 }, { osc2Level, 0.15f }, { filterCutoff, 3000 },
            { ampDecay, 700 }, { ampSustain, 0 }, { ampRelease, 420 }, { delayMix, 0.15f }, { reverbMix, 0.3f },
            { drift, 0.4f }, { masterVolume, 4 } }));
        list.push_back(make("Pluck", "Night Pluck", {
            { osc2Fine, 8 }, { osc2Level, 0.6f }, { filterCutoff, 480 }, { filterResonance, 0.3f },
            { filterEnvAmount, 0.5f }, { modDecay, 300 }, { ampDecay, 600 }, { ampSustain, 0 }, { ampRelease, 350 },
            { delayMix, 0.3f }, { delayTime, 375 }, { delayFeedback, 0.45f }, { reverbMix, 0.25f } }));
        list.push_back(make("Pluck", "Chip Arp", {
            { osc1Wave, pulse }, { osc1Width, 0.25f }, { osc2Level, 0 }, { filterCutoff, 12000 }, { ampDecay, 260 },
            { ampSustain, 0.1f }, { ampRelease, 70 }, { drift, 0 }, { masterVolume, 2.5f } }));
        list.push_back(make("Pluck", "Bell Drop", {
            { osc1Wave, sine }, { osc1Octave, 1 }, { osc2Wave, sine }, { osc2Octave, 3 }, { osc2Semi, 7 },
            { osc2Level, 0.2f }, { filterCutoff, 14000 }, { ampDecay, 2600 }, { ampSustain, 0 }, { ampRelease, 1800 },
            { chorusMix, 0.2f }, { reverbMix, 0.4f }, { reverbSize, 0.8f }, { masterVolume, 1.5f } }));

        // Effects ------------------------------------------------------------
        list.push_back(make("FX", "Vinyl Wow", {
            { osc1Wave, tri }, { osc2Wave, tri }, { osc2Fine, 12 }, { osc2Level, 0.6f }, { noiseLevel, 0.04f },
            { lfo2Rate, 0.55f }, { lfo2Amount, 0.15f }, { lfo2Target, toPitch }, { drift, 1 }, { filterType, band },
            { filterCutoff, 1100 }, { ampAttack, 60 }, { ampRelease, 700 }, { reverbMix, 0.25f }, { masterVolume, 10 } }));
        list.push_back(make("FX", "Riser Noise", {
            { osc1Level, 0.1f }, { osc2Level, 0 }, { noiseLevel, 0.8f }, { filterType, band }, { filterCutoff, 300 },
            { filterResonance, 0.5f }, { filterEnvAmount, 0.8f }, { modAttack, 5000 }, { modSustain, 1 },
            { ampAttack, 3000 }, { ampSustain, 1 }, { ampRelease, 600 }, { reverbMix, 0.35f }, { masterVolume, 12 } }));
        list.push_back(make("FX", "Robot Steps", {
            { osc1Wave, pulse }, { osc2Level, 0.3f }, { filterCutoff, 900 }, { filterResonance, 0.65f },
            { lfo1Shape, randomShape }, { lfo1Rate, 8 }, { lfo1Amount, 0.7f }, { lfo1Target, toCutoff },
            { lfo2Shape, squareShape }, { lfo2Rate, 4 }, { lfo2Amount, 0.6f }, { lfo2Target, toVolume },
            { delayMix, 0.25f }, { delayTime, 250 } }));
        list.push_back(make("FX", "Air Swell", {
            { osc1Level, 0.35f }, { osc2Level, 0.3f }, { noiseLevel, 0.25f }, { unisonVoices, 5 }, { unisonDetune, 30 },
            { unisonSpread, 1 }, { filterType, high }, { filterCutoff, 1200 }, { ampAttack, 1500 }, { ampRelease, 3000 },
            { reverbMix, 0.6f }, { reverbSize, 0.95f }, { masterVolume, 6 } }));

        juce::ignoreUnused(lp24);
        return list;
    }
}

const std::vector<Preset>& getFactoryPresets()
{
    static const auto presets = buildFactoryPresets();
    return presets;
}

std::unique_ptr<juce::XmlElement> valuesToXml(const Values& values)
{
    auto xml = std::make_unique<juce::XmlElement>(valuesTag);

    for (int i = 0; i < numParams; ++i)
    {
        auto* child = xml->createNewChildElement("Param");
        child->setAttribute("id", getParamInfo(i).id);
        child->setAttribute("value", static_cast<double>(values[static_cast<size_t>(i)]));
    }

    return xml;
}

Values valuesFromXml(const juce::XmlElement& xml)
{
    auto values = getDefaultValues();

    for (auto* child : xml.getChildWithTagNameIterator("Param"))
    {
        const auto index = findParam(child->getStringAttribute("id"));

        if (index < 0 || ! child->hasAttribute("value"))
            continue;

        const auto& info = getParamInfo(index);
        const auto value = static_cast<float>(child->getDoubleAttribute("value"));

        if (std::isfinite(value))
            values[static_cast<size_t>(index)] = juce::jlimit(info.minimum, info.maximum, value);
    }

    return values;
}

std::vector<Preset> loadUserPresets(const juce::File& folder)
{
    std::vector<Preset> presets;

    for (const auto& file : folder.findChildFiles(juce::File::findFiles, false, juce::String("*") + fileExtension))
    {
        const auto xml = juce::parseXML(file);

        if (xml == nullptr || ! xml->hasTagName(presetTag))
            continue;

        const auto* values = xml->getChildByName(valuesTag);

        if (values == nullptr)
            continue;

        Preset preset;
        preset.name = xml->getStringAttribute("name", file.getFileNameWithoutExtension());
        preset.category = userCategory;
        preset.values = valuesFromXml(*values);
        preset.file = file;
        presets.push_back(std::move(preset));
    }

    std::sort(presets.begin(), presets.end(),
              [] (const Preset& a, const Preset& b) { return a.name.compareNatural(b.name) < 0; });
    return presets;
}

juce::File saveUserPreset(const juce::File& folder, const juce::String& name, const Values& values)
{
    const auto trimmed = name.trim();
    const auto fileName = juce::File::createLegalFileName(trimmed);

    // A name of nothing but dots would be a hidden file, or the folder itself.
    if (fileName.isEmpty() || fileName.startsWithChar('.') || ! folder.createDirectory())
        return {};

    juce::XmlElement xml(presetTag);
    xml.setAttribute("name", trimmed);
    xml.addChildElement(valuesToXml(values).release());

    const auto file = folder.getChildFile(fileName + fileExtension);
    return xml.writeTo(file) ? file : juce::File();
}

} // namespace djr::synth
