#pragma once

#include "PianoRollView.h"
#include "TrackNameEditor.h"
#include "StepSequencerView.h"
#include "UiControls.h"
#include "VelocityLane.h"

#include "audio/Transport.h"
#include "midi/PianoRollModel.h"

#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <vector>

namespace djr
{

/** Tabbed editor card holding the piano roll (plus velocity lane) and the step
    sequencer.
*/
class EditorPanel final : public juce::Component,
                          private juce::Button::Listener,
                          private juce::ChangeListener
{
public:
    EditorPanel(PianoRollModel& model, Transport& transport);
    ~EditorPanel() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    void showPianoRoll();
    void showStepSequencer();
    StepSequencerView& getStepSequencer() noexcept { return stepSequencer; }
    PianoRollView& getPianoRoll() noexcept { return pianoRoll; }
    bool isPianoRollVisible() const noexcept;
    /** Quick quantize on the roll; the window's Ctrl+Q lands here when the
        roll itself does not have keyboard focus.
    */
    void quantizeNotes();
    /** The piano roll's own keys (FL's), for the window to pass on when focus
        is elsewhere. False when the roll is not showing or does not use it.
    */
    bool handlePianoRollShortcut(const juce::KeyPress& key);
    /** A tool picked by its key, as by its button. */
    void setPianoRollTool(PianoRollView::Tool tool);
    /** How many notes a quantize moved, for the status bar. */
    void setQuantizeCallback(std::function<void(int)> callback);

    /** Passes the snap choice down to the piano roll, which resolves it,
        and shows it on the Grid chip.
    */
    void setSnapUnit(SnapUnit unit);
    SnapUnit getSnapUnit() const noexcept { return gridUnit; }
    /** A grid picked from the Grid chip: the same setting as SNAP at the top,
        so the host sets it there and both show it.
    */
    std::function<void(SnapUnit)> onGridChosen;
    /** Brackets note drags in the roll and the velocity lane for undo. */
    void setNoteGestureCallback(std::function<void(bool)> callback);

    /** The scale highlighted in the piano roll's key rows. */
    void setScale(const Scale& newScale);
    const Scale& getScale() const noexcept;
    /** Fired when the user picks a scale from the roll's own badge menu. */
    void setScaleChangedCallback(std::function<void(Scale)> callback);

    void setVelocityLaneVisible(bool shouldBeVisible);
    bool isVelocityLaneVisible() const noexcept;
    /** The height the velocity lane was dragged to. It is shown at less while
        the panel is too short for both it and the roll, and comes back to this
        once there is room again.
    */
    void setVelocityLaneHeight(int newHeight);
    int getVelocityLaneHeight() const noexcept;

    void setViewChangedCallback(std::function<void()> callback);
    /** Shows which pattern the editors are on and lets the user change it. */
    void setActivePattern(int patternIndex);
    void setPatternChangedCallback(std::function<void(int)> callback);
    /** The pattern's display name, shown in place of the "PAT n" default. */
    void setPatternName(const juce::String& name);
    /** Which track's notes are on screen.

        A pattern number says which pattern; it does not say whose. Opening the
        roll from a clip on the playlist is exactly the moment that question
        arises, so the answer is kept next to the pattern badge.
    */
    void setTrackName(const juce::String& name);
    /** Fired when the name badge is clicked, to ask the host for a rename. */
    void setPatternRenameCallback(std::function<void()> callback);
    /** Types the pattern's name where it is shown. False when the badge is not
        on screen, so the caller can ask some other way. An empty name goes back
        to the default. */
    bool beginPatternRename(const juce::String& name, std::function<void(const juce::String&)> onNewName);
    /** Shows the pattern's loop length; `locked` means it was set by hand. */
    void setPatternLengthBeats(double beats, bool locked);
    void setPatternLengthChangedCallback(std::function<void(double)> callback);

    /** One entry in the track-name badge's picker menu. */
    struct PickableTrack
    {
        int index = -1;
        juce::String name;
    };
    /** Every MIDI track the roll could switch to, in mixer order - queried
        fresh each time the track name badge is clicked, so the menu always
        matches whatever the mixer currently holds.
    */
    void setTrackListProvider(std::function<std::vector<PickableTrack>()> provider);
    /** Which track the badge's list should tick as current. Independent of
        setTrackName: a track can be selected before its name is known to be
        worth showing (an audio track selected mid-switch, say).
    */
    void setSelectedTrackIndex(int trackIndex) noexcept;
    /** Fired with the chosen track's index when a pick is made in that menu. */
    void setTrackChangedCallback(std::function<void(int)> callback);

    /** Notes played on the on-screen keyboard, ready for the live MIDI path. */
    void setKeyboardMessageCallback(std::function<void(const juce::MidiMessage&)> callback);
    /** The state behind the on-screen keyboard. Driving it lights the keys up
        and feeds the live MIDI path in one go, so the typing keyboard does not
        need a second route to the engine.
    */
    juce::MidiKeyboardState& getKeyboardState() noexcept;
    /** Lights the keys - the strip and the roll's key column - for a note a
        hardware controller played. Only shown: the engine already has the
        note, so it is not posted down the live MIDI path a second time.
    */
    void showExternalMidi(const juce::MidiMessage& message);
    /** Keeps the visible range around `note`, so playing high or low on the
        typing keyboard does not run off the end of the strip.
    */
    void ensureKeyVisible(int note);

private:
    class KeyboardBridge final : public juce::MidiKeyboardState::Listener
    {
    public:
        void handleNoteOn(juce::MidiKeyboardState*, int channel, int note, float velocity) override;
        void handleNoteOff(juce::MidiKeyboardState*, int channel, int note, float velocity) override;

        std::function<void(const juce::MidiMessage&)> onMessage;
        /** Set while mirroring a controller, so its notes are not echoed back. */
        bool muted = false;
    };

    /** The seam between the roll and the velocity lane: drag it to share the
        space out differently, double-click for the default height.
    */
    class LaneResizer final : public juce::Component,
                              public juce::SettableTooltipClient
    {
    public:
        explicit LaneResizer(EditorPanel& ownerToUse);

        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& event) override;
        void mouseDrag(const juce::MouseEvent& event) override;
        void mouseDoubleClick(const juce::MouseEvent& event) override;

    private:
        EditorPanel& owner;
        int heightAtDown = 0;
        int screenYAtDown = 0;
    };

    void buttonClicked(juce::Button* button) override;
    void mouseDown(const juce::MouseEvent& event) override;
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void refreshTabs();

    static constexpr int defaultVelocityLaneHeight = 56;

    PianoRollModel& model;

    struct ToolButton
    {
        PianoRollView::Tool tool;
        Icon icon;
        const char* tooltip;
    };

    void buildToolButtons();
    void refreshToolButtons();
    void refreshFollowButton();

    juce::OwnedArray<IconChipButton> toolButtons;

    UnderlineTab pianoRollTab { "Piano Roll", Icon::notes };
    UnderlineTab stepSequencerTab { "Step Sequencer", Icon::steps };
    HitAreaButton velocityToggle { "Velocity lane" };
    /** Toggles the roll's own follow-the-playhead autoscroll, same idea as the
        playlist's follow button.
    */
    IconChipButton followButton { "Ikuti playhead", Icon::chevronRight };
    /** The pattern's loop region on and off, like the playlist's. */
    IconChipButton loopButton { TRANS("Pattern loop region"), Icon::loop };
    void refreshLoopButton();
    /** The roll's grid - where notes land when drawn or moved. It moves no
        note already there; Ctrl+Q does that, onto this grid.
    */
    HitAreaButton gridButton { "Grid" };
    SnapUnit gridUnit = SnapUnit::step;
    void showGridMenu();

    PianoRollView pianoRoll;
    VelocityLane velocityLane;
    LaneResizer laneResizer { *this };
    StepSequencerView stepSequencer;

    juce::MidiKeyboardState keyboardState;
    juce::MidiKeyboardComponent keyboard { keyboardState, juce::MidiKeyboardComponent::horizontalKeyboard };
    KeyboardBridge keyboardBridge;

    juce::Rectangle<int> getPreviousPatternBounds() const;
    juce::Rectangle<int> getNextPatternBounds() const;
    /** The name badge; it widens with the name so long titles stay readable. */
    juce::Rectangle<int> getPatternNameBounds() const;
    juce::Rectangle<int> getPatternLengthBounds() const;
    juce::Rectangle<int> getInstrumentNameBounds() const;
    /** Scale + chord stamp badge, sat in the strip level with the Piano Roll
        tab rather than crammed into one of the roll's own corners.
    */
    juce::Rectangle<int> getHelperBadgeBounds() const;
    /** Too narrow for one row: the roll's tools and the buttons on the right
        move to a second one under the tabs and the pattern controls.
    */
    bool usesTwoRows() const;
    int getStripHeight() const;
    juce::Rectangle<int> getToolRow() const;
    int getToolsLeft() const;
    /** Where the left-aligned part of the tab strip ends. */
    int getLeftClusterRight() const;
    void showPatternLengthMenu();
    void showTrackMenu();

    std::function<void()> viewChangedCallback;
    std::function<void(int)> patternChangedCallback;
    std::function<std::vector<PickableTrack>()> trackListProvider;
    std::function<void(int)> trackChangedCallback;
    std::function<void(double)> patternLengthChangedCallback;
    std::function<void()> patternRenameCallback;
    TrackNameEditor patternNameEditor;
    void placePatternNameEditor();
    juce::String patternName;
    juce::String trackName;
    int selectedTrackIndex = -1;
    int activePattern = 0;
    double patternLengthBeats = 4.0;
    bool patternLengthLocked = false;
    bool pianoRollVisible = true;
    /** Set by resized() when the strip is too narrow for the full "Grid"
        chip next to the Key | Chord badge; it then shows the grid alone.
    */
    bool compactGrid = false;
    bool velocityLaneVisible = true;
    int velocityLaneHeight = defaultVelocityLaneHeight;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EditorPanel)
};

} // namespace djr
