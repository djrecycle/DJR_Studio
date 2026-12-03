#include "MidiEngine.h"

namespace djr
{

namespace
{
    constexpr double minimumNoteLengthBeats = 0.0625;
    // Only there to light keys up; if the message thread is stuck for a while
    // there is no point piling up thousands of stale notes for it.
    constexpr int maxPendingHardwareMessages = 512;
}

MidiEngine::MidiEngine(juce::AudioDeviceManager& manager, Transport& transportToUse)
    : deviceManager(manager), transport(transportToUse)
{
    noteStartBeats.fill(0.0);
    noteVelocities.fill(0.0f);
    noteHeld.fill(false);
    clearHardwareNoteMap();

    // An empty identifier means "every enabled input": the device manager opens
    // whatever is ticked in Preferences -> MIDI, but without a callback the
    // notes were opened, received and dropped - the controller showed up and
    // stayed silent.
    deviceManager.addMidiInputDeviceCallback({}, this);
}

MidiEngine::~MidiEngine()
{
    deviceManager.removeMidiInputDeviceCallback({}, this);
    cancelPendingUpdate();
}

int MidiEngine::getLastNote() const noexcept
{
    return lastNote.load(std::memory_order_acquire);
}

float MidiEngine::getLastVelocity() const noexcept
{
    return lastVelocity.load(std::memory_order_acquire);
}

void MidiEngine::postLiveMessage(const juce::MidiMessage& message)
{
    // Messages built by the keyboards carry no timestamp, but the collector
    // measures them against the same clock JUCE stamps hardware input with, so
    // an unstamped one would land far in the past. Note played now means now.
    auto stamped = message;
    stamped.setTimeStamp(juce::Time::getMillisecondCounterHiRes() * 0.001);
    handleMessage(stamped);
}

void MidiEngine::prepareLiveMidi(double sampleRate)
{
    if (sampleRate <= 0.0)
        return;

    collector.reset(sampleRate);
    collectorReady.store(true, std::memory_order_release);
}

void MidiEngine::fetchLiveMidi(juce::MidiBuffer& destination, int numSamples)
{
    if (! collectorReady.load(std::memory_order_acquire))
        return;

    collector.removeNextBlockOfMessages(destination, numSamples);
}

void MidiEngine::setRecordingArmed(bool shouldRecord) noexcept
{
    if (recordingArmed.exchange(shouldRecord, std::memory_order_acq_rel) == shouldRecord)
        return;

    if (! shouldRecord)
    {
        // Close anything still held, so a key released after the take cannot
        // bleed into the next one.
        const juce::ScopedLock scoped(recordLock);

        for (int pitch = 0; pitch < 128; ++pitch)
            if (noteHeld[static_cast<size_t>(pitch)])
                finishRecordedNote(pitch);
    }
}

bool MidiEngine::isRecordingArmed() const noexcept
{
    return recordingArmed.load(std::memory_order_acquire);
}

juce::Array<MidiNote> MidiEngine::takeRecordedNotes()
{
    const juce::ScopedLock scoped(recordLock);
    auto taken = recordedNotes;
    recordedNotes.clearQuick();
    return taken;
}

void MidiEngine::discardRecordedNotes()
{
    const juce::ScopedLock scoped(recordLock);
    recordedNotes.clearQuick();
    noteHeld.fill(false);
}

void MidiEngine::setHardwareNoteMap(const std::array<int, numNoteSources>& map) noexcept
{
    for (size_t i = 0; i < map.size(); ++i)
        hardwareNoteMap[i].store(juce::isPositiveAndBelow(map[i], 128) ? map[i] : -1, std::memory_order_relaxed);
}

void MidiEngine::clearHardwareNoteMap() noexcept
{
    for (auto& entry : hardwareNoteMap)
        entry.store(-1, std::memory_order_relaxed);
}

int MidiEngine::getLastHardwareSource() const noexcept
{
    return lastHardwareSource.load(std::memory_order_acquire);
}

juce::uint32 MidiEngine::getHardwareNoteCount() const noexcept
{
    return hardwareNoteCount.load(std::memory_order_acquire);
}

void MidiEngine::handleIncomingMidiMessage(juce::MidiInput* source, const juce::MidiMessage& message)
{
    juce::ignoreUnused(source);
    receiveHardwareMessage(message);
}

void MidiEngine::receiveHardwareMessage(const juce::MidiMessage& incoming)
{
    auto message = incoming;

    if (message.isNoteOnOrOff())
    {
        const auto source = (message.getChannel() - 1) * 128 + message.getNoteNumber();

        if (juce::isPositiveAndBelow(source, numNoteSources))
        {
            if (message.isNoteOn())
            {
                lastHardwareSource.store(source, std::memory_order_release);
                hardwareNoteCount.fetch_add(1, std::memory_order_acq_rel);
            }

            const auto mapped = hardwareNoteMap[static_cast<size_t>(source)].load(std::memory_order_relaxed);

            if (mapped >= 0)
                message.setNoteNumber(mapped);
        }
    }

    handleMessage(message);

    // The engine hears the controller, but the keyboards on screen did not:
    // their state was only ever driven by the mouse and the typing keyboard,
    // so a controller played sound with every key staying dark.
    if (message.isNoteOnOrOff() || message.isAllNotesOff() || message.isAllSoundOff())
    {
        {
            const juce::ScopedLock scoped(hardwareLock);

            if (pendingHardwareMessages.size() < maxPendingHardwareMessages)
                pendingHardwareMessages.add(message);
        }

        triggerAsyncUpdate();
    }
}

void MidiEngine::handleAsyncUpdate()
{
    juce::Array<juce::MidiMessage> messages;

    {
        const juce::ScopedLock scoped(hardwareLock);
        messages.swapWith(pendingHardwareMessages);
    }

    if (onHardwareMessage == nullptr)
        return;

    for (const auto& message : messages)
        onHardwareMessage(message);
}

void MidiEngine::handleMessage(const juce::MidiMessage& message)
{
    // The collector timestamps against the audio clock, so live playing lands
    // at the right sample inside the next block.
    if (collectorReady.load(std::memory_order_acquire))
        collector.addMessageToQueue(message);

    if (message.isNoteOn())
    {
        lastNote.store(message.getNoteNumber(), std::memory_order_release);
        lastVelocity.store(message.getFloatVelocity(), std::memory_order_release);

        if (isRecordingArmed())
        {
            const juce::ScopedLock scoped(recordLock);
            beginRecordedNote(message.getNoteNumber(), message.getFloatVelocity());
        }

        sendChangeMessage();
        return;
    }

    if (message.isNoteOff())
    {
        lastVelocity.store(0.0f, std::memory_order_release);

        if (isRecordingArmed())
        {
            const juce::ScopedLock scoped(recordLock);
            finishRecordedNote(message.getNoteNumber());
        }

        sendChangeMessage();
    }
}

void MidiEngine::beginRecordedNote(int pitch, float velocity)
{
    if (! juce::isPositiveAndBelow(pitch, 128))
        return;

    const auto index = static_cast<size_t>(pitch);
    noteStartBeats[index] = juce::jmax(0.0, transport.getPositionBeats());
    noteVelocities[index] = velocity;
    noteHeld[index] = true;
}

void MidiEngine::finishRecordedNote(int pitch)
{
    if (! juce::isPositiveAndBelow(pitch, 128))
        return;

    const auto index = static_cast<size_t>(pitch);

    if (! noteHeld[index])
        return;

    noteHeld[index] = false;

    MidiNote note;
    note.pitch = pitch;
    note.velocity = noteVelocities[index];
    note.startBeat = noteStartBeats[index];
    note.lengthBeats = juce::jmax(minimumNoteLengthBeats,
                                  transport.getPositionBeats() - noteStartBeats[index]);

    recordedNotes.add(note);
}

} // namespace djr
