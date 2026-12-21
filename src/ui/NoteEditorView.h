#pragma once

#include "AudioEditorStyle.h"

#include "audio/NoteMap.h"
#include "audio/NoteRender.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <vector>

namespace djr
{

/** The note editor: the notes heard in a piece of audio, drawn as blobs on a
    piano grid, each with the pitch it was sung at running through it.

    The DJR Audio Editor shows it in place of the waveform. A note dragged up
    or down, or snapped onto its pitch, is an edit this view keeps - one per
    note, with its own undo - and hands on through onEditsChanged once the
    mouse is let go; turning the edits into sound is the owner's job.
*/
class NoteMacroCard;

class NoteEditorView final : public juce::Component,
                             private juce::Button::Listener
{
public:
    NoteEditorView();
    ~NoteEditorView() override;

    /** Shows the notes read from `audio`. The audio is held weakly, only to
        tell whether the notes still belong to what is being edited. */
    void setNoteMap(std::unique_ptr<NoteMap> map, const std::shared_ptr<const juce::AudioBuffer<float>>& audio);
    const NoteMap* getNoteMap() const noexcept { return noteMap.get(); }
    /** Whether the notes shown were read from `audio`, as it is now. */
    bool isShowing(const std::shared_ptr<const juce::AudioBuffer<float>>& audio) const;
    void clear();

    /** The audio the notes now play through, after an edit was rendered into
        it: the notes, and their edits, belong to it from here on. */
    void adoptAudio(const std::shared_ptr<const juce::AudioBuffer<float>>& audio);

    // Editing ----------------------------------------------------------------
    /** One for each note: what has been done to it. */
    const std::vector<NoteEdit>& getEdits() const noexcept { return edits; }
    /** Edits made before, put back with no step to undo and no call out - a
        session brought back. */
    void setEdits(std::vector<NoteEdit> newEdits);
    /** The pitch a note is heard at now: as it was sung, plus its edit. */
    float getShownPitch(int index) const;
    /** Moves the pitched ones of `notes` by `semitones`, as one step. */
    void shiftNotes(const std::vector<int>& notes, double semitones);
    /** Each pitched one of `notes` onto its nearest semitone, as one step. */
    void snapNotesToPitch(const std::vector<int>& notes);
    /** `notes` back as they were sung, as one step. */
    void resetNotes(const std::vector<int>& notes);
    /** How far a note at `fromPitch` moves for a drag of `rawSemitones`,
        under the snap - or none, when `free`. */
    double snappedShift(float fromPitch, double rawSemitones, bool free) const;

    bool canUndo() const noexcept { return ! undoStack.empty(); }
    bool canRedo() const noexcept { return ! redoStack.empty(); }
    void undo();
    void redo();

    /** After each finished edit: a drag let go, a snap, an undo. */
    std::function<void()> onEditsChanged;

    /** What becomes of the edits when the project closes, as the "On close"
        list shows it. */
    void setKeepChoice(NoteKeepChoice choice);
    NoteKeepChoice getKeepChoice() const noexcept { return keepChoice; }
    /** Another answer picked in the "On close" list. */
    std::function<void(NoteKeepChoice)> onKeepChoiceChosen;
    /** "Apply edits now", from the same list. */
    std::function<void()> onApplyNow;
    /** "To piano roll": shown only when there is somewhere to send them. */
    void setCanSendToPianoRoll(bool canSend);
    std::function<void()> onSendToPianoRoll;

    /** The "Waveform" button. */
    std::function<void()> onBackToWaveform;
    /** Another way of reading chosen in the Detect list. */
    std::function<void(NoteDetection)> onDetectionChosen;

    /** Play plays source samples from the first up to the second, round again
        with the flag; `position` says where it is, below 0 when stopped. */
    void setPlaybackCallbacks(std::function<void(int, int, bool)> play, std::function<void()> stop,
                              std::function<double()> position);

    /** The key the scale lanes and the snap follow: tonic 0 (C) to 11, or -1
        for none. */
    void setKey(int tonic, bool minor);
    int getKeyTonic() const noexcept { return keyTonic; }
    bool isKeyMinor() const noexcept { return keyMinor; }

    enum class Snap { off, chromatic, scale, chord };
    Snap getSnap() const noexcept { return snap; }
    void setSnap(Snap newSnap);

    /** Main moves pitch up and down and time sideways, Pitch scales a note's
        wobble (Alt: its wander), Amplitude makes it louder or quieter (a
        double-click mutes it), Timing only moves time, Separation splits a
        note where it is clicked and joins two at a double-click between them. */
    enum class Tool { main, pitch, amplitude, timing, separation };
    Tool getTool() const noexcept { return tool; }
    void setTool(Tool newTool);

    /** The time grid, in beats - 0.25 is sixteenths - or 0 for none. Counted
        from the start of the audio, at the tempo `tempo` says. */
    void setGrid(double beats);
    double getGrid() const noexcept { return gridBeats; }
    void setTempoSource(std::function<double()> tempo);
    /** `sample` onto the nearest grid line, or as it is with no grid. */
    double snapToGrid(double sample) const;

    // Time -------------------------------------------------------------------
    /** Where a note now starts and ends, its edit applied, in source samples. */
    double getPlacedStart(int index) const;
    double getPlacedEnd(int index) const;
    /** Moves the notes by `samples`, as one step, as far as their neighbours
        let them. */
    void moveNotes(const std::vector<int>& notes, double samples);
    /** Gives a note a new end, as one step, keeping its start. */
    void setNoteEnd(int index, double placedEnd);
    /** Splits a note at `placedSample`, as one step; false if either part
        would be too short to be a note. */
    bool splitNote(int index, double placedSample);
    /** Joins a note with the next, as one step. */
    bool joinNotes(int index);

    // Level ------------------------------------------------------------------
    /** Changes `notes` by `decibels`, as one step, each kept between the
        quietest and the loudest a note can be made. */
    void changeGain(const std::vector<int>& notes, double decibels);
    /** Mutes `notes` - or, when all of them are muted already, brings them
        back - as one step. */
    void toggleMute(const std::vector<int>& notes);
    static constexpr double quietestGain = -36.0;
    static constexpr double loudestGain = 12.0;

    // The macros -------------------------------------------------------------
    /** What the macros work on: the selected notes, or all of them. */
    std::vector<int> macroNotes() const;
    /** Correct pitch, as one step: each pitched one of `notes` moved
        `centre` (0 to 1) of the way onto its note - the nearest semitone, or
        with `toScale` the nearest note of the key - and its drift taken down
        by `drift` (0 to 1). Its vibrato stays. */
    void correctPitch(const std::vector<int>& notes, double centre, double drift, bool toScale);
    /** Quantize time, as one step: each of `notes` started `intensity` (0 to
        1) of the way to the nearest line of a grid `beats` apart, as far as
        its neighbours let it. */
    void quantizeTime(const std::vector<int>& notes, double beats, double intensity);
    /** Leveling, as one step: each of `notes` louder than their average
        brought `loud` (0 to 1) of the way down to it, each quieter `quiet` of
        the way up. Pitch and time are not touched. */
    void levelNotes(const std::vector<int>& notes, double loud, double quiet);

    enum class Macro { correctPitch, quantizeTime, leveling };
    /** Opens a macro's card over the editor; Apply runs it on macroNotes(). */
    void showMacro(Macro macro);
    /** The card open, or null. */
    NoteMacroCard* getMacroCard() const noexcept { return macroCard.get(); }

    // The inspector ----------------------------------------------------------
    /** Its rows: Pitch center, Pitch modulation, Pitch drift, Formant,
        Amplitude, Sibilant. */
    static constexpr int numParameters = 6;
    static constexpr int amplitudeRow = 4;
    /** Whether a row can be changed here yet: the pitch rows and Amplitude. */
    static bool isEditable(int row) noexcept { return (row >= 0 && row <= 2) || row == amplitudeRow; }
    /** A row's bar, which a press or drag sets, and its reset button. Empty
        for a row the inspector has no room for. */
    juce::Rectangle<int> getParameterBar(int row) const;
    juce::Rectangle<int> getParameterReset(int row) const;
    /** Sets a row's value on every selected pitched note, as one step: cents
        off the semitone for Pitch center (-50 to 50), a scale for modulation
        and drift (0 to 2), decibels for Amplitude (on hits too). */
    void setParameter(int row, double value);
    void resetParameter(int row);

    // Selection --------------------------------------------------------------
    const std::vector<int>& getSelection() const noexcept { return selection; }
    void setSelection(std::vector<int> notes);
    /** The note under a point, in this component's coordinates, or -1. */
    int getNoteAt(juce::Point<int> position) const;
    /** Where a note is drawn, in this component's coordinates. */
    juce::Rectangle<float> getNoteArea(int index) const;
    /** "A4 +8 c" for the first selected note, or empty. */
    juce::String getSelectedNoteText() const;
    /** The line along the bottom: how it was read, how many notes, the key. */
    juce::String getStatusText() const;
    /** The info strip as text, "Caption: value" per cell. */
    juce::StringArray getInfoText() const;

    // The view ---------------------------------------------------------------
    /** Source samples across the grid: [first, first + length). */
    double getVisibleStart() const noexcept { return viewStart; }
    double getVisibleLength() const;
    void showRange(double start, double length);
    /** The pitch at the grid's top edge, fractional MIDI. */
    float getTopPitch() const noexcept { return topPitch; }
    /** Puts the playhead where playback is - a page on when it reaches the
        right edge. Run by a timer while playing. */
    void followPlayhead();

    /** "A4", "C#3". */
    static juce::String noteName(int midi);
    /** "+8 c", "−24 c", "±0 c": how far from the nearest note. */
    static juce::String centsText(float pitch);

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseMove(const juce::MouseEvent& event) override;
    void mouseExit(const juce::MouseEvent& event) override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseDoubleClick(const juce::MouseEvent& event) override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    void buttonClicked(juce::Button* button) override;

    // Areas, in this component's coordinates.
    juce::Rectangle<int> getToolbarArea() const;
    juce::Rectangle<int> getInfoArea() const;
    juce::Rectangle<int> getFooterArea() const;
    juce::Rectangle<int> getInspectorArea() const;
    juce::Rectangle<int> getRulerArea() const;
    juce::Rectangle<int> getKeysArea() const;
    juce::Rectangle<int> getGridArea() const;
    juce::Rectangle<int> getOverviewBarArea() const;
    juce::Rectangle<int> getOverviewArea() const;

    double xAtSample(double sample) const;
    double sampleAtX(double x) const;
    float yAtPitch(float pitch) const;
    float pitchAtY(float y) const;
    /** The height of a semitone lane. */
    float laneHeight() const noexcept { return 20.0f; }
    /** The pitch the hits of a drum part are drawn at: the middle of the grid. */
    float percussionPitch() const;
    bool isInScale(int midi) const;

    void drawToolbar(juce::Graphics& g);
    void drawInfoStrip(juce::Graphics& g) const;
    void drawRuler(juce::Graphics& g) const;
    void drawKeys(juce::Graphics& g) const;
    void drawGrid(juce::Graphics& g) const;
    void drawNote(juce::Graphics& g, int index) const;
    void drawOverview(juce::Graphics& g) const;
    void drawInspector(juce::Graphics& g) const;
    void drawFooter(juce::Graphics& g) const;
    void drawPlayhead(juce::Graphics& g) const;
    void drawTimeGrid(juce::Graphics& g) const;

    /** The outline of a note and the pitch curve inside it, moved by `shift`
        semitones from where it was sung. */
    void buildNoteShape(int index, const NoteEdit& edit, juce::Path& outline, juce::Path& curve) const;
    double shiftOf(int index) const;
    NoteEdit editOf(int index) const;
    /** What can be undone: the notes - a split changes them - and their edits. */
    struct Snapshot
    {
        std::vector<NoteMap::Note> notes;
        std::vector<NoteEdit> edits;
    };
    Snapshot snapshot() const;
    /** Makes the edits as they are now a step that can be undone back to
        `before`, and says so - if anything changed. */
    void commitEdits(std::vector<NoteEdit> before, const juce::String& name);
    void commitSnapshot(Snapshot before, const juce::String& name);
    void restoreSnapshot(Snapshot state);
    /** How far `notes` may move, earlier and later, before one of them
        meets a neighbour that is not moving with it, or the edge of what was
        read. */
    juce::Range<double> movableRange(const std::vector<int>& notes, const std::vector<NoteEdit>& from) const;
    /** The shortest a note can be made, and the most it is stretched or squeezed. */
    double shortestNote() const;
    /** A note's edit with its end, or its start, moved to `placed` - as far
        as its neighbours, and how far it can be stretched, let it. */
    NoteEdit withEnd(int index, const std::vector<NoteEdit>& from, double placed) const;
    NoteEdit withStart(int index, const std::vector<NoteEdit>& from, double placed) const;
    /** The note boundary under a point, as the index of the note before it, or -1. */
    int getSeparationAt(juce::Point<int> position) const;
    /** Which part of a note a point is on. */
    enum class Grip { none, body, start, end };
    Grip getGripAt(int index, juce::Point<int> position) const;
    void showGridMenu();
    double gridSamples() const;
    /** "+2 st", "−35 c". */
    static juce::String shiftText(double semitones);
    /** Seconds per ruler step that keeps the labels apart. */
    double rulerStepSeconds() const;

    void clampView();
    void zoomBy(double factor, double anchorX);
    /** Fits the notes' pitches into the grid's height. */
    void centrePitches();
    void moveViewToOverview(int x);
    void showKeyMenu();
    void showDetectionMenu();
    void showKeepMenu();
    void closeMacro();
    /** A grid `beats` apart, in samples, at the tempo. */
    double beatSamples(double beats) const;
    /** The note nearest `pitch`: a semitone, or with `toScale` (and a key) a
        note of the key. */
    double nearestTarget(double pitch, bool toScale) const;
    /** A note's height on the grid, its gain counted. */
    float blobHeight(const NoteMap::Note& note, const NoteEdit& edit) const;
    void togglePlayback();
    void refreshButtons();

    std::unique_ptr<NoteMap> noteMap;
    std::weak_ptr<const juce::AudioBuffer<float>> noteMapFor;
    std::vector<NoteEdit> edits;
    struct Step { Snapshot state; juce::String name; };
    std::vector<Step> undoStack, redoStack;
    /** How many channels the audio read had, for the info strip. */
    int channels = 0;
    /** Set with new notes: the view is placed on them once the grid has a width. */
    bool needsOpeningView = false;
    std::vector<int> selection;
    int hoveredNote = -1;
    int keyTonic = -1;
    bool keyMinor = false;
    Snap snap = Snap::scale;
    Tool tool = Tool::main;
    double gridBeats = 0.0;
    std::function<double()> tempoSource;
    /** Where the pointer is over the grid, for the separation tool's line. */
    juce::Point<int> pointer { -1, -1 };
    NoteKeepChoice keepChoice = NoteKeepChoice::ask;
    std::unique_ptr<NoteMacroCard> macroCard, retiredMacroCard;
    /** The macros' settings, as they were last left. */
    double correctCentre = 0.7, correctDrift = 0.3;
    bool correctToScale = true;
    double quantizeBeats = 0.25, quantizeIntensity = 0.6;
    double levelLoud = 0.4, levelQuiet = 0.4;

    double viewStart = 0.0;
    double samplesPerPixel = 100.0;
    float topPitch = 84.0f;
    double shownPlayhead = -1.0;

    /** `undecided`: a Main tool drag that has not moved far enough yet to say
        whether it is up and down (pitch) or sideways (time). */
    enum class Drag { none, overview, undecided, pitch, time, start, end, modulation, drift, gain, parameter };
    Drag drag = Drag::none;
    double overviewGrabOffset = 0.0;
    /** A pitch drag: the note taken hold of, where, the edits from before it,
        and how far it has moved them. */
    int dragNote = -1;
    int dragStartX = 0;
    int dragStartY = 0;
    bool dragMoved = false;
    /** A click on a note already among several selected: the selection is
        kept for a drag, and narrowed to the note if there was none. */
    bool narrowOnRelease = false;
    std::vector<NoteEdit> editsBeforeDrag;
    double dragShift = 0.0;
    /** The inspector row a drag on it is setting. */
    int dragParameter = -1;
    juce::Rectangle<int> getParameterRow(int row) const;
    /** A row's value from where on its bar `x` is. */
    double parameterAtX(int row, int x) const;
    /** `row` set to `value` on the selected notes, from `from`. */
    void applyParameter(int row, double value, const std::vector<NoteEdit>& from);

    std::function<void(int, int, bool)> playCallback;
    std::function<void()> stopCallback;
    std::function<double()> positionCallback;
    juce::TimedCallback playheadTimer { [this] { followPlayhead(); } };

    using Glyph = EditorStyle::Glyph;
    using Kind = EditorButton::Kind;

    EditorButton playButton { "Play", Kind::chip, Glyph::play };
    EditorButton stopButton { "Stop", Kind::chip, Glyph::stop };
    EditorButton loopButton { "Loop", Kind::chip, Glyph::loop };
    EditorButton backButton { "Waveform", Kind::pill, Glyph::back, "Waveform" };
    EditorButton mainToolButton { "Main tool", Kind::chip, Glyph::mainTool };
    EditorButton pitchToolButton { "Pitch tool", Kind::chip, Glyph::pitchTool };
    EditorButton formantToolButton { "Formant tool", Kind::chip, Glyph::formantTool };
    EditorButton amplitudeToolButton { "Amplitude tool", Kind::chip, Glyph::amplitudeTool };
    EditorButton timingToolButton { "Timing tool", Kind::chip, Glyph::timingTool };
    EditorButton separationToolButton { "Note separation tool", Kind::chip, Glyph::separationTool };
    EditorButton sibilantToolButton { "Sibilant tool", Kind::chip, Glyph::sibilantTool };
    EditorButton correctPitchButton { "Correct pitch", Kind::pill, Glyph::correctPitch, "Correct pitch" };
    EditorButton quantizeButton { "Quantize time", Kind::pill, Glyph::quantizeTime, "Quantize time" };
    EditorButton levelingButton { "Leveling", Kind::pill, Glyph::leveling, "Leveling" };
    EditorButton pianoRollButton { "To piano roll", Kind::pill, Glyph::toNotes, "To piano roll" };
    EditorButton snapOffButton { "Snap off", Kind::pill, Glyph::none, "Off" };
    EditorButton snapChromaticButton { "Snap chromatic", Kind::pill, Glyph::none, "Chromatic" };
    EditorButton snapScaleButton { "Snap scale", Kind::pill, Glyph::none, "Scale" };
    EditorButton snapChordButton { "Snap chord", Kind::pill, Glyph::none, "Chord" };
    EditorButton keyButton { "Key", Kind::dropdown, Glyph::none, "None" };
    EditorButton detectButton { "Detect", Kind::dropdown, Glyph::none, "Melodic" };
    EditorButton gridButton { "Grid", Kind::dropdown, Glyph::none, "1/16" };
    EditorButton undoButton { "Undo", Kind::chip, Glyph::undo };
    EditorButton redoButton { "Redo", Kind::chip, Glyph::redo };
    EditorButton keepButton { "On close", Kind::dropdown, Glyph::none, "Ask" };
    EditorButton snapToNoteButton { "Snap to note", Kind::pill, Glyph::none, "Snap to note" };
    EditorButton resetAllButton { "Reset all", Kind::pill, Glyph::none, "Reset all" };

    juce::Array<EditorButton*> allButtons();
    /** Where the toolbar's captions and separators are drawn. */
    struct Caption { juce::String text; juce::Rectangle<int> area; };
    juce::Array<Caption> captions;
    juce::Array<juce::Rectangle<int>> separators;
    juce::Rectangle<int> snapGroupArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoteEditorView)
};

/** A macro's card: its settings, a little picture of what they do, Cancel
    and Apply. Drawn over the whole editor, which it dims. */
class NoteMacroCard final : public juce::Component
{
public:
    using Macro = NoteEditorView::Macro;

    /** `notesText`: "3 notes", "all notes". `scaleText`: the key the
        Target can snap to, "Scale · A minor" - empty when there is none. */
    NoteMacroCard(Macro macro, const juce::String& notesText, const juce::String& scaleText);

    Macro getMacro() const noexcept { return macro; }

    /** Its sliders, 0 to 1: Pitch center and Pitch drift, Intensity, or
        Even out loud notes and Even out quiet notes. */
    int getNumSliders() const noexcept { return macro == Macro::quantizeTime ? 1 : 2; }
    double getValue(int slider) const;
    void setValue(int slider, double value);
    juce::Rectangle<int> getSliderBar(int slider) const;

    /** Correct pitch: onto the key's notes, or every semitone. */
    bool isToScale() const noexcept { return toScale; }
    void setToScale(bool shouldSnapToScale);
    /** Quantize time: the grid, in beats - 1, 0.5, 0.25 or 0.125. */
    double getGridBeats() const noexcept { return gridBeats; }
    void setGridBeats(double beats);
    juce::Rectangle<int> getCardArea() const;

    std::function<void()> onApply, onCancel;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    juce::Rectangle<int> getPreviewArea() const;
    juce::Rectangle<int> getSliderRow(int slider) const;
    void drawPreview(juce::Graphics& g, juce::Rectangle<float> area) const;
    void refreshButtons();

    Macro macro;
    juce::String notesText, scaleText;
    double values[2] { 0.5, 0.5 };
    bool toScale = true;
    double gridBeats = 0.25;
    int draggedSlider = -1;

    using Kind = EditorButton::Kind;
    EditorButton targetButton { "Target", Kind::dropdown, EditorStyle::Glyph::none, "Chromatic" };
    EditorButton gridButtons[4] { { "1/4", Kind::pill, EditorStyle::Glyph::none, "1/4" },
                                  { "1/8", Kind::pill, EditorStyle::Glyph::none, "1/8" },
                                  { "1/16", Kind::pill, EditorStyle::Glyph::none, "1/16" },
                                  { "1/32", Kind::pill, EditorStyle::Glyph::none, "1/32" } };
    EditorButton cancelButton { "Cancel", Kind::pill, EditorStyle::Glyph::none, "Cancel" };
    EditorButton applyButton { "Apply", Kind::pill, EditorStyle::Glyph::none, "Apply" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoteMacroCard)
};

/** "Detect notes": how the audio is to be read, before the note editor opens
    on it for the first time. Drawn over the whole editor, which it dims. */
class NoteDetectDialog final : public juce::Component
{
public:
    NoteDetectDialog();

    /** The way picked when it opened. */
    void setDetection(NoteDetection detection);
    NoteDetection getDetection() const noexcept { return detection; }
    bool shouldRemember() const noexcept { return remember; }
    void setRemember(bool shouldRememberChoice);
    /** "≈ 4 s for 3:37 of audio". */
    void setEstimate(const juce::String& text);

    /** Analyze: with the way picked and whether to remember it. */
    std::function<void(NoteDetection, bool)> onAnalyse;
    std::function<void()> onCancel;

    juce::Rectangle<int> getCardArea() const;
    juce::Rectangle<int> getOptionArea(int index) const;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& event) override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    juce::Rectangle<int> getRememberArea() const;

    NoteDetection detection = NoteDetection::melodic;
    bool remember = true;
    juce::String estimate;
    EditorButton cancelButton { "Cancel", EditorButton::Kind::pill, EditorStyle::Glyph::none, "Cancel" };
    EditorButton analyseButton { "Analyze", EditorButton::Kind::pill, EditorStyle::Glyph::none, "Analyze" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoteDetectDialog)
};

/** The question asked when a project with note edits still editable is
    closed: one row per track, Keep editable or Apply edits, and whether to
    remember the answers for this project. Content for an AlertWindow. */
class NoteKeepPrompt final : public juce::Component
{
public:
    explicit NoteKeepPrompt(const juce::StringArray& trackNames);

    int getNumRows() const noexcept { return static_cast<int>(rows.size()); }
    /** Keep editable unless Apply edits was picked: the answer that loses nothing. */
    NoteKeepChoice getChoice(int row) const;
    void setChoice(int row, NoteKeepChoice choice);
    bool shouldRemember() const { return remember.getToggleState(); }
    void setRemember(bool shouldRememberChoices) { remember.setToggleState(shouldRememberChoices, juce::dontSendNotification); }

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    struct Row
    {
        juce::String name;
        std::unique_ptr<juce::ToggleButton> keep, apply;
    };

    std::vector<Row> rows;
    juce::ToggleButton remember;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoteKeepPrompt)
};

/** A long reading's progress: a bar, how far, and Cancel. Over the whole
    editor, which it dims. */
class NoteProgressOverlay final : public juce::Component,
                                  private juce::Timer
{
public:
    explicit NoteProgressOverlay(std::function<double()> progress);
    ~NoteProgressOverlay() override;

    void setTitle(const juce::String& text);
    std::function<void()> onCancel;

    double getShownProgress() const noexcept { return shown; }

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override;
    juce::Rectangle<int> getCardArea() const;

    std::function<double()> progressSource;
    double shown = 0.0;
    juce::String title;
    EditorButton cancelButton { "Cancel", EditorButton::Kind::pill, EditorStyle::Glyph::none, "Cancel" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoteProgressOverlay)
};

} // namespace djr
