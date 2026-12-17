#pragma once

#include "AudioEditorStyle.h"

#include "audio/NoteMap.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <vector>

namespace djr
{

/** The note editor: the notes heard in a piece of audio, drawn as blobs on a
    piano grid, each with the pitch it was sung at running through it.

    The DJR Audio Editor shows it in place of the waveform. This step reads and
    shows; it does not change the audio yet - the tools that will are on its
    toolbar, and say so.
*/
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

    /** The outline of a note and the pitch curve inside it. */
    void buildNoteShape(int index, juce::Path& outline, juce::Path& curve) const;
    /** Seconds per ruler step that keeps the labels apart. */
    double rulerStepSeconds() const;

    void clampView();
    void zoomBy(double factor, double anchorX);
    /** Fits the notes' pitches into the grid's height. */
    void centrePitches();
    void moveViewToOverview(int x);
    void showKeyMenu();
    void showDetectionMenu();
    void togglePlayback();
    void refreshButtons();

    std::unique_ptr<NoteMap> noteMap;
    std::weak_ptr<const juce::AudioBuffer<float>> noteMapFor;
    /** How many channels the audio read had, for the info strip. */
    int channels = 0;
    /** Set with new notes: the view is placed on them once the grid has a width. */
    bool needsOpeningView = false;
    std::vector<int> selection;
    int hoveredNote = -1;
    int keyTonic = -1;
    bool keyMinor = false;
    Snap snap = Snap::scale;

    double viewStart = 0.0;
    double samplesPerPixel = 100.0;
    float topPitch = 84.0f;
    double shownPlayhead = -1.0;

    enum class Drag { none, overview };
    Drag drag = Drag::none;
    double overviewGrabOffset = 0.0;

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
    EditorButton snapOffButton { "Snap off", Kind::pill, Glyph::none, "Off" };
    EditorButton snapChromaticButton { "Snap chromatic", Kind::pill, Glyph::none, "Chromatic" };
    EditorButton snapScaleButton { "Snap scale", Kind::pill, Glyph::none, "Scale" };
    EditorButton snapChordButton { "Snap chord", Kind::pill, Glyph::none, "Chord" };
    EditorButton keyButton { "Key", Kind::dropdown, Glyph::none, "None" };
    EditorButton detectButton { "Detect", Kind::dropdown, Glyph::none, "Melodic" };
    EditorButton gridButton { "Grid", Kind::dropdown, Glyph::none, "1/16" };
    EditorButton undoButton { "Undo", Kind::chip, Glyph::undo };
    EditorButton redoButton { "Redo", Kind::chip, Glyph::redo };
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
