#include "SynthProcessor.h"

#include "ui/SynthEditor.h"

namespace djr
{

const char* const SynthProcessor::identifier = "djr:builtin:synth";

juce::PluginDescription SynthProcessor::getDescription()
{
    juce::PluginDescription description;
    description.name = "DJR Synth";
    description.descriptiveName = "Two-oscillator subtractive synthesiser";
    description.pluginFormatName = "DJR";
    description.category = "Built-in";
    description.manufacturerName = "DJR Studio";
    description.version = "1.0";
    description.fileOrIdentifier = identifier;
    description.isInstrument = true;
    description.numInputChannels = 0;
    description.numOutputChannels = 2;
    // Fixed, because it is written into every project that loads the plugin.
    description.uniqueId = 0x444A5259; // 'DJRY'
    description.deprecatedUid = description.uniqueId;
    return description;
}

bool SynthProcessor::matches(const juce::PluginDescription& description)
{
    return description.fileOrIdentifier == identifier;
}

juce::File SynthProcessor::getDefaultPresetFolder()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("DJR_Studio").getChildFile("Presets").getChildFile("DJR Synth");
}

SynthProcessor::SynthProcessor()
    : juce::AudioPluginInstance(BusesProperties()
                                    .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      presetFolder(getDefaultPresetFolder())
{
    for (int i = 0; i < synth::numParams; ++i)
    {
        auto parameter = std::make_unique<synth::Parameter>(i);
        params[static_cast<size_t>(i)] = parameter.get();
        addHostedParameter(std::move(parameter));
    }

    refreshPresets();
    loadPreset(0);
}

synth::Parameter& SynthProcessor::getParam(int index) noexcept
{
    return *params[static_cast<size_t>(juce::jlimit(0, synth::numParams - 1, index))];
}

synth::Values SynthProcessor::getValues() const
{
    synth::Values values {};

    for (size_t i = 0; i < values.size(); ++i)
        values[i] = params[i]->get();

    return values;
}

void SynthProcessor::applyValues(const synth::Values& values)
{
    for (size_t i = 0; i < values.size(); ++i)
    {
        const auto before = params[i]->get();
        // Set directly, not through 0 to 1 and back: a preset is exact.
        params[i]->set(values[i]);

        if (! juce::exactlyEqual(before, params[i]->get()))
            params[i]->sendValueChangedMessageToListeners(params[i]->getValue());
    }
}

//==============================================================================
void SynthProcessor::refreshPresets()
{
    presets = synth::getFactoryPresets();

    for (auto& preset : synth::loadUserPresets(presetFolder))
        presets.push_back(std::move(preset));

    currentPreset = findPreset(presetName, presetCategory);
}

int SynthProcessor::findPreset(const juce::String& name, const juce::String& category) const
{
    for (size_t i = 0; i < presets.size(); ++i)
        if (presets[i].name == name && presets[i].category == category)
            return static_cast<int>(i);

    return -1;
}

bool SynthProcessor::isPresetModified() const
{
    for (size_t i = 0; i < presetValues.size(); ++i)
        if (! juce::approximatelyEqual(presetValues[i], params[i]->get()))
            return true;

    return false;
}

void SynthProcessor::loadPreset(int index)
{
    if (! juce::isPositiveAndBelow(index, static_cast<int>(presets.size())))
        return;

    const auto& preset = presets[static_cast<size_t>(index)];
    applyValues(preset.values);
    currentPreset = index;
    presetName = preset.name;
    presetCategory = preset.category;
    presetValues = getValues();
}

void SynthProcessor::stepPreset(int direction)
{
    const auto count = static_cast<int>(presets.size());

    if (count == 0)
        return;

    // From nowhere in the list, forwards is the first and back is the last.
    const auto from = currentPreset < 0 && direction < 0 ? 0 : currentPreset;
    loadPreset((from + direction + count) % count);
}

bool SynthProcessor::savePreset(const juce::String& name)
{
    // Saving again under the name that is loaded updates it; landing on some
    // other sound's name by accident must not cost the user that sound.
    for (size_t i = 0; i < presets.size(); ++i)
        if (! presets[i].isFactory() && static_cast<int>(i) != currentPreset
            && presets[i].name.equalsIgnoreCase(name.trim()))
            return false;

    const auto file = synth::saveUserPreset(presetFolder, name, getValues());

    if (file == juce::File())
        return false;

    refreshPresets();

    for (size_t i = 0; i < presets.size(); ++i)
    {
        if (presets[i].file != file)
            continue;

        currentPreset = static_cast<int>(i);
        presetName = presets[i].name;
        presetCategory = presets[i].category;
        presetValues = getValues();
    }

    return true;
}

bool SynthProcessor::deletePreset(int index)
{
    if (! juce::isPositiveAndBelow(index, static_cast<int>(presets.size())))
        return false;

    const auto& preset = presets[static_cast<size_t>(index)];

    if (preset.isFactory() || ! preset.file.moveToTrash())
        return false;

    refreshPresets();
    return true;
}

void SynthProcessor::setPresetFolder(const juce::File& folder)
{
    presetFolder = folder;
    refreshPresets();
}

//==============================================================================
void SynthProcessor::pressKey(int note, float velocity) noexcept
{
    if (! juce::isPositiveAndBelow(note, 128))
        return;

    releasedKeys[static_cast<size_t>(note)].store(false, std::memory_order_relaxed);
    pressedKeys[static_cast<size_t>(note)].store(juce::jlimit(1, 127, juce::roundToInt(velocity * 127.0f)),
                                                 std::memory_order_release);
}

void SynthProcessor::releaseKey(int note) noexcept
{
    if (juce::isPositiveAndBelow(note, 128))
        releasedKeys[static_cast<size_t>(note)].store(true, std::memory_order_release);
}

bool SynthProcessor::isNoteHeld(int note) const noexcept
{
    return juce::isPositiveAndBelow(note, 128)
        && heldKeys[static_cast<size_t>(note)].load(std::memory_order_relaxed);
}

void SynthProcessor::readScope(std::array<float, scopeSize>& destination) const noexcept
{
    const auto start = scopePosition.load(std::memory_order_acquire);

    for (int i = 0; i < scopeSize; ++i)
        destination[static_cast<size_t>(i)] =
            scope[static_cast<size_t>((start + i) % scopeSize)].load(std::memory_order_relaxed);
}

void SynthProcessor::trackHeldNote(const juce::MidiMessage& message) noexcept
{
    if (message.isNoteOnOrOff())
        heldKeys[static_cast<size_t>(message.getNoteNumber())].store(message.isNoteOn(), std::memory_order_relaxed);
    else if (message.isAllNotesOff() || message.isAllSoundOff())
        for (auto& key : heldKeys)
            key.store(false, std::memory_order_relaxed);
}

//==============================================================================
void SynthProcessor::fillInPluginDescription(juce::PluginDescription& description) const { description = getDescription(); }
const juce::String SynthProcessor::getName() const { return "DJR Synth"; }

void SynthProcessor::prepareToPlay(double sampleRate, int)
{
    engine.prepare(sampleRate);
    reset();
    // Every key down and up in one block, at a few bytes of header each.
    mergedMidi.ensureSize(128 * 2 * 16 + 4096);
}

void SynthProcessor::releaseResources()
{
    reset();
}

void SynthProcessor::reset()
{
    engine.reset();

    for (auto& key : heldKeys)
        key.store(false, std::memory_order_relaxed);
}

void SynthProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    mergedMidi.clear();
    mergedMidi.addEvents(midi, 0, -1, 0);

    for (int note = 0; note < 128; ++note)
    {
        const auto index = static_cast<size_t>(note);
        const auto velocity = pressedKeys[index].exchange(0, std::memory_order_acquire);

        if (velocity > 0)
            mergedMidi.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(velocity)), 0);

        // A press this block is released in the next one at the earliest, or a
        // quick click would be a note with no length.
        if (velocity == 0 && releasedKeys[index].exchange(false, std::memory_order_acquire))
            mergedMidi.addEvent(juce::MidiMessage::noteOff(1, note), 0);
    }

    for (const auto metadata : mergedMidi)
        trackHeldNote(metadata.getMessage());

    engine.process(buffer, mergedMidi, getValues());

    if (buffer.getNumChannels() > 0)
    {
        const auto* output = buffer.getReadPointer(0);
        auto position = scopePosition.load(std::memory_order_relaxed);

        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            scope[static_cast<size_t>(position)].store(output[i], std::memory_order_relaxed);
            position = (position + 1) % scopeSize;
        }

        scopePosition.store(position, std::memory_order_release);
    }
}

double SynthProcessor::getTailLengthSeconds() const { return 6.0; }
bool SynthProcessor::acceptsMidi() const { return true; }
bool SynthProcessor::producesMidi() const { return false; }
juce::AudioProcessorEditor* SynthProcessor::createEditor() { return new SynthEditor(*this); }
bool SynthProcessor::hasEditor() const { return true; }
int SynthProcessor::getNumPrograms() { return 1; }
int SynthProcessor::getCurrentProgram() { return 0; }
void SynthProcessor::setCurrentProgram(int) {}
const juce::String SynthProcessor::getProgramName(int) { return {}; }
void SynthProcessor::changeProgramName(int, const juce::String&) {}

void SynthProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    juce::XmlElement state("DJRSynth");
    state.setAttribute("preset", presetName);
    state.setAttribute("category", presetCategory);
    state.addChildElement(synth::valuesToXml(getValues()).release());

    // The preset as it was loaded too, so a reopened project still knows
    // whether its sound has been changed since.
    auto reference = synth::valuesToXml(presetValues);
    reference->setTagName("Reference");
    state.addChildElement(reference.release());

    copyXmlToBinary(state, destination);
}

void SynthProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto state = getXmlFromBinary(data, sizeInBytes);

    if (state == nullptr || ! state->hasTagName("DJRSynth"))
        return;

    const auto* values = state->getChildByName("Values");

    if (values == nullptr)
        return;

    applyValues(synth::valuesFromXml(*values));
    presetName = state->getStringAttribute("preset");
    presetCategory = state->getStringAttribute("category");
    currentPreset = findPreset(presetName, presetCategory);

    const auto* reference = state->getChildByName("Reference");
    presetValues = reference != nullptr ? synth::valuesFromXml(*reference) : getValues();
}

} // namespace djr
