#pragma once

#include "audio/AudioAnalysis.h"
#include "audio/AudioClip.h"
#include "audio/NoteRender.h"
#include "audio/Transport.h"
#include "recording/SampleCapture.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>

#include <functional>
#include <limits>
#include <memory>

namespace djr
{

/** The sample editor as an insert effect.

    This is not a window that happens to draw a waveform: it is a plugin
    sitting in an insert slot, which is what lets it see audio the timeline
    never holds - a live input, a synth's output, the mixer bus after everything
    ahead of it. That is the reason for wrapping the editor rather than only
    opening it on a clip.

    The audio still passes through untouched - an insert that is only watching
    has no business changing what it watches - but while armed it is also
    copied out, and what was copied becomes the clip the editor draws and edits.

    The draining and the rebuilding live here rather than in the editor, because
    a capture has to survive its window being closed: arming it, closing the window,
    playing, and opening it again is the ordinary way to use it.
*/
class AudioEditorProcessor final : public juce::AudioPluginInstance,
                                   private juce::Timer
{
public:
    /** What the browser and the project file know this plugin by. Saved into
        projects, so it is a promise: changing it orphans every insert slot
        that already refers to it.
    */
    static const char* const identifier;

    /** The entry the plugin library lists it under, built rather than scanned. */
    static juce::PluginDescription getDescription();
    /** Whether a description names this plugin - asked before a scanned plugin
        would be created, so the built-in never goes near a format manager.
    */
    static bool matches(const juce::PluginDescription& description);

    AudioEditorProcessor();

    /** The audio the editor is showing, or nullptr while there is none.
        Rebuilt as a capture grows, so it is fetched again each time rather
        than held.
    */
    AudioClip* getEditedClip() const noexcept;
    /** What the audio being edited is called - a file, a clip, or a capture. */
    juce::String getEditedName() const;

    /** Reads an audio file in and edits that instead. Returns why it failed,
        or an empty string.
    */
    juce::String loadFile(const juce::File& file);
    /** Takes audio handed in from elsewhere - a clip double clicked on the
        timeline - and edits that.
    */
    void adoptAudio(const juce::AudioBuffer<float>& source,
                    int numSamples,
                    double sourceSampleRate,
                    const juce::String& name);

    /** Where a capture is written when the project is saved, and where a
        "send" writes before handing the file over. The host owns the answer
        because it owns the project; without one, both fall back to the
        machine's music folder.
    */
    void setWorkingFolder(const juce::File& folder);
    /** What the editor's "Send to playlist" hands the host: a file on disk,
        already written. Nothing else about the timeline is the plugin's
        business.
    */
    void setSendToPlaylistCallback(std::function<void(const juce::File&, const juce::String&)> callback);
    /** True when there is a host to send to at all, so the button can be
        hidden rather than offered and then doing nothing.
    */
    bool canSendToPlaylist() const noexcept;

    /** A region written out as a file of its own, and where it sat in the
        audio relative to the first region - so a chopped loop can be laid back
        out as it was. */
    struct RegionFile
    {
        juce::File file;
        double offsetSeconds = 0.0;
        juce::String name;
    };

    /** Told the files of the regions that were sent, or why there are none;
        `toSampler` says where they were meant to go. */
    void setSendRegionsCallback(std::function<void(const std::vector<RegionFile>&, bool, const juce::String&)> callback);
    bool canSendRegions() const noexcept { return sendRegionsCallback != nullptr; }
    /** Told the notes the window heard in the audio (see SampleEditorView::setNotesCallback). */
    void setNotesCallback(std::function<void(const std::vector<AudioAnalysis::Note>&, double, const juce::String&)> callback) { notesCallback = std::move(callback); }
    bool canSendNotes() const noexcept { return notesCallback != nullptr; }
    void sendNotes(const std::vector<AudioAnalysis::Note>& notes, double rate, const juce::String& name)
    {
        if (notesCallback != nullptr)
            notesCallback(notes, rate, name);
    }
    /** Writes each region marked in the window to its own file in the working
        folder and hands them to the callback. */
    void sendRegions(bool toSampler);
    /** Writes what is being edited to the working folder and hands it over. */
    void sendToPlaylist();
    /** Where a drag off the editor's send button was let go.

        The host is handed the position and a way to write the audio, and calls
        the writer only if the position turns out to be a track. A drop that
        lands nowhere should not leave a file behind.
    */
    void setDropAtCallback(std::function<void(juce::Point<int>, const std::function<juce::File()>&)> callback);
    void dropOnPlaylistAt(juce::Point<int> screenPosition);
    /** Writes the audio to a new file in the working folder, or an empty File
        when there is nothing to write.
    */
    juce::File writeToNewFile();
    /** Marks an edit made to the clip as needing to be written. The clip is
        the one copy of the audio; a recording started later continues it.
    */
    void commitClipEdits();

    // Playback of the audio being edited - message thread ---------------------
    /** Plays the clip's source samples from `firstSample` up to `endSample`,
        out of this insert's output alongside whatever passes through, and
        round again from `firstSample` with `loop`. */
    void startPlayback(int firstSample, int endSample, bool loop);
    void stopPlayback();
    bool isPlayingBack() const noexcept;
    /** Where playback is, in the clip's source samples; -1 when stopped. */
    double getPlaybackPosition() const noexcept;

    // Undo - message thread ------------------------------------------------------
    /** Keeps the audio as it is now, as the step `name` undoes. Called before
        every edit, a load, a clear and a take. Forgets what could be redone. */
    void pushUndo(const juce::String& name);
    bool canUndo() const noexcept { return ! undoSteps.empty(); }
    bool canRedo() const noexcept { return ! redoSteps.empty(); }
    /** The name of the step undo() would take back, or redo() put back. */
    juce::String getUndoName() const;
    juce::String getRedoName() const;
    bool undo();
    bool redo();

    /** How much audio this editor holds in memory, in bytes: the clip, the
        capture store and every undo and redo step, a buffer shared by two of
        them counted once. What the memory tests measure.
    */
    size_t getHeldAudioBytes() const;

    /** What "Set project tempo" on a detected tempo calls: the host's. */
    void setTempoCallback(std::function<void(double)> callback) { tempoCallback = std::move(callback); }
    const std::function<void(double)>& getTempoCallback() const noexcept { return tempoCallback; }

    /** Renames what is being edited - the title field's answer. */
    void setEditedName(const juce::String& name);
    /** The loudest sample per channel (left, right) since this was last
        asked: what arrived, or what went out with the editor's playback. */
    std::pair<float, float> takeLevels(bool input) noexcept;

    /** Arms the capture, or stops it and shows what was caught. */
    void toggleCapture();
    /** How the next take starts: when it begins keeping audio, and whether it
        continues what is on screen or replaces it. Takes effect when armed. */
    void setCaptureOptions(SampleCapture::Trigger trigger, bool appendToExisting) noexcept;
    /** How long the next take may run; zero for as long as allowed. */
    void setCaptureSeconds(double seconds) noexcept { capture.setTakeSeconds(seconds); }
    /** Armed, and waiting for the first sound or the first Play. */
    bool isWaitingForTrigger() const noexcept;
    /** Lets "on play" see the app's transport. Read on the audio thread, so
        it is a pointer swapped atomically; the transport must outlive this. */
    void setTransport(const Transport* newTransport) noexcept;
    /** The app's tempo, for the note editor's time grid; 120 with no app. */
    double getHostTempo() const noexcept;
    /** The detectors' findings (beats, chords, tempo, key, pitch) belong to the
        audio, so they are kept here with it and written into the project: the
        window that drew them may be closed, or the app, by the time they are
        wanted again. The provider asks the open window for the latest; it is
        cleared when that window goes. */
    /** Told the marks a restored state brings, for a window that was already
        up when it arrived (a window starts empty, and would otherwise save
        its emptiness over them). */
    void setMarksConsumer(std::function<void(const juce::XmlElement&)> consumer) { marksConsumer = std::move(consumer); }
    void setMarksProvider(std::function<std::unique_ptr<juce::XmlElement>()> provider);
    void storeMarks(std::unique_ptr<juce::XmlElement> marks);
    /** The beats and chords as they are now, in seconds from the start of the
        file this editor writes - what a clip sent to the playlist carries, so
        the playlist can draw what the editor found. Empty when nothing was
        marked or the audio was edited since. */
    AudioClip::Marks getMarksForFile();
    /** The other way: marks a clip on the playlist carries (in seconds from its
        file's start) put back on the audio just opened from it. `offsetSamples`
        is where the opened audio starts in that file, so a trimmed clip's marks
        land where they were. Marks outside the audio are left out. */
    void setMarksFromClip(const AudioClip::Marks& clipMarks, double offsetSamples);
    /** What was stored, if the audio is still the audio it was found in. */
    std::unique_ptr<juce::XmlElement> getCurrentMarks() const;
    /** The note editing of this editor's audio, shared with the editor window
        while it is open. Never null; empty when no notes have been read. */
    const std::shared_ptr<NoteSession>& getNoteSession() const noexcept { return noteSession; }
    /** Whether there are note edits that can still be changed note by note: a
        session on the audio as it is now, with something moved. */
    bool hasEditableNotes() const;
    /** Makes the note edits the audio for good: the clip already plays them,
        so only the audio as it was sung is let go of, and with it the chance
        to move a note again without reading it afresh. */
    void applyNoteEdits();
    NoteKeepChoice getNoteKeepChoice() const noexcept { return noteSession->keepChoice; }
    void setNoteKeepChoice(NoteKeepChoice choice) noexcept { noteSession->keepChoice = choice; }
    /** Throws the capture away, back to the empty editor. */
    void clearCapture();
    bool isCapturing() const noexcept;
    double getCapturedSeconds() const noexcept;
    int getDroppedSamples() const noexcept;
    bool hasReachedCaptureLimit() const noexcept;
    /** The formats the editor writes exports with. Owned here rather than
        borrowed from the app: a plugin is handed to its editor and nothing
        else, and an export that silently does nothing because no format
        manager arrived is the worst way to find that out.
    */
    juce::AudioFormatManager& getAudioFormats() noexcept;

    /** Counts up whenever the clip is replaced, so an open editor can redraw
        when there is something new and stay still when there is not.
    */
    int getCaptureVersion() const noexcept;

    void fillInPluginDescription(juce::PluginDescription& description) const override;

    const juce::String getName() const override;
    void prepareToPlay(double sampleRate, int blockSize) override;
    void releaseResources() override;
    /** Only the float path is ours; the double one stays the base class's,
        which would otherwise be hidden rather than inherited.
    */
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
    /** Drains the ring and, when enough has arrived, rebuilds the clip. */
    void timerCallback() override;
    /** Replaces the clip with the capture as it now stands. Once the capture
        has stopped its audio moves into the clip rather than being copied:
        the store is only needed while a take is growing.
    */
    void rebuildClip();
    /** A saved note session put back on the audio just loaded. */
    void restoreNoteSession(const juce::XmlElement& saved);
    /** The clip, made from audio already in memory, as the one being edited. */
    void installClip(std::unique_ptr<AudioClip> clip);
    /** How often the clip may be rebuilt, in milliseconds.

        Rebuilding copies the whole capture and re-reads it for peaks, so the
        cost grows with the recording while the benefit - watching the waveform
        arrive - does not. A long capture is rebuilt more slowly for that
        reason, not because anything breaks.
    */
    int getRebuildIntervalMs() const noexcept;
    /** Where captures and sends are written. The project's Samples folder when
        the host has said so, the music folder when it has not.
    */
    juce::File getWorkingFolder() const;
    /** Writes what is being edited to `file` as a wav. Empty on success. */
    juce::String writeEditedAudioTo(const juce::File& file);

    /** The audio and its name at one undo step; empty audio is "nothing".

        A step is first the whole audio as it was - shared with the clip, not
        copied, since a clip's buffer never changes once made. Once the step
        above it is taken it becomes a difference instead: only the part that
        was changed, plus how much of the state above it it shares at either
        end. A fade on two seconds of a four-minute file keeps two seconds.
    */
    struct UndoStep
    {
        juce::String name;
        /** The whole audio, or with `partial` only the part that differs. */
        std::shared_ptr<const juce::AudioBuffer<float>> audio;
        double sampleRate = 0.0;
        juce::String editedName;
        bool partial = false;
        /** With `partial`: samples taken from the start and the end of the
            state above, and that state's length, so a mismatch is caught. */
        int keptStart = 0, keptEnd = 0, baseLength = 0;
        size_t bytes() const noexcept;
    };
    std::vector<UndoStep> undoSteps, redoSteps;
    UndoStep currentStep(const juce::String& name) const;
    void restoreStep(const UndoStep& step);
    /** Pushes `step` on `stack`, first turning the step under it into a
        difference from it. */
    static void pushStep(std::vector<UndoStep>& stack, UndoStep step);
    /** Turns `below` into its difference from `above`, the state it is
        undone from, when that saves anything. */
    static void compact(UndoStep& below, const UndoStep& above);
    /** `step`'s whole audio, rebuilt from `above` when it is partial; null
        when `above` is not the state it was taken against. */
    static std::shared_ptr<const juce::AudioBuffer<float>> wholeAudio(const UndoStep& step, const UndoStep& above);
    /** Moves one step from `from` to `to`, the current audio going the other way. */
    bool stepAcross(std::vector<UndoStep>& from, std::vector<UndoStep>& to);
    /** Drops the oldest steps past this much audio held for undo. */
    static constexpr size_t maxUndoBytes = 128u * 1024u * 1024u;

    /** Playback: the message thread owns the buffer, the audio thread only
        borrows it inside a try-lock, so no reference is ever let go there. */
    juce::SpinLock playLock;
    std::shared_ptr<const juce::AudioBuffer<float>> playAudio;   // under playLock
    double playPosition = 0.0, playStep = 1.0;                  // under playLock
    int playFirst = 0, playEnd = 0;                             // under playLock
    bool playLoop = false, playActive = false;                  // under playLock
    std::atomic<double> shownPlayPosition { -1.0 };
    double hostSampleRate = 44100.0;
    std::function<void(double)> tempoCallback;
    /** Peaks since the editor last read them: [0] input, [1] output. */
    std::atomic<float> peakLeft[2] {}, peakRight[2] {};
    static void notePeaks(const juce::AudioBuffer<float>& buffer, std::atomic<float>& left, std::atomic<float>& right) noexcept;
    void renderPlayback(juce::AudioBuffer<float>& buffer);

    SampleCapture capture;
    std::function<std::unique_ptr<juce::XmlElement>()> marksProvider;
    std::function<void(const juce::XmlElement&)> marksConsumer;
    std::unique_ptr<juce::XmlElement> marks;
    std::weak_ptr<const juce::AudioBuffer<float>> marksFor;
    SampleCapture::Trigger captureTrigger = SampleCapture::Trigger::now;
    bool captureAppends = true;
    std::atomic<const Transport*> transport { nullptr };
    juce::AudioFormatManager audioFormats;
    std::unique_ptr<AudioClip> capturedClip;
    int captureVersion = 0;
    juce::uint32 lastRebuildMs = 0;
    juce::String editedName;
    juce::File workingFolder;
    /** The capture's own file inside the project, kept stable across saves so
        repeated saves overwrite one file instead of leaving a trail of them.
    */
    juce::String savedAudioFileName;
    /** Whether the audio has changed since it was last written out.

        The host asks for plugin state whenever it re-reads the session, which
        is far more often than the user saves - loading a plugin does it, so
        does dropping a clip. Two minutes of audio is 42 MB, and writing it
        again to say the same thing is the kind of cost that only shows up as
        the app feeling slow for no reason.
    */
    bool audioNeedsWriting = false;
    std::shared_ptr<NoteSession> noteSession = std::make_shared<NoteSession>();
    /** The file beside the project holding the audio as it was sung, and the
        audio it was last written from: written again only when that changes. */
    juce::String noteOriginalFileName;
    std::weak_ptr<const juce::AudioBuffer<float>> noteOriginalWritten;
    std::function<void(const juce::File&, const juce::String&)> sendToPlaylistCallback;
    std::function<void(const std::vector<RegionFile>&, bool, const juce::String&)> sendRegionsCallback;
    std::function<void(const std::vector<AudioAnalysis::Note>&, double, const juce::String&)> notesCallback;
    std::function<void(juce::Point<int>, const std::function<juce::File()>&)> dropAtCallback;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AudioEditorProcessor)
};

} // namespace djr
