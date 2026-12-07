#include "DrumsProcessor.h"

#include "ui/DrumsEditor.h"

namespace djr
{

namespace
{
    constexpr std::array<const char*, DrumsProcessor::numFields> fieldIds { "tune", "decay", "tone", "level", "pan" };
    constexpr std::array<const char*, DrumsProcessor::numFields> fieldNames { "Tune", "Decay", "Tone", "Level", "Pan" };

    juce::String withSign(float value, int decimals)
    {
        return (value > 0.0f ? "+" : "") + juce::String(value, decimals);
    }

    std::unique_ptr<juce::AudioParameterFloat> makeParameter(int index)
    {
        using Attributes = juce::AudioParameterFloatAttributes;
        const auto id = juce::ParameterID { DrumsProcessor::paramId(index), 1 };

        const auto faderText = [] (float v, int) { return v <= -59.9f ? juce::String("-inf dB") : withSign(v, 1) + " dB"; };
        const auto switchText = [] (float v, int) { return juce::String(v >= 0.5f ? "On" : "Off"); };

        if (index == DrumsProcessor::masterParam)
            return std::make_unique<juce::AudioParameterFloat>(id, "Kit Volume", juce::NormalisableRange<float>(-60.0f, 6.0f, 0.1f, 2.5f), 0.0f,
                Attributes().withLabel("dB").withStringFromValueFunction(faderText));

        if (index >= DrumsProcessor::firstBlendParam)
        {
            const auto voice = index - DrumsProcessor::firstBlendParam;
            // How much synthesis goes in with the sample: none at first, so a
            // sample is heard as it was recorded.
            return std::make_unique<juce::AudioParameterFloat>(id, juce::String(drums::voiceName(voice)) + " Mix",
                juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f,
                Attributes().withStringFromValueFunction([] (float v, int)
                {
                    if (v <= 0.0f) return juce::String("Sample");
                    if (v >= 1.0f) return juce::String("Synth");
                    return juce::String(juce::roundToInt(v * 100.0f)) + "% synth";
                }));
        }

        if (index == DrumsProcessor::masterMuteParam)
            return std::make_unique<juce::AudioParameterFloat>(id, "Master Mute", juce::NormalisableRange<float>(0.0f, 1.0f, 1.0f), 0.0f,
                Attributes().withStringFromValueFunction(switchText));

        if (index >= DrumsProcessor::firstMixParam && index < DrumsProcessor::masterMuteParam)
        {
            const auto channel = (index - DrumsProcessor::firstMixParam) / DrumsProcessor::numMixFields;
            const auto field = (index - DrumsProcessor::firstMixParam) % DrumsProcessor::numMixFields;
            const auto strip = juce::String("Mixer ") + drums::channelName(channel);

            switch (field)
            {
                case DrumsProcessor::mixLevel:
                    return std::make_unique<juce::AudioParameterFloat>(id, strip + " Level", juce::NormalisableRange<float>(-60.0f, 6.0f, 0.1f, 2.5f), 0.0f,
                        Attributes().withLabel("dB").withStringFromValueFunction(faderText));
                case DrumsProcessor::mixPan:
                    return std::make_unique<juce::AudioParameterFloat>(id, strip + " Pan", juce::NormalisableRange<float>(-1.0f, 1.0f, 0.01f), 0.0f,
                        Attributes().withStringFromValueFunction([] (float v, int)
                        {
                            const auto amount = juce::roundToInt(std::abs(v) * 100.0f);
                            return amount == 0 ? juce::String("C") : juce::String(v < 0.0f ? "L" : "R") + juce::String(amount);
                        }));
                default:
                    return std::make_unique<juce::AudioParameterFloat>(id, strip + (field == DrumsProcessor::mixMute ? " Mute" : " Solo"),
                        juce::NormalisableRange<float>(0.0f, 1.0f, 1.0f), 0.0f, Attributes().withStringFromValueFunction(switchText));
            }
        }

        if (index == DrumsProcessor::velocityParam)
            return std::make_unique<juce::AudioParameterFloat>(id, "Velocity", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.8f,
                Attributes().withStringFromValueFunction([] (float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; }));

        const auto voice = index / DrumsProcessor::numFields;
        const auto field = index % DrumsProcessor::numFields;
        const auto name = juce::String(drums::voiceName(voice)) + " " + fieldNames[static_cast<size_t>(field)];

        switch (field)
        {
            case DrumsProcessor::tune:
                return std::make_unique<juce::AudioParameterFloat>(id, name, juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
                    Attributes().withLabel("st").withStringFromValueFunction([] (float v, int) { return withSign(v, 1) + " st"; }));
            case DrumsProcessor::decay:
            {
                // A quarter to four times the voice's own length, at its own in the middle.
                juce::NormalisableRange<float> range(0.25f, 4.0f, 0.01f);
                range.setSkewForCentre(1.0f);
                return std::make_unique<juce::AudioParameterFloat>(id, name, range, 1.0f,
                    Attributes().withStringFromValueFunction([] (float v, int) { return juce::String(v, 2) + "x"; }));
            }
            case DrumsProcessor::tone:
                return std::make_unique<juce::AudioParameterFloat>(id, name, juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f,
                    Attributes().withStringFromValueFunction([] (float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; }));
            case DrumsProcessor::level:
                return std::make_unique<juce::AudioParameterFloat>(id, name, juce::NormalisableRange<float>(-40.0f, 6.0f, 0.1f), 0.0f,
                    Attributes().withLabel("dB").withStringFromValueFunction([] (float v, int)
                    {
                        return v <= -40.0f ? juce::String("Off") : withSign(v, 1) + " dB";
                    }));
            default:
                return std::make_unique<juce::AudioParameterFloat>(id, name, juce::NormalisableRange<float>(-1.0f, 1.0f, 0.01f), 0.0f,
                    Attributes().withStringFromValueFunction([] (float v, int)
                    {
                        const auto amount = juce::roundToInt(std::abs(v) * 100.0f);
                        return amount == 0 ? juce::String("C") : juce::String(v < 0.0f ? "L" : "R") + juce::String(amount);
                    }));
        }
    }
}

const char* const DrumsProcessor::identifier = "djr:builtin:drums";

juce::PluginDescription DrumsProcessor::getDescription()
{
    juce::PluginDescription description;
    description.name = "DJR Drums";
    description.descriptiveName = "Drum kit made in code";
    description.pluginFormatName = "DJR";
    description.category = "Built-in";
    description.manufacturerName = "DJR Studio";
    description.version = "1.0";
    description.fileOrIdentifier = identifier;
    description.isInstrument = true;
    description.numInputChannels = 0;
    description.numOutputChannels = 2;
    // Fixed, because it is written into every project that loads the plugin.
    description.uniqueId = 0x444A5244; // 'DJRD'
    description.deprecatedUid = description.uniqueId;
    return description;
}

bool DrumsProcessor::matches(const juce::PluginDescription& description)
{
    return description.fileOrIdentifier == identifier;
}

bool DrumsProcessor::isStarterFor(const juce::String& trackName)
{
    return trackName.trim().equalsIgnoreCase("Drums");
}

juce::File DrumsProcessor::getDefaultKitFolder()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("DJR_Studio").getChildFile("Presets").getChildFile("DJR Drums");
}

juce::String DrumsProcessor::paramId(int index)
{
    if (index == masterParam)
        return "kitVolume";

    if (index == velocityParam)
        return "velocity";

    if (index == masterMuteParam)
        return "masterMute";

    if (index >= firstBlendParam && index < numParams)
        return juce::String(drums::voiceId(index - firstBlendParam)) + "_synth";

    if (index >= firstMixParam && index < masterMuteParam)
    {
        static constexpr std::array<const char*, numMixFields> mixIds { "level", "pan", "mute", "solo" };
        const auto offset = index - firstMixParam;
        return juce::String("mix_") + drums::channelId(offset / numMixFields) + "_" + mixIds[static_cast<size_t>(offset % numMixFields)];
    }

    if (! juce::isPositiveAndBelow(index, masterParam))
        return {};

    return juce::String(drums::voiceId(index / numFields)) + "_" + fieldIds[static_cast<size_t>(index % numFields)];
}

DrumsProcessor::DrumsProcessor()
    : juce::AudioPluginInstance(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      kitFolder(getDefaultKitFolder())
{
    for (int i = 0; i < numParams; ++i)
    {
        auto parameter = makeParameter(i);
        params[static_cast<size_t>(i)] = parameter.get();
        addHostedParameter(std::move(parameter));
    }

    refreshKits();
    loadKit(0);
}

void DrumsProcessor::applySettings(const drums::Settings& settings)
{
    const auto set = [this] (int index, float value)
    {
        auto& parameter = *params[static_cast<size_t>(index)];
        parameter.setValueNotifyingHost(parameter.convertTo0to1(value));
    };

    for (int voice = 0; voice < drums::numVoices; ++voice)
    {
        const auto& pad = settings.pads[static_cast<size_t>(voice)];
        set(paramIndex(voice, tune), pad.tune);
        set(paramIndex(voice, decay), pad.decay);
        set(paramIndex(voice, tone), pad.tone);
        set(paramIndex(voice, level), pad.levelDb);
        set(paramIndex(voice, pan), pad.pan);
        set(blendParam(voice), 1.0f - pad.blend);
    }

    set(masterParam, settings.masterDb);
    set(velocityParam, settings.velocitySensitivity);
}

void DrumsProcessor::refreshKits()
{
    kits = drums::getFactoryKits();

    for (auto& kit : drums::loadUserKits(kitFolder))
        kits.push_back(std::move(kit));

    currentKit = -1;

    for (size_t i = 0; i < kits.size(); ++i)
        if (kits[i].name == kitName)
            currentKit = static_cast<int>(i);
}

bool DrumsProcessor::isKitModified() const
{
    // Read back through the knobs, so the comparison sees what they round to.
    const auto now = getSettings();
    const auto near = [] (float a, float b) { return std::abs(a - b) < 0.011f; };

    for (size_t voice = 0; voice < now.pads.size(); ++voice)
    {
        const auto& a = now.pads[voice];
        const auto& b = kitSettings.pads[voice];

        if (! near(a.tune, b.tune) || ! near(a.decay, b.decay) || ! near(a.tone, b.tone)
            || ! near(a.levelDb, b.levelDb) || ! near(a.pan, b.pan) || ! near(a.blend, b.blend))
            return true;
    }

    if (sampleFiles != kitSamples)
        return true;

    return ! near(now.masterDb, kitSettings.masterDb) || ! near(now.velocitySensitivity, kitSettings.velocitySensitivity);
}

void DrumsProcessor::loadKit(int index)
{
    if (! juce::isPositiveAndBelow(index, static_cast<int>(kits.size())))
        return;

    const auto kit = kits[static_cast<size_t>(index)];
    applySettings(kit.settings);
    applySamples(kit.samples);
    currentKit = index;
    kitName = kit.name;
    kitSettings = getSettings();
    kitSamples = kit.samples;
}

void DrumsProcessor::stepKit(int direction)
{
    if (kits.empty())
        return;

    const auto count = static_cast<int>(kits.size());
    const auto from = currentKit >= 0 ? currentKit : (direction > 0 ? -1 : 0);
    loadKit(((from + direction) % count + count) % count);
}

bool DrumsProcessor::saveKit(const juce::String& name)
{
    const auto trimmed = name.trim();

    // Saving again under the loaded kit's name updates it; landing on another
    // of the user's kits by accident must not cost them that kit.
    for (size_t i = 0; i < kits.size(); ++i)
        if (! kits[i].isFactory() && static_cast<int>(i) != currentKit && kits[i].name.equalsIgnoreCase(trimmed))
            return false;

    const auto file = drums::saveUserKit(kitFolder, trimmed, getSettings(), sampleFiles);

    if (file == juce::File())
        return false;

    kitName = trimmed;
    refreshKits();

    for (size_t i = 0; i < kits.size(); ++i)
        if (kits[i].file == file)
            currentKit = static_cast<int>(i);

    kitSettings = getSettings();
    kitSamples = sampleFiles;
    return true;
}

bool DrumsProcessor::deleteKit(int index)
{
    if (! juce::isPositiveAndBelow(index, static_cast<int>(kits.size())) || kits[static_cast<size_t>(index)].isFactory())
        return false;

    const auto file = kits[static_cast<size_t>(index)].file;

    if (! file.moveToTrash() && ! file.deleteFile())
        return false;

    refreshKits();
    return true;
}

void DrumsProcessor::setKitFolder(const juce::File& folder)
{
    kitFolder = folder;
    refreshKits();
}

juce::String DrumsProcessor::loadSample(int voice, const juce::File& file)
{
    if (! juce::isPositiveAndBelow(voice, static_cast<int>(drums::numVoices)))
        return TRANS("No such pad.");

    juce::String error;
    auto sample = drums::readSampleFile(file, error);

    if (sample == nullptr)
        return error;

    sampleFiles[static_cast<size_t>(voice)] = file;
    setSampleAudio(voice, std::move(sample));
    return {};
}

void DrumsProcessor::clearSample(int voice)
{
    if (! juce::isPositiveAndBelow(voice, static_cast<int>(drums::numVoices)))
        return;

    sampleFiles[static_cast<size_t>(voice)] = juce::File();
    setSampleAudio(voice, nullptr);
}

juce::File DrumsProcessor::getSampleFile(int voice) const
{
    return juce::isPositiveAndBelow(voice, static_cast<int>(drums::numVoices)) ? sampleFiles[static_cast<size_t>(voice)] : juce::File();
}

bool DrumsProcessor::hasSample(int voice) const noexcept
{
    return juce::isPositiveAndBelow(voice, static_cast<int>(drums::numVoices)) && sampleAudio[static_cast<size_t>(voice)] != nullptr;
}

bool DrumsProcessor::isSampleMissing(int voice) const noexcept
{
    return juce::isPositiveAndBelow(voice, static_cast<int>(drums::numVoices))
        && sampleFiles[static_cast<size_t>(voice)] != juce::File() && sampleAudio[static_cast<size_t>(voice)] == nullptr;
}

drums::ImportResult DrumsProcessor::importKit(const juce::File& source)
{
    auto result = drums::importKit(source, kitFolder.getChildFile("Samples"));

    if (result.countMatched() == 0)
    {
        if (result.error.isEmpty())
            result.error = TRANS("Nothing in it matched a drum.");

        return result;
    }

    const auto set = [this] (int index, float value)
    {
        auto& parameter = *params[static_cast<size_t>(index)];
        parameter.setValueNotifyingHost(parameter.convertTo0to1(value));
    };

    // Every file read first: one that is not audio after all leaves its drum
    // its own sound, and nothing changes when none of them is.
    std::array<std::unique_ptr<drums::Sample>, drums::numVoices> loaded;

    for (int voice = 0; voice < drums::numVoices; ++voice)
    {
        auto& file = result.samples[static_cast<size_t>(voice)];

        if (file == juce::File())
            continue;

        juce::String error;
        loaded[static_cast<size_t>(voice)] = drums::readSampleFile(file, error);

        if (loaded[static_cast<size_t>(voice)] == nullptr)
        {
            result.unreadable.add(juce::String(drums::voiceName(voice)) + ": " + file.getFileName());
            file = juce::File();
        }
    }

    if (result.countMatched() == 0)
    {
        result.error = TRANS("None of its files is audio DJR Drums can read.");
        return result;
    }

    for (int voice = 0; voice < drums::numVoices; ++voice)
    {
        if (result.samples[static_cast<size_t>(voice)] == juce::File())
            continue;

        set(blendParam(voice), 0.0f);
        set(paramIndex(voice, tune), result.tune[static_cast<size_t>(voice)]);
        set(paramIndex(voice, level), result.level[static_cast<size_t>(voice)]);
    }

    for (int voice = 0; voice < drums::numVoices; ++voice)
    {
        sampleFiles[static_cast<size_t>(voice)] = result.samples[static_cast<size_t>(voice)];
        setSampleAudio(voice, std::move(loaded[static_cast<size_t>(voice)]));
    }

    // Its own kit now, under the source's name: saved as one when the user says.
    kitName = result.name;
    currentKit = -1;
    kitSettings = getSettings();
    kitSamples = sampleFiles;
    return result;
}

juce::String DrumsProcessor::setImportedDrum(int voice, const juce::File& file, float tuneValue)
{
    if (! juce::isPositiveAndBelow(voice, static_cast<int>(drums::numVoices)))
        return TRANS("No such pad.");

    const auto wasUnchanged = currentKit < 0 && ! isKitModified();

    if (file == juce::File())
    {
        clearSample(voice);
    }
    else
    {
        if (const auto error = loadSample(voice, file); error.isNotEmpty())
            return error;

        const auto set = [this] (int index, float value)
        {
            auto& parameter = *params[static_cast<size_t>(index)];
            parameter.setValueNotifyingHost(parameter.convertTo0to1(value));
        };

        set(blendParam(voice), 0.0f);
        set(paramIndex(voice, tune), tuneValue);
    }

    // Still the kit as imported, only chosen differently.
    if (wasUnchanged)
    {
        kitSettings = getSettings();
        kitSamples = sampleFiles;
    }

    return {};
}

void DrumsProcessor::applySamples(const drums::SampleFiles& files)
{
    for (int voice = 0; voice < drums::numVoices; ++voice)
    {
        const auto& file = files[static_cast<size_t>(voice)];

        // Read again only what changed, or what could not be read before.
        if (file == sampleFiles[static_cast<size_t>(voice)] && (file == juce::File() || hasSample(voice)))
            continue;

        sampleFiles[static_cast<size_t>(voice)] = file;
        juce::String error;
        setSampleAudio(voice, file != juce::File() ? drums::readSampleFile(file, error) : nullptr);
    }
}

void DrumsProcessor::setSampleAudio(int voice, std::unique_ptr<drums::Sample> sample)
{
    auto& slot = sampleAudio[static_cast<size_t>(voice)];
    std::unique_ptr<drums::Sample> old;

    {
        const juce::SpinLock::ScopedLockType lock(sampleLock);
        engine.dropSample(slot.get());
        old = std::move(slot);
        slot = std::move(sample);
        samplePointers[static_cast<size_t>(voice)] = slot.get();
    }

    // Freed here, with the audio thread no longer able to reach it.
    old.reset();
    ++sampleVersion;
}

juce::AudioParameterFloat& DrumsProcessor::getParam(int index) noexcept
{
    return *params[static_cast<size_t>(juce::jlimit(0, numParams - 1, index))];
}

drums::Settings DrumsProcessor::getSettings() const noexcept
{
    drums::Settings settings;
    const auto value = [this] (int index) { return params[static_cast<size_t>(index)]->get(); };

    for (int voice = 0; voice < drums::numVoices; ++voice)
    {
        auto& pad = settings.pads[static_cast<size_t>(voice)];
        pad.tune = value(paramIndex(voice, tune));
        pad.decay = value(paramIndex(voice, decay));
        pad.tone = value(paramIndex(voice, tone));
        pad.levelDb = value(paramIndex(voice, level));
        pad.pan = value(paramIndex(voice, pan));
        pad.blend = 1.0f - value(blendParam(voice));
    }

    settings.masterDb = value(masterParam);
    settings.velocitySensitivity = value(velocityParam);

    for (int channel = 0; channel < drums::numChannels; ++channel)
    {
        auto& strip = settings.channels[static_cast<size_t>(channel)];
        strip.levelDb = value(mixParam(channel, mixLevel));
        strip.pan = value(mixParam(channel, mixPan));
        strip.mute = value(mixParam(channel, mixMute)) >= 0.5f;
        strip.solo = value(mixParam(channel, mixSolo)) >= 0.5f;
    }

    settings.masterMute = value(masterMuteParam) >= 0.5f;
    return settings;
}

void DrumsProcessor::fillInPluginDescription(juce::PluginDescription& description) const { description = getDescription(); }
const juce::String DrumsProcessor::getName() const { return "DJR Drums"; }

void DrumsProcessor::prepareToPlay(double sampleRate, int)
{
    preparedRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    engine.prepare(sampleRate);
    mergedMidi.ensureSize(4096);
}

void DrumsProcessor::startGroovePreview(const juce::String& grooveId, double bpm)
{
    const auto* groove = drums::findGroove(grooveId);

    if (groove == nullptr || groove->lengthBeats <= 0.0)
    {
        stopGroovePreview();
        return;
    }

    {
        const juce::SpinLock::ScopedLockType lock(previewLock);
        preview.hits = groove->hits;
        preview.lengthBeats = groove->lengthBeats;
        preview.bpm = juce::jlimit(20.0, 300.0, bpm > 0.0 ? bpm : groove->bpm);
        preview.active = true;
        previewBeat = 0.0;
    }

    previewPosition.store(0.0, std::memory_order_relaxed);
    previewingGroove = grooveId;
}

void DrumsProcessor::stopGroovePreview()
{
    {
        const juce::SpinLock::ScopedLockType lock(previewLock);
        preview.active = false;
    }

    previewingGroove = {};
}

void DrumsProcessor::renderPreview(juce::MidiBuffer& midi, int numSamples)
{
    const juce::SpinLock::ScopedTryLockType lock(previewLock);

    // Being changed this very moment: a block without it is not heard.
    if (! lock.isLocked() || ! preview.active || preview.lengthBeats <= 0.0 || numSamples <= 0)
        return;

    const auto beatsPerSample = preview.bpm / 60.0 / preparedRate;
    const auto blockBeats = numSamples * beatsPerSample;

    // Every hit whose time comes round inside this block, wrapping at the end.
    for (const auto& hit : preview.hits)
    {
        auto ahead = hit.beat - previewBeat;

        if (ahead < 0.0)
            ahead += preview.lengthBeats;

        if (ahead < blockBeats)
            midi.addEvent(juce::MidiMessage::noteOn(10, drums::noteForVoice(hit.voice), hit.velocity),
                          juce::jlimit(0, numSamples - 1, static_cast<int>(ahead / beatsPerSample)));
    }

    previewBeat = std::fmod(previewBeat + blockBeats, preview.lengthBeats);
    previewPosition.store(previewBeat, std::memory_order_relaxed);
}

void DrumsProcessor::hitPad(int voice, float velocity) noexcept
{
    if (juce::isPositiveAndBelow(voice, static_cast<int>(drums::numVoices)))
        pendingHits[static_cast<size_t>(voice)].store(juce::jlimit(0.01f, 1.0f, velocity), std::memory_order_release);
}

void DrumsProcessor::strikeFromPanel(int voice, float velocity)
{
    if (onPanelStrike)
        onPanelStrike(voice, velocity);
    else
        hitPad(voice, velocity);
}

juce::uint32 DrumsProcessor::getHitCount(int voice) const noexcept
{
    return juce::isPositiveAndBelow(voice, static_cast<int>(drums::numVoices))
               ? hitCounts[static_cast<size_t>(voice)].load(std::memory_order_acquire) : 0u;
}

float DrumsProcessor::getLastHitVelocity(int voice) const noexcept
{
    return juce::isPositiveAndBelow(voice, static_cast<int>(drums::numVoices))
               ? hitVelocities[static_cast<size_t>(voice)].load(std::memory_order_relaxed) : 0.0f;
}

void DrumsProcessor::releaseResources() { engine.reset(); }
void DrumsProcessor::reset() { engine.reset(); }

void DrumsProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    mergedMidi.clear();
    mergedMidi.addEvents(midi, 0, -1, 0);

    for (int voice = 0; voice < drums::numVoices; ++voice)
        if (const auto velocity = pendingHits[static_cast<size_t>(voice)].exchange(0.0f, std::memory_order_acquire); velocity > 0.0f)
            mergedMidi.addEvent(juce::MidiMessage::noteOn(10, drums::noteForVoice(voice), velocity), 0);

    renderPreview(mergedMidi, buffer.getNumSamples());

    // Told to the panel as they are played, whatever played them.
    for (const auto metadata : mergedMidi)
    {
        const auto message = metadata.getMessage();

        if (! message.isNoteOn())
            continue;

        if (const auto voice = drums::voiceForNote(message.getNoteNumber()); voice >= 0)
        {
            hitVelocities[static_cast<size_t>(voice)].store(message.getFloatVelocity(), std::memory_order_relaxed);
            hitCounts[static_cast<size_t>(voice)].fetch_add(1, std::memory_order_release);
        }
    }

    auto settings = getSettings();
    const juce::SpinLock::ScopedLockType lock(sampleLock);
    settings.samples = samplePointers;
    engine.process(buffer, mergedMidi, settings);
}

// The longest a cymbal rings at its longest decay, or a sample if longer.
double DrumsProcessor::getTailLengthSeconds() const
{
    auto longest = 12.0;

    for (const auto& sample : sampleAudio)
        if (sample != nullptr)
            longest = juce::jmax(longest, sample->lengthSeconds() * 2.0);

    return longest;
}
bool DrumsProcessor::acceptsMidi() const { return true; }
bool DrumsProcessor::producesMidi() const { return false; }

juce::AudioProcessorEditor* DrumsProcessor::createEditor() { return new DrumsEditor(*this); }
bool DrumsProcessor::hasEditor() const { return true; }

int DrumsProcessor::getNumPrograms() { return 1; }
int DrumsProcessor::getCurrentProgram() { return 0; }
void DrumsProcessor::setCurrentProgram(int) {}
const juce::String DrumsProcessor::getProgramName(int) { return {}; }
void DrumsProcessor::changeProgramName(int, const juce::String&) {}

void DrumsProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    juce::XmlElement state("DJRDrums");
    state.setAttribute("version", 1);
    state.setAttribute("kit", kitName);

    if (panelScale > 0.0f)
        state.setAttribute("panelScale", static_cast<double>(panelScale));

    // The kit as it was loaded too, so a reopened project still knows whether
    // its sound has been changed since.
    auto reference = drums::settingsToXml(kitSettings);
    reference->setTagName("Reference");
    reference->addChildElement(drums::samplesToXml(kitSamples).release());
    state.addChildElement(reference.release());
    state.addChildElement(drums::samplesToXml(sampleFiles).release());

    for (int i = 0; i < numParams; ++i)
        state.setAttribute(paramId(i), static_cast<double>(params[static_cast<size_t>(i)]->get()));

    copyXmlToBinary(state, destination);
}

void DrumsProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto state = getXmlFromBinary(data, sizeInBytes);

    if (state == nullptr || ! state->hasTagName("DJRDrums"))
        return;

    // A knob this version does not know is skipped; one the state does not
    // mention keeps its default, so a newer kit's settings still open here.
    for (int i = 0; i < numParams; ++i)
    {
        auto& parameter = *params[static_cast<size_t>(i)];
        const auto id = paramId(i);
        auto value = state->hasAttribute(id) ? static_cast<float>(state->getDoubleAttribute(id))
                                             : parameter.convertFrom0to1(static_cast<const juce::AudioProcessorParameter&>(parameter).getDefaultValue());

        // Saved before the Mix knob turned round: it was the sample's share then.
        if (i >= firstBlendParam && ! state->hasAttribute(id))
            if (const auto old = juce::String(drums::voiceId(i - firstBlendParam)) + "_blend"; state->hasAttribute(old))
                value = 1.0f - static_cast<float>(state->getDoubleAttribute(old));

        parameter.setValueNotifyingHost(parameter.convertTo0to1(value));
    }

    kitName = state->getStringAttribute("kit");
    panelScale = static_cast<float>(state->getDoubleAttribute("panelScale", 0.0));
    refreshKits();
    // A sample that cannot be read now is kept by name, to be saved again.
    applySamples(drums::samplesFromXml(state->getChildByName("Samples")));

    const auto* reference = state->getChildByName("Reference");
    kitSettings = reference != nullptr ? drums::settingsFromXml(*reference) : getSettings();
    kitSamples = reference != nullptr ? drums::samplesFromXml(reference->getChildByName("Samples")) : sampleFiles;
}

} // namespace djr
