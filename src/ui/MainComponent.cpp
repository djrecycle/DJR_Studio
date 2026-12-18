#include "MainComponent.h"

#include <limits>

#include "plugins/LoadablePluginFile.h"
#include "project/DrumsMigration.h"

#include "app/Settings.h"
#include "app/UiScale.h"

#include "PanelLayoutMigration.h"
#include "Theme.h"
#include "audio/BusTrack.h"
#include "midi/MidiFileIO.h"
#include "plugins/DrumsProcessor.h"
#include "plugins/drums/DrumInputMap.h"
#include "plugins/MidiSamplerProcessor.h"
#include "plugins/StarterKitSamples.h"
#include "project/ProjectTrackLayout.h"
#include "utils/FileUtils.h"
#include "utils/Logger.h"

#include <algorithm>
#include <utility>
#include <map>

namespace djr
{

namespace
{
    constexpr int menuBarHeight = Metrics::menuBarHeight;
    constexpr int transportHeight = Metrics::transportHeight;
    constexpr int statusBarHeight = Metrics::statusBarHeight;
    constexpr int bottomBrowserHeight = 170;
    constexpr int gap = Metrics::gap;

    const juce::String playlistPanelId = "playlist";
    const juce::String editorPanelId = "editor";
    const juce::String mixerPanelId = "mixer";
    const juce::String pluginsPanelId = "plugins";
    const juce::String insertPanelId = "inserts";

    /** A session counts as whole no sooner than this many timer ticks after a
        project starts loading: the last of it arrives in messages posted along
        the way. Ticks rather than time, which also passes while a slow start
        keeps those messages waiting.
    */
    constexpr int settleTicks = 12;
    /** How long closing waits for plugins that are still loading. */
    constexpr juce::uint32 closeWaitMs = 10000;
    const juce::String samplePanelId = "sample";

    /** JUCE builds every TooltipWindow opaque, which tells it nothing behind
        the tip needs painting - but DJRLookAndFeel draws the tip with rounded
        corners, so those corners showed black. It lives inside this window,
        not on the desktop, so it can simply let the panel behind show through.
    */
    std::unique_ptr<juce::TooltipWindow> makeTooltipWindow(juce::Component& parent)
    {
        auto window = std::make_unique<juce::TooltipWindow>(&parent, 600);
        window->setOpaque(false);
        return window;
    }
}

struct MainComponent::ClickWatcher final : public juce::MouseListener
{
    explicit ClickWatcher(MainComponent& ownerToUse) : owner(ownerToUse) {}

    void mouseDown(const juce::MouseEvent& event) override
    {
        owner.notePanelClicked(event.eventComponent);
    }

    MainComponent& owner;
};

MainComponent::MainComponent(const UserPreferences& startWith)
    : midiEngine(audioEngine.getDeviceManager(), audioEngine.getTransport()),
      transportBar(audioEngine),
      arrangementView(audioEngine.getMixer(), audioEngine.getTransport()),
      editorPanel(pianoRollModel, audioEngine.getTransport()),
      pluginBrowserView(pluginManager, audioEngine.getMixer()),
      insertChainPanel(audioEngine.getMixer()),
      mixerView(audioEngine.getMixer(), insertChainPanel),
      statusBar(audioEngine),
      preferencesDialog(audioEngine.getDeviceManager(), audioEngine)
{
    juce::LookAndFeel::setDefaultLookAndFeel(&lookAndFeel);
    tooltipWindow = makeTooltipWindow(*this);
    Tooltips::setOn(true);
    audioFormats.registerBasicFormats();

    workspace.onResized = [this] { layoutWorkspace(); };

    addAndMakeVisible(workspace);

    workspace.addAndMakeVisible(menuBar);
    workspace.addAndMakeVisible(transportBar);
    workspace.addAndMakeVisible(browserPanel);
    workspace.addAndMakeVisible(panelHost);
    workspace.addAndMakeVisible(statusBar);

    panelHost.addPanel(playlistPanelId, "Playlist", Icon::lines, arrangementView);
    panelHost.addPanel(editorPanelId, "Editor", Icon::notes, editorPanel);
    panelHost.addPanel(mixerPanelId, "Mixer", Icon::waveform, mixerView);
    panelHost.addPanel(pluginsPanelId, "Plugins", Icon::plug, pluginBrowserView);
    // Closed until a clip asks for it: a window with nothing in it
    // is a window in the way.
    panelHost.addPanel(samplePanelId, "Sample Editor", Icon::waveform, sampleEditorView);
    panelHost.setPanelOpen(samplePanelId, false);

    panelHost.setLayoutBuilder([this] (PanelHost& host, juce::Rectangle<int> area)
    {
        buildDefaultPanelLayout(host, area);
    });
    panelHost.onPanelStateChanged = [this] { refreshMenuState(); };

    workspace.addChildComponent(projectManagerDialog);
    workspace.addChildComponent(preferencesDialog);

    // Wiring -----------------------------------------------------------------
    menuBar.setCommandHandler([this] (AppCommand command) { handleCommand(command); });

    browserPanel.setCollapseToggleCallback([this] { toggleBrowserCollapsed(); });
    browserPanel.setMinimizeToggleCallback([this] { toggleBrowserMinimized(); });
    browserPanel.setDockCycleCallback([this] { cycleBrowserDock(); });
    // A file dragged onto the playlist - from the audio editor, or from a file
    // manager - lands on the track it was dropped on rather than the selected
    // one: the pointer already said which track was meant.
    arrangementView.setFileDropCallback([this] (const juce::File& file, int trackIndex, double beat)
    {
        if (file.hasFileExtension(".mid;.midi"))
            importMidiFile(file);
        else
            addAudioClipToTrack(trackIndex, file, beat);
    });

    browserPanel.setFileActivatedCallback([this] (const juce::File& file)
    {
        if (file.hasFileExtension(".djrs"))
        {
            switchToSession({ file, false });
            return;
        }

        if (file.hasFileExtension(".mid;.midi"))
        {
            importMidiFile(file);
            return;
        }

        if (file.hasFileExtension(".wav;.aif;.aiff;.flac;.mp3;.ogg"))
        {
            // Drop it on the selected audio track at the playhead.
            addAudioClipToTrack(sessionState.getSelectedTrack(),
                                file,
                                audioEngine.getTransport().getPositionBeats());
            return;
        }

        setStatusMessage("Preview " + file.getFileName() + TRANS(" is not supported yet."));
    });

    // Double clicking a plugin in the browser loads it onto the selected track,
    // the same way double clicking a sample drops it on one.
    browserPanel.setPluginActivatedCallback([this] (int pluginIndex)
    {
        loadSelectedPluginIntoTrack(pluginIndex, sessionState.getSelectedTrack());
    });

    browserPanel.setExternalAppActivatedCallback([this] (int appIndex)
    {
        connectExternalApp(appIndex);
    });

    browserPanel.setExternalAppQuitRequestedCallback([this] (int appIndex)
    {
        quitExternalApp(appIndex);
    });

    // The editor's Grid chip is SNAP by another name: picked there, it is
    // set here, and both show it.
    editorPanel.onGridChosen = [this] (SnapUnit unit) { transportBar.setSnapUnit(unit); };
    transportBar.setSnapChangeCallback([this] (SnapUnit unit)
    {
        // Each editor resolves Line and Cell against its own zoom and grid.
        arrangementView.setSnapUnit(unit);
        editorPanel.setSnapUnit(unit);
        setStatusMessage("Snap: " + getSnapUnitLabel(unit));
    });
    transportBar.setPatternModeChangeCallback([this] (bool patternMode)
    {
        // Pattern mode auditions one track in isolation; Song mode hands
        // back whatever solo state the user had set by hand before that.
        if (patternMode)
            beginPatternAuditionSolo(sessionState.getSelectedTrack());
        else
            endPatternAuditionSolo();

        sessionState.setSongMode(! patternMode);
        setStatusMessage(patternMode
                             ? TRANS("Pattern mode: the active pattern loops.")
                             : TRANS("Song mode: plays the pattern placements on the playlist."));
    });
    transportBar.setRecordToggleCallback([this] { toggleRecording(); });
    transportBar.setTimeSignatureChangeCallback([this] (int numerator, int denominator)
    {
        // Record before applying, or the snapshot captures the new value.
        editHistory.pushSnapshot("Time signature");
        audioEngine.getTransport().setTimeSignature(numerator, denominator);

        // Bar lines, the loop length and the step grid all derive from this.
        refreshPatternLength();
        arrangementView.repaint();
        editorPanel.repaint();
        markDirty();
        setStatusMessage("Time signature: "
                       + juce::String(audioEngine.getTransport().getTimeSignatureNumerator()) + "/"
                       + juce::String(audioEngine.getTransport().getTimeSignatureDenominator()));
    });
    transportBar.setMetronomeToggleCallback([this] { toggleMetronome(); });
    transportBar.setUndoCallback([this] { undoEdit(); });
    transportBar.setRedoCallback([this] { redoEdit(); });

    arrangementView.setTrackSelectedCallback([this] (int trackIndex) { selectTrack(trackIndex); });
    arrangementView.setTrackRenameCallback([this] (int trackIndex, const juce::String& newName)
    {
        renameTrack(trackIndex, newName);
    });
    arrangementView.setTrackFreezeCallback([this] (int trackIndex) { freezeTrack(trackIndex); });
    arrangementView.setTrackChannelCallback([this] (int trackIndex) { openTrackPluginEditor(trackIndex); });
    arrangementView.setTrackBounceCallback([this] (int trackIndex) { bounceTrackToAudio(trackIndex); });
    arrangementView.setTrackDuplicateCallback([this] (int trackIndex) { duplicateTrack(trackIndex); });
    arrangementView.setClipEditedCallback([this]
    {
        pianoRollModel.notifyClipChanged();
        markDirty();
    });
    arrangementView.setAudioClipOpenRequestCallback([this] (int trackIndex, int clipIndex)
    {
        showSampleEditor(trackIndex, clipIndex);
    });
    arrangementView.setTrackListChangedCallback([this]
    {
        closeWindowsForMissingTracks();
        wirePluginLifecycleNotifications();
        mixerView.refreshStrips();
        insertChainPanel.refresh();
        pluginBrowserView.refreshTrackList();
        selectTrack(arrangementView.getSelectedTrack());
        markDirty();
    });
    arrangementView.setAudioTrackAddedCallback([this] (int trackIndex)
    {
        autoAddBuiltInEditorToTrack(trackIndex);
    });
    arrangementView.setMidiTrackAddedCallback([this] (int trackIndex)
    {
        autoAddMidiSamplerToTrack(trackIndex);
    });

    // Covers the tracks the mixer already starts with; new ones get the same
    // wiring above, whenever the track list changes.
    wirePluginLifecycleNotifications();

    // The mixer's own starting tracks never go through "New MIDI track", so
    // nothing above would ever give them an instrument - caught up once
    // here instead, the same call a fresh MIDI track gets either way.
    for (int i = 0; i < audioEngine.getMixer().getNumTracks(); ++i)
        autoAddMidiSamplerToTrack(i);

    arrangementView.setClipOpenRequestCallback([this] (int trackIndex, int patternIndex)
    {
        // Double clicking a clip should land you on its notes: right track, right
        // pattern, editor open and showing the piano roll.
        selectTrack(trackIndex);
        sessionState.setActivePattern(patternIndex);
        panelHost.setPanelOpen(editorPanelId, true);

        // Editing notes wants the room, so the editor comes up full size.
        if (auto* panel = panelHost.findPanel(editorPanelId))
        {
            panel->setRolledUp(false);
            panel->setMaximised(true);
            panel->toFront(true);
        }

        editorPanel.showPianoRoll();

        // Opening a clip to audition its notes should loop that pattern alone,
        // not play the whole playlist underneath it, and only that track
        // should be heard while it does.
        setPatternPlaybackMode(true);
        beginPatternAuditionSolo(trackIndex);

        refreshMenuState();
        setStatusMessage("Piano roll: " + juce::String(getTrack(trackIndex) != nullptr
                                                           ? getTrack(trackIndex)->getName()
                                                           : juce::String())
                       + " - PAT " + juce::String(patternIndex + 1));
    });

    arrangementView.setPatternNameProvider([this] (int patternIndex)
    {
        return sessionState.getPatternName(patternIndex);
    });
    arrangementView.setPatternLengthProvider([this] (int patternIndex)
    {
        return getEffectivePatternLength(patternIndex);
    });
    arrangementView.setPatternRenameCallback([this] (int patternIndex) { renamePattern(patternIndex); });
    editorPanel.setPatternRenameCallback([this] { renamePattern(sessionState.getActivePattern()); });

    // The track name next to the pattern badge is the channel these notes go
    // to - clicking it picks a different MIDI track to edit, without a trip
    // back to the playlist or the mixer. Opening the instrument itself is
    // still one click away, from the mixer channel or the insert chain.
    editorPanel.setTrackListProvider([this]
    {
        std::vector<EditorPanel::PickableTrack> tracks;
        auto& mixer = audioEngine.getMixer();

        for (int i = 0; i < mixer.getNumTracks(); ++i)
            if (auto* track = mixer.getTrack(i); track != nullptr && track->getKind() == TrackKind::midi)
                tracks.push_back({ i, track->getName() });

        return tracks;
    });
    editorPanel.setTrackChangedCallback([this] (int trackIndex) { selectTrack(trackIndex); });

    // The scale badge is the roll's own UI, but the choice belongs to the
    // session - every other panel that cares (none yet, but the project file
    // does) reads it from there, not from the roll directly.
    editorPanel.setScaleChangedCallback([this] (Scale newScale) { sessionState.setScale(newScale); });
    editorPanel.setQuantizeCallback([this] (int moved)
    {
        setStatusMessage(moved > 0 ? TRANS("Quantized notes: ") + juce::String(moved)
                                   : TRANS("Notes are already on the grid"));
    });

    wireUndoHooks();

    // Before the piano roll gets a say: what it suspends, and hands back
    // later, has to be the saved choice rather than the built-in default.
    preferences = startWith;
    arrangementView.setFollowPlayhead(preferences.autoScroll);
    autoOpenPluginEditor = preferences.autoOpenEditor;
    typingKeyboard.setEnabled(preferences.typingKeyboard);
    typingKeyboard.setKeymap(preferences.simpleKeymap ? TypingKeyboard::Keymap::simple
                                                      : TypingKeyboard::Keymap::flStudio);
    typingKeyboard.setBaseOctave(preferences.typingOctave);

    if (! preferences.tooltips)
        tooltipWindow = nullptr;

    Tooltips::setOn(preferences.tooltips);

    editorPanel.setViewChangedCallback([this] { handleEditorViewChanged(); });
    handleEditorViewChanged();
    editorPanel.setPatternChangedCallback([this] (int patternIndex)
    {
        sessionState.setActivePattern(patternIndex);
    });
    editorPanel.setPatternLengthChangedCallback([this] (double beats)
    {
        editHistory.pushSnapshot(TRANS("Pattern length"));
        sessionState.setPatternLengthBeats(sessionState.getActivePattern(), beats);
        refreshPatternLength();
        setStatusMessage(beats <= 0.0
                             ? TRANS("Pattern length follows its contents.")
                             : TRANS("Pattern length locked to ")
                                   + juce::String(beats / audioEngine.getTransport().getBeatsPerBar(), 0)
                                   + " bar.");
    });
    editorPanel.setKeyboardMessageCallback([this] (const juce::MidiMessage& message)
    {
        midiEngine.postLiveMessage(message);
    });

    midiEngine.onHardwareMessage = [this] (const juce::MidiMessage& message)
    {
        editorPanel.showExternalMidi(message);
    };

    // Driving the on-screen keyboard's state rather than the engine directly:
    // the keys light up and the live MIDI path is the same one the mouse and a
    // hardware controller already use, so there is only ever one route in.
    // The step sequencer has a row for every drum of the kit on the track:
    // DJR Drums' thirteen, or the four General MIDI ones for anything else.
    // Rows arranged by hand - with its + and x - are the track's own and are
    // saved with it.
    // Ghost notes: what the other instruments play in this pattern, faintly
    // behind the selected track's own notes, as FL shows them.
    editorPanel.getPianoRoll().onGrooveDropped = [this] (const juce::String& name)
    {
        refreshPatternLength();
        setStatusMessage(TRANS("Groove") + " \"" + name + "\" " + TRANS("added to the pattern. Ctrl+Z takes it out."));
    };
    editorPanel.getPianoRoll().setGhostNotesProvider([this]
    {
        std::vector<PianoRollView::GhostNote> ghosts;
        const auto selected = sessionState.getSelectedTrack();
        auto& mixer = audioEngine.getMixer();

        for (int i = 0; i < mixer.getNumTracks(); ++i)
        {
            if (i == selected)
                continue;

            if (auto* track = dynamic_cast<MidiTrack*>(getTrack(i)))
            {
                const auto colour = Theme::trackColour(i);

                for (const auto& note : track->getClip().getNotesSnapshot())
                    if (! note.muted)
                        ghosts.push_back({ note.pitch, note.startBeat, note.lengthBeats, colour });
            }
        }

        return ghosts;
    });

    editorPanel.getStepSequencer().setLanesProvider([this]
    {
        auto& steps = editorPanel.getStepSequencer();
        auto* track = dynamic_cast<MidiTrack*>(getTrack(sessionState.getSelectedTrack()));
        const auto kit = track != nullptr && dynamic_cast<DrumsProcessor*>(track->getInstrument()) != nullptr;
        steps.setKitNames(kit);

        if (track != nullptr)
            if (auto own = StepSequencerView::lanesFromVar(track->getStepRows(), kit); ! own.empty())
                return own;

        return kit ? StepSequencerView::drumKitLanes() : StepSequencerView::defaultLanes();
    });
    editorPanel.getStepSequencer().onLanesEdited = [this] (const std::vector<StepSequencerView::Lane>& rows)
    {
        if (auto* track = dynamic_cast<MidiTrack*>(getTrack(sessionState.getSelectedTrack())))
        {
            track->setStepRows(rows.empty() ? juce::var() : StepSequencerView::lanesToVar(rows));
            markDirty();
        }
    };
    editorPanel.getStepSequencer().onAudition = [this] (int pitch) { strikeLiveNote(pitch, 0.85f); };

    typingKeyboard.onNoteOn = [this] (int note, float velocity)
    {
        editorPanel.getKeyboardState().noteOn(1, note, velocity);
        editorPanel.ensureKeyVisible(note);
    };

    typingKeyboard.onNoteOff = [this] (int note)
    {
        editorPanel.getKeyboardState().noteOff(1, note, 0.0f);
    };

    pluginBrowserView.setLoadPluginCallback([this] (int pluginIndex, int trackIndex)
    {
        loadSelectedPluginIntoTrack(pluginIndex, trackIndex);
    });
    pluginBrowserView.setOpenEditorCallback([this] (int trackIndex) { openTrackPluginEditor(trackIndex); });
    pluginBrowserView.setStatusCallback([this] (const juce::String& text) { setStatusMessage(text); });

    insertChainPanel.setLoadSelectedPluginCallback([this] (int trackIndex)
    {
        loadSelectedPluginIntoTrack(pluginBrowserView.getSelectedPluginIndex(), trackIndex);
    });
    insertChainPanel.setOpenEditorCallback([this] (int trackIndex) { openTrackPluginEditor(trackIndex); });
    insertChainPanel.setOpenSlotCallback([this] (int trackIndex, int slotIndex)
    {
        openTrackPlugin(trackIndex,
                        slotIndex < 0 ? PluginSlot::instrument : PluginSlot::insert,
                        juce::jmax(0, slotIndex));
    });

    projectManagerDialog.setCloseCallback([this] { closeDialogs(); });
    projectManagerDialog.setNewProjectCallback([this] { chooseSession(SessionChooser::Page::create); });
    projectManagerDialog.setBrowseCallback([this] { chooseSession(SessionChooser::Page::recent); });
    projectManagerDialog.setOpenProjectCallback([this] (const juce::File& file)
    {
        closeDialogs();
        switchToSession({ file, false });
    });

    preferencesDialog.setTypingKeyboardEnabledCallback([this] (bool enabled)
    {
        typingKeyboard.setEnabled(enabled);
        preferences.typingKeyboard = enabled;
        preferenceChanged();
        setStatusMessage(enabled ? TRANS("Computer keyboard is now a MIDI controller.")
                                 : TRANS("The computer keyboard no longer plays notes."));
    });

    preferencesDialog.setTypingKeymapCallback([this] (int keymapIndex)
    {
        const auto keymap = keymapIndex == 1 ? TypingKeyboard::Keymap::simple
                                             : TypingKeyboard::Keymap::flStudio;
        typingKeyboard.setKeymap(keymap);
        preferences.simpleKeymap = keymapIndex == 1;
        preferenceChanged();
        setStatusMessage("Keymap: " + TypingKeyboard::getKeymapName(keymap));
    });

    preferencesDialog.setTypingOctaveCallback([this] (int octave)
    {
        typingKeyboard.setBaseOctave(octave);
        preferenceChanged();
        setStatusMessage(TRANS("Keyboard octave: ") + juce::String(typingKeyboard.getBaseOctave()));
    });

    preferencesDialog.setLanguageChangedCallback([this] (int index)
    {
        applyLanguage(index == 1 ? Localisation::Language::indonesian
                                 : Localisation::Language::english);
        preferenceChanged();
    });

    preferencesDialog.setCloseCallback([this]
    {
        closeDialogs();

        // The window was asked to close over the open dialog; its question is
        // settled, so the close goes on from where it stopped.
        if (auto resume = std::exchange(closeAfterPreferences, nullptr))
            requestClose(std::move(resume));
    });
    preferencesDialog.setCloseCancelledCallback([this] { closeAfterPreferences = nullptr; });
    preferencesDialog.setSaveCallback([this]
    {
        preferences = getCurrentPreferences();
        // For this session, and as what the next new one starts out with.
        preferences.save();
        preferencesWhenOpened = preferences;
        preferencesDialog.setUnsavedChanges(false);
        saveSessionSettings();
        setStatusMessage(TRANS("Preferences saved."));
    });
    preferencesDialog.setRevertCallback([this]
    {
        applyPreferences(preferencesWhenOpened);
        showPreferencesInDialog();
        preferencesDialog.setUnsavedChanges(false);
        setStatusMessage(TRANS("Preferences put back as they were."));
    });
    preferencesDialog.setThemeChangedCallback([this] (ThemeVariant variant)
    {
        applyThemeVariant(variant);
        preferenceChanged();
    });
    preferencesDialog.setScaleChangedCallback([this] (int choice)
    {
        setInterfaceScaleChoice(choice);
        preferenceChanged();
    });
    preferencesDialog.setScanRequestedCallback([this] { handleCommand(AppCommand::scanPlugins); });
    preferencesDialog.setTooltipsChangedCallback([this] (bool enabled)
    {
        preferences.tooltips = enabled;
        tooltipWindow = enabled ? makeTooltipWindow(*this) : nullptr;
        Tooltips::setOn(enabled);
        preferenceChanged();
    });
    preferencesDialog.setAutoScrollChangedCallback([this] (bool enabled)
    {
        preferences.autoScroll = enabled;
        // Takes effect now, and is what leaving the piano roll goes back to.
        wasFollowingPlayhead = enabled;
        arrangementView.setFollowPlayhead(enabled);
        preferenceChanged();
    });
    preferencesDialog.setAutoOpenEditorChangedCallback([this] (bool enabled)
    {
        autoOpenPluginEditor = enabled;
        preferenceChanged();
    });
    showPreferencesInDialog();

    // The header's panel shortcuts toggle exactly what View > Playlist and the
    // rest toggle; refreshMenuState() lights them, via onPanelStateChanged.
    transportBar.setTidyPanelsCallback([this]
    {
        panelHost.resetLayout();
        setStatusMessage(TRANS("Panels tidied."));
    });

    transportBar.setPanelShortcutCallback([this] (TransportBar::PanelShortcut shortcut)
    {
        using Shortcut = TransportBar::PanelShortcut;

        // Not a panel of its own but a column of the mixer.
        if (shortcut == Shortcut::insertChain)
        {
            showInsertChain(! isInsertChainShown());
            return;
        }

        const auto& id = shortcut == Shortcut::playlist ? playlistPanelId
                       : shortcut == Shortcut::editor   ? editorPanelId
                       : shortcut == Shortcut::mixer    ? mixerPanelId
                                                        : pluginsPanelId;
        panelHost.togglePanel(id);
    });

    mixerView.setTrackSelectedCallback([this] (int trackIndex)
    {
        if (trackIndex == Mixer::masterTrackIndex)
            selectMaster();
        else
            selectTrack(trackIndex);
    });
    mixerView.setOpenChannelCallback([this] (int trackIndex) { openTrackPluginEditor(trackIndex); });

    // A strip's insert slots: the same loading, windows and refreshes the
    // Insert Chain panel uses, reached from the channel itself.
    MixerView::InsertCallbacks insertCallbacks;
    insertCallbacks.add = [this] (int trackIndex) { showAddInsertMenu(trackIndex); };
    insertCallbacks.open = [this] (int trackIndex, int insertIndex)
    {
        openTrackPlugin(trackIndex, PluginSlot::insert, insertIndex);
    };
    insertCallbacks.changed = [this] (int)
    {
        insertChainPanel.refresh();
        pluginBrowserView.refreshTrackList();
        markDirty();
    };
    insertCallbacks.showChain = [this] (int trackIndex)
    {
        if (trackIndex == Mixer::masterTrackIndex)
            selectMaster();
        else
            selectTrack(trackIndex);

        showInsertChain(true);
    };
    mixerView.setInsertCallbacks(std::move(insertCallbacks));

    // "+ Send" > "New bus" on a strip: the bus is made the same way the
    // playlist's "New bus" makes one, then the send is pointed at it. The
    // track list change rebuilds every view, exactly as it does from there.
    mixerView.setCreateBusForSendCallback([this] (int trackIndex, int slot)
    {
        auto& mixer = audioEngine.getMixer();

        if (mixer.getTrack(trackIndex) == nullptr)
            return;

        if (mixer.addTrack(std::make_unique<BusTrack>("Bus " + juce::String(mixer.getNumTracks() + 1))) == nullptr)
            return;

        TrackSend send;
        send.destination = mixer.getNumTracks() - 1;
        send.level = 1.0f;
        mixer.setTrackSend(trackIndex, slot, send);

        arrangementView.notifyTrackListChanged();
        setStatusMessage(TRANS("Send ") + juce::String(slot + 1) + " -> " + mixer.getTrack(send.destination)->getName());
    });

    // A lane created from a mixer strip has to show up as a playlist row, and
    // counts as an unsaved change like any other edit.
    mixerView.setAutomationChangedCallback([this]
    {
        arrangementView.repaint();
        markDirty();
    });

    sessionState.addChangeListener(this);
    pianoRollModel.addChangeListener(this);
    projectManager.addChangeListener(this);
    pluginManager.addChangeListener(this);

    setWantsKeyboardFocus(true);
    setSize(1600, 1000);

    // A key means what it means where the user last clicked, as in FL.
    clickWatcher = std::make_unique<ClickWatcher>(*this);
    juce::Desktop::getInstance().addGlobalMouseListener(clickWatcher.get());

    // Keys typed in a plugin's own window are shortcuts too, unless the
    // plugin was given the keyboard.
    PluginView::forwardShortcut = [this] (const juce::KeyPress& key) { return keyPressed(key); };

    if (! audioEngine.initialise())
        Logger::write("Audio engine started without an active device.");

    // Live playing reaches the graph only once the engine knows where to pull it.
    audioEngine.setLiveMidiSource(&midiEngine);
    autoSaveOn = Settings::get("autoSave", "on") != "off";
    startTimerHz(12);

    refreshBrowserLayoutState();
    syncBrowserPluginLibrary();
    selectTrack(0);
    refreshMenuState();
    browserPanel.refreshContent();
    projectDirty = false;
    lastAutoSaveCheck = juce::Time::getMillisecondCounter();
}

MainComponent::~MainComponent()
{
    PluginView::forwardShortcut = nullptr;
    juce::Desktop::getInstance().removeGlobalMouseListener(clickWatcher.get());
    stopTimer();
    midiEngine.onHardwareMessage = nullptr;
    audioEngine.stopAudioRecording();
    audioEngine.setLiveMidiSource(nullptr);
    sessionState.removeChangeListener(this);
    pianoRollModel.removeChangeListener(this);
    projectManager.removeChangeListener(this);
    pluginManager.removeChangeListener(this);
    audioEngine.shutdown();

    tooltipWindow = nullptr;
    pluginWindows.clear();
    juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
}

void MainComponent::paint(juce::Graphics& g)
{
    ++paintCount;
    g.fillAll(Theme::windowBackground());
}

void MainComponent::resized()
{
    // Interface scale is the desktop's global factor (UiScale), not a
    // transform here - a transform only reached this window, leaving popup
    // menus, tooltips and every other window at their small size.
    workspace.setBounds(getLocalBounds());
    layoutWorkspace();
}

void MainComponent::layoutWorkspace()
{
    auto area = workspace.getLocalBounds();

    projectManagerDialog.setBounds(area);
    preferencesDialog.setBounds(area);

    menuBar.setBounds(area.removeFromTop(menuBarHeight));
    transportBar.setBounds(area.removeFromTop(transportHeight));
    statusBar.setBounds(area.removeFromBottom(statusBarHeight));

    area = area.reduced(gap);

    if (browserVisible)
    {
        const auto sideWidth = getBrowserPrimarySize();

        switch (browserDockPosition)
        {
            case BrowserDockPosition::right:
                browserPanel.setBounds(area.removeFromRight(sideWidth));
                area.removeFromRight(gap);
                break;

            case BrowserDockPosition::bottom:
            {
                const auto height = browserCollapsed ? 60 : (browserMinimized ? 118 : bottomBrowserHeight);
                browserPanel.setBounds(area.removeFromBottom(height));
                area.removeFromBottom(gap);
                break;
            }

            case BrowserDockPosition::left:
            default:
                browserPanel.setBounds(area.removeFromLeft(sideWidth));
                area.removeFromLeft(gap);
                break;
        }
    }

    panelHost.setBounds(area);
}

void MainComponent::buildDefaultPanelLayout(PanelHost& host, juce::Rectangle<int> area)
{
    // Only the open panels, side by side and never over each other, filling
    // the workspace: playlist with the plugin rack beside it on top; editor,
    // sample editor and mixer along the bottom. A row with nothing open in it
    // gives its height to the other, a panel closed in a row its width to
    // the rest of the row. Every panel is free to move from here.
    const auto open = [&host] (const juce::String& id) { return host.isPanelOpen(id); };
    const auto place = [&host] (const juce::String& id, juce::Rectangle<int> bounds)
    {
        if (auto* panel = host.findPanel(id))
            panel->setRestoredBounds(bounds);
    };

    const auto playlist = open(playlistPanelId), plugins = open(pluginsPanelId);
    const auto editor = open(editorPanelId), sample = open(samplePanelId), mixer = open(mixerPanelId);
    const auto upper = playlist || plugins;
    const auto lower = editor || sample || mixer;

    // The lower row gets the height the strips need to show whole - EQ,
    // inserts, fader, sends, M/S/R and the output - or a little over half,
    // whichever is more, but the playlist never less than a usable 120 px.
    const auto mixerWanted = mixerView.getPreferredHeight() + Metrics::panelTitleHeight + 1;
    const auto lowerHeight = juce::jlimit(120, juce::jmax(120, area.getHeight() - 120 - gap),
                                          juce::jmax(area.getHeight() * 55 / 100, mixerWanted));

    auto upperRow = area;
    juce::Rectangle<int> lowerRow;

    if (upper && lower)
    {
        lowerRow = upperRow.removeFromBottom(lowerHeight);
        upperRow.removeFromBottom(gap);
    }
    else if (lower)
    {
        lowerRow = area;
    }

    // Upper row: the rack a quarter of the width beside the playlist.
    if (playlist && plugins)
    {
        const auto rightWidth = juce::jlimit(200, 320, area.getWidth() / 4);
        place(pluginsPanelId, upperRow.removeFromRight(rightWidth));
        upperRow.removeFromRight(gap);
        place(playlistPanelId, upperRow);
    }
    else if (upper)
    {
        place(playlist ? playlistPanelId : pluginsPanelId, upperRow);
    }

    // Lower row: the mixer only as wide as its strips - across the whole
    // window half of it was empty - and the editors sharing the rest.
    if (lower)
    {
        juce::StringArray editors;

        if (editor) editors.add(editorPanelId);
        if (sample) editors.add(samplePanelId);

        if (mixer && editors.isEmpty())
        {
            place(mixerPanelId, lowerRow);
        }
        else
        {
            if (mixer)
            {
                const auto mixerWidth = juce::jlimit(240, juce::jmax(240, area.getWidth() * 54 / 100),
                                                     mixerView.getPreferredWidth() + 2);
                place(mixerPanelId, lowerRow.removeFromRight(mixerWidth));
                lowerRow.removeFromRight(gap);
            }

            const auto each = (lowerRow.getWidth() - gap * (editors.size() - 1)) / editors.size();

            for (int i = 0; i < editors.size(); ++i)
            {
                const auto last = i == editors.size() - 1;
                place(editors[i], last ? lowerRow : lowerRow.removeFromLeft(each));
                lowerRow.removeFromLeft(gap);
            }
        }
    }
}

void MainComponent::handleCommand(AppCommand command)
{
    switch (command)
    {
        case AppCommand::newProject:          chooseSession(SessionChooser::Page::create); break;
        case AppCommand::openProject:         chooseSession(SessionChooser::Page::recent); break;
        case AppCommand::saveProject:         saveProject(false); break;
        case AppCommand::saveProjectAs:       saveProject(true); break;
        case AppCommand::saveNewVersion:      saveNewVersion(); break;
        case AppCommand::showShortcuts:       openPreferences(4); break;
        case AppCommand::toggleAutoSave:      toggleAutoSave(); break;

        case AppCommand::exportAudio:
            exportAudio();
            break;

        case AppCommand::exportStems:
            exportAudio(true);
            break;

        case AppCommand::importMidi:          importMidi(); break;
        case AppCommand::exportMidi:          exportMidi(); break;

        case AppCommand::showProjectManager:
            projectManagerDialog.refresh();
            showDialog(&projectManagerDialog);
            break;

        case AppCommand::showPreferences:
            // Audio Device, not Appearance: the first thing a new user needs is
            // an input and an output, and the page was reachable only by
            // knowing to click past the theme picker.
            openPreferences(0);
            break;

        case AppCommand::audioSettings:
            openPreferences(0);
            break;

        case AppCommand::quit:
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
            break;

        case AppCommand::scanPlugins:
            setStatusMessage("Scanning folder VST3...");
            pluginManager.scanPluginsAsync();
            browserPanel.setScanProgress(true, 0, 0, "");
            break;

        case AppCommand::about:
            // The version carries the git describe, so a bug report can always
            // be tied back to the exact commit it came from.
            showError("DJR_Studio",
                      "DJR_Studio " + juce::String(DJR_STUDIO_VERSION_STRING)
                          + "\n" + TRANS("Linux DAW - still in beta")
                          + "\nJUCE " + juce::SystemStats::getJUCEVersion());
            break;

        case AppCommand::toggleMetronome: toggleMetronome(); break;
        case AppCommand::metronomeSettings: transportBar.showMetronomeSettings(); break;
        case AppCommand::countInOff:     setCountInBars(0); break;
        case AppCommand::countInOneBar:  setCountInBars(1); break;
        case AppCommand::countInTwoBars: setCountInBars(2); break;

        case AppCommand::undo: undoEdit(); break;
        case AppCommand::redo: redoEdit(); break;

        case AppCommand::togglePlaylist:    panelHost.togglePanel(playlistPanelId); break;
        case AppCommand::toggleEditor:      panelHost.togglePanel(editorPanelId); break;
        case AppCommand::toggleMixer:       panelHost.togglePanel(mixerPanelId); break;
        case AppCommand::togglePlugins:     panelHost.togglePanel(pluginsPanelId); break;
        case AppCommand::toggleInsertChain: showInsertChain(! isInsertChainShown()); break;
        case AppCommand::toggleSampleEditor: panelHost.togglePanel(samplePanelId); break;

        case AppCommand::resetPanelLayout:
            panelHost.resetLayout();
            setStatusMessage(TRANS("Panel layout reset to the default."));
            break;

        case AppCommand::toggleBrowser:        toggleBrowserVisible(); break;
        case AppCommand::cycleBrowserDock:     cycleBrowserDock(); break;

        case AppCommand::toggleVelocityLane:
            editorPanel.setVelocityLaneVisible(! editorPanel.isVelocityLaneVisible());
            refreshMenuState();
            break;

        case AppCommand::showPianoRoll:
            editorPanel.showPianoRoll();
            break;

        case AppCommand::showStepSequencer:
            editorPanel.showStepSequencer();
            break;
    }
}

void MainComponent::setInterfaceScaleChoice(int choice)
{
    preferences.scaleChoice = choice;
    const auto factor = UiScale::apply(choice);
    preferencesDialog.setInterfaceScale(choice, juce::roundToInt(factor * 100.0));

    // The window keeps its size in device pixels, so at a bigger scale it is
    // now logically smaller - but at a smaller one it may have grown past
    // the screen. A maximised window is the window manager's to size.
    if (auto* window = findParentComponentOfClass<juce::ResizableWindow>())
    {
        if (! window->isFullScreen() && ! window->isMinimised())
        {
            if (const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(window->getScreenBounds()))
            {
                const auto bounds = window->getBounds();
                const auto fitted = bounds.constrainedWithin(display->userArea);

                if (fitted != bounds)
                    window->setBounds(fitted);
            }
        }
    }

    setStatusMessage(TRANS("Interface scale: ") + juce::String(juce::roundToInt(factor * 100.0)) + "%"
                     + (choice == UiScale::autoChoice ? " (" + TRANS("auto") + ")" : juce::String()));
}

void MainComponent::applyLanguage(Localisation::Language language)
{
    Localisation::setLanguage(language);
    preferences.indonesian = language == Localisation::Language::indonesian;

    // Everything drawn in paint() picks the new language up on the next
    // repaint, which is the great majority of the interface. A handful of
    // captions were handed to a control once at construction - toolbar tooltips
    // and a few button labels - and those only change on the next start.
    setStatusMessage(Localisation::getLanguageName(language)
                         + " - " + TRANS("some labels change after a restart"));
    repaint();
}

UserPreferences MainComponent::getCurrentPreferences() const
{
    auto current = preferences;
    current.theme = Theme::getVariant();
    current.autoOpenEditor = autoOpenPluginEditor;
    // Ctrl + Up/Down moves this one from outside the dialog as well.
    current.typingOctave = typingKeyboard.getBaseOctave();
    return current;
}

void MainComponent::applyPreferences(const UserPreferences& wanted)
{
    const auto current = getCurrentPreferences();

    if (wanted.theme != current.theme)
        applyThemeVariant(wanted.theme);

    if (wanted.tooltips != current.tooltips)
    {
        tooltipWindow = wanted.tooltips ? makeTooltipWindow(*this) : nullptr;
        Tooltips::setOn(wanted.tooltips);
    }

    if (wanted.autoScroll != current.autoScroll)
    {
        wasFollowingPlayhead = wanted.autoScroll;
        arrangementView.setFollowPlayhead(wanted.autoScroll && ! pianoRollFollowOverrideActive);
    }

    if (wanted.scaleChoice != current.scaleChoice)
        setInterfaceScaleChoice(wanted.scaleChoice);

    if (wanted.indonesian != current.indonesian)
        applyLanguage(wanted.indonesian ? Localisation::Language::indonesian : Localisation::Language::english);

    autoOpenPluginEditor = wanted.autoOpenEditor;
    typingKeyboard.setEnabled(wanted.typingKeyboard);
    typingKeyboard.setKeymap(wanted.simpleKeymap ? TypingKeyboard::Keymap::simple : TypingKeyboard::Keymap::flStudio);
    typingKeyboard.setBaseOctave(wanted.typingOctave);
    preferences = wanted;
}

void MainComponent::showPreferencesInDialog()
{
    const auto current = getCurrentPreferences();

    preferencesDialog.setToggleStates(current.tooltips, current.autoScroll, current.autoOpenEditor);
    preferencesDialog.setInterfaceScale(current.scaleChoice,
                                        juce::roundToInt(juce::Desktop::getInstance().getGlobalScaleFactor() * 100.0f));
    preferencesDialog.setLanguageIndex(current.indonesian ? 1 : 0);
    preferencesDialog.setTypingKeyboardState(current.typingKeyboard, current.simpleKeymap ? 1 : 0, current.typingOctave);
}

void MainComponent::preferenceChanged()
{
    preferencesDialog.setUnsavedChanges(getCurrentPreferences() != preferencesWhenOpened);
}

void MainComponent::openPreferences(int page)
{
    preferencesDialog.showPage(page);
    showDialog(&preferencesDialog);

    // What was in force before any of it is touched, which is what Revert
    // means - not the file, which the octave shortcut may have drifted from.
    preferencesWhenOpened = getCurrentPreferences();
    showPreferencesInDialog();
    preferencesDialog.setUnsavedChanges(false);
}

void MainComponent::applyThemeVariant(ThemeVariant variant)
{
    Theme::setVariant(variant);
    lookAndFeel.refreshColours();
    sendLookAndFeelChange();
    repaint();
    setStatusMessage("Theme: " + Theme::getVariantName(variant) + ".");
}

void MainComponent::toggleBrowserCollapsed()
{
    browserCollapsed = ! browserCollapsed;
    refreshBrowserLayoutState();
    resized();
    repaint();
}

void MainComponent::toggleBrowserMinimized()
{
    if (browserCollapsed)
        browserCollapsed = false;

    browserMinimized = ! browserMinimized;
    refreshBrowserLayoutState();
    resized();
    repaint();
}

void MainComponent::cycleBrowserDock()
{
    if (browserDockPosition == BrowserDockPosition::left)
        browserDockPosition = BrowserDockPosition::right;
    else if (browserDockPosition == BrowserDockPosition::right)
        browserDockPosition = BrowserDockPosition::bottom;
    else
        browserDockPosition = BrowserDockPosition::left;

    refreshBrowserLayoutState();
    resized();
    repaint();
}

void MainComponent::toggleBrowserVisible()
{
    browserVisible = ! browserVisible;
    browserPanel.setVisible(browserVisible);
    refreshBrowserLayoutState();
    refreshMenuState();
    resized();
    repaint();
}

void MainComponent::refreshBrowserLayoutState()
{
    browserPanel.setCollapsed(browserCollapsed);
    browserPanel.setMinimized(browserMinimized);

    auto dock = BrowserPanel::DockPosition::left;
    if (browserDockPosition == BrowserDockPosition::right)
        dock = BrowserPanel::DockPosition::right;
    else if (browserDockPosition == BrowserDockPosition::bottom)
        dock = BrowserPanel::DockPosition::bottom;

    browserPanel.setDockPosition(dock);
    browserPanel.setVisible(browserVisible);

}

bool MainComponent::isInsertChainShown() const
{
    return panelHost.isPanelOpen(mixerPanelId) && mixerView.isInsertChainVisible();
}

void MainComponent::showInsertChain(bool shouldShow)
{
    mixerView.setInsertChainVisible(shouldShow);

    if (shouldShow)
        panelHost.setPanelOpen(mixerPanelId, true);

    refreshMenuState();
}

juce::var MainComponent::capturePanelLayout() const
{
    auto layout = panelHost.getLayoutState();

    // Kept under the id it had as a panel of its own, so whether it is shown
    // carries over from the projects saved back then, and to older versions.
    if (auto* entries = layout.getArray())
    {
        auto* object = new juce::DynamicObject();
        object->setProperty("id", insertPanelId);
        object->setProperty("open", mixerView.isInsertChainVisible());
        object->setProperty("inMixer", true);
        object->setProperty("x", 0);
        object->setProperty("y", 0);
        object->setProperty("width", 254);
        object->setProperty("height", 160);
        object->setProperty("hostWidth", panelHost.getWidth());
        object->setProperty("hostHeight", panelHost.getHeight());
        entries->add(juce::var(object));
    }

    return layout;
}

void MainComponent::applyPanelLayout(const juce::var& layout)
{
    if (const auto* inserts = PanelLayoutMigration::findEntry(layout, insertPanelId))
        mixerView.setInsertChainVisible(static_cast<bool>(inserts->getProperty("open")));

    panelHost.applyLayoutState(PanelLayoutMigration::giveRoomTo(layout, insertPanelId, pluginsPanelId));
}

void MainComponent::refreshMenuState()
{
    ViewState state;
    state.playlistVisible = panelHost.isPanelOpen(playlistPanelId);
    state.editorVisible = panelHost.isPanelOpen(editorPanelId);
    state.mixerVisible = panelHost.isPanelOpen(mixerPanelId);
    state.pluginsVisible = panelHost.isPanelOpen(pluginsPanelId);
    state.insertChainVisible = isInsertChainShown();
    state.sampleEditorVisible = panelHost.isPanelOpen(samplePanelId);
    state.velocityLaneVisible = editorPanel.isVelocityLaneVisible();
    state.browserVisible = browserVisible;
    state.pianoRollSelected = editorPanel.isPianoRollVisible();
    state.canUndo = editHistory.canUndo();
    state.canRedo = editHistory.canRedo();
    state.metronomeOn = audioEngine.getMetronome().isEnabled();
    state.countInBars = countInBars;
    state.autoSaveOn = autoSaveOn;
    state.undoName = editHistory.getUndoName();
    state.redoName = editHistory.getRedoName();
    menuBar.setViewState(state);

    // The header buttons follow the same state as the menu items.
    transportBar.setUndoState(state.canUndo, state.canRedo, state.undoName, state.redoName);

    using Shortcut = TransportBar::PanelShortcut;
    transportBar.setPanelShortcutState(Shortcut::playlist, state.playlistVisible);
    transportBar.setPanelShortcutState(Shortcut::editor, state.editorVisible);
    transportBar.setPanelShortcutState(Shortcut::mixer, state.mixerVisible);
    transportBar.setPanelShortcutState(Shortcut::plugins, state.pluginsVisible);
    transportBar.setPanelShortcutState(Shortcut::insertChain, state.insertChainVisible);
}

void MainComponent::syncBrowserPluginLibrary()
{
    const auto plugins = pluginManager.getKnownPlugins();
    browserPanel.setPluginList(plugins);
    browserPanel.setScanProgress(pluginManager.isScanning(), plugins.size(), plugins.size(), "");
    statusBar.setPluginCount(plugins.size());
}

void MainComponent::showDialog(juce::Component* dialog)
{
    closeDialogs();

    if (dialog == nullptr)
        return;

    dialog->setVisible(true);
    dialog->toFront(true);
}

void MainComponent::closeDialogs()
{
    // Closed past its own question - by a shortcut opening something else -
    // so nothing was agreed to: the preview goes.
    if (preferencesDialog.isVisible() && preferencesDialog.hasUnsavedChanges())
    {
        applyPreferences(preferencesWhenOpened);
        preferencesDialog.setUnsavedChanges(false);
    }

    projectManagerDialog.setVisible(false);
    preferencesDialog.setVisible(false);
}

int MainComponent::getBrowserPrimarySize() const noexcept
{
    if (browserCollapsed)
        return 30;

    if (browserMinimized)
        return 140;

    return Metrics::browserWidth;
}

bool MainComponent::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        if (preferencesDialog.isVisible())
            preferencesDialog.requestClose();
        else
            closeDialogs();

        return true;
    }

    // The typing keyboard gets first refusal on every letter it maps, which is
    // what FL does: with it on, R is F above middle C, not record - and
    // Shift + the letter is the shortcut instead (Shortcuts::find).
    if (typingKeyboard.isKeyMapped(key))
        return false;

    const auto action = Shortcuts::find(key, getShortcutArea(), typingKeyboard.isEnabled());
    return action.has_value() && runShortcut(*action, key);
}

void MainComponent::notePanelClicked(juce::Component* clicked)
{
    if (clicked == nullptr)
        return;

    const auto within = [clicked] (juce::Component& panel)
    {
        return clicked == &panel || panel.isParentOf(clicked);
    };

    // Anywhere else - the header, a dialog, a plugin's window - leaves the
    // keys meaning what they meant, as clicking a plugin's window does in FL.
    if (within(arrangementView))
        lastClickedPanel = ClickedPanel::playlist;
    else if (within(editorPanel))
        lastClickedPanel = ClickedPanel::editor;
    else if (within(mixerView))
        lastClickedPanel = ClickedPanel::mixer;
}

Shortcuts::Area MainComponent::getShortcutArea() const
{
    switch (lastClickedPanel)
    {
        case ClickedPanel::editor:
            return editorPanel.isPianoRollVisible() ? Shortcuts::Area::pianoRoll : Shortcuts::Area::stepSequencer;
        case ClickedPanel::mixer:
            return Shortcuts::Area::mixer;
        case ClickedPanel::playlist:
        default:
            return Shortcuts::Area::playlist;
    }
}

bool MainComponent::runPlaylistShortcut(Shortcuts::Action action)
{
    using A = Shortcuts::Action;
    using Tool = ArrangementView::Tool;

    const auto tool = [this] (Tool chosen)
    {
        panelHost.setPanelOpen(playlistPanelId, true);
        arrangementView.setTool(chosen);
        return true;
    };

    switch (action)
    {
        // The playlist's paint tool is both FL's draw and its paint.
        case A::toolDraw:
        case A::toolPaint:    return tool(Tool::paint);
        case A::toolSlice:    return tool(Tool::slice);
        case A::toolDelete:   return tool(Tool::erase);
        case A::toolSelect:   return tool(Tool::select);
        case A::toolSlip:     return tool(Tool::slip);
        case A::toolMute:     return tool(Tool::mute);
        case A::toolPlayback: return tool(Tool::playback);
        case A::toolZoom:     return tool(Tool::zoom);

        case A::selectAll:       arrangementView.selectAllClips(); return true;
        case A::deselect:        arrangementView.deselectAllClips(); return true;
        case A::copy:            arrangementView.copySelectedClips(); return true;
        case A::cut:             arrangementView.cutSelectedClips(); return true;
        case A::paste:           arrangementView.pasteClips(); return true;
        case A::duplicate:       arrangementView.duplicateSelectedClips(); return true;
        case A::deleteSelection: arrangementView.deleteSelection(); return true;
        case A::zoomIn:          arrangementView.zoomByStep(true); return true;
        case A::zoomOut:         arrangementView.zoomByStep(false); return true;
        case A::moveLeft:        arrangementView.nudgeSelectedClips(-1); return true;
        case A::moveRight:       arrangementView.nudgeSelectedClips(1); return true;
        default:                 return false;
    }
}

bool MainComponent::runShortcut(Shortcuts::Action action, const juce::KeyPress& key)
{
    using A = Shortcuts::Action;
    using Area = Shortcuts::Area;
    auto& transport = audioEngine.getTransport();
    const auto area = getShortcutArea();

    if (action != A::undoOrRedo)
        ctrlZUndid = false;

    if (area == Area::playlist && runPlaylistShortcut(action))
        return true;

    if (area == Area::pianoRoll)
    {
        using Tool = PianoRollView::Tool;
        const auto tool = [this] (Tool chosen)
        {
            editorPanel.setPianoRollTool(chosen);
            return true;
        };

        switch (action)
        {
            case A::toolDraw:
            case A::toolPaint:    return tool(Tool::draw);
            case A::toolSlice:    return tool(Tool::slice);
            case A::toolDelete:   return tool(Tool::erase);
            case A::toolSelect:   return tool(Tool::select);
            case A::toolMute:     return tool(Tool::mute);
            case A::toolPlayback: return tool(Tool::playback);
            case A::toolZoom:     return tool(Tool::zoom);

            case A::quickQuantize:
                editorPanel.quantizeNotes();
                return true;

            // The roll's own: it has these keys when it has the focus, and
            // keeps them after a click elsewhere in it took the focus away.
            case A::selectAll: case A::deselect: case A::copy: case A::cut: case A::paste:
            case A::duplicate: case A::deleteSelection: case A::zoomIn: case A::zoomOut:
            case A::moveLeft: case A::moveRight: case A::moveUp: case A::moveDown:
            case A::strum: case A::flam: case A::arpeggiate:
                editorPanel.handlePianoRollShortcut(key);
                return true;

            // Notes selected: they move an octave. None: the typing keyboard does.
            case A::octaveUp:
            case A::octaveDown:
                if (! editorPanel.handlePianoRollShortcut(key))
                    shiftKeyboardOctave(action == A::octaveUp ? 1 : -1);
                return true;

            default:
                break;
        }
    }

    switch (action)
    {
        case A::saveProject:    saveProject(false); return true;
        case A::saveProjectAs:  saveProject(true); return true;
        case A::saveNewVersion: saveNewVersion(); return true;
        case A::openProject:    chooseSession(SessionChooser::Page::recent); return true;
        case A::exportWave:     exportAudio(); return true;

        // FL's Ctrl+Z: undo, and pressed again straight away, redo - the
        // last edit can be looked at both ways. Ctrl+Alt+Z goes further back.
        case A::undoOrRedo:
            if (ctrlZUndid && editHistory.canRedo())
            {
                redoEdit();
                ctrlZUndid = false;
            }
            else
            {
                undoEdit();
                ctrlZUndid = true;
            }
            return true;

        case A::undoStep: undoEdit(); return true;
        case A::redo:     redoEdit(); return true;

        case A::playStop: transport.togglePlayStop(); return true;

        case A::playPause:
            if (transport.isPlaying())
                transport.pause();
            else
                transport.play();
            return true;

        case A::toggleSongMode:       setPatternPlaybackMode(! transportBar.isPatternMode()); return true;
        case A::toggleRecording:      toggleRecording(); return true;
        case A::toggleMetronome:      toggleMetronome(); return true;
        case A::togglePrecount:       togglePrecount(); return true;
        case A::toggleTypingKeyboard: toggleTypingKeyboard(); return true;

        case A::panic:
            audioEngine.getMixer().panic();
            typingKeyboard.releaseAllNotes();
            setStatusMessage(TRANS("All sound stopped."));
            return true;

        case A::toggleSnap:         toggleSnapOff(); return true;
        case A::goToStart:          transport.setPositionBeats(0.0); return true;
        case A::nextPattern:        stepPattern(1); return true;
        case A::previousPattern:    stepPattern(-1); return true;
        case A::nextEmptyPattern:   selectNextEmptyPattern(); return true;
        case A::renamePattern:      renamePattern(sessionState.getActivePattern()); return true;
        case A::keyboardOctaveUp:   shiftKeyboardOctave(1); return true;
        case A::keyboardOctaveDown: shiftKeyboardOctave(-1); return true;

        case A::showShortcuts:      openPreferences(4); return true;
        case A::togglePlaylist:     panelHost.showOrHidePanel(playlistPanelId); return true;
        case A::showStepSequencer:  toggleEditorPage(false); return true;
        case A::showPianoRoll:      toggleEditorPage(true); return true;
        case A::togglePluginPicker: panelHost.showOrHidePanel(pluginsPanelId); return true;
        case A::toggleMixer:        panelHost.showOrHidePanel(mixerPanelId); return true;
        case A::toggleBrowser:      handleCommand(AppCommand::toggleBrowser); return true;
        case A::midiSettings:       openPreferences(1); return true;
        case A::arrangeWindows:     handleCommand(AppCommand::resetPanelLayout); return true;
        case A::closePluginWindows: closePluginWindows(); return true;

        case A::closeAllWindows:
            closePluginWindows();
            closeDialogs();
            return true;

        case A::soloTrack:   soloSelectedTrack(); return true;
        case A::renameTrack: arrangementView.beginRename(sessionState.getSelectedTrack()); return true;

        default:
            return false;
    }
}

void MainComponent::stepPattern(int delta)
{
    const auto pattern = juce::jlimit(0, MidiTrack::maxPatterns - 1, sessionState.getActivePattern() + delta);
    sessionState.setActivePattern(pattern);
    setStatusMessage(TRANS("Pattern ") + juce::String(pattern + 1));
}

void MainComponent::selectNextEmptyPattern()
{
    auto& mixer = audioEngine.getMixer();

    for (int pattern = sessionState.getActivePattern() + 1; pattern < MidiTrack::maxPatterns; ++pattern)
    {
        auto empty = true;

        for (int i = 0; i < mixer.getNumTracks() && empty; ++i)
            if (const auto* midi = dynamic_cast<const MidiTrack*>(mixer.getTrack(i)))
                empty = midi->getClip(pattern).getNumNotes() == 0;

        if (empty)
        {
            // FL's F4: the next empty pattern, and its name asked for.
            sessionState.setActivePattern(pattern);
            renamePattern(pattern);
            return;
        }
    }

    setStatusMessage(TRANS("There is no empty pattern left."));
}

void MainComponent::toggleSnapOff()
{
    // FL's Backspace: between no snap and what it was - Line, at first.
    const auto current = transportBar.getSnapUnit();

    if (current != SnapUnit::none)
    {
        snapBeforeOff = current;
        transportBar.setSnapUnit(SnapUnit::none);
    }
    else
    {
        transportBar.setSnapUnit(snapBeforeOff);
    }
}

void MainComponent::togglePrecount()
{
    if (countInBars > 0)
    {
        countInBeforeOff = countInBars;
        setCountInBars(0);
    }
    else
    {
        setCountInBars(juce::jmax(1, countInBeforeOff));
    }

    setStatusMessage(countInBars > 0 ? TRANS("Count-in before recording: ") + juce::String(countInBars) + " bar"
                                     : TRANS("Count-in before recording: off"));
}

void MainComponent::toggleTypingKeyboard()
{
    const auto enabled = ! typingKeyboard.isEnabled();
    typingKeyboard.setEnabled(enabled);
    preferences.typingKeyboard = enabled;
    preferencesDialog.setTypingKeyboardState(enabled,
                                             typingKeyboard.getKeymap() == TypingKeyboard::Keymap::simple ? 1 : 0,
                                             typingKeyboard.getBaseOctave());
    preferenceChanged();
    setStatusMessage(enabled ? TRANS("Computer keyboard is now a MIDI controller.")
                             : TRANS("The computer keyboard no longer plays notes."));
}

void MainComponent::shiftKeyboardOctave(int delta)
{
    typingKeyboard.setBaseOctave(typingKeyboard.getBaseOctave() + delta);
    preferencesDialog.setTypingKeyboardState(typingKeyboard.isEnabled(),
                                             typingKeyboard.getKeymap() == TypingKeyboard::Keymap::simple ? 1 : 0,
                                             typingKeyboard.getBaseOctave());
    setStatusMessage(TRANS("Keyboard octave: ") + juce::String(typingKeyboard.getBaseOctave()));
}

void MainComponent::closePluginWindows()
{
    // Each one says it is gone on its own, later; closing them all at once is
    // letting go of them here.
    pluginWindows.clear();
}

void MainComponent::toggleEditorPage(bool pianoRoll)
{
    // FL's F6 and F7: shown, or hidden when it is already what is showing.
    const auto showing = panelHost.isPanelOpen(editorPanelId) && ! panelHost.isPanelCovered(editorPanelId)
                         && editorPanel.isPianoRollVisible() == pianoRoll;

    if (showing)
    {
        panelHost.setPanelOpen(editorPanelId, false);
        return;
    }

    panelHost.setPanelOpen(editorPanelId, true);

    if (auto* panel = panelHost.findPanel(editorPanelId))
        panel->toFront(false);

    if (pianoRoll)
        editorPanel.showPianoRoll();
    else
        editorPanel.showStepSequencer();

    lastClickedPanel = ClickedPanel::editor;
}

void MainComponent::soloSelectedTrack()
{
    // FL's S in the mixer: this track alone, or - already alone - everything back.
    auto& mixer = audioEngine.getMixer();
    const auto selected = sessionState.getSelectedTrack();
    auto* track = mixer.getTrack(selected);

    if (track == nullptr)
        return;

    auto alone = track->isSoloed();

    for (int i = 0; i < mixer.getNumTracks() && alone; ++i)
        if (i != selected)
            if (const auto* other = mixer.getTrack(i))
                alone = ! other->isSoloed();

    if (alone)
        track->setSoloed(false);
    else
        soloTrackExclusively(selected);

    mixerView.repaint();
}

void MainComponent::prepareWarpedClips()
{
    const auto tempo = audioEngine.getTransport().getTempoBpm();

    if (std::abs(tempo - lastWarpTempo) < 1.0e-9)
        return;

    // Only clips that asked for pitch-preserved warp do any work here, and each
    // one keeps its own copy once built. Stretching a long take costs about a
    // second, which is why it is not attempted for every clip in the session.
    auto& mixer = audioEngine.getMixer();

    for (int i = 0; i < mixer.getNumTracks(); ++i)
    {
        auto* track = dynamic_cast<AudioTrack*>(mixer.getTrack(i));

        if (track == nullptr)
            continue;

        for (int clipIndex = 0; clipIndex < track->getNumClips(); ++clipIndex)
            if (auto* clip = track->getClip(clipIndex))
                clip->prepareWarp(tempo);
    }

    lastWarpTempo = tempo;
}

void MainComponent::handleEditorViewChanged()
{
    if (editorPanel.isPianoRollVisible())
    {
        // refreshTabs also runs when the velocity lane changes. Capture the
        // previous value only when actually entering the piano roll, otherwise
        // toggling that lane would make us forget what has to be restored.
        if (! pianoRollFollowOverrideActive)
        {
            pianoRollFollowOverrideActive = true;
            wasFollowingPlayhead = arrangementView.isFollowingPlayhead();
            arrangementView.setFollowPlayhead(false);
        }
    }
    else if (pianoRollFollowOverrideActive)
    {
        pianoRollFollowOverrideActive = false;
        arrangementView.setFollowPlayhead(wasFollowingPlayhead);
    }

    refreshMenuState();
}

void MainComponent::setPatternPlaybackMode(bool shouldUsePatternMode)
{
    if (transportBar.isPatternMode() != shouldUsePatternMode)
    {
        transportBar.setPatternMode(shouldUsePatternMode);
        return;
    }

    // setPatternMode intentionally does nothing when its button already has
    // this state. The editor can still need to correct the session after a
    // project/view change, so keep the engine's three representations aligned.
    sessionState.setSongMode(! shouldUsePatternMode);
    audioEngine.getTransport().setSongMode(! shouldUsePatternMode);
    audioEngine.getTransport().setLoopEnabled(shouldUsePatternMode);
}

void MainComponent::soloTrackExclusively(int trackIndex)
{
    auto& mixer = audioEngine.getMixer();

    for (int i = 0; i < mixer.getNumTracks(); ++i)
        if (auto* track = mixer.getTrack(i))
            track->setSoloed(i == trackIndex);
}

void MainComponent::beginPatternAuditionSolo(int trackIndex)
{
    if (! patternAuditionSoloActive)
    {
        patternAuditionSoloActive = true;

        auto& mixer = audioEngine.getMixer();
        soloStateBeforeAudition.clearQuick();
        for (int i = 0; i < mixer.getNumTracks(); ++i)
        {
            auto* track = mixer.getTrack(i);
            soloStateBeforeAudition.add(track != nullptr && track->isSoloed());
        }
    }

    soloTrackExclusively(trackIndex);
}

void MainComponent::endPatternAuditionSolo()
{
    if (! patternAuditionSoloActive)
        return;

    patternAuditionSoloActive = false;

    auto& mixer = audioEngine.getMixer();
    for (int i = 0; i < mixer.getNumTracks() && i < soloStateBeforeAudition.size(); ++i)
        if (auto* track = mixer.getTrack(i))
            track->setSoloed(soloStateBeforeAudition[i]);
}

void MainComponent::timerCallback()
{
    // Here rather than at startup: the device can be swapped in Preferences,
    // and the input menu has to follow it. setDeviceInputCount ignores a value
    // it already has, so this costs nothing on the ticks where nothing changed.
    mixerView.setDeviceInputCount(audioEngine.getInputChannelCount());

    // Here rather than only after loading a plugin: a plugin may change its own
    // latency while it runs - an oversampling switch is the usual reason - and
    // nothing tells the host when it does.
    audioEngine.getMixer().refreshLatencyCompensation();
    prepareWarpedClips();

    // The count-in runs on the audio thread; this is where we notice it ended.
    if (waitingForCountIn && ! audioEngine.getMetronome().isCountingIn())
    {
        waitingForCountIn = false;
        audioEngine.getMetronome().setEnabled(metronomeWasEnabled);
        beginRecording();
    }

    syncDrumPads();
    collectRecordedNotes();
    updateSettledState();
    runAutoSave();
    runRecoverySnapshot();
    preferencesDialog.refreshInputMeter();

    // A close that came while the project was still loading: once it is whole,
    // or after long enough that something is clearly stuck, ask then.
    if (pendingClose != nullptr && ! closePromptOpen
        && (sessionSettled || juce::Time::getMillisecondCounter() - closeRequestedAt > closeWaitMs))
        askToSaveBeforeClosing();
}

void MainComponent::toggleMetronome()
{
    auto& metronome = audioEngine.getMetronome();
    const auto turningOn = ! metronome.isEnabled();

    metronome.setEnabled(turningOn);
    transportBar.setMetronomeActive(turningOn);
    refreshMenuState();
    setStatusMessage(turningOn ? "Metronome nyala." : TRANS("Metronome off."));
}

void MainComponent::setCountInBars(int bars)
{
    countInBars = juce::jlimit(0, 8, bars);
    refreshMenuState();
    setStatusMessage(countInBars == 0
                         ? TRANS("Count-in off.")
                         : "Count-in " + juce::String(countInBars) + TRANS(" bars before recording."));
}

void MainComponent::toggleRecording()
{
    auto& transport = audioEngine.getTransport();

    if (waitingForCountIn)
    {
        audioEngine.getMetronome().cancelCountIn();
        audioEngine.getMetronome().setEnabled(metronomeWasEnabled);
        waitingForCountIn = false;
        setStatusMessage(TRANS("Count-in cancelled."));
        return;
    }

    if (transport.isRecording())
    {
        transport.setRecording(false);
        midiEngine.setRecordingArmed(false);
        collectRecordedNotes();

        const auto file = audioEngine.getCurrentRecordingFile();
        const auto wasWritingAudio = audioEngine.isAudioRecording();
        audioEngine.stopAudioRecording();

        if (wasWritingAudio && file.existsAsFile())
        {
            browserPanel.refreshContent();

            // Close the loop: the take lands on the timeline where it started.
            const auto trackIndex = findAudioTrackForRecording();

            if (trackIndex < 0 || ! addAudioClipToTrack(trackIndex, file, recordingStartBeat))
                setStatusMessage(TRANS("Recording saved: ") + file.getFileName()
                                     + " (" + juce::File::descriptionOfSizeInBytes(file.getSize()) + ")");
        }
        else
        {
            setStatusMessage(TRANS("Recording finished."));
        }

        markDirty();
        return;
    }

    // Count the click in first, if asked. Recording arms when it finishes.
    if (countInBars > 0)
    {
        auto& metronome = audioEngine.getMetronome();
        metronomeWasEnabled = metronome.isEnabled();
        waitingForCountIn = true;

        const auto beats = juce::roundToInt(countInBars * transport.getBeatsPerBar());
        metronome.startCountIn(beats, transport.getTempoBpm(), transport.getBeatsPerBar());

        setStatusMessage("Count-in " + juce::String(countInBars) + " bar...");
        return;
    }

    beginRecording();
}

void MainComponent::beginRecording()
{
    auto& transport = audioEngine.getTransport();

    midiEngine.discardRecordedNotes();
    midiEngine.setRecordingArmed(true);
    recordingStartBeat = transport.getPositionBeats();
    transport.setRecording(true);

    // Recording with the transport parked would capture nothing.
    if (! transport.isPlaying())
        transport.play();

    // Audio capture only makes sense when the device actually has inputs.
    if (audioEngine.getInputChannelCount() > 0)
    {
        const auto folder = Sessions::getMediaFolder(projectManager.getProject().projectFile, "Recordings");
        const auto stamp = juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S");
        const auto file = folder.getChildFile("take-" + stamp + ".wav");

        // The take lands on this track afterwards, so it is also the track
        // whose input should be captured.
        auto firstChannel = 0;
        auto numChannels = 0;

        if (auto* target = getTrack(findAudioTrackForRecording()))
        {
            firstChannel = juce::jmax(0, target->getInputChannel());
            numChannels = target->getInputChannelCount();
        }

        if (audioEngine.startAudioRecording(file, firstChannel, numChannels))
            setStatusMessage(TRANS("Recording to ") + file.getFileName() + TRANS(" - MIDI was recorded too."));
        else
            setStatusMessage(TRANS("Audio input could not be recorded; MIDI still was."));
    }
    else
    {
        setStatusMessage(TRANS("No audio input - recording MIDI only."));
    }
}

bool MainComponent::addAudioClipToTrack(int trackIndex, const juce::File& file, double startBeat,
                                        AudioClip::Marks marks)
{
    auto* audioTrack = dynamic_cast<AudioTrack*>(getTrack(trackIndex));

    if (audioTrack == nullptr)
    {
        setStatusMessage(TRANS("Pick an audio track first - ") + file.getFileName() + TRANS(" cannot be placed on a MIDI track."));
        return false;
    }

    juce::String error;
    auto clip = AudioClip::createFromFile(file, audioEngine.getCurrentSampleRate(), audioFormats, error);

    if (clip == nullptr)
    {
        setStatusMessage(error);
        return false;
    }

    const auto name = clip->getName();
    const auto lengthSeconds = clip->getPlayLengthSeconds();
    clip->setOriginalTempo(audioEngine.getTransport().getTempoBpm());
    clip->setStartBeat(startBeat);
    clip->setMarks(std::move(marks));
    audioTrack->addClip(std::move(clip));

    arrangementView.repaint();
    markDirty();

    setStatusMessage(name + " (" + juce::String(lengthSeconds, 1) + TRANS(" s) landed on ")
                         + audioTrack->getName() + TRANS(" at beat ") + juce::String(startBeat, 2) + ".");
    return true;
}

int MainComponent::findAudioTrackForRecording()
{
    auto& mixer = audioEngine.getMixer();

    // Prefer an armed audio track, then the selection, then the first one.
    for (int i = 0; i < mixer.getNumTracks(); ++i)
        if (auto* track = mixer.getTrack(i))
            if (track->getKind() == TrackKind::audio && track->isRecordArmed())
                return i;

    const auto selected = sessionState.getSelectedTrack();

    if (auto* track = mixer.getTrack(selected))
        if (track->getKind() == TrackKind::audio)
            return selected;

    for (int i = 0; i < mixer.getNumTracks(); ++i)
        if (auto* track = mixer.getTrack(i))
            if (track->getKind() == TrackKind::audio)
                return i;

    return -1;
}

void MainComponent::collectRecordedNotes()
{
    auto captured = midiEngine.takeRecordedNotes();
    if (captured.isEmpty())
        return;

    auto notes = pianoRollModel.getNotes();
    notes.addArray(captured);
    pianoRollModel.setNotes(notes);

    setStatusMessage(juce::String(captured.size()) + TRANS(" MIDI notes recorded."));
}

void MainComponent::startSession(const Sessions::Choice& session)
{
    if (session.isNew)
        createSession(session.file);
    else
        openProjectFile(session.file);
}

void MainComponent::chooseSession(SessionChooser::Page page)
{
    closeDialogs();

    sessionWindow = std::make_unique<SessionWindow>(page, this,
        [safe = juce::Component::SafePointer<MainComponent>(this)] (const Sessions::Choice* choice)
        {
            if (safe == nullptr)
                return;

            safe->sessionWindow.reset();

            if (choice != nullptr)
                safe->switchToSession(*choice);
        });
}

void MainComponent::switchToSession(const Sessions::Choice& session)
{
    // Going to another session is closing this one, and asks the same things.
    requestClose([this, session] { startSession(session); });
}

void MainComponent::leaveCurrentSession()
{
    closeDialogs();
    endPatternAuditionSolo();

    auto& transport = audioEngine.getTransport();
    transport.stop();
    transport.setPositionBeats(0.0);

    // Its steps hold the notes and clips of the session that is going. Undone
    // later, they would put them in the one that comes next.
    editHistory.clear();
}

void MainComponent::createSession(const juce::File& file)
{
    if (const auto result = Sessions::createFolders(file); result.failed())
    {
        showError(TRANS("The session could not be created"), result.getErrorMessage());
        return;
    }

    const auto settings = captureSessionSettings();

    leaveCurrentSession();
    beginProjectLoad();
    projectManager.newProject(file.getParentDirectory());

    auto& project = projectManager.getProject();
    project.name = file.getFileNameWithoutExtension();
    project.settings = Sessions::settingsToVar(settings);
    sessionIsNew = true;

    // The last session's loop region is not this one's.
    audioEngine.getTransport().clearSongLoop();
    audioEngine.getTransport().setSongLoopEnabled(false);
    audioEngine.getTransport().clearPatternLoop();
    audioEngine.getTransport().setPatternLoopEnabled(false);

    // Patterns the new tracks say nothing about would otherwise stay.
    for (int i = 0; i < audioEngine.getMixer().getNumTracks(); ++i)
    {
        if (auto* midiTrack = dynamic_cast<MidiTrack*>(getTrack(i)))
        {
            for (int pattern = 0; pattern < MidiTrack::maxPatterns; ++pattern)
                midiTrack->getClip(pattern).setNotes({});

            midiTrack->clearPlacements();
        }
    }

    // Straight away, so a place that cannot be written to is found out about
    // now and not after an hour of work.
    juce::String error;

    if (! writeProjectTo(file, error))
    {
        project.projectFile = juce::File();
        showError(TRANS("The session could not be created"), error);
        return;
    }

    Sessions::noteOpened(file);
    setStatusMessage(TRANS("Session created: ") + file.getFileNameWithoutExtension());
}

juce::StringPairArray MainComponent::captureSessionSettings()
{
    // While Preferences is still asking whether to keep what it shows, what
    // counts is what was there before.
    const auto previewing = preferencesDialog.isVisible() && preferencesDialog.hasUnsavedChanges();
    auto values = (previewing ? preferencesWhenOpened : getCurrentPreferences()).toValues();

    const auto setFlag = [&values] (const char* key, bool value) { values.set(key, value ? "1" : "0"); };

    values.set("autoSave", autoSaveOn ? "on" : "off");
    // The count-in borrows the metronome; whether it is on is what it was.
    setFlag("metronome", waitingForCountIn ? metronomeWasEnabled : audioEngine.getMetronome().isEnabled());
    values.set("countInBars", juce::String(countInBars));
    values.set("metronomeVolume", juce::String(audioEngine.getMetronome().getVolume(), 3));
    values.set("metronomeSound", juce::String(static_cast<int>(audioEngine.getMetronome().getSound())));
    values.set("snap", getSnapUnitLabel(transportBar.getSnapUnit()));
    setFlag("velocityLane", editorPanel.isVelocityLaneVisible());
    values.set("velocityLaneHeight", juce::String(editorPanel.getVelocityLaneHeight()));
    setFlag("browserVisible", browserVisible);
    setFlag("browserCollapsed", browserCollapsed);
    setFlag("browserMinimized", browserMinimized);
    values.set("browserDock", browserDockPosition == BrowserDockPosition::right  ? "right"
                            : browserDockPosition == BrowserDockPosition::bottom ? "bottom"
                                                                                 : "left");
    return values;
}

void MainComponent::applySessionSettings(const juce::StringPairArray& settings)
{
    applyPreferences(UserPreferences::forSession(settings));
    preferencesWhenOpened = preferences;

    // Whatever a file does not say stays as it is: one from before sessions
    // kept their settings opens into the studio as it stands.
    const auto flag = [&settings] (const char* key, bool current)
    {
        const auto text = settings.getValue(key, {});
        return text == "1" ? true : text == "0" ? false : current;
    };

    autoSaveOn = settings.getValue("autoSave", autoSaveOn ? "on" : "off") != "off";

    const auto metronomeOn = flag("metronome", audioEngine.getMetronome().isEnabled());
    audioEngine.getMetronome().setEnabled(metronomeOn);
    transportBar.setMetronomeActive(metronomeOn);
    countInBars = juce::jlimit(0, 8, settings.getValue("countInBars", juce::String(countInBars)).getIntValue());

    if (const auto level = settings.getValue("metronomeVolume", {}); level.isNotEmpty())
        audioEngine.getMetronome().setVolume(level.getFloatValue());

    if (const auto sound = settings.getValue("metronomeSound", {}); sound.isNotEmpty())
        audioEngine.getMetronome().setSound(static_cast<Metronome::Sound>(juce::jlimit(0, Metronome::numSounds - 1, sound.getIntValue())));

    auto count = 0;
    const auto* units = getSnapMenuOrder(count);

    for (int i = 0; i < count; ++i)
        if (getSnapUnitLabel(units[i]) == settings.getValue("snap", {}))
            transportBar.setSnapUnit(units[i]);

    editorPanel.setVelocityLaneVisible(flag("velocityLane", editorPanel.isVelocityLaneVisible()));

    if (const auto height = settings.getValue("velocityLaneHeight", {}).getIntValue(); height > 0)
        editorPanel.setVelocityLaneHeight(height);

    browserVisible = flag("browserVisible", browserVisible);
    browserCollapsed = flag("browserCollapsed", browserCollapsed);
    browserMinimized = flag("browserMinimized", browserMinimized);

    const auto dock = settings.getValue("browserDock", {});

    if (dock.isNotEmpty())
        browserDockPosition = dock == "right"  ? BrowserDockPosition::right
                            : dock == "bottom" ? BrowserDockPosition::bottom
                                               : BrowserDockPosition::left;

    refreshBrowserLayoutState();
    refreshMenuState();
    resized();
}

void MainComponent::saveSessionSettings()
{
    auto& project = projectManager.getProject();
    const auto file = project.projectFile;

    // Only into a file that is still the one this session read or wrote.
    if (! sessionSettled || ! file.existsAsFile() || file.getLastModificationTime() != projectFileTime)
        return;

    project.settings = Sessions::settingsToVar(captureSessionSettings());
    project.panelLayout = capturePanelLayout();

    if (const auto result = Sessions::updateSettings(file, project.settings, project.panelLayout); result.failed())
        Logger::write("Session settings not saved: " + result.getErrorMessage());

    projectFileTime = file.getLastModificationTime();
}

bool MainComponent::writeProjectTo(const juce::File& file, juce::String& error)
{
    if (! projectManager.saveProject(file, error))
        return false;

    projectDirty = false;
    projectFileTime = file.getLastModificationTime();
    savedContentHash = projectManager.getProject().getContentHash();
    // Saved: nothing is left that a copy would be for.
    discardRecoveryFor(file);
    lastAutoSaveCheck = juce::Time::getMillisecondCounter();
    lastAutoSaveVerdict = AutoSave::Verdict::wait;
    refreshProjectInfo();
    refreshMenuState();
    return true;
}

void MainComponent::saveProject(bool forceChooser, std::function<void(bool)> onDone, const juce::File& target)
{
    synchroniseProjectState();

    const auto finish = [onDone] (bool saved)
    {
        if (onDone)
            onDone(saved);
    };

    const auto saveTo = [this, finish] (const juce::File& file)
    {
        // Plugins that could not be loaded go into the file as they were saved
        // - see Track::keepUnloadedPlugin() - so writing it loses none of them.
        juce::String error;
        const auto previousFile = projectManager.getProject().projectFile;

        if (! writeProjectTo(file, error))
        {
            // The manager takes the new path before it writes. Left there, a
            // failed Save As would point auto-save at a file that never was.
            projectManager.getProject().projectFile = previousFile;
            showError("Save failed", error);
            finish(false);
            return;
        }

        setStatusMessage(TRANS("Saved: ") + file.getFileName());
        finish(true);
    };

    if (target != juce::File())
    {
        saveTo(target);
        return;
    }

    const auto currentFile = projectManager.getProject().projectFile;

    if (! forceChooser && currentFile.existsAsFile())
    {
        saveTo(currentFile);
        return;
    }

    auto start = currentFile.existsAsFile()
        ? currentFile
        : FileUtils::getDefaultProjectRoot().getChildFile("Untitled.djrs");

    fileChooser = std::make_unique<juce::FileChooser>("Save DJR_Studio project", start, "*.djrs");

    fileChooser->launchAsync(juce::FileBrowserComponent::saveMode
                           | juce::FileBrowserComponent::canSelectFiles
                           | juce::FileBrowserComponent::warnAboutOverwriting,
        [saveTo, finish] (const juce::FileChooser& chooser)
        {
            auto file = chooser.getResult();

            if (file == juce::File())
            {
                finish(false);
                return;
            }

            if (! file.hasFileExtension(".djrs"))
                file = file.withFileExtension(".djrs");

            saveTo(file);
        });
}

void MainComponent::saveNewVersion()
{
    const auto currentFile = projectManager.getProject().projectFile;

    // Never saved: there is nothing to number yet, so it is Save As.
    if (! currentFile.existsAsFile())
    {
        saveProject(true);
        return;
    }

    const auto file = Sessions::nextVersionFile(currentFile);
    saveProject(false, [this, file] (bool saved)
    {
        if (saved)
            setStatusMessage(TRANS("Saved new version: ") + file.getFileName());
    }, file);
}

void MainComponent::beginProjectLoad()
{
    // A different project: ask about its drums too.
    drumsMigrationAsked = hashBeforeMigration.has_value();

    // A name half typed belongs to a track of the project that is going.
    arrangementView.cancelRename();

    ++projectGeneration;
    sessionIsNew = false;
    sessionSettled = false;
    projectApplyPending = true;
    masterSelected = false;
    pluginsStillLoading.clear();
    pluginsFailedToLoad.clear();
    ticksSinceLoad = 0;
    lastAutoSaveCheck = juce::Time::getMillisecondCounter();
    lastAutoSaveVerdict = AutoSave::Verdict::wait;
}

void MainComponent::updateSettledState()
{
    if (sessionSettled || projectApplyPending || ! pluginsStillLoading.isEmpty() || autoLoadsPending > 0)
    {
        ticksSinceLoad = 0;
        return;
    }

    if (++ticksSinceLoad < settleTicks)
        return;

    // What the session holds now is what the file holds: loading touches the
    // same models an edit does, so they have all reported changes by now.
    synchroniseProjectState();
    sessionSettled = true;

    // Moved to DJR Drums while reloading: the file still has the sampler, so
    // the session differs from it until it is saved.
    if (const auto before = std::exchange(hashBeforeMigration, std::nullopt))
    {
        savedContentHash = *before;
        projectDirty = true;
    }
    else
    {
        savedContentHash = projectManager.getProject().getContentHash();
        projectDirty = false;
    }

    refreshProjectInfo();

    // After a crash, that first: the drums question waits for the next time.
    if (! recoveryOffered)
        offerRecovery();
    else if (! sessionIsNew && ! std::exchange(drumsMigrationAsked, true))
        offerDrumsMigration();

    // The window takes the keyboard when it opens, and keeps it to itself: the
    // shortcuts are in here, and would be dead until something was clicked.
    if (juce::Component::getCurrentlyFocusedComponent() == getTopLevelComponent())
        grabKeyboardFocus();

    // It was written as it was made, before its instruments had arrived.
    if (std::exchange(sessionIsNew, false))
    {
        juce::String error;

        if (! writeProjectTo(projectManager.getProject().projectFile, error))
            setStatusMessage(TRANS("Save failed: ") + error);

        // The instruments have put their samples in its folder meanwhile.
        browserPanel.refreshContent();
    }
}

void MainComponent::offerDrumsMigration()
{
    if (DrumsMigration::findCandidates(projectManager.getProject()).isEmpty())
        return;

    const auto options = juce::MessageBoxOptions::makeOptionsOkCancel(
        juce::MessageBoxIconType::QuestionIcon,
        TRANS("Move the drums to DJR Drums?"),
        TRANS("This project's Drums track still plays DJR MIDI Sampler, from before DJR Drums existed.\n\n"
              "Moving it over keeps your notes. Samples you loaded yourself come along, on the same drum. "
              "Pads DJR Drums has no drum for go to a new track, \"Drums (extra)\", with their notes - nothing that played goes quiet. "
              "The sampler's built-in starter sounds are replaced by DJR Drums' own.\n\n"
              "Save the project afterwards to keep the change. \"Later\" asks again the next time it is opened."),
        TRANS("Move to DJR Drums"),
        TRANS("Later"));

    juce::AlertWindow::showAsync(options, [safe = juce::Component::SafePointer<MainComponent>(this),
                                           generation = projectGeneration] (int result)
    {
        // Answered after another project was opened: not this one's question.
        if (safe != nullptr && result != 0 && generation == safe->projectGeneration)
            safe->migrateDrumsTracks();
    });
}

void MainComponent::migrateDrumsTracks()
{
    // The project's data has to hold the session as it is now - edits made
    // while the question was up included - before it is changed and reloaded.
    synchroniseProjectState();
    auto& project = projectManager.getProject();
    const auto before = savedContentHash;
    const auto report = DrumsMigration::migrate(project);

    if (report.tracksMoved == 0)
        return;

    hashBeforeMigration = before;
    beginProjectLoad();
    applyProjectToSession();
    projectApplyPending = false;

    auto message = TRANS("Drums moved to DJR Drums");

    if (report.samplesCarried > 0)
        message << " - " << juce::String(report.samplesCarried) << TRANS(" of your samples came along");

    if (! report.extraTracks.isEmpty())
        message << " - " << juce::String(report.padsToExtra) << TRANS(" pads moved to ") << report.extraTracks.joinIntoString(", ");

    if (! report.missingFiles.isEmpty())
        message << " - " << juce::String(report.missingFiles.size()) << TRANS(" sample files were missing");

    setStatusMessage(message + TRANS(". Save to keep it."));
}

bool MainComponent::hasUnsavedChanges()
{
    // Asked of the content itself: faders, pan and plugin knobs are moved
    // without anything being told, so the dirty flag alone misses them.
    synchroniseProjectState();
    return ! sessionSettled || projectManager.getProject().getContentHash() != savedContentHash;
}

juce::StringArray MainComponent::getMissingPlugins() const
{
    auto missing = pluginsFailedToLoad;
    missing.addArray(pluginsStillLoading);
    return missing;
}

void MainComponent::runAutoSave()
{
    const auto now = juce::Time::getMillisecondCounter();

    if (now - lastAutoSaveCheck < static_cast<juce::uint32>(AutoSave::intervalSeconds) * 1000u)
        return;

    const auto file = projectManager.getProject().projectFile;

    AutoSave::Situation situation;
    situation.enabled = autoSaveOn;
    situation.hasFile = file != juce::File();
    situation.settled = sessionSettled;
    situation.busy = audioEngine.getTransport().isRecording()
                  || waitingForCountIn
                  || closePromptOpen
                  || juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0
                  || juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown();
    situation.fileExists = file.existsAsFile();
    situation.fileChangedOnDisk = situation.fileExists && file.getLastModificationTime() != projectFileTime;

    const auto verdict = AutoSave::decide(situation);

    if (verdict == AutoSave::Verdict::wait)
        return;             // looked at again on the next tick, not in a minute

    lastAutoSaveCheck = now;

    if (! hasUnsavedChanges())
    {
        if (projectDirty)
        {
            projectDirty = false;
            refreshProjectInfo();
        }

        return;
    }

    if (verdict == AutoSave::Verdict::save)
    {
        juce::String error;

        // No dialog: one popping up by itself every minute would be worse
        // than the failure it reports.
        setStatusMessage(writeProjectTo(file, error) ? TRANS("Auto-saved: ") + file.getFileName()
                                                     : TRANS("Auto-save failed: ") + error);
        return;
    }

    if (verdict == lastAutoSaveVerdict)
        return;

    lastAutoSaveVerdict = verdict;

    const auto reason = verdict == AutoSave::Verdict::fileMissing
                            ? TRANS("the project file is gone. Use Save As to choose a new place.")
                            : TRANS("the project file was changed by another program. Use Save to overwrite it.");

    setStatusMessage(TRANS("Auto-save paused: ") + reason);
}

void MainComponent::discardRecoveryFor(const juce::File& original)
{
    const auto folder = CrashRecovery::defaultFolder();
    CrashRecovery::discard(folder, original);
    CrashRecovery::discard(folder, juce::File());

    if (recoveryWritten)
        CrashRecovery::discard(folder, recoveryOf);

    recoveryWritten = false;
}

void MainComponent::runRecoverySnapshot()
{
    const auto now = juce::Time::getMillisecondCounter();

    if (now - lastRecoveryCheck < static_cast<juce::uint32>(AutoSave::intervalSeconds) * 1000u)
        return;

    // Not while the project is half loaded, or something is being dragged:
    // a copy of that is worse than none. Asked again on the next tick.
    if (! sessionSettled || ! recoveryOffered
        || audioEngine.getTransport().isRecording() || waitingForCountIn || closePromptOpen
        || juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0
        || juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown())
        return;

    lastRecoveryCheck = now;
    const auto folder = CrashRecovery::defaultFolder();
    const auto original = projectManager.getProject().projectFile;

    if (! hasUnsavedChanges())
    {
        if (recoveryWritten)
            CrashRecovery::discard(folder, recoveryOf);

        recoveryWritten = false;
        return;
    }

    // Saved under another name since the last copy: that one is of nothing now.
    if (recoveryWritten && recoveryOf != original)
        CrashRecovery::discard(folder, recoveryOf);

    juce::String error;
    const auto file = CrashRecovery::snapshotFor(folder, original);

    if (folder.createDirectory() && projectManager.saveSnapshot(file, error) && CrashRecovery::writeNote(folder, original))
    {
        recoveryOf = original;
        recoveryWritten = true;
    }
}

void MainComponent::offerRecovery()
{
    const auto entries = CrashRecovery::find(CrashRecovery::defaultFolder());

    if (entries.empty())
    {
        recoveryOffered = true;
        return;
    }

    const auto& entry = entries.front();
    const auto name = entry.original != juce::File() ? entry.original.getFileName() : TRANS("an unsaved project");

    const auto options = juce::MessageBoxOptions::makeOptionsOkCancel(
        juce::MessageBoxIconType::QuestionIcon,
        TRANS("Recover your work?"),
        TRANS("DJR_Studio did not close properly last time. A copy of ") + name + TRANS(" from ")
            + entry.time.formatted("%d %b %Y, %H:%M") + TRANS(" was kept.\n\n"
              "Recover opens that copy, as unsaved changes. Discard throws it away."),
        TRANS("Recover"),
        TRANS("Discard"));

    juce::AlertWindow::showAsync(options, [safe = juce::Component::SafePointer<MainComponent>(this), entry] (int result)
    {
        if (safe == nullptr)
            return;

        if (result != 0)
        {
            safe->recoverFrom(entry);
            return;
        }

        CrashRecovery::discard(CrashRecovery::defaultFolder(), entry);
        // The next one, if the crash left several.
        safe->offerRecovery();
    });
}

void MainComponent::recoverFrom(const CrashRecovery::Entry& entry)
{
    juce::String error;

    if (! projectManager.loadProject(entry.snapshot, error))
    {
        showError(TRANS("Recovery failed"), error);
        // Left where it is: it can be tried again, or by hand.
        recoveryOffered = true;
        return;
    }

    // It is the project it was a copy of, with changes that are not saved.
    projectManager.getProject().projectFile = entry.original;
    leaveCurrentSession();
    hashBeforeMigration = std::numeric_limits<juce::int64>::min();
    beginProjectLoad();
    recoveryOffered = true;
    projectFileTime = entry.original.existsAsFile() ? entry.original.getLastModificationTime() : juce::Time();
    projectDirty = true;
    setStatusMessage(TRANS("Recovered. Save to keep it."));
}

void MainComponent::toggleAutoSave()
{
    autoSaveOn = ! autoSaveOn;
    Settings::set("autoSave", autoSaveOn ? "on" : "off");
    refreshMenuState();

    if (! autoSaveOn)
        setStatusMessage(TRANS("Auto-save off."));
    else if (projectManager.getProject().projectFile == juce::File())
        setStatusMessage(TRANS("Auto-save on. It starts once the project has been saved for the first time."));
    else
        setStatusMessage(TRANS("Auto-save on."));
}

void MainComponent::requestClose(std::function<void()> onClose)
{
    // Asked again while the question is already on screen: it stays the one.
    if (closePromptOpen)
        return;

    // Preferences first, in the dialog that is showing them; the close goes on
    // once that question has its answer.
    if (preferencesDialog.isVisible() && preferencesDialog.hasUnsavedChanges())
    {
        closeAfterPreferences = std::move(onClose);
        preferencesDialog.requestClose();
        return;
    }

    if (pendingClose == nullptr)
        closeRequestedAt = juce::Time::getMillisecondCounter();

    pendingClose = std::move(onClose);

    // The take in progress is part of what there is to save.
    if (waitingForCountIn || audioEngine.getTransport().isRecording())
        toggleRecording();

    if (sessionSettled)
        askToSaveBeforeClosing();
    else
        setStatusMessage(TRANS("Finishing loading before closing..."));
}

std::vector<std::pair<AudioEditorProcessor*, juce::String>> MainComponent::findEditableNoteEdits()
{
    std::vector<std::pair<AudioEditorProcessor*, juce::String>> found;

    for (int i = 0; i < audioEngine.getMixer().getNumTracks(); ++i)
        if (auto* track = getTrack(i))
            for (int slot = 0; slot < track->getPluginCount(); ++slot)
                if (auto* editor = dynamic_cast<AudioEditorProcessor*>(track->getPlugin(slot)); editor != nullptr && editor->hasEditableNotes())
                    found.emplace_back(editor, track->getName());

    return found;
}

void MainComponent::askToSaveBeforeClosing()
{
    noteEditsToApply.clear();
    noteChoicesChanged = false;

    // Tracks that already have their answer get it; the rest are asked, all
    // in one question. Nothing is applied yet: only a save on the way out
    // does that, so Cancel - here or at the save - leaves everything editable.
    std::vector<AudioEditorProcessor*> asking;
    juce::StringArray names;

    for (const auto& [editor, name] : findEditableNoteEdits())
    {
        if (editor->getNoteKeepChoice() == NoteKeepChoice::applyEdits)
            noteEditsToApply.push_back(editor);
        else if (editor->getNoteKeepChoice() == NoteKeepChoice::ask)
        {
            asking.push_back(editor);
            names.add(name);
        }
    }

    if (asking.empty())
    {
        askToSaveChanges();
        return;
    }

    auto* window = new juce::AlertWindow(TRANS("Keep the note edits editable?"),
                                         TRANS("These tracks have notes moved in the Note Editor. Keep editable saves the audio as it was "
                                               "sung beside the project, so the notes can still be moved next time. Apply edits makes "
                                               "them part of the audio."),
                                         juce::AlertWindow::NoIcon);
    DJRLookAndFeel::makeRounded(*window, this);
    auto prompt = std::make_shared<NoteKeepPrompt>(names);
    window->addCustomComponent(prompt.get());
    window->addButton(TRANS("Continue"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    closePromptOpen = true;

    window->enterModalState(true,
        juce::ModalCallbackFunction::create([this, window, prompt, asking] (int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(window);
            closePromptOpen = false;

            if (result != 1)
            {
                pendingClose = nullptr;
                return;
            }

            for (size_t i = 0; i < asking.size(); ++i)
            {
                const auto choice = prompt->getChoice(static_cast<int>(i));

                if (choice == NoteKeepChoice::applyEdits)
                    noteEditsToApply.push_back(asking[i]);

                if (prompt->shouldRemember())
                {
                    asking[i]->setNoteKeepChoice(choice);
                    noteChoicesChanged = true;
                }
            }

            askToSaveChanges();
        }),
        false);
}

void MainComponent::askToSaveChanges()
{
    const auto close = [this]
    {
        // Saved, or given up on: either way, nothing to bring back.
        discardRecoveryFor(projectManager.getProject().projectFile);

        if (auto callback = std::exchange(pendingClose, nullptr))
            callback();
    };

    // Edits to apply, or an answer to remember, are something to save.
    const auto notesToSave = ! noteEditsToApply.empty() || noteChoicesChanged;

    if (! hasUnsavedChanges() && ! notesToSave)
    {
        // Where the panels are and how the workspace is set up is not work to
        // ask about, but the session still comes back the way it was left.
        if (autoSaveOn)
            saveSessionSettings();

        close();
        return;
    }

    const auto file = projectManager.getProject().projectFile;
    const auto name = file != juce::File() ? file.getFileName() : juce::String("Untitled.djrs");

    auto message = TRANS("Do you want to save your changes to ") + name + "?\n"
                 + TRANS("If you don't save, your changes will be lost.");

    if (const auto missing = getMissingPlugins(); ! missing.isEmpty())
        message << "\n\n" << TRANS("These plugins could not be loaded. They stay in the project, and come back once they can be found: ")
                << missing.joinIntoString(", ");

    if (! noteEditsToApply.empty())
        message << "\n\n" << TRANS("Saving applies the note edits. If you don't save, they stay editable in the saved project.");

    auto* window = new juce::AlertWindow(TRANS("Save changes before closing?"), message,
                                         juce::AlertWindow::NoIcon);
    DJRLookAndFeel::makeRounded(*window, this);
    window->addButton(TRANS("Save"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(TRANS("Don't Save"), 2);
    window->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    closePromptOpen = true;

    window->enterModalState(true,
        juce::ModalCallbackFunction::create([this, window, close] (int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(window);

            if (result == 2)
            {
                closePromptOpen = false;
                close();
                return;
            }

            if (result != 1)
            {
                closePromptOpen = false;
                pendingClose = nullptr;
                return;
            }

            // Only now, with the save that keeps them: the audio as sung is let
            // go of and the edits stay in the audio.
            for (auto* editor : std::exchange(noteEditsToApply, {}))
                editor->applyNoteEdits();

            // A project with no file yet is asked for one; backing out of
            // that, or a failed write, leaves the app open with nothing lost.
            saveProject(false, [this, close] (bool saved)
            {
                closePromptOpen = false;

                if (saved)
                    close();
                else
                    pendingClose = nullptr;
            });
        }),
        false);
}

void MainComponent::openProjectFile(const juce::File& file)
{
    juce::String error;

    if (! projectManager.loadProject(file, error))
    {
        showError("Open failed", error);
        return;
    }

    // Only now: a file that failed to load leaves the session as it was.
    leaveCurrentSession();
    beginProjectLoad();
    Sessions::noteOpened(file);
    projectFileTime = file.getLastModificationTime();
    projectDirty = false;
    setStatusMessage(TRANS("Project opened: ") + file.getFileName());
}

void MainComponent::importMidi()
{
    const auto projectFile = projectManager.getProject().projectFile;
    const auto start = projectFile.existsAsFile() ? projectFile.getParentDirectory()
                                                  : FileUtils::getDefaultProjectRoot();

    fileChooser = std::make_unique<juce::FileChooser>(TRANS("Import MIDI file"), start, "*.mid;*.midi");

    fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this] (const juce::FileChooser& chooser)
        {
            if (const auto file = chooser.getResult(); file.existsAsFile())
                importMidiFile(file);
        });
}

void MainComponent::importMidiFile(const juce::File& file)
{
    MidiFileIO::Contents contents;
    juce::String error;

    if (! MidiFileIO::read(file, contents, error))
    {
        showError(TRANS("MIDI import failed"), error);
        return;
    }

    auto& mixer = audioEngine.getMixer();
    const auto pattern = sessionState.getActivePattern();
    const auto barBeats = audioEngine.getTransport().getBeatsPerBar();

    // Room on the playlist for the whole part, in whole bars - without a
    // placement a part brought in for song mode would never be heard.
    const auto placementFor = [&] (const juce::Array<MidiNote>& notes)
    {
        auto last = 0.0;

        for (const auto& note : notes)
            last = juce::jmax(last, note.startBeat + note.lengthBeats);

        PatternPlacement placement;
        placement.patternIndex = pattern;
        placement.startBeat = 0.0;
        placement.lengthBeats = juce::jmax(barBeats, std::ceil(last / barBeats) * barBeats);
        return placement;
    };

    juce::String where;
    const auto selected = sessionState.getSelectedTrack();
    auto* selectedMidi = dynamic_cast<MidiTrack*>(getTrack(selected));

    if (contents.parts.size() == 1 && selectedMidi != nullptr && ! selectedMidi->patternHasContent(pattern))
    {
        editHistory.pushSnapshot(TRANS("Import MIDI file"));
        selectedMidi->getClip(pattern).setNotes(contents.parts.getReference(0).notes);
        // The piano roll, velocity lane and step sequencer read the clip again.
        pianoRollModel.sendChangeMessage();

        if (selectedMidi->getPlacements().empty())
            selectedMidi->addPlacement(placementFor(contents.parts.getReference(0).notes));

        where = selectedMidi->getName() + ", " + sessionState.getPatternName(pattern);
        arrangementView.repaint();
    }
    else
    {
        juce::StringArray names;
        auto firstNew = -1;

        for (const auto& part : contents.parts)
        {
            auto* added = dynamic_cast<MidiTrack*>(mixer.addTrack(std::make_unique<MidiTrack>(part.name)));

            if (added == nullptr)
            {
                showError(TRANS("MIDI import incomplete"),
                          TRANS("The mixer is full - no more tracks can be added. Imported so far: ")
                              + (names.isEmpty() ? TRANS("nothing") : names.joinIntoString(", ")));
                break;
            }

            const auto index = mixer.indexOf(added);
            added->setActivePattern(pattern);
            added->getClip(pattern).setNotes(part.notes);
            added->addPlacement(placementFor(part.notes));

            if (part.isDrums())
                added->setPreviewDrumKit(true);

            autoAddMidiSamplerToTrack(index, part.isDrums());

            names.add(part.name);

            if (firstNew < 0)
                firstNew = index;
        }

        if (names.isEmpty())
            return;

        // Rebuilds the mixer, the insert chain and the plugin list, and
        // re-selects - the same path a track added from the playlist takes.
        arrangementView.notifyTrackListChanged();
        selectTrack(firstNew);
        where = juce::String(names.size()) + (names.size() == 1 ? TRANS(" new track: ") : TRANS(" new tracks: "))
              + names.joinIntoString(", ");
    }

    markDirty();

    auto message = TRANS("MIDI imported: ") + file.getFileName() + " -> " + where;
    const auto tempo = audioEngine.getTransport().getTempoBpm();

    // Not taken over: a different tempo would move every audio clip already
    // in the project. Said, so a song that sounds slow is explained.
    if (contents.tempoBpm > 0.0 && std::abs(contents.tempoBpm - tempo) > 0.05)
        message << " (" << TRANS("the file is at ") << juce::String(contents.tempoBpm, 1) << " BPM, "
                << TRANS("the project stays at ") << juce::String(tempo, 1) << " BPM)";

    setStatusMessage(message);
}

void MainComponent::addDetectedNotes(const std::vector<AudioAnalysis::Note>& notes, double sampleRate, const juce::String& name)
{
    if (notes.empty() || sampleRate <= 0.0)
        return;

    const auto beatsPerSecond = audioEngine.getTransport().getTempoBpm() / 60.0;
    const auto barBeats = audioEngine.getTransport().getBeatsPerBar();
    const auto pattern = sessionState.getActivePattern();
    juce::Array<MidiNote> converted;
    auto last = 0.0;

    for (const auto& heard : notes)
    {
        MidiNote note;
        note.pitch = juce::jlimit(0, 127, heard.midi);
        note.velocity = heard.velocity;
        note.startBeat = heard.startSamples / sampleRate * beatsPerSecond;
        note.lengthBeats = juce::jmax(0.05, heard.lengthSamples / sampleRate * beatsPerSecond);
        last = juce::jmax(last, note.startBeat + note.lengthBeats);
        converted.add(note);
    }

    editHistory.pushSnapshot(TRANS("Audio to notes"));
    auto& mixer = audioEngine.getMixer();
    auto* added = dynamic_cast<MidiTrack*>(mixer.addTrack(std::make_unique<MidiTrack>(name + " " + TRANS("notes"))));

    if (added == nullptr)
    {
        showError(TRANS("Audio to notes"), TRANS("The mixer is full - no more tracks can be added."));
        return;
    }

    const auto index = mixer.indexOf(added);
    added->setActivePattern(pattern);
    added->getClip(pattern).setNotes(converted);

    PatternPlacement placement;
    placement.patternIndex = pattern;
    placement.startBeat = 0.0;
    placement.lengthBeats = juce::jmax(barBeats, std::ceil(last / barBeats) * barBeats);
    added->addPlacement(placement);

    autoAddMidiSamplerToTrack(index, false);
    arrangementView.notifyTrackListChanged();
    selectTrack(index);
    pianoRollModel.sendChangeMessage();
    markDirty();
    setStatusMessage(juce::String(converted.size()) + TRANS(" notes from the audio -> ") + added->getName());
}

void MainComponent::exportMidi()
{
    auto& mixer = audioEngine.getMixer();
    const auto songMode = sessionState.isSongMode();
    const auto pattern = sessionState.getActivePattern();
    const auto drumsName = DrumsProcessor::getDescription().name;

    juce::Array<MidiFileIO::Part> parts;
    auto nextChannel = 1;

    for (int i = 0; i < mixer.getNumTracks(); ++i)
    {
        const auto* track = dynamic_cast<const MidiTrack*>(mixer.getTrack(i));

        // Left out as they are left out of the mixdown and the stems.
        if (track == nullptr || track->isMuted())
            continue;

        MidiFileIO::Part part;
        part.name = track->getName();
        part.notes = songMode
            ? MidiFileIO::flattenPlacements(track->getPlacements(),
                                            [track] (int index) { return track->getClip(index).getNotesSnapshot(); })
            : track->getClip(pattern).getNotesSnapshot();

        auto sounding = false;

        for (const auto& note : part.notes)
            sounding = sounding || ! note.muted;

        if (! sounding)
            continue;

        // Drums on channel 10, so another program plays them on a kit; the
        // rest take the other fifteen in turn.
        if (track->isPreviewDrumKit() || track->getInstrumentName() == drumsName)
        {
            part.channel = 10;
        }
        else
        {
            part.channel = nextChannel;
            nextChannel = nextChannel % 16 + 1;

            if (nextChannel == 10)
                nextChannel = 11;
        }

        parts.add(std::move(part));
    }

    if (parts.isEmpty())
    {
        showError(TRANS("Nothing to export"),
                  songMode ? TRANS("No MIDI track has notes placed on the playlist. Place a pattern, or switch to pattern mode to export the pattern.")
                           : TRANS("No MIDI track has notes in ") + sessionState.getPatternName(pattern) + ".");
        return;
    }

    auto start = projectManager.getProject().projectFile;
    start = start.existsAsFile() ? start.getSiblingFile(start.getFileNameWithoutExtension() + ".mid")
                                 : FileUtils::getDefaultProjectRoot().getChildFile("Export.mid");

    fileChooser = std::make_unique<juce::FileChooser>(TRANS("Export MIDI file"), start, "*.mid");

    fileChooser->launchAsync(juce::FileBrowserComponent::saveMode
                           | juce::FileBrowserComponent::canSelectFiles
                           | juce::FileBrowserComponent::warnAboutOverwriting,
        [this, parts, songMode, pattern] (const juce::FileChooser& chooser)
        {
            auto file = chooser.getResult();

            if (file == juce::File())
                return;

            if (! file.hasFileExtension(".mid;.midi"))
                file = file.withFileExtension(".mid");

            auto& transport = audioEngine.getTransport();
            juce::String error;

            if (! MidiFileIO::write(file, parts, transport.getTempoBpm(),
                                    transport.getTimeSignatureNumerator(), transport.getTimeSignatureDenominator(), error))
            {
                showError(TRANS("MIDI export failed"), error);
                return;
            }

            browserPanel.refreshContent();
            setStatusMessage(TRANS("MIDI exported: ") + file.getFileName() + " ("
                             + juce::String(parts.size()) + (parts.size() == 1 ? TRANS(" track, ") : TRANS(" tracks, "))
                             + (songMode ? TRANS("the song") : sessionState.getPatternName(pattern)) + ")");
        });
}

double MainComponent::getSongLengthBeats()
{
    auto& mixer = audioEngine.getMixer();
    const auto tempo = audioEngine.getTransport().getTempoBpm();
    auto last = 0.0;

    for (int i = 0; i < mixer.getNumTracks(); ++i)
    {
        if (const auto* midiTrack = dynamic_cast<const MidiTrack*>(mixer.getTrack(i)))
        {
            for (const auto& placement : midiTrack->getPlacements())
                last = juce::jmax(last, placement.startBeat + placement.lengthBeats);

            for (int pattern = 0; pattern < MidiTrack::maxPatterns; ++pattern)
                for (const auto& note : midiTrack->getClip(pattern).getNotesSnapshot())
                    last = juce::jmax(last, note.startBeat + note.lengthBeats);
        }

        if (const auto* audioTrack = dynamic_cast<const AudioTrack*>(mixer.getTrack(i)))
            for (const auto* clip : audioTrack->getClipsSnapshot())
                if (clip != nullptr)
                    last = juce::jmax(last, clip->getStartBeat() + clip->getLengthBeats(tempo));
    }

    // Round up to a whole bar in the current signature, and never export nothing.
    const auto barBeats = audioEngine.getTransport().getBeatsPerBar();
    return juce::jmax(barBeats, std::ceil(last / barBeats) * barBeats);
}

void MainComponent::exportAudio(bool stems)
{
    using Format = ExportManager::Format;

    // The last choices come back next time: someone delivering FLAC masters
    // should not have to pick FLAC again for every bounce.
    const auto savedFormat = Settings::get("exportFormat", "wav");
    const auto format = savedFormat == "flac" ? Format::flac
                      : savedFormat == "aiff" ? Format::aiff
                                              : Format::wav;
    const auto bitDepth = ExportManager::resolveBitDepth(format, Settings::get("exportBitDepth", "24").getIntValue());
    const auto normalise = Settings::get("exportNormalise", "0") == "1";

    auto* window = stems
        ? new juce::AlertWindow(TRANS("Export stems"),
                                TRANS("One file per track, with its fader, pan, inserts and buses - the stems add up to the mixdown. "
                                      "Muted and empty tracks are left out."),
                                juce::AlertWindow::NoIcon)
        : new juce::AlertWindow(TRANS("Export audio"),
                                TRANS("Choose the file format for the mixdown."),
                                juce::AlertWindow::NoIcon);

    DJRLookAndFeel::makeRounded(*window, this);
    window->addComboBox("format", { "WAV", "FLAC", "AIFF" }, TRANS("Format"));
    window->addComboBox("depth", { "16-bit", "24-bit", "32-bit float" }, TRANS("Bit depth"));

    // Stems are never normalised - scaling each one to its own peak would stop
    // them adding up to the mix - so the choice is not offered at all.
    if (! stems)
        window->addComboBox("normalise", { TRANS("Off"), TRANS("On (peak at -0.3 dBFS)") }, TRANS("Normalise"));

    auto* formatBox = window->getComboBoxComponent("format");
    auto* depthBox = window->getComboBoxComponent("depth");

    // Combo ids are 1-based: format 1-3 follows the enum, depth 1-3 is 16/24/32.
    formatBox->setSelectedId(static_cast<int>(format) + 1, juce::dontSendNotification);
    depthBox->setSelectedId(bitDepth == 16 ? 1 : bitDepth == 32 ? 3 : 2, juce::dontSendNotification);

    if (auto* normaliseBox = window->getComboBoxComponent("normalise"))
        normaliseBox->setSelectedId(normalise ? 2 : 1, juce::dontSendNotification);

    // Float only exists for wav, so it is greyed out rather than silently
    // turned into 24 bit after the user picked it.
    const auto refreshDepths = [formatBox, depthBox]
    {
        const auto isWav = formatBox->getSelectedId() == 1;
        depthBox->setItemEnabled(3, isWav);

        if (! isWav && depthBox->getSelectedId() == 3)
            depthBox->setSelectedId(2, juce::dontSendNotification);
    };

    refreshDepths();
    formatBox->onChange = refreshDepths;

    window->addButton(TRANS("Next..."), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    window->enterModalState(true,
        juce::ModalCallbackFunction::create([this, window, stems] (int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(window);

            if (result != 1)
                return;

            ExportManager::Options choices;
            choices.format = static_cast<Format>(window->getComboBoxComponent("format")->getSelectedId() - 1);

            const auto depthId = window->getComboBoxComponent("depth")->getSelectedId();
            choices.bitDepth = ExportManager::resolveBitDepth(choices.format, depthId == 1 ? 16 : depthId == 3 ? 32 : 24);

            if (auto* normaliseBox = window->getComboBoxComponent("normalise"))
            {
                choices.normalise = normaliseBox->getSelectedId() == 2;
                Settings::set("exportNormalise", choices.normalise ? "1" : "0");
            }

            Settings::set("exportFormat", choices.format == Format::flac ? "flac"
                                        : choices.format == Format::aiff ? "aiff"
                                                                         : "wav");
            Settings::set("exportBitDepth", juce::String(choices.bitDepth));

            if (stems)
                exportStemsTo(choices);
            else
                exportAudioTo(choices);
        }),
        false);
}

void MainComponent::exportAudioTo(const ExportManager::Options& choices)
{
    const auto extension = ExportManager::extensionFor(choices.format);

    auto start = projectManager.getProject().projectFile;
    start = start.existsAsFile()
        ? start.getSiblingFile(start.getFileNameWithoutExtension() + extension)
        : FileUtils::getDefaultProjectRoot().getChildFile("Export" + extension);

    fileChooser = std::make_unique<juce::FileChooser>(TRANS("Export audio"), start, "*" + extension);

    fileChooser->launchAsync(juce::FileBrowserComponent::saveMode
                           | juce::FileBrowserComponent::canSelectFiles
                           | juce::FileBrowserComponent::warnAboutOverwriting,
        [this, choices, extension] (const juce::FileChooser& chooser)
        {
            auto file = chooser.getResult();

            if (file == juce::File())
                return;

            if (! file.hasFileExtension(extension))
                file = file.withFileExtension(extension);

            const auto options = withSessionSettings(choices);

            setStatusMessage("Rendering "
                           + juce::String(options.lengthBeats / audioEngine.getTransport().getBeatsPerBar(), 1)
                           + " bar...");

            juce::String error;
            auto succeeded = false;

            // The device must let go of the mixer before we drive it by hand.
            audioEngine.renderOffline([&]
            {
                succeeded = exportManager.render(audioEngine.getMixer(), file, options, error);
            });

            if (! succeeded)
            {
                showError(TRANS("Export failed"), error);
                return;
            }

            browserPanel.refreshContent();
            setStatusMessage(TRANS("Export finished: ") + file.getFileName()
                                 + " (" + juce::File::descriptionOfSizeInBytes(file.getSize()) + ")");
        });
}

ExportManager::Options MainComponent::withSessionSettings(ExportManager::Options options)
{
    options.sampleRate = audioEngine.getCurrentSampleRate();
    options.blockSize = audioEngine.getCurrentBufferSize();
    options.tempoBpm = audioEngine.getTransport().getTempoBpm();
    options.startBeat = 0.0;
    options.lengthBeats = getSongLengthBeats();
    options.songMode = sessionState.isSongMode();
    return options;
}

void MainComponent::exportStemsTo(const ExportManager::Options& choices)
{
    const auto projectFile = projectManager.getProject().projectFile;
    const auto start = projectFile.existsAsFile() ? projectFile.getParentDirectory()
                                                  : FileUtils::getDefaultProjectRoot();

    fileChooser = std::make_unique<juce::FileChooser>(TRANS("Choose a folder for the stems"), start);

    fileChooser->launchAsync(juce::FileBrowserComponent::openMode
                           | juce::FileBrowserComponent::canSelectDirectories,
        [this, choices, projectFile] (const juce::FileChooser& chooser)
        {
            const auto parent = chooser.getResult();

            if (parent == juce::File())
                return;

            // The stems get a folder of their own, named after the project, so
            // they neither scatter across the chosen folder nor overwrite an
            // earlier export: a second export goes into "... Stems (2)".
            const auto baseName = projectFile.existsAsFile() ? projectFile.getFileNameWithoutExtension()
                                                             : juce::String("Export");
            auto folder = parent.getChildFile(juce::File::createLegalFileName(baseName + " Stems"));

            if (folder.exists())
                folder = folder.getNonexistentSibling(true);

            const auto options = withSessionSettings(choices);

            setStatusMessage(TRANS("Rendering stems..."));

            std::vector<ExportManager::Stem> stems;
            juce::StringArray skipped;
            juce::String error;
            auto succeeded = false;

            audioEngine.renderOffline([&]
            {
                succeeded = exportManager.renderStems(audioEngine.getMixer(), folder, options,
                                                      stems, skipped, error);
            });

            browserPanel.refreshContent();

            if (! succeeded)
            {
                showError(TRANS("Stem export failed"), error);
                return;
            }

            auto message = juce::String(static_cast<int>(stems.size())) + TRANS(" stems exported to ")
                         + folder.getFullPathName();

            if (! skipped.isEmpty())
                message << " (" << TRANS("silent, skipped: ") << skipped.joinIntoString(", ") << ")";

            setStatusMessage(message);
        });
}

juce::File MainComponent::renderTrackToFile(int trackIndex, const juce::String& suffix)
{
    auto* track = getTrack(trackIndex);

    if (track == nullptr)
        return {};

    const auto folder = Sessions::getMediaFolder(projectManager.getProject().projectFile, "Renders");

    // The track name is in the file name so a folder full of renders is still
    // readable, and the stamp keeps a re-freeze from overwriting a file another
    // clip might still be reading.
    const auto stamp = juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S");
    const auto file = folder.getChildFile(track->getName().retainCharacters(
                                              "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")
                                          + "-" + suffix + "-" + stamp + ".wav");

    TrackRenderer::Options options;
    options.sampleRate = audioEngine.getCurrentSampleRate();
    options.blockSize = audioEngine.getCurrentBufferSize();
    options.tempoBpm = audioEngine.getTransport().getTempoBpm();
    options.startBeat = 0.0;
    options.lengthBeats = getSongLengthBeats();
    options.songMode = sessionState.isSongMode();

    juce::String error;
    auto succeeded = false;

    // The device must let go of the track before we drive it by hand, exactly
    // as a full export does.
    audioEngine.renderOffline([&]
    {
        succeeded = trackRenderer.render(*track, file, options, error);
    });

    if (! succeeded)
    {
        showError(TRANS("Track render failed"), error);
        return {};
    }

    return file;
}

void MainComponent::freezeTrack(int trackIndex)
{
    auto* track = getTrack(trackIndex);

    if (track == nullptr)
        return;

    if (track->isFrozen())
    {
        // Unfreeze: the clips, instrument and inserts were never touched, so
        // dropping the render is all it takes to get them back.
        track->setFrozenAudio(nullptr);
        mixerView.repaint();
        arrangementView.repaint();
        markDirty();
        setStatusMessage("Unfreeze: " + track->getName() + TRANS(" is processed live again."));
        return;
    }

    setStatusMessage("Freeze " + track->getName() + "...");

    const auto file = renderTrackToFile(trackIndex, "freeze");

    if (file == juce::File())
        return;

    juce::String error;
    auto clip = AudioClip::createFromFile(file, audioEngine.getCurrentSampleRate(), audioFormats, error);

    if (clip == nullptr)
    {
        showError(TRANS("Freeze failed"), TRANS("The render could not be read back: ") + error);
        return;
    }

    // The render is already at the session tempo and must play back sample for
    // sample, so warping it would resample what was just rendered.
    clip->setWarpEnabled(false);
    track->setFrozenAudio(std::move(clip));

    browserPanel.refreshContent();
    mixerView.repaint();
    arrangementView.repaint();
    markDirty();
    setStatusMessage(TRANS("Freeze finished: ") + track->getName()
                         + " (" + juce::File::descriptionOfSizeInBytes(file.getSize()) + ")");
}

void MainComponent::bounceTrackToAudio(int trackIndex)
{
    auto* track = getTrack(trackIndex);

    if (track == nullptr)
        return;

    setStatusMessage("Bounce " + track->getName() + "...");

    const auto sourceName = track->getName();
    const auto file = renderTrackToFile(trackIndex, "bounce");

    if (file == juce::File())
        return;

    // A bounce is a new audio track rather than a replacement: the source is
    // left exactly as it was, so the render can be thrown away without having
    // destroyed anything.
    editHistory.pushSnapshot(TRANS("Bounce to audio"));

    auto* bounced = audioEngine.getMixer().addTrack(std::make_unique<AudioTrack>(sourceName + " (bounce)"));

    if (bounced == nullptr)
    {
        showError(TRANS("Bounce failed"), TRANS("The mixer is full - no more tracks can be added."));
        return;
    }

    const auto bouncedIndex = audioEngine.getMixer().indexOf(bounced);

    arrangementView.notifyTrackListChanged();
    mixerView.refreshStrips();
    insertChainPanel.refresh();
    pluginBrowserView.refreshTrackList();

    if (! addAudioClipToTrack(bouncedIndex, file, 0.0))
    {
        showError(TRANS("Bounce failed"), TRANS("The render could not be placed on the new track."));
        return;
    }

    browserPanel.refreshContent();
    selectTrack(bouncedIndex);
    markDirty();
    setStatusMessage(TRANS("Bounce finished: ") + file.getFileName()
                         + " (" + juce::File::descriptionOfSizeInBytes(file.getSize()) + ")");
}

void MainComponent::showError(const juce::String& title, const juce::String& message)
{
    juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::WarningIcon, title, message);
}

void MainComponent::setStatusMessage(const juce::String& message)
{
    statusBar.setMessage(message);
}

void MainComponent::markDirty()
{
    projectDirty = true;
    refreshProjectInfo();
}

void MainComponent::refreshProjectInfo()
{
    const auto& project = projectManager.getProject();
    const auto file = project.projectFile;
    browserPanel.setSessionFolder(Sessions::hasOwnFolder(file) ? file.getParentDirectory() : juce::File());
    menuBar.setProjectInfo(file.existsAsFile() ? file.getParentDirectory().getFullPathName() + "/"
                                               : FileUtils::getDefaultProjectRoot().getFullPathName() + "/",
                           file.existsAsFile() ? file.getFileName() : juce::String("Untitled.djrs"),
                           projectDirty);
}

void MainComponent::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    if (source == &sessionState)
    {
        applySelectionToPanels();
        return;
    }

    if (source == &pianoRollModel)
    {
        // The model edits the track's clip in place, so the engine already has
        // the change; only the project snapshot and the playlist need telling.
        refreshPatternLength();
        synchroniseProjectState();
        arrangementView.repaint();
        projectDirty = true;
        markDirty();
        return;
    }

    if (source == &projectManager)
    {
        applyProjectToSession();
        projectApplyPending = false;

        if (sessionIsNew)
        {
            // It has no layout of its own yet; not the last session's, either.
            for (const auto& id : { playlistPanelId, editorPanelId, mixerPanelId, pluginsPanelId })
                panelHost.setPanelOpen(id, true);

            panelHost.setPanelOpen(samplePanelId, false);
            panelHost.resetLayout();
            mixerView.setInsertChainVisible(true);
            refreshMenuState();

            for (int i = 0; i < audioEngine.getMixer().getNumTracks(); ++i)
                autoAddMidiSamplerToTrack(i);

            setStatusMessage(TRANS("Session created: ")
                             + projectManager.getProject().projectFile.getFileNameWithoutExtension());
        }
        refreshProjectInfo();
        return;
    }

    if (source == &pluginManager)
    {
        syncBrowserPluginLibrary();
        insertChainPanel.refresh();
    }
}

void MainComponent::connectExternalApp(int appIndex)
{
    const auto& apps = ExternalAppBridge::knownApps();

    if (! juce::isPositiveAndBelow(appIndex, static_cast<int>(apps.size())))
        return;

    const auto app = apps[static_cast<size_t>(appIndex)];
    const auto trackIndex = sessionState.getSelectedTrack();

    if (getTrack(trackIndex) == nullptr)
    {
        setStatusMessage(TRANS("Select a track first."));
        return;
    }

    // Switching device type takes over the audio callback and briefly
    // interrupts whatever is playing - worth asking first, not something to
    // do as a side effect of a browser double click.
    if (audioEngine.getDeviceManager().getCurrentAudioDeviceType() != "JACK")
    {
        const auto currentType = audioEngine.getDeviceManager().getCurrentAudioDeviceType();
        const auto options = juce::MessageBoxOptions::makeOptionsOkCancel(
            juce::MessageBoxIconType::QuestionIcon,
            TRANS("Switch to JACK Audio?"),
            TRANS("Connecting to ") + app.displayName
                + TRANS(" needs DJR_Studio's audio device set to JACK, not ")
                + currentType + TRANS(". Switch now?"),
            TRANS("Switch and connect"),
            TRANS("Cancel"));

        juce::AlertWindow::showAsync(options, [this, app, trackIndex] (int result)
        {
            if (result != 0)
                beginExternalAppConnect(app, trackIndex);
        });

        return;
    }

    beginExternalAppConnect(app, trackIndex);
}

void MainComponent::beginExternalAppConnect(const ExternalApp& app, int trackIndex)
{
    auto* track = getTrack(trackIndex);

    if (track == nullptr)
        return;

    // Also makes sure every input channel this app asks for is actually
    // open, not just whichever count JACK last happened to remember - see
    // AudioEngine::switchToJack(). A no-op when JACK is already current with
    // its full channel count.
    audioEngine.switchToJack();

    // A track that has never been pointed at an input of its own gets one
    // here, deterministically by its own index - so connecting a second app
    // to a second track lands on a different pair without either of them
    // having to know the device's channel layout. One that already has a
    // pair (the user's own choice, from the mixer strip's Input menu) keeps
    // it untouched.
    if (track->getInputChannel() == Track::noInput)
    {
        const auto numPairs = juce::jmax(1, AudioEngine::maxInputChannels / 2);
        track->setInputChannel((trackIndex % numPairs) * 2);
        track->setInputStereo(true);
    }

    // Connecting an external source in is only useful heard, and there is no
    // separate step in this flow for the user to turn monitoring on by hand.
    track->setInputMonitoring(true);

    const auto firstChannel = track->getInputChannel();
    const auto trackName = track->getName();

    setStatusMessage(TRANS("Connecting ") + app.displayName + TRANS(" to ") + trackName + "...");

    externalAppConnector.begin(app, firstChannel,
        [this, trackName, displayName = app.displayName] (int connected, juce::String error)
        {
            setStatusMessage(connected > 0
                                 ? displayName + TRANS(" connected to ") + trackName
                                     + TRANS(" (") + juce::String(connected) + TRANS(" port(s)).")
                                 : displayName + ": " + error);

            browserPanel.refreshContent();
        });
}

void MainComponent::quitExternalApp(int appIndex)
{
    const auto& apps = ExternalAppBridge::knownApps();

    if (! juce::isPositiveAndBelow(appIndex, static_cast<int>(apps.size())))
        return;

    const auto& app = apps[static_cast<size_t>(appIndex)];
    const auto quit = ExternalAppBridge::quit(app);

    setStatusMessage(quit ? app.displayName + TRANS(" was asked to quit.")
                         : app.displayName + TRANS(" was not running."));

    browserPanel.refreshContent();
}

void MainComponent::loadSelectedPluginIntoTrack(int pluginIndex, int trackIndex)
{
    const auto plugins = pluginManager.getKnownPlugins();
    auto* track = audioEngine.getMixer().getTrackOrMaster(trackIndex);

    if (! juce::isPositiveAndBelow(pluginIndex, plugins.size()) || track == nullptr)
    {
        setStatusMessage(TRANS("Pick a plugin in the PLUGINS panel first."));
        return;
    }

    const auto description = plugins[pluginIndex];

    if (description.isInstrument && trackIndex == Mixer::masterTrackIndex)
    {
        setStatusMessage(description.name + TRANS(" is an instrument - the master only takes effects."));
        return;
    }

    setStatusMessage(TRANS("Loading ") + description.name + TRANS(" into ") + track->getName() + "...");

    pluginManager.createPluginAsync(description,
                                    audioEngine.getCurrentSampleRate(),
                                    audioEngine.getCurrentBufferSize(),
        [this, trackIndex, description] (std::unique_ptr<juce::AudioPluginInstance> instance, juce::String error)
        {
            if (instance == nullptr)
            {
                setStatusMessage(error.isNotEmpty() ? error : TRANS("The plugin could not be created."));
                return;
            }

            if (auto* targetTrack = audioEngine.getMixer().getTrackOrMaster(trackIndex))
            {
                prepareBuiltInEditor(*instance, trackIndex);

                // Instruments own the track's synth slot; everything else is an insert.
                if (description.isInstrument)
                {
                    targetTrack->setInstrument(std::move(instance));

                    // Whatever channel window was open for this track showed the
                    // preview synth's placeholder page. It is no longer true.
                    closeEmptyChannelWindow(targetTrack);
                }
                else
                {
                    targetTrack->addPlugin(std::move(instance));
                }

                mixerView.repaint();
                insertChainPanel.refresh();
                pluginBrowserView.refreshTrackList();
                setStatusMessage(description.name
                                     + (description.isInstrument ? TRANS(" loaded as the instrument on ") : TRANS(" loaded as an insert on "))
                                     + targetTrack->getName() + ".");

                if (autoOpenPluginEditor)
                    openTrackPluginEditor(trackIndex);

                markDirty();
                synchroniseProjectState();
            }
        });
}

void MainComponent::showAddInsertMenu(int trackIndex)
{
    if (audioEngine.getMixer().getTrackOrMaster(trackIndex) == nullptr)
        return;

    // Effects only: an instrument belongs in the channel's instrument slot,
    // not in its insert chain. The menu item ids are indices into
    // getKnownPlugins() (offset by one, as 0 means "dismissed"), which is
    // what loadSelectedPluginIntoTrack takes.
    const auto plugins = pluginManager.getKnownPlugins();
    constexpr int idOffset = 1;

    juce::PopupMenu menu;
    menu.addSectionHeader(TRANS("Add effect"));

    const auto selected = pluginBrowserView.getSelectedPluginIndex();

    if (juce::isPositiveAndBelow(selected, plugins.size()) && ! plugins[selected].isInstrument)
    {
        menu.addItem(idOffset + selected, TRANS("Selected: ") + plugins[selected].name);
        menu.addSeparator();
    }

    std::map<juce::String, std::map<juce::String, juce::PopupMenu>> byFormat;
    auto anyEffect = false;

    for (int i = 0; i < plugins.size(); ++i)
    {
        const auto& description = plugins.getReference(i);

        if (description.isInstrument)
            continue;

        anyEffect = true;

        if (PluginManager::isBuiltIn(description))
        {
            menu.addItem(idOffset + i, description.name);
            continue;
        }

        const auto maker = description.manufacturerName.isNotEmpty() ? description.manufacturerName
                                                                     : TRANS("Unknown maker");
        byFormat[description.pluginFormatName][maker].addItem(idOffset + i, description.name);
    }

    for (auto& [format, makers] : byFormat)
    {
        juce::PopupMenu formatMenu;

        for (auto& [maker, makerMenu] : makers)
            formatMenu.addSubMenu(maker, makerMenu);

        menu.addSubMenu(format, formatMenu);
    }

    if (! anyEffect)
        menu.addItem(-1, TRANS("No effect plugins found - scan in Preferences > Plugins"), false);

    menu.showMenuAsync(juce::PopupMenu::Options()
                           .withMousePosition()
                           .withMinimumWidth(200)
                           .withStandardItemHeight(21),
        [this, trackIndex] (int result)
        {
            if (result >= idOffset)
                loadSelectedPluginIntoTrack(result - idOffset, trackIndex);
        });
}

void MainComponent::openTrackPluginEditor(int trackIndex)
{
    openTrackPlugin(trackIndex, PluginSlot::automatic, 0);
}

void MainComponent::openTrackPlugin(int trackIndex, PluginSlot slot, int insertIndex)
{
    auto* track = audioEngine.getMixer().getTrackOrMaster(trackIndex);
    if (track == nullptr)
        return;

    if (slot != PluginSlot::insert)
    {
        if (auto* synth = track->getInstrument())
        {
            showPluginWindow(synth, track);
            return;
        }

        if (slot == PluginSlot::instrument)
        {
            setStatusMessage(TRANS("This track has no instrument yet."));
            return;
        }
    }

    if (track->getPluginCount() == 0)
    {
        // A MIDI channel with nothing loaded is not empty: it plays through its
        // preview synth, and the channel's own envelope, filter and arpeggiator
        // pages act on it. So the window opens with no generator in it rather
        // than refusing, the way FL opens a channel whatever is inside it.
        const auto kind = track->getKind();

        if (slot == PluginSlot::automatic && (kind == TrackKind::midi || kind == TrackKind::instrument))
        {
            showPluginWindow(nullptr, track);
            return;
        }

        setStatusMessage(TRANS("This track has no plugin to open."));
        return;
    }

    const auto index = juce::jlimit(0, track->getPluginCount() - 1,
                                    slot == PluginSlot::insert ? insertIndex : track->getPluginCount() - 1);

    if (auto* plugin = track->getPlugin(index))
        showPluginWindow(plugin, track);
}

void MainComponent::prepareBuiltInEditor(juce::AudioPluginInstance& plugin, int trackIndex)
{
    if (auto* drums = dynamic_cast<DrumsProcessor*>(&plugin))
    {
        // A drum struck on its panel is played like a key: the piano roll
        // shows it and recording keeps it - on its own track, that is. With
        // another track taking the keyboard it just sounds, so a kick never
        // lands in the bass line.
        drums->onPanelStrike = [safe = juce::Component::SafePointer<MainComponent>(this), drums] (int voice, float velocity)
        {
            if (safe == nullptr || ! safe->playAsLiveNote(*drums, drums::noteForVoice(voice), velocity))
                drums->hitPad(voice, velocity);
        };
        // The Demo tab previews at the song's tempo, and its "Use in pattern"
        // writes into the pattern of whichever track holds this kit now.
        drums->tempoProvider = [safe = juce::Component::SafePointer<MainComponent>(this)]
        {
            return safe != nullptr ? safe->audioEngine.getTransport().getTempoBpm() : 0.0;
        };
        drums->isSongPlaying = [safe = juce::Component::SafePointer<MainComponent>(this)]
        {
            return safe != nullptr && safe->audioEngine.getTransport().isPlaying();
        };
        drums->onUseGroove = [safe = juce::Component::SafePointer<MainComponent>(this), drums] (const juce::String& grooveId)
        {
            if (safe != nullptr)
                safe->useGroove(*drums, grooveId);
        };
        return;
    }

    if (auto* sampler = dynamic_cast<MidiSamplerProcessor*>(&plugin))
    {
        // Same folder as the audio editor below: a starter sound this
        // sampler generates for itself needs somewhere to be written once
        // the project is saved, and the project's own Samples folder is
        // where every other piece of this project's audio already lives.
        sampler->setWorkingFolder(projectManager.getProject().samplesFolder);
        return;
    }

    auto* editor = dynamic_cast<AudioEditorProcessor*>(&plugin);

    if (editor == nullptr)
        return;

    editor->setSendRegionsCallback([this, trackIndex] (const std::vector<AudioEditorProcessor::RegionFile>& files,
                                                       bool toSampler, const juce::String& error)
    {
        if (files.empty())
        {
            setStatusMessage(error.isNotEmpty() ? error : TRANS("Nothing was sent."));
            return;
        }

        if (toSampler)
        {
            sendRegionsToSampler(files);
            return;
        }

        // Back where they were, from the playhead on: the chopped loop plays as it did.
        const auto startBeat = audioEngine.getTransport().getPositionBeats();
        const auto beatsPerSecond = audioEngine.getTransport().getTempoBpm() / 60.0;

        for (const auto& region : files)
            addAudioClipToTrack(trackIndex, region.file, startBeat + region.offsetSeconds * beatsPerSecond);
    });

    editor->setNotesCallback([this] (const std::vector<AudioAnalysis::Note>& notes, double rate, const juce::String& name)
    {
        addDetectedNotes(notes, rate, name);
    });

    // "Record when: on play" waits for this transport.
    editor->setTransport(&audioEngine.getTransport());

    // Where its captures are written, and where a send lands: the project's own
    // Samples folder, so a project carries its audio rather than pointing at
    // somewhere on this machine.
    editor->setWorkingFolder(projectManager.getProject().samplesFolder);

    editor->setTempoCallback([this] (double bpm) { setProjectTempoFromDetection(bpm); });

    editor->setSendToPlaylistCallback([this, trackIndex, editor] (const juce::File& file, const juce::String& error)
    {
        if (file == juce::File())
        {
            setStatusMessage(error.isNotEmpty() ? error : TRANS("Nothing was sent."));
            return;
        }

        // Onto the track the plugin itself sits on, at the playhead: the answer
        // to "where did it go" should be somewhere the user was already looking.
        addAudioClipToTrack(trackIndex, file, audioEngine.getTransport().getPositionBeats(),
                            editor->getMarksForFile());
    });

    // Dragging aims it instead of accepting the default. The audio is written
    // only once the position turns out to be a track, so a drag let go over
    // nothing costs nothing.
    editor->setDropAtCallback([this, editor] (juce::Point<int> screenPosition, const std::function<juce::File()>& writeAudio)
    {
        auto dropTrack = -1;
        auto dropBeat = 0.0;

        if (! arrangementView.findDropTarget(screenPosition, dropTrack, dropBeat))
        {
            setStatusMessage(TRANS("Let go over a playlist track to place it there."));
            return;
        }

        const auto file = writeAudio();

        if (file == juce::File())
        {
            setStatusMessage(TRANS("There is nothing to place yet."));
            return;
        }

        addAudioClipToTrack(dropTrack, file, dropBeat, editor->getMarksForFile());
    });
}

void MainComponent::showPluginWindow(juce::AudioProcessor* plugin, Track* track)
{
    for (auto& window : pluginWindows)
    {
        if (window == nullptr)
            continue;

        // A window with no plugin in it is identified by its track instead:
        // there is no processor to match it by, and one channel wants one window.
        const auto sameWindow = plugin != nullptr
                                    ? window->getProcessor() == plugin
                                    : (window->getProcessor() == nullptr && window->getTrack() == track);

        if (sameWindow)
        {
            window->present();
            return;
        }
    }

    // The channel window opened before anything was loaded is now out of date:
    // this track has a generator, and the placeholder page would sit there
    // claiming it does not.
    if (plugin != nullptr && track != nullptr)
        closeEmptyChannelWindow(track);

    // DJR's own plugins open inside this window, as a panel: nothing on their
    // pages needs a window of its own, and one more top-level window is one
    // more entry on the taskbar and more for the desktop to composite.
    std::unique_ptr<PluginView> window;

    if (PluginPanel::opensInApp(plugin))
    {
        auto panel = std::make_unique<PluginPanel>(plugin, track, panelHost);
        panel->onClose = [this] (PluginPanel& closing)
        {
            // After the click: the panel's own close button is still on the
            // stack. Let go of it then - its GUI is rebuilt when opened again.
            juce::Component::SafePointer<MainComponent> self(this);
            auto* target = &closing;
            juce::MessageManager::callAsync([self, target]
            {
                if (self == nullptr)
                    return;

                auto& open = self->pluginWindows;
                open.erase(std::remove_if(open.begin(), open.end(),
                                          [target] (const std::unique_ptr<PluginView>& view)
                                          {
                                              auto* panel = dynamic_cast<PluginPanel*>(view.get());
                                              return panel == target && ! panel->getPanel().isVisible();
                                          }),
                           open.end());
            });
        };
        window = std::move(panel);
    }
    else
    {
        window = std::make_unique<PluginWindow>(plugin, track, this);
    }

    window->present();
    pluginWindows.push_back(std::move(window));
}

void MainComponent::closeWindowsForMissingTracks()
{
    // A deleted track takes its plugins with it, so a window still pointing at
    // either is holding a dangling pointer - and it is still on screen.
    const auto gone = std::remove_if(pluginWindows.begin(), pluginWindows.end(),
        [this] (const std::unique_ptr<PluginView>& window)
        {
            if (window == nullptr)
                return true;

            auto* track = window->getTrack();

            if (track == nullptr)
                return false;

            auto& mixer = audioEngine.getMixer();

            if (track == &mixer.getMasterTrack())
                return false;

            for (int i = 0; i < mixer.getNumTracks(); ++i)
                if (mixer.getTrack(i) == track)
                    return false;

            return true;
        });

    pluginWindows.erase(gone, pluginWindows.end());
}

void MainComponent::closeWindowForProcessor(juce::AudioProcessor* processor)
{
    if (processor == nullptr)
        return;

    const auto stale = std::remove_if(pluginWindows.begin(), pluginWindows.end(),
        [processor] (const std::unique_ptr<PluginView>& window)
        {
            return window != nullptr && window->getProcessor() == processor;
        });

    pluginWindows.erase(stale, pluginWindows.end());
}

void MainComponent::wirePluginLifecycleNotifications()
{
    auto& mixer = audioEngine.getMixer();

    for (int i = 0; i <= mixer.getNumTracks(); ++i)
        if (auto* track = i < mixer.getNumTracks() ? mixer.getTrack(i) : &mixer.getMasterTrack())
        {
            track->onPluginAboutToBeRemoved = [this] (juce::AudioPluginInstance* plugin)
            {
                closeWindowForProcessor(plugin);
            };
            track->onPluginChannelCountExceeded = [this] (juce::AudioPluginInstance* plugin, int requiredChannels)
            {
                setStatusMessage(plugin->getName() + TRANS(" wants ") + juce::String(requiredChannels)
                                     + TRANS(" channels, more than this host can feed a plugin (")
                                     + juce::String(PluginChain::maxPluginChannels)
                                     + TRANS(") - it is loaded but will stay silent."));
                Logger::write("Plugin \"" + plugin->getName() + "\" needs "
                               + juce::String(requiredChannels) + " channels, over the "
                               + juce::String(PluginChain::maxPluginChannels) + "-channel limit; skipped every block.");
            };
        }
}

void MainComponent::closeEmptyChannelWindow(Track* track)
{
    const auto stale = std::remove_if(pluginWindows.begin(), pluginWindows.end(),
        [track] (const std::unique_ptr<PluginView>& window)
        {
            return window != nullptr && window->getProcessor() == nullptr && window->getTrack() == track;
        });

    pluginWindows.erase(stale, pluginWindows.end());
}

void MainComponent::selectMaster()
{
    // Not a track the session can be on: the editors, the keyboard and the
    // playlist stay with the track they are on, only the mixer moves.
    masterSelected = true;
    insertChainPanel.setSelectedTrack(Mixer::masterTrackIndex);
    mixerView.setSelectedTrack(Mixer::masterTrackIndex);
}

void MainComponent::useGroove(DrumsProcessor& drums, const juce::String& grooveId)
{
    const auto* groove = drums::findGroove(grooveId);
    auto& mixer = audioEngine.getMixer();
    auto trackIndex = -1;

    for (int i = 0; i < mixer.getNumTracks() && trackIndex < 0; ++i)
        if (auto* track = mixer.getTrack(i); track != nullptr && track->getInstrument() == &drums)
            trackIndex = i;

    auto* midiTrack = trackIndex >= 0 ? dynamic_cast<MidiTrack*>(getTrack(trackIndex)) : nullptr;

    if (groove == nullptr || midiTrack == nullptr)
    {
        setStatusMessage(TRANS("This kit is not on a track, so there is no pattern to put the groove in."));
        return;
    }

    // In place of what the pattern held - one undo step brings it back.
    editHistory.pushSnapshot(TRANS("Use groove"));
    auto& clip = midiTrack->getClip(sessionState.getActivePattern());
    clip.setNotes(drums::grooveNotes(*groove));

    selectTrack(trackIndex);
    applySelectionToPanels();
    pianoRollModel.notifyClipChanged();
    refreshPatternLength();
    editorPanel.showPianoRoll();
    arrangementView.repaint();
    markDirty();
    refreshMenuState();
    // After the track switch has had its say on the status line.
    const auto message = TRANS("Groove") + " \"" + groove->name + "\" " + TRANS("is now pattern") + " "
                       + sessionState.getPatternName(sessionState.getActivePattern()) + " " + TRANS("of") + " "
                       + midiTrack->getName() + ". " + TRANS("Ctrl+Z brings back what was there.");
    juce::MessageManager::callAsync([safe = juce::Component::SafePointer<MainComponent>(this), message]
    {
        if (safe != nullptr)
            safe->setStatusMessage(message);
    });
}

void MainComponent::selectTrack(int trackIndex)
{
    masterSelected = false;

    const auto clamped = juce::jlimit(0, juce::jmax(0, audioEngine.getMixer().getNumTracks() - 1), trackIndex);

    if (clamped == sessionState.getSelectedTrack())
    {
        // Same track, but the panels may still be stale after an add or remove.
        applySelectionToPanels();
        return;
    }

    sessionState.setSelectedTrack(clamped);
}

double MainComponent::getEffectivePatternLength(int patternIndex)
{
    const auto manual = sessionState.getPatternLengthBeats(patternIndex);

    if (manual > 0.0)
        return manual;

    // Auto: follow the furthest note in this pattern across every track,
    // rounded up to a whole bar so the loop lands musically.
    auto& mixer = audioEngine.getMixer();
    auto lastBeat = 0.0;

    for (int i = 0; i < mixer.getNumTracks(); ++i)
        if (const auto* midiTrack = dynamic_cast<const MidiTrack*>(mixer.getTrack(i)))
            for (const auto& note : midiTrack->getClip(patternIndex).getNotesSnapshot())
                lastBeat = juce::jmax(lastBeat, note.startBeat + note.lengthBeats);

    const auto barBeats = audioEngine.getTransport().getBeatsPerBar();
    return juce::jmax(barBeats, std::ceil(lastBeat / barBeats) * barBeats);
}

void MainComponent::wireUndoHooks()
{
    // Recording a point changes what Undo/Redo would do, so the menu has to be
    // rebuilt: it caches its state rather than asking each time it opens.
    sampleEditorView.setTempoCallback([this] (double bpm) { setProjectTempoFromDetection(bpm); });

    sampleEditorView.setExportCallback([this] (const juce::File& file, const juce::String& error)
    {
        if (error.isNotEmpty())
        {
            setStatusMessage(TRANS("Export failed: ") + error);
            return;
        }

        setStatusMessage(TRANS("Sample exported: ") + file.getFileName());
        browserPanel.refreshContent();
    });

    sampleEditorView.setBeforeEditCallback([this] (const juce::String& name)
    {
        editHistory.pushSnapshot(name);
        refreshMenuState();
    });
    sampleEditorView.setEditCallback([this] (const juce::String& name)
    {
        if (name.isEmpty())
        {
            // The edit had nothing to do. Nothing was snapshotted either, so
            // there is only the status line to answer with.
            setStatusMessage(TRANS("Nothing to change: the clip is already like that."));
            return;
        }

        arrangementView.repaint();
        markDirty();
        setStatusMessage(name);
    });

    arrangementView.setUndoHooks([this] (const juce::String& name)
                                 {
                                     editHistory.pushSnapshot(name);
                                     refreshMenuState();
                                 },
                                 [this] (bool opening)
                                 {
                                     if (opening)
                                         editHistory.beginGesture({});
                                     else
                                         editHistory.endGesture();
                                 });

    // Every note editor writes through the model, so one hook covers the piano
    // roll, the velocity lane and the step sequencer alike.
    pianoRollModel.onBeforeEdit = [this]
    {
        // Only the first edit of a drag is a new undo step, and only then is
        // there anything for the menus to say differently. Refreshing them on
        // every mouse move made dragging a note feel like wading.
        if (editHistory.pushSnapshot("Edit note"))
            refreshMenuState();
    };

    const auto bracket = [this] (bool opening)
    {
        if (opening)
            editHistory.beginGesture({});
        else
            editHistory.endGesture();
    };

    editorPanel.setNoteGestureCallback(bracket);

    editHistory.onChanged = [this]
    {
        // The model changed underneath every panel, so make them all re-read it.
        pianoRollModel.notifyClipChanged();
        arrangementView.repaint();
        editorPanel.repaint();
        // The clip it was showing has been replaced by the restored one, so it
        // has to look the clip up again rather than redraw the old pointer.
        sampleEditorView.refresh();
        refreshMenuState();
        markDirty();
    };
}

void MainComponent::undoEdit()
{
    if (! editHistory.canUndo())
    {
        setStatusMessage(TRANS("Nothing to undo."));
        return;
    }

    const auto name = editHistory.getUndoName();
    editHistory.undo();
    setStatusMessage("Undo: " + (name.isEmpty() ? TRANS("the last edit") : name));
}

void MainComponent::redoEdit()
{
    if (! editHistory.canRedo())
    {
        setStatusMessage(TRANS("Nothing to redo."));
        return;
    }

    const auto name = editHistory.getRedoName();
    editHistory.redo();
    setStatusMessage("Redo: " + (name.isEmpty() ? TRANS("the last edit") : name));
}

void MainComponent::renameTrack(int trackIndex, const juce::String& newName)
{
    auto* track = getTrack(trackIndex);

    if (track == nullptr)
        return;

    editHistory.pushSnapshot(TRANS("Rename track"));
    track->setName(newName);

    // The name is shown all over the window at once, so every place is
    // re-read rather than left to notice on its own.
    arrangementView.repaint();
    mixerView.refreshStrips();
    applySelectionToPanels();
    insertChainPanel.refresh();
    pluginBrowserView.refreshTrackList();
    markDirty();
    setStatusMessage(TRANS("Track: ") + track->getName());
}

void MainComponent::renamePattern(int patternIndex)
{
    if (! juce::isPositiveAndBelow(patternIndex, SessionState::maxPatterns))
        return;

    const auto apply = [this, patternIndex] (const juce::String& name)
    {
        // An empty name is how you go back to the "PAT n" default.
        editHistory.pushSnapshot(TRANS("Rename pattern"));
        sessionState.setPatternName(patternIndex, name);
        refreshPatternName();
        arrangementView.repaint();
        markDirty();
        setStatusMessage("Pattern: " + sessionState.getPatternName(patternIndex));
    };

    // Where the name is shown, when it is: no window in the way of the roll.
    // Another pattern than the one on screen has no name badge to type in.
    if (patternIndex == sessionState.getActivePattern()
        && editorPanel.beginPatternRename(sessionState.getPatternName(patternIndex), apply))
        return;

    auto* window = new juce::AlertWindow(TRANS("Rename pattern"),
                                         TRANS("Name for PAT ") + juce::String(patternIndex + 1) + ":",
                                         juce::AlertWindow::NoIcon);

    DJRLookAndFeel::makeRounded(*window, this);
    window->addTextEditor("name", sessionState.getCustomPatternName(patternIndex), juce::String());
    window->addButton(TRANS("Save"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    window->enterModalState(true,
        juce::ModalCallbackFunction::create([apply, window] (int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(window);

            if (result == 1)
                apply(owned->getTextEditorContents("name"));
        }),
        false);
}

void MainComponent::refreshPatternName()
{
    editorPanel.setPatternName(sessionState.getPatternName(sessionState.getActivePattern()));
}

void MainComponent::refreshPatternLength()
{
    const auto length = getEffectivePatternLength(sessionState.getActivePattern());

    // This is the bug fix: the loop used to be pinned at 16 beats forever, so a
    // one bar pattern played followed by three bars of silence.
    audioEngine.getTransport().setLoopRangeBeats(0.0, length);
    arrangementView.setPatternLengthBeats(length);
    editorPanel.setPatternLengthBeats(length, sessionState.getPatternLengthBeats(sessionState.getActivePattern()) > 0.0);
}

void MainComponent::applySelectionToPanels()
{
    const auto trackIndex = juce::jlimit(0,
                                         juce::jmax(0, audioEngine.getMixer().getNumTracks() - 1),
                                         sessionState.getSelectedTrack());

    // Every MIDI track edits and plays the same pattern slot.
    const auto pattern = sessionState.getActivePattern();

    for (int i = 0; i < audioEngine.getMixer().getNumTracks(); ++i)
        if (auto* midi = dynamic_cast<MidiTrack*>(getTrack(i)))
            midi->setActivePattern(pattern);

    audioEngine.getTransport().setSongMode(sessionState.isSongMode());
    editorPanel.setActivePattern(pattern);
    editorPanel.setScale(sessionState.getScale());
    arrangementView.setActivePattern(pattern);
    refreshPatternName();
    refreshPatternLength();

    // Whose notes the roll is showing. Only a track that has notes puts its
    // name up there: on an audio track the roll is empty and naming it would
    // suggest the two had something to do with each other.
    const auto* selected = getTrack(trackIndex);
    editorPanel.setTrackName(dynamic_cast<const MidiTrack*>(selected) != nullptr ? selected->getName()
                                                                                 : juce::String());
    editorPanel.setSelectedTrackIndex(trackIndex);

    arrangementView.setSelectedTrack(trackIndex);
    insertChainPanel.setSelectedTrack(masterSelected ? Mixer::masterTrackIndex : trackIndex);
    pluginBrowserView.setTargetTrack(trackIndex);
    mixerView.setSelectedTrack(masterSelected ? Mixer::masterTrackIndex : trackIndex);

    // Playing the keyboard should sound on whichever track is selected.
    audioEngine.getMixer().setLiveMidiTarget(trackIndex);

    // The piano roll, velocity lane and step sequencer are all views onto the
    // selected track's clip - point them at it, or blank them for audio tracks.
    auto* midiTrack = dynamic_cast<MidiTrack*>(getTrack(trackIndex));
    pianoRollModel.setTargetClip(midiTrack != nullptr ? &midiTrack->getClip() : nullptr);
    // The others are now a different set of tracks.
    editorPanel.getPianoRoll().refreshGhostNotes();

    if (auto* track = getTrack(trackIndex))
    {
        // A bus is neither MIDI nor audio, and calling it an audio track was
        // simply wrong once buses existed.
        const auto note = track->getKind() == TrackKind::midi ? juce::String()
                        : track->getKind() == TrackKind::bus
                              ? juce::String(TRANS(" (bus - receives sends from other tracks)"))
                              : juce::String(TRANS(" (audio track - the MIDI editor is empty)"));

        setStatusMessage(TRANS("Active track: ") + track->getName() + note);
    }
}

// Plugins are saved with their own parameter state so a project reopens
// sounding the way it was left, not just with the right names.
juce::var MainComponent::capturePluginState(juce::AudioPluginInstance& plugin, bool isInstrument, bool bypassed)
{
    // Save-as moves the project; the plugin is told again rather than
    // writing its audio next to where the project used to be.
    if (auto* editor = dynamic_cast<AudioEditorProcessor*>(&plugin))
        editor->setWorkingFolder(projectManager.getProject().samplesFolder);

    juce::MemoryBlock stateBlock;
    plugin.getStateInformation(stateBlock);

    auto* object = new juce::DynamicObject();
    object->setProperty("name", plugin.getName());
    object->setProperty("isInstrument", isInstrument);
    object->setProperty("bypassed", bypassed);
    object->setProperty("state", stateBlock.toBase64Encoding());

    // By its bundle for a VST3, which is what it is loaded from again.
    if (auto xml = describedForProject(plugin.getPluginDescription()).createXml())
        object->setProperty("description", xml->toString());

    return juce::var(object);
}

juce::Array<juce::var> MainComponent::capturePluginsOfTrack(Track& track)
{
    juce::Array<juce::var> states;

    if (auto* instrument = track.getInstrument())
        states.add(capturePluginState(*instrument, true, false));

    for (int slot = 0; slot < track.getPluginCount(); ++slot)
        if (auto* insert = track.getPlugin(slot))
            states.add(capturePluginState(*insert, false, track.isPluginBypassed(slot)));

    // With whatever it was given that could not be loaded, back where it sat.
    return withUnloadedPlugins(states, track.getInstrument() != nullptr, track.getUnloadedPlugins());
}

void MainComponent::duplicateTrack(int trackIndex)
{
    auto& mixer = audioEngine.getMixer();
    auto* source = getTrack(trackIndex);

    if (source == nullptr)
        return;

    // Read before the copy exists, while the original is the only one.
    const auto pluginStates = capturePluginsOfTrack(*source);
    const auto name = source->getName() + TRANS(" (copy)");
    const auto copyIndex = mixer.duplicateTrack(trackIndex, name);

    if (copyIndex < 0)
    {
        showError(TRANS("Duplicate failed"), TRANS("The mixer is full - no more tracks can be added."));
        return;
    }

    arrangementView.setRowHeight(copyIndex, arrangementView.hasCustomRowHeight(trackIndex)
                                                ? arrangementView.getRowHeight(trackIndex) : 0);

    // From the same saved state a project reopens from: a new instance of each
    // plugin, set up the way the original's is now.
    restorePluginsForTrack(copyIndex, pluginStates);

    arrangementView.setSelectedTrack(copyIndex);
    arrangementView.notifyTrackListChanged();
    setStatusMessage(TRANS("Duplicated as ") + name + ".");
}

void MainComponent::synchroniseProjectState()
{
    // The project has been read and the studio does not hold it yet. What it
    // does hold is the one before, which would go over the one just opened.
    if (projectApplyPending)
        return;

    auto& project = projectManager.getProject();
    project.settings = Sessions::settingsToVar(captureSessionSettings());
    project.tempo = audioEngine.getTransport().getTempoBpm();
    project.timeSigNumerator = audioEngine.getTransport().getTimeSignatureNumerator();
    project.timeSigDenominator = audioEngine.getTransport().getTimeSignatureDenominator();
    project.songLoopStart = audioEngine.getTransport().getSongLoopStartBeats();
    project.songLoopEnd = audioEngine.getTransport().getSongLoopEndBeats();
    project.songLoopOn = audioEngine.getTransport().isSongLoopEnabled();
    project.patternLoopStart = audioEngine.getTransport().getPatternLoopStartBeats();
    project.patternLoopEnd = audioEngine.getTransport().getPatternLoopEndBeats();
    project.patternLoopOn = audioEngine.getTransport().isPatternLoopEnabled();
    project.sampleRate = audioEngine.getCurrentSampleRate();
    project.tracks.clear();
    project.panelLayout = capturePanelLayout();

    project.patternNames.clear();
    project.patternLengths.clear();
    for (int i = 0; i < SessionState::maxPatterns; ++i)
    {
        project.patternNames.add(sessionState.getCustomPatternName(i));
        project.patternLengths.add(sessionState.getPatternLengthBeats(i));
    }

    project.scaleRoot = sessionState.getScale().getRoot();
    project.scaleType = static_cast<int>(sessionState.getScale().getType());

    const auto capturePlugin = [this] (juce::AudioPluginInstance& plugin, bool isInstrument, bool bypassed = false)
    {
        return capturePluginState(plugin, isInstrument, bypassed);
    };

    auto& masterTrack = audioEngine.getMixer().getMasterTrack();
    project.masterGain = audioEngine.getMixer().getMasterBus().getGain();
    project.masterEq = masterTrack.getChannelEq().toVar();
    project.masterCompressor = masterTrack.getChannelCompressor().toVarIfTouched();
    project.masterLimiter = audioEngine.getMixer().getMasterBus().isLimiterEnabled();
    project.masterPlugins.clear();

    for (int slot = 0; slot < masterTrack.getPluginCount(); ++slot)
        if (auto* insert = masterTrack.getPlugin(slot))
            project.masterPlugins.add(capturePlugin(*insert, false, masterTrack.isPluginBypassed(slot)));

    // With whatever it was given that could not be loaded, back where it sat.
    project.masterPlugins = withUnloadedPlugins(project.masterPlugins, false, masterTrack.getUnloadedPlugins());

    for (int i = 0; i < audioEngine.getMixer().getNumTracks(); ++i)
    {
        const auto* track = audioEngine.getMixer().getTrack(i);
        if (track == nullptr)
            continue;

        ProjectTrackState state;
        state.name = track->getName();
        state.type = track->getKind() == TrackKind::midi ? "midi"
                   : track->getKind() == TrackKind::bus ? "bus"
                                                        : "audio";
        state.outputDestination = track->getOutputDestination();
        state.inputChannel = track->getInputChannel();
        state.inputStereo = track->isInputStereo();
        state.channelSettings = track->getChannelSettings().toVar();
        state.channelEq = track->getChannelEq().toVar();
        state.channelCompressor = track->getChannelCompressor().toVarIfTouched();

        // Only when it is the thing making the sound, and only when it has been
        // shaped: a track with an instrument loaded has no preview to describe.
        if (const auto* midi = dynamic_cast<const MidiTrack*>(track))
            if (! track->hasInstrument() && ! midi->getPreviewSynth().isDefault())
                state.previewSynth = midi->getPreviewSynth().toVar();
        state.frozenFile = track->isFrozen() ? track->getFrozenFile().getFullPathName() : juce::String();

        for (int slot = 0; slot < Track::maxSends; ++slot)
        {
            const auto send = track->getSend(slot);

            auto* sendObject = new juce::DynamicObject();
            sendObject->setProperty("destination", send.destination);
            sendObject->setProperty("level", send.level);
            sendObject->setProperty("preFader", send.preFader);
            state.sends.add(juce::var(sendObject));
        }

        state.volume = track->getVolume();
        state.pan = track->getPan();
        state.trimDb = track->getTrimDb();
        state.phaseInverted = track->isPhaseInverted();
        state.mute = track->isMuted();
        // Auditioning a pattern solos its track for the moment; what is saved
        // is the solo the user set, which comes back when it ends.
        state.solo = patternAuditionSoloActive && i < soloStateBeforeAudition.size()
                         ? soloStateBeforeAudition[i]
                         : track->isSoloed();
        state.plugins = track->getPluginNames();
        // Zero for a lane left at the default, so it follows the default
        // should that change, instead of keeping today's number.
        state.laneHeight = arrangementView.hasCustomRowHeight(i) ? arrangementView.getRowHeight(i) : 0;

        if (const auto* midi = dynamic_cast<const MidiTrack*>(track))
            state.stepRows = midi->getStepRows();

        auto* editableTrack = audioEngine.getMixer().getTrack(i);

        if (editableTrack != nullptr)
        {
            state.pluginStates = capturePluginsOfTrack(*editableTrack);

            for (int lane = 0; lane < editableTrack->getNumAutomationLanes(); ++lane)
                if (const auto* automationLane = editableTrack->getAutomationLane(lane))
                    state.automation.add(automationLane->toVar());
        }

        if (const auto* audioTrack = dynamic_cast<const AudioTrack*>(track))
            for (const auto* clip : audioTrack->getClipsSnapshot())
                if (clip != nullptr)
                    state.audioClips.add(clip->toVar());

        // Every pattern of the track is saved, plus where they sit in the song.
        if (const auto* midiTrack = dynamic_cast<const MidiTrack*>(track))
        {
            for (int pattern = 0; pattern < MidiTrack::maxPatterns; ++pattern)
            {
                juce::Array<juce::var> patternNotes;

                for (const auto& note : midiTrack->getClip(pattern).getNotesSnapshot())
                    patternNotes.add(note.toVar());

                state.patterns.add(patternNotes);
            }

            for (const auto& placement : midiTrack->getPlacements())
                state.placements.add(placement.toVar());

            // Kept for older projects that only understood one clip.
            for (const auto& note : midiTrack->getClip().getNotesSnapshot())
                state.midiNotes.add(note.toVar());
        }

        project.tracks.add(state);
    }
}

void MainComponent::showSampleEditor(int trackIndex, int clipIndex)
{
    auto* audioTrack = dynamic_cast<AudioTrack*>(getTrack(trackIndex));
    auto* clip = audioTrack != nullptr ? audioTrack->getClip(clipIndex) : nullptr;

    if (clip == nullptr)
    {
        setStatusMessage(TRANS("That clip has no audio to edit."));
        return;
    }

    selectTrack(trackIndex);

    // The panel keeps following the clip even though the double click now opens
    // the plugin. The two edit different things on purpose: the panel rewrites
    // the clip on the timeline and can be undone, the plugin works on a copy
    // that comes back only when it is sent back. View - Sample Editor is still
    // the way to the first one.
    //
    // Looked up by index rather than held: undo swaps a track's whole clip list
    // out, and a pointer taken now would point at a clip that no longer exists.
    sampleEditorView.setClipSource([this, trackIndex, clipIndex] () -> AudioClip*
                                   {
                                       auto* track = dynamic_cast<AudioTrack*>(getTrack(trackIndex));
                                       return track != nullptr ? track->getClip(clipIndex) : nullptr;
                                   },
                                   audioTrack->getName() + " - " + clip->getName());

    // The project's own Samples folder is where an exported edit belongs, so
    // that is where the chooser opens.
    sampleEditorView.setExportContext(&audioFormats, projectManager.getProject().samplesFolder);
    // A cut or a paste makes audio no file holds yet: it is written beside the
    // project's other media, so the project opens to what was edited.
    sampleEditorView.setBakeFolder(Sessions::getMediaFolder(projectManager.getProject().projectFile, "Edits"));
    refreshMenuState();

    if (auto* editor = findBuiltInEditor(trackIndex))
    {
        openClipInBuiltInEditor(*editor, trackIndex, clipIndex);
        return;
    }

    // No editor on this track yet, so one is added. It is a real insert and it
    // is saved with the project, which is the price of the double click doing
    // what was asked of it.
    setStatusMessage(TRANS("Opening ") + clip->getName() + TRANS(" in the audio editor..."));

    pluginManager.createPluginAsync(AudioEditorProcessor::getDescription(),
                                    audioEngine.getCurrentSampleRate(),
                                    audioEngine.getCurrentBufferSize(),
        [this, trackIndex, clipIndex] (std::unique_ptr<juce::AudioPluginInstance> instance, juce::String error)
        {
            if (instance == nullptr)
            {
                setStatusMessage(error.isNotEmpty() ? error : TRANS("The audio editor could not be created."));
                return;
            }

            auto* target = getTrack(trackIndex);

            if (target == nullptr)
                return;

            prepareBuiltInEditor(*instance, trackIndex);
            target->addPlugin(std::move(instance));

            mixerView.repaint();
            insertChainPanel.refresh();
            markDirty();
            synchroniseProjectState();

            if (auto* editor = findBuiltInEditor(trackIndex))
                openClipInBuiltInEditor(*editor, trackIndex, clipIndex);
        });
}

void MainComponent::setProjectTempoFromDetection(double bpm)
{
    // Whole and half BPM read cleaner than 123.87, and the detection is not
    // finer than that anyway.
    const auto rounded = std::round(bpm * 2.0) / 2.0;
    audioEngine.getTransport().setTempoBpm(juce::jlimit(20.0, 999.0, rounded));
    setStatusMessage(TRANS("Tempo set to ") + juce::String(rounded, 1) + " BPM");
}

AudioEditorProcessor* MainComponent::findBuiltInEditor(int trackIndex)
{
    auto* track = getTrack(trackIndex);

    if (track == nullptr)
        return nullptr;

    // The first one on the track: a second editor would be a second answer to
    // "where did my clip go".
    for (int slot = 0; slot < track->getPluginCount(); ++slot)
        if (auto* editor = dynamic_cast<AudioEditorProcessor*>(track->getPlugin(slot)))
            return editor;

    return nullptr;
}

void MainComponent::openClipInBuiltInEditor(AudioEditorProcessor& editor, int trackIndex, int clipIndex)
{
    auto* audioTrack = dynamic_cast<AudioTrack*>(getTrack(trackIndex));
    auto* clip = audioTrack != nullptr ? audioTrack->getClip(clipIndex) : nullptr;

    if (clip == nullptr)
        return;

    // The part the clip plays, not the whole file: the trim on the timeline is
    // already the user saying which bit they mean.
    int first = 0;
    int length = 0;
    clip->getPlayedRegion(first, length);

    juce::AudioBuffer<float> audio;

    if (length <= 0 || ! clip->copySamples(first, length, audio))
    {
        setStatusMessage(TRANS("That clip's audio could not be read."));
        return;
    }

    editor.adoptAudio(audio, length, clip->getClipSampleRate(), clip->getName());
    // What was found in it before it went to the playlist comes back with it.
    editor.setMarksFromClip(clip->getMarks(), static_cast<double>(first));
    showPluginWindow(&editor, getTrack(trackIndex));

    setStatusMessage(clip->getName() + TRANS(" opened in the audio editor - send it back when you are done."));
}

void MainComponent::autoAddBuiltInEditorToTrack(int trackIndex)
{
    // Should never already be there on a track that was just created, but the
    // check is free and matches the guard the double-click path relies on.
    if (findBuiltInEditor(trackIndex) != nullptr)
        return;

    ++autoLoadsPending;

    pluginManager.createPluginAsync(AudioEditorProcessor::getDescription(),
                                    audioEngine.getCurrentSampleRate(),
                                    audioEngine.getCurrentBufferSize(),
        [this, trackIndex, generation = projectGeneration]
        (std::unique_ptr<juce::AudioPluginInstance> instance, juce::String error)
        {
            --autoLoadsPending;

            // Meant for a track of a session that is not open any more.
            if (generation != projectGeneration)
                return;

            if (instance == nullptr)
            {
                setStatusMessage(error.isNotEmpty() ? error : TRANS("The audio editor could not be created."));
                return;
            }

            // The track may have been removed while creation was in flight.
            auto* target = getTrack(trackIndex);

            if (target == nullptr)
                return;

            prepareBuiltInEditor(*instance, trackIndex);
            target->addPlugin(std::move(instance));

            mixerView.repaint();
            insertChainPanel.refresh();
            markDirty();
            synchroniseProjectState();
        });
}

void MainComponent::autoAddMidiSamplerToTrack(int trackIndex, bool drums)
{
    auto* track = getTrack(trackIndex);

    // Only a MIDI track has any use for an instrument at all, and only one
    // that does not already have one - the tonal preview voice is not a
    // signal that a track is "empty", a plugin loaded on it (by the user,
    // or by this same call already having run) is.
    if (track == nullptr || track->getKind() != TrackKind::midi || track->hasInstrument())
        return;

    ++autoLoadsPending;

    // The Drums track gets the drum kit; every other one the sampler, with a
    // starter sound after its name.
    const auto description = drums || DrumsProcessor::isStarterFor(track->getName()) ? DrumsProcessor::getDescription()
                                                                                       : MidiSamplerProcessor::getDescription();

    pluginManager.createPluginAsync(description,
                                    audioEngine.getCurrentSampleRate(),
                                    audioEngine.getCurrentBufferSize(),
        [this, trackIndex, generation = projectGeneration]
        (std::unique_ptr<juce::AudioPluginInstance> instance, juce::String error)
        {
            --autoLoadsPending;

            // Meant for a track of a session that is not open any more.
            if (generation != projectGeneration)
                return;

            if (instance == nullptr)
            {
                setStatusMessage(error.isNotEmpty() ? error : TRANS("The track's instrument could not be created."));
                return;
            }

            // The track may have been removed, or already given an
            // instrument some other way, while creation was in flight.
            auto* target = getTrack(trackIndex);

            if (target == nullptr || target->hasInstrument())
                return;

            prepareBuiltInEditor(*instance, trackIndex);

            // A silent 16-pad kit is not what "gives the track a sound"
            // means - fill in a starter sound matching the track's own
            // name, synthesised in code rather than any bundled recording,
            // so the track answers a note before the user has loaded
            // anything at all.
            if (auto* sampler = dynamic_cast<MidiSamplerProcessor*>(instance.get()))
                populateStarterKit(*sampler, target->getName());

            target->setInstrument(std::move(instance));

            mixerView.repaint();
            insertChainPanel.refresh();
            markDirty();
            synchroniseProjectState();
        });
}

void MainComponent::sendRegionsToSampler(const std::vector<AudioEditorProcessor::RegionFile>& files)
{
    // The selected track's sampler if it has one, else the first one there is.
    MidiSamplerProcessor* target = nullptr;
    const auto selected = sessionState.getSelectedTrack();

    for (int pass = 0; pass < 2 && target == nullptr; ++pass)
    {
        for (int i = 0; i < audioEngine.getMixer().getNumTracks() && target == nullptr; ++i)
        {
            if (pass == 0 && i != selected)
                continue;

            if (auto* track = getTrack(i))
                target = dynamic_cast<MidiSamplerProcessor*>(track->getInstrument());
        }
    }

    if (target == nullptr)
    {
        setStatusMessage(TRANS("There is no sampler to send to: add a MIDI track with a sampler first."));
        return;
    }

    auto loaded = 0;

    for (size_t i = 0; i < files.size() && loaded < MidiSamplerProcessor::numPads; ++i)
    {
        const auto problem = target->loadSampleIntoPad(loaded, files[i].file);

        if (problem.isNotEmpty())
        {
            setStatusMessage(problem);
            return;
        }

        ++loaded;
    }

    markDirty();
    setStatusMessage(juce::String(loaded) + TRANS(" regions are on the sampler's pads, from the first one."));
}

void MainComponent::populateStarterKit(MidiSamplerProcessor& sampler, const juce::String& trackName)
{
    const auto sampleRate = audioEngine.getCurrentSampleRate() > 0.0
                                 ? audioEngine.getCurrentSampleRate() : 44100.0;

    auto load = [&sampler, sampleRate] (int padIndex, juce::AudioBuffer<float> audio, const juce::String& name)
    {
        sampler.loadGeneratedSampleIntoPad(padIndex, std::move(audio), sampleRate, name);
    };

    // Bass/Pad/Keys are melodic, not a kit - one sample answering only its
    // own note would leave the rest of the piano roll silent. Keyboard mode
    // spreads it across every note instead, re-pitched from `rootNote` - the
    // pitch the sample was actually synthesised at, so that note plays back
    // unshifted and every other note is a real transposition of it, not an
    // arbitrary one from note 36.
    auto loadKeyboardPad = [&sampler, sampleRate] (int padIndex, juce::AudioBuffer<float> audio,
                                                   const juce::String& name, int rootNote)
    {
        sampler.loadGeneratedSampleIntoPad(padIndex, std::move(audio), sampleRate, name);
        sampler.setPadMidiNote(padIndex, rootNote);
        sampler.setPadKeyboardMode(padIndex, true);
    };

    if (trackName.equalsIgnoreCase("Drums"))
    {
        // Pad index = note - firstPadNote, matching the GM notes a real kit
        // uses for each piece - familiar even before anyone has renamed a
        // pad. Left in plain (non-keyboard) mode: a kick should sound like a
        // kick on every note it is given, not re-pitch into a different drum.
        load(0, StarterKitSamples::makeKick(sampleRate), "Kick");
        load(2, StarterKitSamples::makeSnare(sampleRate), "Snare");
        load(3, StarterKitSamples::makeClap(sampleRate), "Clap");
        load(6, StarterKitSamples::makeClosedHihat(sampleRate), "Closed Hat");
        load(10, StarterKitSamples::makeOpenHihat(sampleRate), "Open Hat");
        return;
    }

    if (trackName.equalsIgnoreCase("Bass"))
    {
        // A1 - the pitch makeBassPluck() actually synthesises at.
        loadKeyboardPad(0, StarterKitSamples::makeBassPluck(sampleRate), "Bass", 33);
        return;
    }

    if (trackName.equalsIgnoreCase("Pad"))
    {
        // A3 - makePadSwell()'s own base frequency.
        loadKeyboardPad(0, StarterKitSamples::makePadSwell(sampleRate), "Pad", 57);
        return;
    }

    // "Keys" and any other MIDI track's own name: the same general-purpose
    // pluck, so a track nobody thought to special-case still answers a note
    // rather than staying silent. C4 - makeKeysPluck()'s own base frequency.
    loadKeyboardPad(0, StarterKitSamples::makeKeysPluck(sampleRate), "Keys", 60);
}

void MainComponent::restorePluginsForTrack(int trackIndex, const juce::Array<juce::var>& pluginStates)
{
    auto* track = audioEngine.getMixer().getTrackOrMaster(trackIndex);

    if (track == nullptr)
        return;

    // Cleared unconditionally, even when pluginStates is empty: this call is
    // what the project file says belongs on this track, and skipping the
    // clear on an empty list used to leave whatever was already there
    // sitting on a track the project itself never gave a plugin - harmless
    // before autoAddMidiSamplerToTrack() existed (nothing was ever there to
    // leave behind on a first open), not harmless now that a MIDI track can
    // pick up an instrument before a project is opened over it.
    track->clearInstrument();
    track->clearPlugins();
    track->clearUnloadedPlugins();

    // Inserts ahead of each one in the saved chain: where it goes back to
    // should it not load, and be saved again without being there.
    auto insertsBefore = 0;

    for (const auto& entry : pluginStates)
    {
        auto* object = entry.getDynamicObject();

        if (object == nullptr)
            continue;

        const auto xmlText = object->getProperty("description").toString();
        const auto stateBase64 = object->getProperty("state").toString();
        const auto isInstrument = static_cast<bool>(object->getProperty("isInstrument"));
        const auto bypassed = static_cast<bool>(object->getProperty("bypassed"));
        const auto name = object->getProperty("name").toString();
        const auto position = isInstrument ? 0 : insertsBefore++;

        // Kept as saved until it is on the track: a save before then - or
        // when it never gets there - writes it back instead of losing it.
        const auto unloadedId = track->keepUnloadedPlugin(isInstrument, position, entry);

        juce::PluginDescription description;

        if (auto xml = juce::parseXML(xmlText); xml == nullptr || ! description.loadFromXml(*xml))
        {
            setStatusMessage("Plugin " + name + TRANS(" could not be restored: its description is damaged."));
            pluginsFailedToLoad.add(name);
            continue;
        }

        pluginsStillLoading.add(name);

        pluginManager.createPluginAsync(description,
                                        audioEngine.getCurrentSampleRate(),
                                        audioEngine.getCurrentBufferSize(),
            [this, trackIndex, isInstrument, bypassed, stateBase64, name, unloadedId, generation = projectGeneration]
            (std::unique_ptr<juce::AudioPluginInstance> instance, juce::String error)
            {
                // Another project was opened meanwhile: this one belongs to
                // the old project, and adding it would put it in the new one.
                if (generation != projectGeneration)
                    return;

                // One of them, not every plugin of that name.
                pluginsStillLoading.remove(pluginsStillLoading.indexOf(name));

                if (instance == nullptr)
                {
                    pluginsFailedToLoad.add(name);
                    setStatusMessage("Plugin " + name + TRANS(" could not be found")
                                         + (error.isNotEmpty() ? ": " + error : "."));
                    return;
                }

                prepareBuiltInEditor(*instance, trackIndex);

                // Restore the saved parameters before the plugin joins the graph.
                juce::MemoryBlock stateBlock;
                if (stateBlock.fromBase64Encoding(stateBase64) && stateBlock.getSize() > 0)
                    instance->setStateInformation(stateBlock.getData(),
                                                  static_cast<int>(stateBlock.getSize()));

                if (auto* target = audioEngine.getMixer().getTrackOrMaster(trackIndex))
                {
                    target->forgetUnloadedPlugin(unloadedId);

                    if (isInstrument)
                        target->setInstrument(std::move(instance));
                    else
                    {
                        target->addPlugin(std::move(instance));
                        target->setPluginBypassed(target->getPluginCount() - 1, bypassed);
                    }

                    insertChainPanel.refresh();
                    mixerView.repaint();
                }
            });
    }
}

void MainComponent::restoreAudioClipsForTrack(int trackIndex, const juce::Array<juce::var>& clipStates)
{
    auto* audioTrack = dynamic_cast<AudioTrack*>(getTrack(trackIndex));

    if (audioTrack == nullptr)
        return;

    audioTrack->clearClips();

    for (const auto& entry : clipStates)
    {
        const auto file = AudioClip::getFileFromVar(entry);

        juce::String error;
        auto clip = AudioClip::createFromFile(file, audioEngine.getCurrentSampleRate(), audioFormats, error);

        if (clip == nullptr)
        {
            setStatusMessage(error.isNotEmpty() ? error
                                                : TRANS("Missing audio clip: ") + file.getFileName());
            continue;
        }

        clip->applyStateFromVar(entry);
        audioTrack->addClip(std::move(clip));
    }
}

void MainComponent::restoreAutomationForTrack(int trackIndex, const juce::Array<juce::var>& laneStates)
{
    auto* track = getTrack(trackIndex);

    if (track == nullptr)
        return;

    // A project with no automation still has to clear whatever the previous one
    // left behind, so this runs even for an empty array.
    std::vector<AutomationLaneState> restored;
    restored.reserve(static_cast<size_t>(laneStates.size()));

    for (const auto& entry : laneStates)
        if (auto lane = AutomationLane::fromVar(entry))
            restored.push_back(lane->captureState());

    track->restoreAutomation(restored);
}

void MainComponent::rebuildTrackListForProject()
{
    auto& mixer = audioEngine.getMixer();

    if (! applyProjectTrackLayout(mixer, projectManager.getProject().tracks))
        return;

    // Opening a project is not an edit, so the panels are brought up to date
    // without the file ending up marked as changed by it.
    const auto wasDirty = projectDirty;

    // A track that changed kind, or one this project does not have, has just
    // been destroyed - and the strips are still holding pointers into it, so they
    // are rebuilt before anything can paint one.
    mixerView.refreshStrips();

    // The selection can now be past the end of a shorter list; it is clamped
    // before the views are told, so they never look up a track that is gone.
    const auto selected = juce::jlimit(0, juce::jmax(0, mixer.getNumTracks() - 1),
                                       sessionState.getSelectedTrack());
    sessionState.setSelectedTrack(selected);
    arrangementView.setSelectedTrack(selected);
    arrangementView.notifyTrackListChanged();

    projectDirty = wasDirty;
}

void MainComponent::restoreFreezeForTrack(int trackIndex, const juce::String& frozenPath)
{
    auto* track = getTrack(trackIndex);

    if (track == nullptr)
        return;

    // Runs even for an empty path, so a track does not keep the previous
    // session's render.
    if (frozenPath.isEmpty())
    {
        track->setFrozenAudio(nullptr);
        return;
    }

    const juce::File file(frozenPath);

    // A missing render is not worth refusing to open the project over: the
    // track still has its clips and plugins, so it simply plays them again.
    if (! file.existsAsFile())
    {
        track->setFrozenAudio(nullptr);
        setStatusMessage("Freeze " + track->getName() + TRANS(" is missing: ") + file.getFileName()
                             + TRANS(" - the track is processed live again."));
        return;
    }

    juce::String error;
    auto clip = AudioClip::createFromFile(file, audioEngine.getCurrentSampleRate(), audioFormats, error);

    if (clip == nullptr)
    {
        track->setFrozenAudio(nullptr);
        setStatusMessage("Freeze " + track->getName() + TRANS(" could not be read: ") + error);
        return;
    }

    clip->setWarpEnabled(false);
    track->setFrozenAudio(std::move(clip));
}

void MainComponent::restoreRoutingFromProject()
{
    const auto& project = projectManager.getProject();
    auto& mixer = audioEngine.getMixer();

    // Every route is cleared first, so a track the file says nothing about does
    // not keep whatever the previous session pointed it at.
    for (int i = 0; i < mixer.getNumTracks(); ++i)
    {
        mixer.setTrackOutput(i, Track::masterDestination);

        for (int slot = 0; slot < Track::maxSends; ++slot)
            mixer.setTrackSend(i, slot, {});
    }

    for (int i = 0; i < project.tracks.size() && i < mixer.getNumTracks(); ++i)
    {
        const auto& projectTrack = project.tracks.getReference(i);

        // Set through the mixer rather than onto the track: a file that has been
        // hand edited, or written by an older build, could describe a loop, and
        // the mixer is what refuses one.
        mixer.setTrackOutput(i, projectTrack.outputDestination);

        if (auto* restored = mixer.getTrack(i))
        {
            restored->setInputChannel(projectTrack.inputChannel);
            restored->setInputStereo(projectTrack.inputStereo);
            restored->getChannelSettings().fromVar(projectTrack.channelSettings);
            restored->getChannelEq().fromVar(projectTrack.channelEq);
            restored->getChannelCompressor().fromVar(projectTrack.channelCompressor);

            if (auto* midi = dynamic_cast<MidiTrack*>(restored))
                midi->getPreviewSynth().fromVar(projectTrack.previewSynth);
        }

        for (int slot = 0; slot < projectTrack.sends.size() && slot < Track::maxSends; ++slot)
        {
            auto* sendObject = projectTrack.sends[slot].getDynamicObject();

            if (sendObject == nullptr)
                continue;

            TrackSend send;
            send.destination = static_cast<int>(sendObject->getProperty("destination"));
            send.level = static_cast<float>(static_cast<double>(sendObject->getProperty("level")));
            send.preFader = static_cast<bool>(sendObject->getProperty("preFader"));

            mixer.setTrackSend(i, slot, send);
        }
    }
}

void MainComponent::applyProjectToSession()
{
    const auto& project = projectManager.getProject();
    audioEngine.getTransport().setTempoBpm(project.tempo);
    audioEngine.getTransport().setTimeSignature(project.timeSigNumerator, project.timeSigDenominator);
    // An empty range clears whatever region the last project left behind.
    audioEngine.getTransport().setSongLoopRange(project.songLoopStart, project.songLoopEnd);
    audioEngine.getTransport().setSongLoopEnabled(project.songLoopOn);
    audioEngine.getTransport().setPatternLoopRange(project.patternLoopStart, project.patternLoopEnd);
    audioEngine.getTransport().setPatternLoopEnabled(project.patternLoopOn);

    // The session has to hold the project's tracks before any of their state is
    // applied: the loop below reaches a seventh track only once one exists, and
    // it can only tell a MIDI track from an audio one once the kinds match.
    rebuildTrackListForProject();

    for (int i = 0; i < project.tracks.size(); ++i)
    {
        auto* runtimeTrack = getTrack(i);
        if (runtimeTrack == nullptr)
            continue;

        const auto& projectTrack = project.tracks.getReference(i);
        // Saved since the first version of the format but never read back, so a
        // renamed track reopened under its old default name.
        runtimeTrack->setName(projectTrack.name);
        runtimeTrack->setVolume(projectTrack.volume);
        runtimeTrack->setPan(projectTrack.pan);
        runtimeTrack->setTrimDb(projectTrack.trimDb);
        runtimeTrack->setPhaseInverted(projectTrack.phaseInverted);
        runtimeTrack->setMuted(projectTrack.mute);
        runtimeTrack->setSoloed(projectTrack.solo);

        // Files used to store the default itself, 30 px then: not a height
        // anybody chose, so it becomes whatever the default is now.
        constexpr int formerDefaultRowHeight = 30;
        arrangementView.setRowHeight(i, projectTrack.laneHeight == formerDefaultRowHeight ? 0 : projectTrack.laneHeight);

        if (auto* midi = dynamic_cast<MidiTrack*>(runtimeTrack))
            midi->setStepRows(projectTrack.stepRows);

        if (auto* midiTrack = dynamic_cast<MidiTrack*>(runtimeTrack))
        {
            if (! projectTrack.patterns.isEmpty())
            {
                for (int pattern = 0; pattern < projectTrack.patterns.size()
                                      && pattern < MidiTrack::maxPatterns; ++pattern)
                {
                    juce::Array<MidiNote> notes;

                    for (const auto& noteValue : projectTrack.patterns[pattern])
                        notes.add(MidiNote::fromVar(noteValue));

                    midiTrack->getClip(pattern).setNotes(notes);
                }
            }
            else
            {
                // Older project: one clip, restore it into the first pattern.
                juce::Array<MidiNote> notes;
                for (const auto& noteValue : projectTrack.midiNotes)
                    notes.add(MidiNote::fromVar(noteValue));

                midiTrack->getClip(0).setNotes(notes);
            }

            midiTrack->clearPlacements();
            for (const auto& placementValue : projectTrack.placements)
                midiTrack->addPlacement(PatternPlacement::fromVar(placementValue));
        }

        restoreAudioClipsForTrack(i, projectTrack.audioClips);
        restorePluginsForTrack(i, projectTrack.pluginStates);
        restoreAutomationForTrack(i, projectTrack.automation);
        restoreFreezeForTrack(i, projectTrack.frozenFile);
    }

    // Routing comes last and in its own pass: a destination is a track index, so
    // every track has to exist before any of them can point at another.
    restoreRoutingFromProject();

    // Set even when the file says nothing about them, so the master does not
    // keep what the project open before had on it.
    audioEngine.getMixer().getMasterBus().setGain(project.masterGain);
    audioEngine.getMixer().getMasterBus().setLimiterEnabled(project.masterLimiter);
    audioEngine.getMixer().getMasterTrack().getChannelEq().fromVar(project.masterEq);
    audioEngine.getMixer().getMasterTrack().getChannelCompressor().fromVar(project.masterCompressor);
    restorePluginsForTrack(Mixer::masterTrackIndex, project.masterPlugins);

    // Before the panels, which are laid out in the room the browser leaves.
    applySessionSettings(Sessions::settingsFromVar(project.settings));
    applyPanelLayout(project.panelLayout);

    for (int i = 0; i < SessionState::maxPatterns; ++i)
    {
        sessionState.setPatternName(i, i < project.patternNames.size() ? project.patternNames[i]
                                                                       : juce::String());
        sessionState.setPatternLengthBeats(i, i < project.patternLengths.size() ? project.patternLengths[i]
                                                                                : 0.0);
    }

    // Absent in projects saved before scale highlighting existed, which reads
    // back as scaleType 0 - chromatic, i.e. off, so an old file opens looking
    // exactly as it did.
    const auto scaleType = juce::jlimit(0, static_cast<int>(ScaleType::count) - 1, project.scaleType);
    sessionState.setScale(Scale(project.scaleRoot, static_cast<ScaleType>(scaleType)));

    // Re-point the editors at the freshly loaded clip.
    applySelectionToPanels();
    pianoRollModel.notifyClipChanged();
    mixerView.repaint();
    arrangementView.repaint();
    insertChainPanel.refresh();
    setStatusMessage(TRANS("Project opened: patterns, audio clips, plugins and the panel layout were restored."));
}

Track* MainComponent::getTrack(int index) noexcept
{
    return audioEngine.getMixer().getTrack(index);
}

void MainComponent::syncDrumPads()
{
    auto& map = drums::InputMap::shared();

    // Only a pad struck after learning began: the count moves on every tick.
    if (const auto count = midiEngine.getHardwareNoteCount(); count != seenHardwareNotes)
    {
        seenHardwareNotes = count;
        map.learnFrom(midiEngine.getLastHardwareSource());
    }

    // The pads play the kit only while it is what live playing reaches: on
    // any other track a pad is just the note it sends, as before.
    auto& mixer = audioEngine.getMixer();
    bool kitLive = false;

    for (int i = 0; i < mixer.getNumTracks() && ! kitLive; ++i)
        if (auto* track = mixer.getTrack(i))
            if (auto* kit = dynamic_cast<DrumsProcessor*>(track->getInstrument()))
                kitLive = mixer.liveTrackFor(*kit) >= 0;

    // The computer's keys likewise: on the kit's track they are its drum keys
    // wherever the focus is - the piano roll, the playlist - not only while
    // its panel has it. (With the panel focused it reads them itself and the
    // typing keyboard stands aside, see PluginKeyboard.)
    juce::Array<TypingKeyboard::DrumKey> drumKeys;

    if (kitLive)
        for (int voice = 0; voice < drums::numVoices; ++voice)
            if (const auto key = map.getKey(voice); key != drums::InputMap::noKey)
                drumKeys.add({ key, drums::noteForVoice(voice) });

    typingKeyboard.setDrumKeys(drumKeys);

    const auto wanted = kitLive ? static_cast<juce::int64>(map.getVersion()) : -2;

    if (wanted == appliedPadMap)
        return;

    appliedPadMap = wanted;

    if (! kitLive)
    {
        midiEngine.clearHardwareNoteMap();
        return;
    }

    std::array<int, MidiEngine::numNoteSources> table;
    table.fill(-1);

    for (int voice = 0; voice < drums::numVoices; ++voice)
        if (const auto source = map.getPad(voice); juce::isPositiveAndBelow(source, MidiEngine::numNoteSources))
            table[static_cast<size_t>(source)] = drums::noteForVoice(voice);

    midiEngine.setHardwareNoteMap(table);
}

bool MainComponent::playAsLiveNote(const juce::AudioProcessor& plugin, int note, float velocity)
{
    if (! juce::isPositiveAndBelow(note, 128))
        return false;

    if (audioEngine.getMixer().liveTrackFor(plugin) < 0)
        return false;

    strikeLiveNote(note, velocity);
    return true;
}

void MainComponent::strikeLiveNote(int note, float velocity)
{
    if (! juce::isPositiveAndBelow(note, 128))
        return;

    auto& keys = editorPanel.getKeyboardState();

    if (keys.isNoteOn(1, note))
        keys.noteOff(1, note, 0.0f);

    keys.noteOn(1, note, juce::jlimit(0.01f, 1.0f, velocity));
    editorPanel.ensureKeyVisible(note);

    // A drum has no release: let go a moment later, so the piano roll's key
    // goes dark again and a recorded hit is a short note.
    const auto stamp = ++liveStrikeStamps[static_cast<size_t>(note)];
    juce::Timer::callAfterDelay(120, [safe = juce::Component::SafePointer<MainComponent>(this), note, stamp]
    {
        if (safe != nullptr && safe->liveStrikeStamps[static_cast<size_t>(note)] == stamp)
            safe->editorPanel.getKeyboardState().noteOff(1, note, 0.0f);
    });
}

} // namespace djr
