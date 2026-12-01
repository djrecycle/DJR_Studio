#pragma once

#include "synth/SynthEngine.h"
#include "synth/SynthPresets.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <memory>
#include <vector>

namespace djr
{

/** DJR Synth: the built-in subtractive synthesiser.

    The plugin half - parameters, presets, saved state, and the small channels
    between the panel and the audio thread. The sound is synth::SynthEngine's.
*/
class SynthProcessor final : public juce::AudioPluginInstance
{
public:
    static const char* const identifier;

    static juce::PluginDescription getDescription();
    static bool matches(const juce::PluginDescription& description);
    /** Where the user's own presets live. */
    static juce::File getDefaultPresetFolder();

    SynthProcessor();

    synth::Parameter& getParam(int index) noexcept;
    synth::Values getValues() const;
    /** Sets every parameter, telling the host about the ones that move. */
    void applyValues(const synth::Values& values);

    // Presets (message thread) ------------------------------------------------
    /** Factory sounds first, then the user's. */
    const std::vector<synth::Preset>& getPresets() const noexcept { return presets; }
    /** The preset last loaded, or -1 when the sound came from somewhere else. */
    int getCurrentPreset() const noexcept { return currentPreset; }
    juce::String getPresetName() const { return presetName; }
    /** Whether a knob has been moved since the preset was loaded. */
    bool isPresetModified() const;
    void loadPreset(int index);
    /** One along in the list, round the end: what the arrows do. */
    void stepPreset(int direction);
    /** Saves the sound as one of the user's own. False when the name is no good,
        is already another of the user's presets, or the disk refused.
    */
    bool savePreset(const juce::String& name);
    /** Removes one of the user's own presets to the trash; a factory one stays. */
    bool deletePreset(int index);
    void setPresetFolder(const juce::File& folder);

    // Panel and audio thread --------------------------------------------------
    /** Plays the panel's own keyboard. Never blocks, either side. */
    void pressKey(int note, float velocity) noexcept;
    void releaseKey(int note) noexcept;
    /** Whether the key is down from anywhere: the song, a controller, the panel. */
    bool isNoteHeld(int note) const noexcept;
    float getLfoValue(int index) const noexcept { return engine.getLfoValue(index); }

    static constexpr int scopeSize = 2048;
    /** The latest output, oldest sample first, for the panel's scope. */
    void readScope(std::array<float, scopeSize>& destination) const noexcept;

    void fillInPluginDescription(juce::PluginDescription& description) const override;
    const juce::String getName() const override;
    void prepareToPlay(double sampleRate, int blockSize) override;
    void releaseResources() override;
    void reset() override;
    using juce::AudioProcessor::processBlock;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;

    double getTailLengthSeconds() const override;
    bool acceptsMidi() const override;
    bool producesMidi() const override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    /** One, unnamed: the panel has its own preset list, with categories and the
        user's sounds in it, and a second one in the shell would only disagree.
    */
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destination) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    void refreshPresets();
    int findPreset(const juce::String& name, const juce::String& category) const;
    void trackHeldNote(const juce::MidiMessage& message) noexcept;

    /** Owned by the base class. */
    std::array<synth::Parameter*, synth::numParams> params {};
    synth::SynthEngine engine;

    std::vector<synth::Preset> presets;
    juce::File presetFolder;
    int currentPreset = -1;
    juce::String presetName, presetCategory;
    /** What the preset sounded like when it was loaded, to tell a moved knob by. */
    synth::Values presetValues {};

    /** Panel key presses on their way to processBlock: 0 for nothing, the
        velocity plus one for a press, -1 for a release - and, for a press and a
        release that both fit between two blocks, a flag that keeps the release.
    */
    std::array<std::atomic<int>, 128> pressedKeys {};
    std::array<std::atomic<bool>, 128> releasedKeys {};
    std::array<std::atomic<bool>, 128> heldKeys {};
    /** Room for everything the panel can add to one block, reserved once. */
    juce::MidiBuffer mergedMidi;

    std::array<std::atomic<float>, scopeSize> scope {};
    std::atomic<int> scopePosition { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SynthProcessor)
};

} // namespace djr
