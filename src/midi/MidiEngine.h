#pragma once

#include "MidiNote.h"
#include "audio/LiveMidiSource.h"
#include "audio/Transport.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_events/juce_events.h>
#include <array>
#include <atomic>
#include <functional>

namespace djr
{

/** Listens to every MIDI input enabled in the device manager (Preferences ->
    MIDI), funnels what is played into the audio graph, and captures notes into
    clips while the transport is recording.
*/
class MidiEngine final : public LiveMidiSource,
                         private juce::MidiInputCallback,
                         private juce::AsyncUpdater,
                         public juce::ChangeBroadcaster
{
public:
    MidiEngine(juce::AudioDeviceManager& manager, Transport& transportToUse);
    ~MidiEngine() override;

    int getLastNote() const noexcept;
    float getLastVelocity() const noexcept;

    /** The on-screen keyboard feeds the graph through here too. */
    void postLiveMessage(const juce::MidiMessage& message);

    void prepareLiveMidi(double sampleRate) override;
    void fetchLiveMidi(juce::MidiBuffer& destination, int numSamples) override;

    /** While armed, completed notes are queued for the piano roll to collect. */
    void setRecordingArmed(bool shouldRecord) noexcept;
    bool isRecordingArmed() const noexcept;
    juce::Array<MidiNote> takeRecordedNotes();
    void discardRecordedNotes();

    /** Called on the message thread with what a hardware controller played,
        so the on-screen keys can light up with it. Notes sent through
        postLiveMessage() are not reported: whoever posted them already knows.
    */
    std::function<void(const juce::MidiMessage&)> onHardwareMessage;

    // Pads -----------------------------------------------------------------------
    /** How many (channel, note) pairs a controller can send: 16 x 128. */
    static constexpr int numNoteSources = 16 * 128;
    /** Plays what a controller sends on a channel and note as another note,
        before it is heard, recorded or shown - so a drum pad lands in the
        piano roll as the drum it plays. One entry per (channel - 1) * 128 +
        note; -1 leaves that note as it is. Message thread; takes effect at
        once for what arrives next.
    */
    void setHardwareNoteMap(const std::array<int, numNoteSources>& map) noexcept;
    void clearHardwareNoteMap() noexcept;
    /** The last note-on a controller sent, as it sent it - before the map -
        as (channel - 1) * 128 + note, or -1 before any.
    */
    int getLastHardwareSource() const noexcept;
    /** Counts controller note-ons, so a change says another one came in. */
    juce::uint32 getHardwareNoteCount() const noexcept;

    /** What a controller's input goes through: also how the tests play one. */
    void receiveHardwareMessage(const juce::MidiMessage& message);

private:
    void handleIncomingMidiMessage(juce::MidiInput* source, const juce::MidiMessage& message) override;
    void handleMessage(const juce::MidiMessage& message);
    void handleAsyncUpdate() override;
    void beginRecordedNote(int pitch, float velocity);
    void finishRecordedNote(int pitch);

    juce::AudioDeviceManager& deviceManager;
    Transport& transport;
    juce::MidiMessageCollector collector;

    std::atomic<int> lastNote { -1 };
    std::atomic<float> lastVelocity { 0.0f };
    std::atomic<bool> recordingArmed { false };
    std::atomic<bool> collectorReady { false };

    juce::CriticalSection recordLock;
    juce::Array<MidiNote> recordedNotes;
    std::array<double, 128> noteStartBeats {};
    std::array<float, 128> noteVelocities {};
    std::array<bool, 128> noteHeld {};

    std::array<std::atomic<int>, numNoteSources> hardwareNoteMap;
    std::atomic<int> lastHardwareSource { -1 };
    std::atomic<juce::uint32> hardwareNoteCount { 0 };

    juce::CriticalSection hardwareLock;
    juce::Array<juce::MidiMessage> pendingHardwareMessages;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MidiEngine)
};

} // namespace djr
