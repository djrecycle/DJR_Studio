#pragma once

#include "drums/DrumEngine.h"
#include "drums/DrumGrooves.h"
#include "drums/DrumImport.h"
#include "drums/DrumKits.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <functional>
#include <vector>

namespace djr
{

/** DJR Drums: the built-in drum kit, every voice made in code.

    The plugin half - parameters and saved state. The sound is
    drums::DrumEngine's; the panel is DrumsEditor.
*/
class DrumsProcessor final : public juce::AudioPluginInstance
{
public:
    static const char* const identifier;

    static juce::PluginDescription getDescription();
    /** Whether a new MIDI track called `trackName` starts with this kit rather
        than the sampler: the Drums track every new project has, by name.
    */
    static bool isStarterFor(const juce::String& trackName);
    static bool matches(const juce::PluginDescription& description);
    /** Where the user's own kits live. */
    static juce::File getDefaultKitFolder();

    /** A pad's knobs, in the order each pad's parameters come in. */
    enum Field { tune = 0, decay, tone, level, pan, numFields };

    /** Parameters are numbered pad by pad, then the kit's own. Automation is
        saved by these numbers: new ones only ever go at the end.
    */
    static constexpr int paramIndex(int voice, int field) noexcept { return voice * numFields + field; }
    static constexpr int masterParam = static_cast<int>(drums::numVoices) * static_cast<int>(numFields);
    static constexpr int velocityParam = masterParam + 1;

    /** A mixer strip's controls, in the order each channel's parameters come in. */
    enum MixField { mixLevel = 0, mixPan, mixMute, mixSolo, numMixFields };
    static constexpr int firstMixParam = velocityParam + 1;
    static constexpr int mixParam(int channel, int field) noexcept { return firstMixParam + channel * numMixFields + field; }
    static constexpr int masterMuteParam = firstMixParam + static_cast<int>(drums::numChannels) * static_cast<int>(numMixFields);
    /** Each pad's Mix knob: how much of its synthesis plays with its sample -
        0, the default, the sample alone as recorded; 1 the synthesis alone.
        (drums::PadSettings::blend is the other way round: the sample's share.)
    */
    static constexpr int firstBlendParam = masterMuteParam + 1;
    static constexpr int blendParam(int voice) noexcept { return firstBlendParam + voice; }
    static constexpr int numParams = firstBlendParam + static_cast<int>(drums::numVoices);

    /** Saved in projects: never renamed. */
    static juce::String paramId(int index);

    DrumsProcessor();

    juce::AudioParameterFloat& getParam(int index) noexcept;
    drums::Settings getSettings() const noexcept;
    /** Sets every knob, telling the host about each. */
    void applySettings(const drums::Settings& settings);

    // Kits (message thread) ---------------------------------------------------
    /** The factory kits first, then the user's. */
    const std::vector<drums::Kit>& getKits() const noexcept { return kits; }
    /** The kit last loaded, or -1 when the sound came from somewhere else. */
    int getCurrentKit() const noexcept { return currentKit; }
    juce::String getKitName() const { return kitName; }
    /** Whether a knob has been moved since the kit was loaded. */
    bool isKitModified() const;
    void loadKit(int index);
    /** One along in the list, round the end: what the arrows do. */
    void stepKit(int direction);
    /** Saves the knobs as one of the user's kits. False when the name is no
        good, belongs to another of the user's kits, or the disk refused.
    */
    bool saveKit(const juce::String& name);
    /** Moves one of the user's kits to the trash; a factory one stays. */
    bool deleteKit(int index);
    void setKitFolder(const juce::File& folder);

    // Samples (message thread) ------------------------------------------------
    /** Gives a pad a recording to play, with as much of its synthesis as its
        Mix knob says. Returns why it could not, or nothing.
    */
    juce::String loadSample(int voice, const juce::File& file);
    void clearSample(int voice);
    /** The file a pad's sample is from, loaded or not; none without one. */
    juce::File getSampleFile(int voice) const;
    bool hasSample(int voice) const noexcept;
    /** A sample the pad should have but could not read - moved or deleted -
        kept by name so saving does not lose it.
    */
    bool isSampleMissing(int voice) const noexcept;
    const drums::SampleFiles& getSampleFiles() const noexcept { return sampleFiles; }
    /** Moves on whenever a pad's sample changes, for the panel to notice. */
    juce::uint32 getSampleVersion() const noexcept { return sampleVersion; }

    /** Makes a whole kit from a folder of samples, an SFZ or an SF2 file (see
        drums::importKit): each drum matched gets its file, alone (Mix at 0) and
        tuned as the source says; the rest go back to their synthesis. An
        SF2's samples are written under the kit folder's "Samples". Nothing
        changes when nothing matched - the result's error says why.
    */
    drums::ImportResult importKit(const juce::File& source);
    /** Changes one drum of the kit as the import's card has it: `file`
        alone (Mix at 0) at `tune`, or none for the drum's own sound. A kit just
        imported takes it as though the import had chosen so - not a change
        to save. Returns why the file could not go on, or nothing.
    */
    juce::String setImportedDrum(int voice, const juce::File& file, float tune);

    // Panel and audio thread --------------------------------------------------
    /** Strikes a pad from the panel, at the start of the next block. Never blocks. */
    void hitPad(int voice, float velocity) noexcept;

    /** What a strike on the panel does. Left unset it plays the kit straight
        away; the app sets it so the strike travels the road a played key does
        - lit on the piano roll's keyboard, and recorded. Message thread.
    */
    std::function<void(int voice, float velocity)> onPanelStrike;
    /** A strike from the panel: through onPanelStrike when it is set. */
    void strikeFromPanel(int voice, float velocity);
    /** Counts every strike of the pad, from anywhere - the song, a controller,
        the panel - so the panel can light it up.
    */
    juce::uint32 getHitCount(int voice) const noexcept;
    float getLastHitVelocity(int voice) const noexcept;

    // Demo grooves (message thread) -------------------------------------------
    /** Plays a groove from the Demo tab over and over, through the kit as it
        is now, until stopped - at `bpm`, or the groove's own tempo for 0. */
    void startGroovePreview(const juce::String& grooveId, double bpm);
    void stopGroovePreview();
    /** The groove being previewed, or empty. */
    juce::String getPreviewingGroove() const { return previewingGroove; }
    /** Where the preview is in its groove, in beats - for the panel's cursor. */
    double getPreviewPosition() const noexcept { return previewPosition.load(std::memory_order_relaxed); }
    /** The song's tempo, which a preview plays at; the groove's own when unset. */
    std::function<double()> tempoProvider;
    /** Whether the song is playing: a preview gives way to it, so the two
        never sound together out of time. Unset, nothing interrupts a preview. */
    std::function<bool()> isSongPlaying;
    /** "Use in pattern" - the app puts the groove into the pattern of the
        track this kit is on. Unset, the panel's button is not offered. */
    std::function<void(const juce::String& grooveId)> onUseGroove;

    /** For the meters: see drums::DrumEngine. */
    float takeChannelPeak(int channel) noexcept { return engine.takeChannelPeak(channel); }
    float takeOutputPeak(int side) noexcept { return engine.takeOutputPeak(side); }
    int getNumActiveVoices() const noexcept { return engine.getNumActiveVoices(); }

    /** How big the panel is drawn, as a fraction of its own size; 0 until
        chosen, when the panel picks what fits the screen. Saved with the project.
    */
    float getPanelScale() const noexcept { return panelScale; }
    void setPanelScale(float scale) noexcept { panelScale = scale; }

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

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destination) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    /** Owned by the base class. */
    std::array<juce::AudioParameterFloat*, numParams> params {};
    drums::DrumEngine engine;

    void refreshKits();

    /** Sets every pad's sample to the files given, reading only what changed. */
    void applySamples(const drums::SampleFiles& files);
    /** Swaps a pad's sample with the audio thread out of the way. */
    void setSampleAudio(int voice, std::unique_ptr<drums::Sample> sample);

    drums::SampleFiles sampleFiles {};
    std::array<std::unique_ptr<drums::Sample>, drums::numVoices> sampleAudio;
    /** What processBlock reads: changed only under the lock. */
    std::array<const drums::Sample*, drums::numVoices> samplePointers {};
    juce::SpinLock sampleLock;

    /** The groove the audio thread is previewing: written under the lock on
        the message thread, read with a try-lock on the audio thread. */
    struct Preview
    {
        std::vector<drums::GrooveHit> hits;
        double lengthBeats = 0.0;
        double bpm = 120.0;
        bool active = false;
    };
    Preview preview;
    juce::SpinLock previewLock;
    double previewBeat = 0.0;                     // under previewLock
    double preparedRate = 44100.0;                // from prepareToPlay
    std::atomic<double> previewPosition { 0.0 };
    juce::String previewingGroove;
    void renderPreview(juce::MidiBuffer& midi, int numSamples);
    juce::uint32 sampleVersion = 0;
    drums::SampleFiles kitSamples {};

    std::vector<drums::Kit> kits;
    juce::File kitFolder;
    float panelScale = 0.0f;
    int currentKit = -1;
    juce::String kitName;
    /** How the kit was set when it was loaded, to tell a moved knob by. */
    drums::Settings kitSettings {};

    /** A panel strike on its way to processBlock: its velocity, or 0. */
    std::array<std::atomic<float>, drums::numVoices> pendingHits {};
    std::array<std::atomic<juce::uint32>, drums::numVoices> hitCounts {};
    std::array<std::atomic<float>, drums::numVoices> hitVelocities {};
    /** Room for a block's notes and every panel strike, reserved once. */
    juce::MidiBuffer mergedMidi;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DrumsProcessor)
};

} // namespace djr
