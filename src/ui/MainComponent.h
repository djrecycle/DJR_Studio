#pragma once

#include <optional>

#include "AppCommands.h"
#include "ArrangementView.h"
#include "BrowserPanel.h"
#include "DJRLookAndFeel.h"
#include "EditorPanel.h"
#include "InsertChainPanel.h"
#include "app/AutoSave.h"
#include "app/CrashRecovery.h"
#include "app/SessionWindow.h"
#include "app/UserPreferences.h"
#include "SampleEditorView.h"

#include "plugins/AudioEditorProcessor.h"
#include "plugins/MidiSamplerProcessor.h"
#include "MenuBarView.h"
#include "MixerView.h"
#include "PanelHost.h"
#include "PluginBrowserView.h"
#include "PreferencesDialog.h"
#include "ProjectManagerDialog.h"
#include "StatusBar.h"
#include "TransportBar.h"

#include "app/EditHistory.h"
#include "app/Shortcuts.h"
#include "app/SessionState.h"
#include "app/Localisation.h"
#include "app/TypingKeyboard.h"
#include "audio/AudioEngine.h"
#include "audio/AudioTrack.h"
#include "audio/ExternalAppBridge.h"
#include "audio/MidiTrack.h"
#include "ExternalAppConnector.h"
#include "midi/MidiEngine.h"
#include "midi/PianoRollModel.h"
#include "plugins/PluginManager.h"
#include "plugins/PluginWindow.h"
#include "export/ExportManager.h"
#include "export/TrackRenderer.h"
#include "project/ProjectManager.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <vector>

namespace djr
{
class DrumsProcessor;

class MainComponent final : public juce::Component,
                            public juce::DragAndDropContainer,
                            private juce::ChangeListener,
                            private juce::Timer
{
public:
    enum class BrowserDockPosition
    {
        left,
        right,
        bottom
    };

    /** `startWith` is what the windows were just opened under. */
    explicit MainComponent(const UserPreferences& startWith);
    ~MainComponent() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

    /** Calls `onClose` once the session may be closed: straight away when
        there is nothing to lose, otherwise after offering to save it.
    */
    void requestClose(std::function<void()> onClose);

    /** Opens or makes the session the app was started for. Nothing is asked:
        there is nothing in the studio yet to lose.
    */
    void startSession(const Sessions::Choice& session);
    /** The opened project has been put into the studio. It is read at once
        but applied on the next message, so until then what the studio shows
        is the session before it. */
    bool isProjectApplied() const noexcept { return ! projectApplyPending; }
    /** Everything the project asked for is in: applied, its plugins loaded. */
    bool isSessionSettled() const noexcept { return sessionSettled; }
    /** How often the studio has been drawn: above zero, it is on screen. */
    int getPaintCount() const noexcept { return paintCount; }

private:
    /** Plain container that forwards its resize to an owner supplied layout pass,
        so nested StretchableLayoutResizerBars actually re-run the layout.
    */
    class LayoutHost final : public juce::Component
    {
    public:
        std::function<void()> onResized;
        void resized() override { if (onResized) onResized(); }
    };

    void layoutWorkspace();
    void buildDefaultPanelLayout(PanelHost& host, juce::Rectangle<int> area);
    void handleCommand(AppCommand command);
    /** UiScale::autoChoice or a percentage; saved, and applied live. */
    void setInterfaceScaleChoice(int choice);
    void applyThemeVariant(ThemeVariant variant);
    /** What is in force right now, saved or not. */
    UserPreferences getCurrentPreferences() const;
    /** Puts `preferences` in force; touches only what differs. */
    void applyPreferences(const UserPreferences& preferences);
    /** Sets the dialog's controls to what is in force. */
    void showPreferencesInDialog();
    /** After a control in the dialog changed something: is there anything to save? */
    void preferenceChanged();
    void openPreferences(int page);
    /** Installs a language and re-reads every caption that is not redrawn by a
        plain repaint - button texts and tooltips are set once, so they have to
        be asked for again.
    */
    void applyLanguage(Localisation::Language language);
    void toggleBrowserCollapsed();
    void toggleBrowserMinimized();
    void cycleBrowserDock();
    void toggleBrowserVisible();
    void refreshBrowserLayoutState();
    void refreshMenuState();
    /** The insert chain is a column of the mixer, so it shows only with it. */
    bool isInsertChainShown() const;
    void showInsertChain(bool shouldShow);
    juce::var capturePanelLayout() const;
    void applyPanelLayout(const juce::var& layout);
    void syncBrowserPluginLibrary();
    void showDialog(juce::Component* dialog);
    void closeDialogs();
    int getBrowserPrimarySize() const noexcept;

    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void timerCallback() override;
    /** Arms or disarms recording: audio to disk, MIDI into the active clip. */
    void toggleRecording();
    /** Arms everything and starts writing. Split out so the count-in can call it
        once the click has finished.
    */
    void beginRecording();
    void toggleMetronome();
    void setCountInBars(int bars);
    void collectRecordedNotes();
    /** Decodes `file` and drops it on `trackIndex` at `startBeat`. */
    void sendRegionsToSampler(const std::vector<AudioEditorProcessor::RegionFile>& files);
    bool addAudioClipToTrack(int trackIndex, const juce::File& file, double startBeat,
                             AudioClip::Marks marks = {});
    /** Gives the built-in editor the two things only the host knows: which
        folder the project keeps its audio in, and where a "send" should land.
        Called for every plugin; does nothing for the ones that are not it.
    */
    void prepareBuiltInEditor(juce::AudioPluginInstance& plugin, int trackIndex);
    /** Plays `note` as the on-screen keyboard would - lit on the piano roll,
        recorded - when the track `plugin` is on is the one live playing goes
        to. False, doing nothing, when it is not.
    */
    bool playAsLiveNote(const juce::AudioProcessor& plugin, int note, float velocity);
    /** A short note down the live path: lit on the keyboard, heard on the
        selected track, kept by a recording.
    */
    void strikeLiveNote(int note, float velocity);
    /** Which strike each held note belongs to, so an early release does not
        end a later one.
    */
    std::array<juce::uint32, 128> liveStrikeStamps {};
    /** Keeps the controller's pads playing DJR Drums as mapped: the pad map
        is applied while a track with the kit takes live playing, and a pad
        struck while learning becomes the learning drum's. Every tick.
    */
    void syncDrumPads();
    juce::uint32 seenHardwareNotes = 0;
    juce::int64 appliedPadMap = -1;
    /** The built-in editor already on a track, or nullptr. */
    /** Detect's "Set project tempo", from the panel or the editor plugin. */
    void setProjectTempoFromDetection(double bpm);
    AudioEditorProcessor* findBuiltInEditor(int trackIndex);
    /** Hands a clip's audio to the editor and brings its window up. */
    void openClipInBuiltInEditor(AudioEditorProcessor& editor, int trackIndex, int clipIndex);
    /** "New audio track" hands this the track it just created, so it starts
        with the built-in editor already inserted instead of the user having
        to add it by hand.
    */
    void autoAddBuiltInEditorToTrack(int trackIndex);
    /** Gives a MIDI track the built-in sampler as its instrument, unless it
        already has one - "New MIDI track" hands this the track it just
        created, and it also runs once at startup over every MIDI track the
        mixer already has, so a fresh project never has a track that
        answers with nothing but the tonal preview voice. A track named
        Drums gets DJR Drums instead (DrumsProcessor::isStarterFor), and so
        does one with `drums` set - a part read off MIDI channel 10.
    */
    void autoAddMidiSamplerToTrack(int trackIndex, bool drums = false);
    /** Loads a starter sound onto pad 0 (kit-appropriate pads for a track
        named "Drums") of a freshly created sampler, keyed on `trackName` -
        "Drums" gets a small kit, "Bass"/"Pad"/"Keys" (and anything else)
        get a single pluck/swell suited to that name, so a track answers a
        note before the user has loaded a real sample into it.
    */
    void populateStarterKit(MidiSamplerProcessor& sampler, const juce::String& trackName);
    /** First audio track at or after the selection, so takes land somewhere sensible. */
    int findAudioTrackForRecording();
    /** Empties the studio into a new session and gives it its folder. */
    void createSession(const juce::File& file);
    /** Offers the sessions there are, or a new one, and goes there once the
        one that is open has been taken care of.
    */
    void chooseSession(SessionChooser::Page page);
    /** As opening it does, after the question about unsaved changes. */
    void switchToSession(const Sessions::Choice& session);
    /** Everything of the session that is open and not in its tracks: undo
        steps, playback, dialogs.
    */
    void leaveCurrentSession();
    /** What a session keeps besides the music: Preferences, and how the
        workspace is set up.
    */
    juce::StringPairArray captureSessionSettings();
    void applySessionSettings(const juce::StringPairArray& settings);
    /** Puts the settings and panel layout as they are now into the session's
        file, without saving the music along with them.
    */
    void saveSessionSettings();
    /** `onDone` hears whether the project ended up saved - false when the
        write failed or the file chooser was cancelled.
    */
    /** `target`, given, is written to as Save As would, without asking. */
    void saveProject(bool forceChooser, std::function<void(bool saved)> onDone = {}, const juce::File& target = {});
    /** FL's Ctrl+N: the project saved again beside itself, numbered - song_2,
        song_3 - and carried on with from there. */
    void saveNewVersion();
    /** Writes the project and, if that worked, notes what is now on disk. */
    bool writeProjectTo(const juce::File& file, juce::String& error);
    /** Everything that decides whether saving is safe starts over: called
        when the session is about to hold another project.
    */
    void beginProjectLoad();
    /** Notes the moment the session is whole, and what it holds right then. */
    void updateSettledState();
    /** Asks, once a project has loaded, whether its Drums tracks still on
        DJR MIDI Sampler should move to DJR Drums - and does it if so. */
    void offerDrumsMigration();
    void migrateDrumsTracks();
    /** Compares the session, as it would be saved, with what was last saved. */
    bool hasUnsavedChanges();
    void refreshProjectInfo();
    void runAutoSave();
    /** Keeps a copy of unsaved work apart from the project file, for after a
        crash (see CrashRecovery), and removes it when there is nothing unsaved. */
    void runRecoverySnapshot();
    /** At the first start the project is whole: asks about each copy left behind. */
    void offerRecovery();
    void recoverFrom(const CrashRecovery::Entry& entry);
    void discardRecoveryFor(const juce::File& original);
    void toggleAutoSave();
    /** Asks first what becomes of note edits that can still be changed note
        by note, then whether to save. */
    void askToSaveBeforeClosing();
    void askToSaveChanges();
    /** The Audio Editors with note edits that can still be changed, track by
        track, with the track each is on. */
    std::vector<std::pair<AudioEditorProcessor*, juce::String>> findEditableNoteEdits();
    /** Plugins the project has that the session does not, for whatever reason. */
    juce::StringArray getMissingPlugins() const;
    void openProjectFile(const juce::File& file);
    /** Asks for format and bit depth, then for where to put the result: one
        mixdown file, or with `stems` a folder of one file per track.
    */
    void exportAudio(bool stems = false);
    void exportAudioTo(const ExportManager::Options& choices);
    void exportStemsTo(const ExportManager::Options& choices);
    /** Asks for a .mid file and brings its notes in (see importMidiFile). */
    void importMidi();
    /** One part on its own goes into the selected MIDI track's pattern when
        that pattern is still empty; otherwise every part gets a new track,
        so nothing already written is ever overwritten.
    */
    void importMidiFile(const juce::File& file);
    /** Puts the notes heard in some audio on a new MIDI track, from the start
        of the pattern, with a sampler so they can be heard at once. */
    void addDetectedNotes(const std::vector<AudioAnalysis::Note>& notes, double sampleRate, const juce::String& name);
    /** Writes every unmuted MIDI track to a .mid file: the song as laid out
        on the playlist in song mode, the active pattern in pattern mode.
    */
    void exportMidi();
    /** Format, depth and length the device and transport dictate right now. */
    ExportManager::Options withSessionSettings(ExportManager::Options options);
    /** Last beat any track has content on, so exports cover the whole song. */
    double getSongLengthBeats();
    void showError(const juce::String& title, const juce::String& message);
    void setStatusMessage(const juce::String& message);
    void markDirty();
    /** Which plugin of a track an "open editor" request refers to. */
    enum class PluginSlot
    {
        automatic,  ///< instrument if there is one, otherwise the last insert
        instrument,
        insert
    };

    void loadSelectedPluginIntoTrack(int pluginIndex, int trackIndex);
    /** An External Apps row was activated - connects to the currently
        selected track's own input, the same track double clicking a plugin
        would load onto. Asks first if DJR_Studio's audio device is not
        already JACK (switching is not undoable mid-playback without a
        moment's audio dropout), then hands off to beginExternalAppConnect().
    */
    void connectExternalApp(int appIndex);
    /** The actual launch-then-connect, once JACK is confirmed as the current
        device (or already was). Gives `trackIndex` its own input channel
        pair first if it does not already have one (see
        AudioEngine::maxInputChannels), so it never lands on whatever pair
        another track happens to be using.
    */
    void beginExternalAppConnect(const ExternalApp& app, int trackIndex);
    /** "Quit" from an External Apps row's right-click menu. */
    void quitExternalApp(int appIndex);
    void openTrackPluginEditor(int trackIndex);
    /** "+ FX" on a mixer strip: the plugin library's effects, by format and maker. */
    void showAddInsertMenu(int trackIndex);
    void openTrackPlugin(int trackIndex, PluginSlot slot, int insertIndex);
    /** `plugin` may be nullptr: a channel with no generator still has a window. */
    void showPluginWindow(juce::AudioProcessor* plugin, Track* track);
    /** Drops the generator-less channel window for `track`, if one is open. */
    void closeEmptyChannelWindow(Track* track);
    /** Drops every window whose track is no longer in the mixer. */
    void closeWindowsForMissingTracks();
    /** Drops the window open on `processor`, if any - called just before a
        track destroys a plugin instance, so an open editor never outlives
        the object it is showing.
    */
    void closeWindowForProcessor(juce::AudioProcessor* processor);
    /** Wires every current track's onPluginAboutToBeRemoved so a plugin or
        instrument being removed always closes its own window first. Needs
        re-running whenever the track list changes - a new track starts with
        the callback unset.
    */
    void wirePluginLifecycleNotifications();
    /** Rebuilds the pitch-preserved copies when the tempo has moved. */
    void prepareWarpedClips();
    /** Stops the arrangement view auto-scrolling while the piano roll has
        the room; restores it once the step sequencer takes over.
    */
    void handleEditorViewChanged();
    /** Keeps session, transport and the mode buttons in sync even when the
        requested mode is already selected in the transport bar.
    */
    void setPatternPlaybackMode(bool shouldUsePatternMode);
    /** Auditioning one pattern should only sound its own track. Captures
        whatever solo state the user had set by hand the first time it kicks
        in, and leaves it alone on every track switch after that, so
        endPatternAuditionSolo() has the pre-audition mix to hand back.
    */
    void beginPatternAuditionSolo(int trackIndex);
    /** Hands the manual solo state back once Song mode takes back over. */
    void endPatternAuditionSolo();
    void soloTrackExclusively(int trackIndex);
    void selectTrack(int trackIndex);
    /** The Demo tab's "Use in pattern": the groove becomes the active pattern
        of the track holding `drums`. */
    void useGroove(DrumsProcessor& drums, const juce::String& grooveId);
    /** Points the mixer and its insert column at the master. */
    void selectMaster();
    /** Pushes the current selection into every panel and the audio engine. */
    void applySelectionToPanels();
    /** Reverses or replays the last edit, then re-reads the model everywhere. */
    void undoEdit();
    void redoEdit();

    // Keyboard shortcuts - FL Studio's; see app/Shortcuts.h -------------------
    /** Where the user last clicked, which decides what a key means there. */
    enum class ClickedPanel { playlist, editor, mixer };
    Shortcuts::Area getShortcutArea() const;
    void notePanelClicked(juce::Component* clicked);
    bool runShortcut(Shortcuts::Action action, const juce::KeyPress& key);
    bool runPlaylistShortcut(Shortcuts::Action action);
    void stepPattern(int delta);
    void selectNextEmptyPattern();
    void toggleSnapOff();
    void togglePrecount();
    void toggleTypingKeyboard();
    void shiftKeyboardOctave(int delta);
    void closePluginWindows();
    void toggleEditorPage(bool pianoRoll);
    void soloSelectedTrack();

    struct ClickWatcher;
    std::unique_ptr<ClickWatcher> clickWatcher;
    ClickedPanel lastClickedPanel = ClickedPanel::playlist;
    /** What Backspace puts back after turning the snap off. */
    SnapUnit snapBeforeOff = SnapUnit::line;
    /** What Ctrl+P puts back after turning the count-in off. */
    int countInBeforeOff = 1;
    /** Ctrl+Z undid last, with nothing done since: the next one redoes. */
    bool ctrlZUndid = false;
    /** Points every editor's undo hook at the history. */
    void wireUndoHooks();
    /** Asks for a new name for `patternIndex` and stores it on the session. */
    void renamePattern(int patternIndex);
    /** Asks for a new name for a track and pushes it everywhere it is shown. */
    void renameTrack(int trackIndex, const juce::String& newName);
    /** Renders one track on its own to a wav under Renders/. Empty on failure,
        which it has already reported.
    */
    juce::File renderTrackToFile(int trackIndex, const juce::String& suffix);
    /** Freezes the track, or unfreezes it when it already is. */
    void freezeTrack(int trackIndex);
    /** Renders the track onto a new audio track, leaving the source alone. */
    void bounceTrackToAudio(int trackIndex);
    /** Copies the track - content, mix settings, routing and plugins with
        their state - onto a new track at the end of the list. */
    void duplicateTrack(int trackIndex);
    /** A plugin as the project file stores it: description, state, bypass. */
    juce::var capturePluginState(juce::AudioPluginInstance& plugin, bool isInstrument, bool bypassed);
    /** Instrument then inserts in order, plus any that failed to load. */
    juce::Array<juce::var> capturePluginsOfTrack(Track& track);
    /** Pushes the active pattern's name into the editor header. */
    void refreshPatternName();
    /** Beats the active pattern loops for: the manual length, or its content. */
    double getEffectivePatternLength(int patternIndex);
    /** Re-points the loop and the playlist at the pattern's real length. */
    void refreshPatternLength();
    void synchroniseProjectState();
    /** Makes the mixer hold the project's tracks - as many as it names, each of
        the kind it asks for - and points the views at the new list.
    */
    void rebuildTrackListForProject();
    void applyProjectToSession();
    /** Rebuilds a track's plugins from the project, restoring their state. */
    /** Opens the sample editor on one audio clip, from a double click in the
        playlist or from the View menu.
    */
    void showSampleEditor(int trackIndex, int clipIndex);
    void restorePluginsForTrack(int trackIndex, const juce::Array<juce::var>& pluginStates);
    /** Reloads a track's audio clips from disk with their trim and warp. */
    void restoreAudioClipsForTrack(int trackIndex, const juce::Array<juce::var>& clipStates);
    /** Replaces a track's automation lanes with the ones in the project. */
    void restoreAutomationForTrack(int trackIndex, const juce::Array<juce::var>& laneStates);
    /** Re-points every output and send. Runs after the whole track list exists,
        because a destination is an index into it.
    */
    void restoreRoutingFromProject();
    /** Reloads a frozen track's render, or leaves the track unfrozen when the
        file has gone missing.
    */
    void restoreFreezeForTrack(int trackIndex, const juce::String& frozenPath);
    Track* getTrack(int index) noexcept;

    DJRLookAndFeel lookAndFeel;

    SessionState sessionState;
    AudioEngine audioEngine;
    /** Declared after the engine: it holds a reference to the engine's mixer. */
    EditHistory editHistory { audioEngine.getMixer(), &audioEngine.getTransport(), &sessionState };
    MidiEngine midiEngine;
    /** The computer keyboard as a MIDI controller, for when there is no
        hardware one plugged in.
    */
    TypingKeyboard typingKeyboard;
    PianoRollModel pianoRollModel;
    PluginManager pluginManager;
    ProjectManager projectManager;

    LayoutHost workspace;
    PanelHost panelHost;

    MenuBarView menuBar;
    TransportBar transportBar;
    BrowserPanel browserPanel;
    ExternalAppConnector externalAppConnector;
    ArrangementView arrangementView;
    EditorPanel editorPanel;
    PluginBrowserView pluginBrowserView;
    InsertChainPanel insertChainPanel;
    SampleEditorView sampleEditorView;
    MixerView mixerView;
    StatusBar statusBar;

    ProjectManagerDialog projectManagerDialog;
    PreferencesDialog preferencesDialog;

    std::unique_ptr<juce::TooltipWindow> tooltipWindow;
    std::unique_ptr<juce::FileChooser> fileChooser;
    std::unique_ptr<SessionWindow> sessionWindow;
    /** What each open plugin is shown in: a panel for DJR's own, a window of
        its own for one with a native GUI. */
    std::vector<std::unique_ptr<PluginView>> pluginWindows;

    ExportManager exportManager;
    TrackRenderer trackRenderer;
    juce::AudioFormatManager audioFormats;
    double recordingStartBeat = 0.0;
    /** Bars of click before recording starts; 0 disables the count-in. */
    int countInBars = 0;
    bool waitingForCountIn = false;
    /** Whether the click was already on, so the count-in can put it back. */
    bool metronomeWasEnabled = false;
    BrowserDockPosition browserDockPosition = BrowserDockPosition::left;
    bool browserCollapsed = false;
    bool browserMinimized = false;
    bool browserVisible = true;
    bool autoOpenPluginEditor = true;
    bool projectDirty = false;

    /** In force, whatever the piano roll's override is doing meanwhile. */
    UserPreferences preferences;
    /** What Revert goes back to. */
    UserPreferences preferencesWhenOpened;
    /** A close that is waiting for the Preferences dialog's question. */
    std::function<void()> closeAfterPreferences;

    bool autoSaveOn = true;
    juce::uint32 lastAutoSaveCheck = 0;
    juce::uint32 lastRecoveryCheck = 0;
    bool recoveryOffered = false;
    /** Whose copy is kept now, so it can be removed when that project is saved under another name. */
    juce::File recoveryOf;
    bool recoveryWritten = false;
    /** So a reason auto-save is paused is reported once, not every minute. */
    AutoSave::Verdict lastAutoSaveVerdict = AutoSave::Verdict::wait;
    /** The file on disk as this session last read or wrote it. */
    juce::Time projectFileTime;
    juce::int64 savedContentHash = 0;
    /** The mixer and its insert column are on the master, which the session
        cannot select; cleared as soon as a track is picked.
    */
    bool masterSelected = false;
    /** False from asking for a project until the session holds all of it. */
    bool sessionSettled = false;
    int paintCount = 0;
    /** The project file has been read, but the session still holds the old one. */
    bool projectApplyPending = false;
    /** The session was made just now: its MIDI tracks get the instrument new
        ones do, and the file is written again once they have it.
    */
    bool sessionIsNew = false;
    /** Asked already for the project now open: "Later" means the next open. */
    bool drumsMigrationAsked = false;
    /** The project was changed by the migration as it reloaded: once settled,
        it has unsaved changes against this - what the file holds. */
    std::optional<juce::int64> hashBeforeMigration;
    int ticksSinceLoad = 0;
    /** Built-ins a new track is given by itself that are still on their way. */
    int autoLoadsPending = 0;
    /** Counts projects, so a plugin that finishes loading after another
        project was opened is told apart from that project's own.
    */
    int projectGeneration = 0;
    juce::StringArray pluginsStillLoading;
    juce::StringArray pluginsFailedToLoad;
    /** Set while a close request waits for loading, or for an answer. */
    std::function<void()> pendingClose;
    juce::uint32 closeRequestedAt = 0;
    bool closePromptOpen = false;
    /** Answers to the note edits question, acted on when the project is saved
        on the way out: the editors whose edits become the audio, and whether
        a remembered answer changed what there is to save. */
    std::vector<AudioEditorProcessor*> noteEditsToApply;
    bool noteChoicesChanged = false;
    /** Captured once per piano-roll visit; the velocity-lane toggle also
        refreshes the editor, so it must not overwrite the original value.
    */
    bool pianoRollFollowOverrideActive = false;
    bool wasFollowingPlayhead = true;

    /** Set once when pattern-audition solo first kicks in, so a later track
        switch while still auditioning does not overwrite it with the
        exclusive-solo state audition itself put in place.
    */
    bool patternAuditionSoloActive = false;
    juce::Array<bool> soloStateBeforeAudition;

    /** Tempo the warped clips were last stretched for. */
    double lastWarpTempo = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};

} // namespace djr
