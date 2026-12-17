#pragma once

#include "AudioClip.h"
#include "AutomationLane.h"
#include "ChannelCompressor.h"
#include "ChannelEq.h"
#include "ChannelSettings.h"
#include "plugins/PluginChain.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <array>
#include <atomic>
#include <bitset>
#include <functional>
#include <memory>
#include <vector>

namespace djr
{

enum class TrackKind
{
    audio,
    midi,
    instrument,
    bus
};

struct TrackPlaybackContext
{
    double sampleRate = 44100.0;
    double tempoBpm = 120.0;
    double startBeat = 0.0;
    double endBeat = 0.0;
    bool isPlaying = false;
    /** Song mode plays timeline placements; pattern mode loops one pattern. */
    bool songMode = false;
    /** Live audio input for this block, or nullptr when the device has no inputs. */
    const juce::AudioBuffer<float>* inputBuffer = nullptr;
    /** Freshly played MIDI, set only for the track that should receive it. */
    const juce::MidiBuffer* liveMidi = nullptr;
    /** Everything routed into this bus for this block. The mixer fills it before
        the bus is processed, which the process order guarantees is possible.
        Only set for bus tracks.
    */
    const juce::AudioBuffer<float>* busInput = nullptr;
};

/** One send: a tap off a track into a bus, on top of wherever the track's main
    output already goes.
*/
struct TrackSend
{
    /** Bus track index, or -1 when the slot is unused. */
    int destination = -1;
    float level = 0.0f;
    /** Pre-fader taps the signal before volume and pan, so riding the fader does
        not also ride the amount going to the reverb.
    */
    bool preFader = false;

    bool isActive() const noexcept { return destination >= 0 && level > 0.0f; }
};

class Track
{
public:
    Track(juce::String trackName, TrackKind kind);
    virtual ~Track() = default;

    const juce::String& getName() const noexcept;
    /** Message thread only, like every reader of the name: the audio thread
        never looks at it, so this needs no lock.
    */
    void setName(juce::String newName);
    TrackKind getKind() const noexcept;

    /** Where a new channel's fader starts, and where a reset puts it: 0 dB. */
    static constexpr float defaultVolume = 1.0f;
    void setVolume(float newVolume) noexcept;
    float getVolume() const noexcept;
    void setPan(float newPan) noexcept;
    float getPan() const noexcept;

    /** The channel's input stage, ahead of the inserts, as on a desk: a trim
        to bring a quiet or a hot source to a sensible level before any plugin
        meets it, and a polarity flip for a source that cancels against
        another - two mics on one drum, a sample layered out of phase. On a
        frozen track both are already in the render.
    */
    static constexpr float minTrimDb = -24.0f;
    static constexpr float maxTrimDb = 24.0f;
    void setTrimDb(float newTrimDb) noexcept;
    float getTrimDb() const noexcept;
    void setPhaseInverted(bool shouldInvert) noexcept;
    bool isPhaseInverted() const noexcept;
    void setMuted(bool shouldMute) noexcept;
    bool isMuted() const noexcept;
    void setSoloed(bool shouldSolo) noexcept;
    bool isSoloed() const noexcept;
    void setRecordArmed(bool shouldArm) noexcept;
    bool isRecordArmed() const noexcept;
    float getPeakLevel() const noexcept;
    /** Per-channel peak, 0 = left, 1 = right. Falls back to the mono peak. */
    float getPeakLevel(int channel) const noexcept;

    // Routing ----------------------------------------------------------------
    /** Four is what a mix actually reaches for - reverb, delay, parallel
        compression, a headphone feed - and keeps the array free of allocation.
    */
    static constexpr int maxSends = 4;
    /** The main output when it is not aimed at a bus. */
    static constexpr int masterDestination = -1;

    /** Routing is written through the Mixer, never straight onto a track: only
        the mixer can see the whole graph, and only it can tell that a route
        would feed back into itself.
    */
    void setOutputDestination(int destination) noexcept;
    int getOutputDestination() const noexcept;
    void setSend(int slot, const TrackSend& send) noexcept;
    TrackSend getSend(int slot) const noexcept;
    /** Whether any slot wants the signal from before the fader, so the mixer
        only pays for that copy when something is listening.
    */
    bool hasPreFaderSend() const noexcept;
    /** Turns off every send aimed at `destination`, and sends the main output
        back to master if it pointed there. For a bus that is going away.
    */
    void dropRoutesTo(int destination) noexcept;
    /** Shifts destination indices after a track is removed from the list. */
    void remapDestinations(int removedIndex) noexcept;

    // Freeze -----------------------------------------------------------------
    /** Plays `clip` in place of everything this track would otherwise render:
        its own clips, its instrument and its inserts are all skipped.

        The clip holds the **pre-fader** signal, so volume and pan still apply
        on top - a frozen track is still yours to mix. Pass nullptr to unfreeze.
    */
    void setFrozenAudio(std::unique_ptr<AudioClip> clip);
    bool isFrozen() const noexcept;
    /** The file the frozen audio came from, so a project can find it again. */
    juce::File getFrozenFile() const;

    // Automation -------------------------------------------------------------
    /** More lanes than this on one track is a mixer, not an automation set. */
    static constexpr int maxAutomationLanes = 32;

    /** Adds a lane for `target`, or hands back the one already aiming there.
        Two lanes on one parameter would take turns overwriting each other and
        nothing on screen would say which one won.
    */
    AutomationLane* addAutomationLane(AutomationTarget target);
    bool removeAutomationLane(int index);
    int getNumAutomationLanes() const noexcept;
    AutomationLane* getAutomationLane(int index) noexcept;
    const AutomationLane* getAutomationLane(int index) const noexcept;
    int findAutomationLane(const AutomationTarget& target) const noexcept;
    /** Whole set as plain data, for undo snapshots and project files. */
    std::vector<AutomationLaneState> captureAutomation() const;
    void restoreAutomation(const std::vector<AutomationLaneState>& lanes);

    /** Volume and pan as the automation last left them, so a fader can follow
        the curve instead of sitting at the value nobody is listening to.
    */
    float getEffectiveVolume() const noexcept;
    float getEffectivePan() const noexcept;
    bool isVolumeAutomated() const noexcept;
    bool isPanAutomated() const noexcept;

    /** The channel's own envelope, LFO, filter and arpeggiator - the stage FL
        puts between the generator and the inserts. Every track carries one; it
        only does anything on a track that has notes to gate it.
    */
    ChannelSettings& getChannelSettings() noexcept;
    const ChannelSettings& getChannelSettings() const noexcept;

    /** The three-band channel EQ, after the inserts and before the fader. */
    ChannelEq& getChannelEq() noexcept;
    const ChannelEq& getChannelEq() const noexcept;

    /** The channel compressor, after the EQ and before the fader. Off until
        switched on. */
    ChannelCompressor& getChannelCompressor() noexcept;
    const ChannelCompressor& getChannelCompressor() const noexcept;
    /** The rate prepare() last ran at - what the EQ curve is drawn for. */
    double getPreparedSampleRate() const noexcept { return preparedSampleRate.load(std::memory_order_acquire); }

    /** Prepares the plugin on the calling thread, then swaps it in under a short lock. */
    void addPlugin(std::unique_ptr<juce::AudioPluginInstance> plugin);
    void clearPlugins();

    /** A plugin the project gave this track that is not on it: still on its
        way in, or not to be found at all. Kept as the project saved it, so
        that saving writes it back rather than dropping it, settings and all.
    */
    struct UnloadedPlugin
    {
        int id = 0;
        bool isInstrument = false;
        /** Inserts ahead of it in the chain it was saved with. */
        int position = 0;
        juce::var saved;
    };

    /** Message thread only, like everything about the project file. Returns
        the id forgetUnloadedPlugin() takes. */
    int keepUnloadedPlugin(bool isInstrument, int position, juce::var saved);
    /** It has arrived, and is on the track now. */
    void forgetUnloadedPlugin(int id);
    void clearUnloadedPlugins();
    const std::vector<UnloadedPlugin>& getUnloadedPlugins() const noexcept;
    /** Removes one insert without disturbing the rest of the chain - unlike
        clearPlugins(), which takes the whole thing. Fires
        onPluginAboutToBeRemoved before the instance is destroyed, same as
        clearPlugins() does for each of its plugins. Out of range is a no-op.
    */
    void removePlugin(int index);
    /** Reorders one insert. No plugin is destroyed, so there is nothing to
        notify. Out of range, or fromIndex == toIndex, is a no-op.
    */
    void movePlugin(int fromIndex, int toIndex);
    /** A bypassed insert stays loaded - still prepared, still holding its
        own state - but is skipped when the chain runs, so the signal passes
        through it untouched. Out of range answers false / does nothing.
    */
    bool isPluginBypassed(int index) const noexcept;
    void setPluginBypassed(int index, bool shouldBypass) noexcept;

    /** The instrument turns this track's MIDI into audio; it runs before the inserts. */
    void setInstrument(std::unique_ptr<juce::AudioPluginInstance> plugin);
    void clearInstrument();
    /** Fired once per instance, right before clearPlugins()/clearInstrument()/
        setInstrument() destroys it. The pointer is about to be deleted - a
        listener may only stop referring to it (e.g. close a window showing
        its editor), never dereference it afterwards or keep it.
    */
    std::function<void(juce::AudioPluginInstance*)> onPluginAboutToBeRemoved;
    /** Fired synchronously from addPlugin()/setInstrument(), right after
        configureAndPrepare() runs, when the plugin's total channel count
        (enableAllBuses() can make this wider than its main bus) exceeds
        PluginChain::maxPluginChannels. process() silently skips such a
        plugin every block since it has nowhere to put the extra channels -
        without this, it just looks like the plugin does nothing, with no
        indication why.
    */
    std::function<void(juce::AudioPluginInstance*, int requiredChannels)> onPluginChannelCountExceeded;
    bool hasInstrument() const noexcept;
    juce::AudioPluginInstance* getInstrument() noexcept;
    juce::String getInstrumentName() const;
    /** Input monitoring: pass the device input through this track. */
    void setInputMonitoring(bool shouldMonitor) noexcept;
    bool isInputMonitoring() const noexcept;

    /** Which of the device's input channels feeds this track, for monitoring
        and for recording. Mono takes the one channel; stereo takes it and the
        next. noInput silences both.

        Per track rather than per device: recording a guitar on one track and a
        microphone on another is the whole point of having more than one input.
    */
    static constexpr int noInput = -1;
    void setInputChannel(int firstChannel) noexcept;
    int getInputChannel() const noexcept;
    void setInputStereo(bool shouldBeStereo) noexcept;
    bool isInputStereo() const noexcept;
    /** How many channels this track's input takes: 0, 1 or 2. */
    int getInputChannelCount() const noexcept;
    int getPluginCount() const noexcept;
    /** Samples of delay this track's own plugins introduce: the instrument plus
        every insert. A linear-phase EQ or a lookahead compressor answers with
        hundreds or thousands, and without compensating for it the track drifts
        late against everything else.
    */
    int getPluginLatencySamples() const noexcept;
    /** The lock only protects this call itself - it is released before the
        pointer comes back, so nothing stops another message-thread call
        (removePlugin, clearPlugins, movePlugin, or setInstrument replacing
        an instrument) from deleting the instance a moment later. Use the
        result immediately, in the same call that asked for it; never store
        it, and never use it again after a call back into this Track or
        after an asynchronous callback runs. Getting this wrong is exactly
        the use-after-free onPluginAboutToBeRemoved exists to prevent for
        an open plugin window - the same rule applies to any other pointer
        pulled out through here.
    */
    juce::AudioPluginInstance* getPlugin(int index) noexcept;
    const juce::AudioPluginInstance* getPlugin(int index) const noexcept;
    juce::StringArray getPluginNames() const;
    /** The format of each insert, in the same order as getPluginNames. */
    juce::StringArray getPluginFormatNames() const;

    virtual void prepare(double sampleRate, int blockSize);
    /** `preFaderOut`, when given, receives the signal as it stands after the
        inserts but before volume and pan - what a pre-fader send taps.
    */
    virtual void processAudio(juce::AudioBuffer<float>& buffer,
                              juce::MidiBuffer& midi,
                              const TrackPlaybackContext& context,
                              juce::AudioBuffer<float>* preFaderOut = nullptr);

    /** In place of processAudio while another track's solo keeps this one from
        being heard. Lets go of every note the first time and costs nothing
        after that; `buffer` and `midi` are only borrowed. Audio thread.
    */
    void processSilenced(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi);

    /** Runs the insert chain, and nothing else, over `buffer`: what
        processAudio does between the instrument and the EQ, and all the
        master needs from the track that holds its inserts. Audio thread.
    */
    void processInserts(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi);

protected:
    virtual void renderAudio(juce::AudioBuffer<float>& buffer,
                             juce::MidiBuffer& midi,
                             const TrackPlaybackContext& context);
    void updatePeak(const juce::AudioBuffer<float>& buffer) noexcept;

    /** The track is about to go unprocessed: drop whatever it makes sound
        itself, as opposed to its instrument.
    */
    virtual void letGoOfNotes() {}

public:
    /** Panic: on its next block the track lets go of every note and its
        instrument drops what is still ringing. Any thread. */
    void requestPanic() noexcept { panicRequested.store(true, std::memory_order_release); }

protected:
    /** It is heard again after its instrument was told to let go: strike what
        the sequence is still holding once more.
    */
    virtual void strikeHeldNotesAgain() {}

private:
    /** Notes what `midi` leaves the instrument holding. */
    void followInstrumentNotes(const juce::MidiBuffer& midi) noexcept;
    /** Runs the instrument for one block that ends everything it was playing.
        A note-off that comes while the track cannot be heard never reaches it,
        so without this the note would still be there afterwards.
    */
    void releaseInstrument(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi);

    /** One plugin parameter this block wants written, gathered before the plugin
        locks are taken so the read and the write never nest.
    */
    struct PendingParameter
    {
        int pluginSlot = AutomationTarget::instrumentSlot;
        int parameterIndex = 0;
        float value = 0.0f;
    };

    /** Automation is evaluated this often inside a block rather than once per
        buffer: at 44.1 kHz that is ~0.7 ms, far finer than any drawn curve, so
        a steep sweep is followed instead of being flattened into one straight
        line per buffer.
    */
    static constexpr int automationChunkSamples = 32;
    static constexpr int maxAutomationChunks = 64;

    /** Reads every lane for this block. Audio thread only. */
    void readAutomation(const TrackPlaybackContext& context, int numSamples) noexcept;
    /** Writes whatever this block's lanes asked of `pluginSlot`. */
    void applyParameterAutomation(juce::AudioPluginInstance& plugin, int pluginSlot) noexcept;
    /** Volume and pan, ramped across the block when automation is moving them. */
    void applyLevels(juce::AudioBuffer<float>& buffer) const noexcept;
    /** Trim and polarity, ramped from where the last block left them. */
    void applyInputStage(juce::AudioBuffer<float>& buffer) noexcept;
    void mixInInput(juce::AudioBuffer<float>& buffer, const TrackPlaybackContext& context) const noexcept;

    juce::String name;
    TrackKind trackKind;
    ChannelSettings channelSettings;
    ChannelEq channelEq;
    ChannelCompressor channelCompressor;
    juce::SpinLock pluginLock;
    PluginChain pluginChain;
    juce::SpinLock instrumentLock;
    std::unique_ptr<juce::AudioPluginInstance> instrument;
    juce::AudioBuffer<float> instrumentScratch;
    std::atomic<bool> instrumentPresent { false };
    // What the instrument has been given since it was last silenced. Audio
    // thread only.
    std::array<std::bitset<128>, 16> instrumentNotes;
    std::bitset<16> instrumentPedals, instrumentChannels;
    bool instrumentReleased = false;
    bool unprocessed = false;
    std::atomic<double> preparedSampleRate { 44100.0 };
    std::atomic<int> preparedBlockSize { 512 };
    std::atomic<bool> inputMonitoring { false };
    /** Channel 0 as a stereo pair is what every track did before this was
        selectable, so an untouched project sounds exactly as it did.
    */
    std::atomic<int> inputChannel { 0 };
    std::atomic<bool> inputStereo { true };
    std::atomic<float> volume { defaultVolume };
    std::atomic<float> pan { 0.0f };
    std::atomic<float> trimDb { 0.0f };
    std::atomic<bool> phaseInverted { false };
    /** What the input stage scaled the last block to, polarity included.
        Audio thread only. */
    float lastInputGain = 1.0f;
    std::atomic<bool> muted { false };
    std::atomic<bool> soloed { false };
    std::atomic<bool> recordArmed { false };
    std::atomic<float> peakLevel { 0.0f };
    std::atomic<float> peakLevelLeft { 0.0f };
    std::atomic<float> peakLevelRight { 0.0f };

    /** Guards the lane list. Editing a lane's points guards itself; this one is
        only about lanes coming and going.
    */
    mutable juce::SpinLock automationLock;
    std::vector<std::unique_ptr<AutomationLane>> automationLanes;
    std::atomic<int> automationLaneCount { 0 };

    // Block-local automation results. Only the audio thread reads or writes
    // these, so they are deliberately not atomic.
    std::array<PendingParameter, maxAutomationLanes> pendingParameters {};
    int pendingParameterCount = 0;
    /** One value per sub-block boundary, so there is one more of these than
        there are chunks.
    */
    std::array<float, maxAutomationChunks + 1> blockVolumeCurve {};
    std::array<float, maxAutomationChunks + 1> blockPanCurve {};
    int blockAutomationChunks = 1;
    bool blockVolumeAutomated = false;
    bool blockPanAutomated = false;

    /** Where the last block's gain actually ended up, automated or not, so the
        non-automated path in applyLevels() can ramp from there instead of
        snapping straight to the fader's new position. Mutable because
        applyLevels() is const: it changes what the buffer is scaled by, not
        the track's settings.
    */
    mutable float lastManualVolume = defaultVolume;
    mutable float lastManualPan = 0.0f;

    // Published for the mixer faders.
    std::atomic<float> automatedVolume { defaultVolume };
    std::atomic<float> automatedPan { 0.0f };
    std::atomic<bool> volumeAutomated { false };
    std::atomic<bool> panAutomated { false };

    // Routing. Kept as separate atomics rather than one guarded struct: a send
    // whose level and destination land a block apart is inaudible, and this
    // keeps the audio thread free of another lock.
    /** Guards the frozen clip. Swapped from the message thread, try-locked by
        the audio thread, like everything else here.
    */
    mutable juce::SpinLock freezeLock;
    std::unique_ptr<AudioClip> frozenAudio;
    std::atomic<bool> frozen { false };

    std::atomic<int> outputDestination { masterDestination };
    std::array<std::atomic<int>, maxSends> sendDestination {};
    std::array<std::atomic<float>, maxSends> sendLevel {};
    std::array<std::atomic<bool>, maxSends> sendPreFader {};

    std::atomic<bool> panicRequested { false };
    std::vector<UnloadedPlugin> unloadedPlugins;
    int nextUnloadedPluginId = 1;
};

/** What is saved for a track's plugins: `loaded` - its instrument first, when
    it has one, then its inserts in order - with `unloaded` put back where they
    sat. An instrument that did not load gives way to one loaded since.
*/
juce::Array<juce::var> withUnloadedPlugins(juce::Array<juce::var> loaded, bool hasInstrument,
                                           const std::vector<Track::UnloadedPlugin>& unloaded);

} // namespace djr
