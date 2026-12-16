#pragma once

#include "app/SnapSetting.h"
#include "midi/Chord.h"
#include "midi/PianoRollModel.h"
#include "midi/Scale.h"
#include "audio/Transport.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include "ZoomScrollBar.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <bitset>
#include <functional>
#include <vector>

namespace djr
{

/** Piano roll grid with a drawn keyboard, bar/beat grid, velocity shaded notes
    and the transport playhead.
*/
class PianoRollView final : public juce::Component,
                            public juce::DragAndDropTarget,
                            private juce::ChangeListener,
                            private juce::Timer
{
public:
    /** What a click or drag on the grid does. The playlist's Slip has no
        meaning for a note, so this set is one shorter than the playlist's.
    */
    enum class Tool
    {
        select,     ///< marquee, move and resize notes
        draw,       ///< add a note; held, it follows the pointer until let go
        erase,      ///< remove notes
        mute,       ///< silence a note without removing it
        slice,      ///< cut a note in two
        zoom,       ///< drag out a range to zoom into
        playback    ///< click to move the playhead and roll
    };

    PianoRollView(PianoRollModel& model, Transport& transport);
    ~PianoRollView() override;

    void setTool(Tool tool);
    Tool getTool() const noexcept;

    /** Brackets a drag: true on mouse down, false on mouse up, so a whole drag
        collapses into one undo step.
    */
    std::function<void(bool)> onEditGesture;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseMove(const juce::MouseEvent& event) override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;
    bool keyPressed(const juce::KeyPress& key) override;

    /** Resolves the snap entry against this view's zoom and pushes the length
        into the model, which is what actually snaps the notes.
    */
    void setSnapUnit(SnapUnit unit);

    int getKeyboardWidth() const noexcept;
    double getPixelsPerBeat() const noexcept;
    double getScrollBeats() const noexcept;
    /** Bar length from the transport, so the velocity lane can line its bar
        markers up with the roll without needing the transport itself.
    */
    double getBeatsPerBar() const noexcept;
    /** Colour used for a note of the given velocity, shared with the velocity lane. */
    static juce::Colour velocityColour(float velocity);

    /** Keep the roll scrolled to the playhead while it plays, like the
        playlist's own follow toggle. On by default.
    */
    void setFollowPlayhead(bool shouldFollow);
    bool isFollowingPlayhead() const noexcept;

    /** The keys held right now - mouse, typing keyboard or a controller - are
        lit in the key column from this state. Null leaves the column unlit.
    */
    void setHeldKeysState(const juce::MidiKeyboardState* state) noexcept;
    /** Where a note clicked, drawn or dragged is heard, as FL does: held in
        this state while the mouse is, moving to the new pitch as the note
        moves. Not while recording - a preview is not a performance.
    */
    void setPreviewKeysState(juce::MidiKeyboardState* state) noexcept;
    /** The pitch sounding for the mouse right now, -1 for none. */
    int getPreviewPitch() const noexcept { return previewPitch; }
    /** Repaints the key column if the held keys changed since it was last
        asked to. Called straight away when a controller note lands, and on
        every timer tick for the mouse and the typing keyboard.
    */
    void refreshHeldKeys();

    /** The scale highlighted in the key rows; chromatic means no highlight. */
    void setScale(const Scale& newScale);
    const Scale& getScale() const noexcept;
    /** Fired with the user's pick from the helper menu - the host owns
        where this is remembered, the roll only asks.
    */
    std::function<void(Scale)> onScaleChanged;

    /** Whether the chord stamp is armed, and which shape it writes. The
        badge for both this and the scale above lives in the host's own
        toolbar - the roll's corners are too small to read a chord name in.
    */
    bool isChordStampEnabled() const noexcept;
    ChordType getActiveChordType() const noexcept;
    /** A click on the host's helper badge: left toggles the chord stamp with
        whatever type was last picked, right opens the combined scale + chord
        menu anchored at `screenAnchor` (already in screen coordinates).
    */
    void handleHelperBadgeClick(bool isRightClick, juce::Rectangle<int> screenAnchor);
    /** Fired after the chord stamp changes, from a toggle or a menu pick, so
        the host badge can repaint to match.
    */
    std::function<void()> onChordStampChanged;
    /** Fired when the beats on screen change - a zoom, a scroll, or following
        the playhead - so whatever is lined up under the roll can repaint.
    */
    std::function<void()> onHorizontalViewChanged;

    /** The pattern's loop region button, as the playlist has for the song:
        on, a drag along the ruler marks the part of the pattern to loop. */
    void setPatternLoopEnabled(bool shouldLoop);
    bool isPatternLoopEnabled() const noexcept;
    /** The region or its button changed - from here, or a project opened. */
    std::function<void()> onPatternLoopChanged;

    /** A note of another instrument in the same pattern, drawn faintly behind
        this one's - FL's ghost notes, a guide for writing a part that fits. */
    struct GhostNote
    {
        int pitch = 60;
        double startBeat = 0.0;
        double lengthBeats = 1.0;
        juce::Colour colour;

        bool operator==(const GhostNote& other) const noexcept
        {
            return pitch == other.pitch && startBeat == other.startBeat
                && lengthBeats == other.lengthBeats && colour == other.colour;
        }
    };
    /** Asked a few times a second for the other instruments' notes. */
    void setGhostNotesProvider(std::function<std::vector<GhostNote>()> provider);
    void setGhostNotesVisible(bool shouldShow);
    bool areGhostNotesVisible() const noexcept { return ghostNotesVisible; }
    const std::vector<GhostNote>& getGhostNotes() const noexcept { return ghostNotes; }
    /** Asks the provider again now, rather than at the next tick. */
    void refreshGhostNotes();

    // A groove dragged from DJR Drums' Demo tab ------------------------------
    bool isInterestedInDragSource(const SourceDetails& details) override;
    void itemDragEnter(const SourceDetails& details) override;
    void itemDragMove(const SourceDetails& details) override;
    void itemDragExit(const SourceDetails& details) override;
    void itemDropped(const SourceDetails& details) override;
    /** Puts the groove into the pattern from the bar under `x`, next to what
        is already there. Returns false when there was nowhere to put it. */
    bool dropGroove(const juce::String& grooveId, int x);
    /** Where a groove dropped at `x` starts: the start of the bar under it. */
    double grooveDropBeat(int x) const;
    /** The x of a beat on the grid, as it is scrolled and zoomed now. */
    int beatToX(double beat) const;
    /** Told after a groove went in, with its name - for the status line. */
    std::function<void(const juce::String& grooveName)> onGrooveDropped;

    /** Pulls the selected notes - or every note, with nothing selected - onto
        the grid (a sixteenth when snap is off). Ctrl+Q. Returns how many
        notes moved, so the caller can say so - zero means they already sat
        on the grid.
    */
    int quantizeSelectedNotes();

    /** FL's piano roll keys, for the window to hand over when the roll does
        not have focus. Same as keyPressed().
    */
    bool handleShortcut(const juce::KeyPress& key) { return keyPressed(key); }
    /** Ctrl+A / Ctrl+D. */
    void selectAllNotes();
    int getNumSelectedNotes() const noexcept { return selectedNotes.size(); }
    /** Ctrl+B: a copy of the selection - every note, with none selected -
        straight after it, and the copy selected so the next Ctrl+B goes on.
    */
    void duplicateSelectedNotes();
    /** Shift+arrows: the selection a semitone up or down, a grid step left or right. */
    void nudgeSelectedNotes(double deltaBeats, int deltaPitch);
    /** Page Up / Page Down: wider or narrower beats, round the middle of the view. */
    void zoomBy(double factor);
    /** Told how many notes a quantize moved, from the button, Ctrl+Q or the
        window-level shortcut alike, so the host can report it.
    */
    std::function<void(int)> onQuantized;

private:
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void timerCallback() override;
    /** Beats between grid lines, widened when they would crowd together. */
    double getGridStepBeats() const noexcept;
    /** Re-resolves Line snapping after a zoom change. */
    void applySnapToModel();
    int noteAtPosition(juce::Point<int> position) const;
    juce::Rectangle<int> noteToBounds(const MidiNote& note) const;
    double xToBeat(int x) const;
    int yToPitch(int y) const;
    int pitchToY(int pitch) const;

    PianoRollModel& model;
    Transport& transport;

    /** Applies the active tool to the note under the pointer. True if handled. */
    bool applyToolToNote(int noteIndex);
    /** Adds a note under the pointer if that spot is free; used by the draw tool.
        With the chord stamp on, writes every interval of the active chord
        instead of the one pitch clicked.
    */
    bool drawNoteAt(juce::Point<int> position);
    /** Whether an existing note at `pitch` already covers `beat` - a chord
        tone lands away from the click, so it needs its own check rather than
        noteAtPosition's screen-space one.
    */
    bool hasNoteAt(int pitch, double beat) const;
    /** One higher than the highest chord group id already in use, so a new
        stamp never collides with notes loaded from a saved project.
    */
    int nextChordGroupId(const juce::Array<MidiNote>& notes) const;
    void toggleChordStamp();
    /** The scale and the chord stamp share one menu, the way FL keeps its
        own key and chord helpers in a single tool.
    */
    void showHelperMenu(juce::Rectangle<int> screenAnchor);
    bool isNoteSelected(int noteIndex) const;
    void clearNoteSelection();
    /** Selects every note sharing `groupId`, so grabbing one tone of a
        chord stamp carries the whole chord with it without the user having
        to marquee-select it first.
    */
    void selectChordGroup(int groupId);
    /** Drops the chord-group tag from the selected notes, freeing them to be
        dragged or resized on their own again.
    */
    void ungroupSelectedNotes();
    void selectNotesInMarquee();
    /** Records where each selected note started, so a group drag or a group
        resize both stay rigid.
    */
    void beginGroupDrag();
    void moveSelectedNotes(double deltaBeats, int deltaPitch);
    /** Applies the same length change to every selected note, relative to
        the length each one had when the resize began.
    */
    void resizeSelectedNotes(double deltaBeats);
    void deleteSelectedNotes();
    /** Snapshots the selected notes into the clipboard, pitch and position as
        they are - paste puts them back untouched, ready to be dragged to
        another octave or, once the target track changes, another instrument.
    */
    void copySelectedNotes();
    /** Appends the clipboard notes to the current clip and selects just the
        new copies, so they can be dragged straight away without disturbing
        what was already there.
    */
    void pasteNotes();
    void shiftSelectedNotesByOctave(int direction);
    /** Fans the selection out in time like a strummed chord - a no-op below
        two selected notes, since there is nothing to stagger.
    */
    void strumSelectedNotes();
    /** Gives each selected note its own grace note just ahead of it - a
        flam. Unlike a strum this needs no second note to fan out against,
        so it works on a selection of just one.
    */
    void flamSelectedNotes();
    /** Chops the selection's time span into equal steps, lowest pitch
        first - a no-op below two selected notes, since there is nothing
        to sequence.
    */
    void arpeggiateSelectedNotes();

    Tool activeTool = Tool::draw;
    int draggedNote = -1;
    bool resizingNote = false;
    /** Live rubber band for the select tool, and what it caught. */
    juce::Rectangle<int> marquee;
    bool marqueeActive = false;
    juce::Array<int> selectedNotes;
    /** The selection is note indices into one clip, so it only means
        anything for the clip it was made in, with the notes it was made
        among. Remembered after each of the roll's own edits; anything else -
        another pattern or track, a step toggled in the sequencer, an undo -
        that leaves a different clip or a different number of notes drops it,
        rather than an action on "the selection" landing on other notes.
    */
    MidiClip* selectionClip = nullptr;
    int selectionNoteCount = -1;
    void rememberSelectionContext();
    void dropStaleSelection();
    /** Drops a stale selection on the way in, remembers the context on the way out. */
    struct SelectionScope
    {
        explicit SelectionScope(PianoRollView& view) : roll(view) { roll.dropStaleSelection(); }
        ~SelectionScope() { roll.rememberSelectionContext(); }
        PianoRollView& roll;
    };
    /** Note starts captured when a group drag began, parallel to selectedNotes. */
    juce::Array<MidiNote> groupDragOrigins;
    /** Survives a track switch, so a block copied from one instrument can be
        pasted into another's pattern.
    */
    juce::Array<MidiNote> clipboardNotes;
    double dragGrabBeat = 0.0;
    /** How far into the note it was grabbed. Without this a note dragged by
        its middle jumps so its start lands under the pointer, which reads as
        the note running away from the mouse.
    */
    double dragGrabOffsetBeats = 0.0;
    int dragGrabPitch = 60;
    /** Live drag rectangle for the zoom tool. */
    juce::Rectangle<int> zoomDrag;
    /** True from a draw click until the button is let go: the note (or chord)
        just placed rides along with the pointer instead of new ones being
        drawn along the way.
    */
    bool carryingDrawnNotes = false;
    /** The length new notes are drawn with. Sticky: resizing a note, or just
        clicking one, sets this so the next note drawn matches it too,
        rather than resetting to the snap-derived default every time.
        Negative means "not set yet" - follow the snap grid, the tool's
        original behaviour.
    */
    double stickyNoteLengthBeats = -1.0;
    /** The chord stamp: off by default, so the draw tool writes single notes
        until it is turned on from its own badge.
    */
    bool chordModeEnabled = false;
    /** Grid picked from the Quantize menu, in beats; zero follows the snap. */
    ChordType activeChordType = ChordType::major;
    /** Where the roll is and how much of it is showing - the same two bars the
        playlist has, so navigating one is navigating the other.
    */
    ZoomScrollBar horizontalBar { ZoomScrollBar::Orientation::horizontal };
    ZoomScrollBar verticalBar { ZoomScrollBar::Orientation::vertical };

    int keyHeight = 14;
    int keyboardWidth = 52;
    const juce::MidiKeyboardState* heldKeysState = nullptr;
    juce::MidiKeyboardState* previewKeysState = nullptr;
    int previewPitch = -1;
    /** Sounds `pitch` in place of whatever the mouse was sounding. */
    void startPreview(int pitch, float velocity);
    void stopPreview();
    /** The dragged note's pitch, heard as it lands on a new one. */
    void previewDraggedNote();
    /** The held keys as of the last key-column repaint that was asked for.
        Not updated in paint(): a paint clipped to some other part of the roll
        would record keys as shown that were never drawn, and the key stuck lit
        (or stayed dark) until something happened to repaint the whole view.
    */
    std::bitset<128> requestedHeldKeys;
    std::bitset<128> readHeldKeys() const;
    SnapUnit snapUnit = SnapUnit::step;
    double pixelsPerBeat = 14.0;
    double scrollBeats = 0.0;
    /** What onHorizontalViewChanged was last fired for. */
    double reportedPixelsPerBeat = 0.0;
    double reportedScrollBeats = 0.0;
    bool followPlayhead = true;
    Scale scale;
    int topPitch = 84;
    /** A drag that started on the ruler keeps moving the playhead, even once
        the pointer has wandered down into the notes.
    */
    bool scrubbingRuler = false;
    /** The ruler press, and whether - the loop button being on - pulling it
        out lays down the pattern's loop region. */
    double rulerAnchorBeat = 0.0;
    bool rulerMarksLoop = false;
    /** How far a ruler press must be pulled before it marks a loop, rather
        than being a click that moves the playhead. */
    static constexpr int loopDragPixels = 10;
    /** What the timer last saw, to tell the panel when a project switched it. */
    bool lastSeenPatternLoop = false;

    std::function<std::vector<GhostNote>()> ghostNotesProvider;
    std::vector<GhostNote> ghostNotes;
    bool ghostNotesVisible = true;
    int ghostRefreshTicks = 0;
    void drawGhostNotes(juce::Graphics& g, juce::Rectangle<int> bounds) const;
    /** The groove being dragged over the roll, drawn where it would land. */
    juce::String hoverGroove;
    int hoverGrooveX = 0;
    void drawGrooveDrop(juce::Graphics& g, juce::Rectangle<int> bounds) const;
    void showRulerMenu();
    void drawPatternLoop(juce::Graphics& g, juce::Rectangle<int> bounds) const;

    /** What the drawing and the mouse both work inside: everything but the
        strips the two bars sit in.
    */
    juce::Rectangle<int> getContentBounds() const;
    /** The bar numbers along the top. Clicking it moves the playhead, which
        is what everyone who has used a piano roll before will try first.
    */
    juce::Rectangle<int> getRulerBounds() const;
    /** The pointer for wherever it is now: the tool it is holding, or the
        resize arrows when it is over the end of a note.

        A cursor that never changes makes the reader guess which of the two a
        click will do, and the answer is a pixel wide.
    */
    void refreshCursor(juce::Point<int> position);
    /** Beats the horizontal bar treats as the whole roll. */
    double getTimelineBeats() const;
    void refreshScrollBars();
    void applyHorizontalRange(double start, double size);
    void applyVerticalRange(double start, double size);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PianoRollView)
};

} // namespace djr
