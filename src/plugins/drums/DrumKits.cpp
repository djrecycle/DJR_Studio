#include "DrumKits.h"

#include <juce_audio_formats/juce_audio_formats.h>

namespace djr::drums
{

namespace
{
    constexpr std::array<const char*, 6> fields { "tune", "decay", "tone", "level", "pan", "blend" };

    float& field(PadSettings& pad, size_t index)
    {
        switch (index)
        {
            case 0: return pad.tune;
            case 1: return pad.decay;
            case 2: return pad.tone;
            case 3: return pad.levelDb;
            case 4: return pad.pan;
            default: return pad.blend;
        }
    }

    /** One pad as {tune, decay, tone, level, pan}: how the kits below are written. */
    struct P { float tune, decay, tone, level, pan; };

    Settings make(std::initializer_list<P> pads, float masterDb, float velocity)
    {
        Settings settings;
        auto voice = 0;

        for (const auto& p : pads)
            settings.pads[static_cast<size_t>(voice++)] = { p.tune, p.decay, p.tone, p.level, p.pan, 1.0f };

        settings.masterDb = masterDb;
        settings.velocitySensitivity = velocity;
        return settings;
    }

    // Pads in voice order: kick, rim, snare, clap, closed hat, open hat,
    // low/mid/high tom, crash, ride, percussion, crash 2.
    std::vector<Kit> buildFactoryKits()
    {
        std::vector<Kit> kits;

        kits.push_back({ "Standard", Settings {}, {}, {} });

        // Played-sounding: a deeper kick with less beater, more snare wires,
        // longer cymbals, and spread across the stereo as a drummer sits.
        kits.push_back({ "Acoustic-ish", make({
            { -2.0f, 1.3f, 0.30f,  0.0f,  0.00f },
            {  0.0f, 1.0f, 0.50f, -3.0f, -0.10f },
            {  0.0f, 1.25f, 0.65f, 0.0f, -0.10f },
            {  0.0f, 1.0f, 0.45f, -4.0f,  0.10f },
            {  0.0f, 1.0f, 0.45f, -4.0f, -0.35f },
            {  0.0f, 1.4f, 0.45f, -4.0f, -0.35f },
            { -1.0f, 1.45f, 0.40f, 0.0f,  0.35f },
            {  0.0f, 1.35f, 0.40f, 0.0f,  0.10f },
            {  0.0f, 1.3f, 0.40f,  0.0f, -0.15f },
            {  0.0f, 1.5f, 0.45f, -3.0f, -0.45f },
            {  0.0f, 1.3f, 0.40f, -3.0f,  0.45f },
            {  0.0f, 1.0f, 0.50f, -6.0f,  0.20f },
            { -1.0f, 1.6f, 0.45f, -3.0f,  0.25f },
        }, 0.0f, 0.85f), {}, {} });

        // Soft and dusty: everything darker, a little lower, the hats pulled
        // back, and less difference between a soft hit and a hard one.
        kits.push_back({ "Lo-fi / Hip-hop", make({
            { -3.0f, 1.2f, 0.20f,  0.0f,  0.00f },
            { -2.0f, 0.9f, 0.30f, -4.0f,  0.00f },
            { -2.0f, 0.8f, 0.30f, -1.0f,  0.00f },
            { -2.0f, 1.0f, 0.25f, -2.0f,  0.00f },
            { -1.0f, 0.8f, 0.15f, -6.0f, -0.15f },
            { -1.0f, 0.8f, 0.15f, -6.0f, -0.15f },
            { -2.0f, 1.1f, 0.30f, -2.0f,  0.20f },
            { -2.0f, 1.1f, 0.30f, -2.0f,  0.05f },
            { -2.0f, 1.1f, 0.30f, -2.0f, -0.10f },
            { -2.0f, 1.0f, 0.20f, -5.0f, -0.30f },
            { -2.0f, 1.0f, 0.25f, -5.0f,  0.30f },
            { -1.0f, 1.0f, 0.30f, -6.0f,  0.10f },
            { -3.0f, 1.1f, 0.20f, -5.0f,  0.20f },
        }, 0.0f, 0.6f), {}, {} });

        // Tight and bright: a punchy kick with a sharp click, a wide clap,
        // short crisp hats and synth-like toms.
        kits.push_back({ "Electronic / House", make({
            {  1.0f, 0.9f, 0.80f,  1.0f,  0.00f },
            {  2.0f, 0.8f, 0.70f, -3.0f,  0.10f },
            {  1.0f, 0.7f, 0.70f, -1.0f,  0.00f },
            {  0.0f, 1.2f, 0.65f,  0.0f,  0.00f },
            {  0.0f, 0.7f, 0.85f, -3.0f,  0.20f },
            {  0.0f, 0.9f, 0.80f, -3.0f,  0.20f },
            {  3.0f, 0.7f, 0.60f, -1.0f,  0.25f },
            {  3.0f, 0.7f, 0.60f, -1.0f,  0.00f },
            {  3.0f, 0.7f, 0.60f, -1.0f, -0.25f },
            {  0.0f, 1.0f, 0.70f, -4.0f, -0.30f },
            {  0.0f, 0.9f, 0.75f, -4.0f,  0.30f },
            {  2.0f, 0.9f, 0.70f, -4.0f, -0.20f },
            {  0.0f, 1.1f, 0.75f, -4.0f,  0.25f },
        }, 0.0f, 0.5f), {}, {} });

        return kits;
    }

    juce::String fileNameFor(const juce::String& name)
    {
        return juce::File::createLegalFileName(name.trim()) + kitFileExtension;
    }
}

const std::vector<Kit>& getFactoryKits()
{
    static const auto kits = buildFactoryKits();
    return kits;
}

std::unique_ptr<juce::XmlElement> settingsToXml(const Settings& settings)
{
    auto xml = std::make_unique<juce::XmlElement>("Kit");
    auto copy = settings;

    for (int voice = 0; voice < numVoices; ++voice)
        for (size_t f = 0; f < fields.size(); ++f)
            xml->setAttribute(juce::String(voiceId(voice)) + "_" + fields[f], static_cast<double>(field(copy.pads[static_cast<size_t>(voice)], f)));

    xml->setAttribute("kitVolume", static_cast<double>(settings.masterDb));
    xml->setAttribute("velocity", static_cast<double>(settings.velocitySensitivity));
    return xml;
}

Settings settingsFromXml(const juce::XmlElement& xml)
{
    Settings settings;

    for (int voice = 0; voice < numVoices; ++voice)
    {
        for (size_t f = 0; f < fields.size(); ++f)
        {
            auto& value = field(settings.pads[static_cast<size_t>(voice)], f);
            value = static_cast<float>(xml.getDoubleAttribute(juce::String(voiceId(voice)) + "_" + fields[f], value));
        }
    }

    settings.masterDb = static_cast<float>(xml.getDoubleAttribute("kitVolume", settings.masterDb));
    settings.velocitySensitivity = static_cast<float>(xml.getDoubleAttribute("velocity", settings.velocitySensitivity));
    return settings;
}

std::vector<Kit> loadUserKits(const juce::File& folder)
{
    std::vector<Kit> kits;

    for (const auto& file : folder.findChildFiles(juce::File::findFiles, false, juce::String("*") + kitFileExtension))
    {
        const auto xml = juce::XmlDocument::parse(file);

        if (xml == nullptr || ! xml->hasTagName("DJRDrumsKit"))
            continue;

        const auto* values = xml->getChildByName("Kit");

        if (values == nullptr)
            continue;

        kits.push_back({ xml->getStringAttribute("name", file.getFileNameWithoutExtension()), settingsFromXml(*values),
                         samplesFromXml(xml->getChildByName("Samples")), file });
    }

    std::sort(kits.begin(), kits.end(), [] (const Kit& a, const Kit& b) { return a.name.compareNatural(b.name) < 0; });
    return kits;
}

std::unique_ptr<juce::XmlElement> samplesToXml(const SampleFiles& samples)
{
    auto xml = std::make_unique<juce::XmlElement>("Samples");

    for (int voice = 0; voice < numVoices; ++voice)
    {
        if (samples[static_cast<size_t>(voice)] == juce::File())
            continue;

        auto* entry = xml->createNewChildElement("Sample");
        entry->setAttribute("voice", voiceId(voice));
        entry->setAttribute("file", samples[static_cast<size_t>(voice)].getFullPathName());
    }

    return xml;
}

SampleFiles samplesFromXml(const juce::XmlElement* xml)
{
    SampleFiles samples {};

    if (xml == nullptr || ! xml->hasTagName("Samples"))
        return samples;

    for (const auto* entry : xml->getChildWithTagNameIterator("Sample"))
    {
        const auto id = entry->getStringAttribute("voice");
        const auto path = entry->getStringAttribute("file");

        if (path.isEmpty() || ! juce::File::isAbsolutePath(path))
            continue;

        for (int voice = 0; voice < numVoices; ++voice)
            if (id == voiceId(voice))
                samples[static_cast<size_t>(voice)] = juce::File(path);
    }

    return samples;
}

std::unique_ptr<Sample> readSampleFile(const juce::File& file, juce::String& error)
{
    if (! file.existsAsFile())
    {
        error = TRANS("The file is not there: ") + file.getFullPathName();
        return nullptr;
    }

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));

    // By what is in it, when its name says otherwise: some kits carry AIFF
    // files called .wav.
    if (reader == nullptr)
        if (auto stream = file.createInputStream())
            reader.reset(formats.createReaderFor(std::unique_ptr<juce::InputStream>(std::move(stream))));

    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->numChannels == 0 || reader->lengthInSamples <= 1)
    {
        error = TRANS("Not an audio file this can read: ") + file.getFileName();
        return nullptr;
    }

    const auto channels = static_cast<int>(juce::jmin(2u, reader->numChannels));
    const auto length = static_cast<int>(juce::jmin(reader->lengthInSamples,
                                                    static_cast<juce::int64>(reader->sampleRate * maxSampleSeconds)));
    auto sample = std::make_unique<Sample>();
    sample->sampleRate = reader->sampleRate;
    sample->audio.setSize(channels, length);

    if (! reader->read(&sample->audio, 0, length, 0, true, channels > 1))
    {
        error = TRANS("The file could not be read: ") + file.getFileName();
        return nullptr;
    }

    error.clear();
    return sample;
}

juce::File saveUserKit(const juce::File& folder, const juce::String& name, const Settings& settings, const SampleFiles& samples)
{
    const auto trimmed = name.trim();

    if (trimmed.isEmpty() || juce::File::createLegalFileName(trimmed).isEmpty() || ! folder.createDirectory())
        return {};

    juce::XmlElement document("DJRDrumsKit");
    document.setAttribute("name", trimmed);
    document.setAttribute("version", 1);
    document.addChildElement(settingsToXml(settings).release());
    document.addChildElement(samplesToXml(samples).release());

    const auto file = folder.getChildFile(fileNameFor(trimmed));
    return document.writeTo(file) ? file : juce::File();
}

} // namespace djr::drums
