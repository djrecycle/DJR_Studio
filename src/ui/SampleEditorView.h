#pragma once

#include "UiControls.h"
#include "ZoomScrollBar.h"

#include "audio/AudioClip.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>

namespace djr
{

/** The sample editor: DJR Audio Editor's window, and the Sample Editor panel.

    A selection dragged over the waveform is what the edits work on - cut,
    copy, paste, delete, trim to it, silence it, insert silence, normalise and
    reverse - and what Play plays (round and round with Loop). With nothing
    selected they take the whole part the clip plays, and a click leaves a
    cursor where a paste goes in. Edges snap to zero crossings unless told not
    to, so a cut does not click. A zoom goes down to one sample per pixel and
    past it, where the samples are drawn as the points they are.
*/
class SampleEditorView final : public juce::Component,
                               private juce::Button::Listener,
                               private juce::Timer
{
public:
    SampleEditorView();
    ~SampleEditorView() override;

    /** Shows whichever clip `source` answers with.

        A function rather than a pointer on purpose. Undo replaces a track's
        whole clip list, and deleting a clip frees it - a pointer kept here
        would outlive either one. Asking again costs a lookup and cannot dangle.
    */
    void setClipSource(std::function<AudioClip*()> source, const juce::String& title);
    /** Redraws from the clip as it now stands, after an edit made elsewhere. */
    void refresh();
    /** Fits the whole sample across the view.

        A capture calls this while the audio is still arriving, so the waveform
        stays whole as it grows - the same thing the eye expects a recorder to
        do. Once it stops, the zoom belongs to whoever is reading it.
    */
    void zoomToWholeSample();

    /** A line in the header for the outcome of something the reader just did -
        an export written, or the reason it was not.

        Kept until something replaces it rather than timed out: a message that
        vanishes on its own is one the reader can miss entirely.
    */
    void setNotice(const juce::String& text);

    /** What is drawn when there is no clip. The panel is opened by double
        clicking a clip, the editor plugin is not, so the same view has two
        different true things to say about why it is empty.
    */
    void setEmptyMessage(const juce::String& message);

    /** What writes the exported file, and where the chooser starts looking.
        Both come from the host: it owns the formats and it knows the project.
    */
    void setExportContext(juce::AudioFormatManager* formats, juce::File defaultFolder);
    /** Called after an export, with the file written or an empty file and the
        reason it failed.
    */
    void setExportCallback(std::function<void(const juce::File&, const juce::String&)> callback);

    /** Turns on the capture controls and says what they drive.

        Only the editor plugin has audio passing through it to capture; the
        panel is opened on a clip that is already in memory and has nothing to
        record, so it never asks for these and never shows them.
    */
    void setCaptureCallbacks(std::function<void()> onToggleCapture,
                             std::function<void()> onClearCapture);
    /** What the capture is doing, for the header. Pushed in rather than polled
        so the view keeps knowing nothing about what is behind it.
    */
    void setCaptureState(bool capturing, double seconds, int droppedSamples, bool reachedLimit);

    /** Turns on the button that opens an audio file, and says what it drives.
        The panel edits a clip that is already on the timeline and has its own
        file; only the plugin has a reason to go looking for another one.
    */
    void setLoadCallback(std::function<void()> onLoad);
    /** Turns on the button that hands the edited audio back to the timeline. */
    void setSendCallback(std::function<void()> onSend);
    /** Where a drag off that button was let go, in screen coordinates.

        Clicking sends the audio where the host decides; dragging lets the
        reader aim it at a track and a bar themselves. The desktop's own file
        drag is not used for this: source and target are two windows of one
        process, and the drop never finds its way back.
    */
    void setDropAtCallback(std::function<void(juce::Point<int>)> onDropAt);
    /** What the header calls the audio, when that is not the clip's own name. */
    void setTitle(const juce::String& title);

    /** Called after an edit, with a name for the undo step. */
    void setEditCallback(std::function<void(const juce::String&)> callback);
    /** Called before an edit, so the host can snapshot for undo. */
    void setBeforeEditCallback(std::function<void(const juce::String&)> callback);

    /** Turns on Play, Loop and Stop: `play` plays source samples from the
        first up to the second, round again with the flag; `position` says
        where it is (below 0 when stopped), for the playhead. */
    void setPlaybackCallbacks(std::function<void(int, int, bool)> play,
                              std::function<void()> stop,
                              std::function<double()> position);
    /** Turns on Undo and Redo (Ctrl+Z, Ctrl+Y) for a host with its own steps -
        the plugin. The panel's edits are undone by the app's Undo. */
    void setUndoCallbacks(std::function<void()> undo, std::function<void()> redo,
                          std::function<bool()> canUndo, std::function<bool()> canRedo);
    /** Where a cut, paste or inserted silence writes the audio it made, so a
        clip on the timeline has a file that holds it. Unset, the host keeps
        the audio itself - the plugin saves its own. */
    void setBakeFolder(const juce::File& folder);

    // Selection --------------------------------------------------------------
    /** What an edit works on: source samples [start, end), inside the part
        the clip plays. Empty (start == end) when only the cursor is set. */
    int getSelectionStart() const noexcept { return selectionStart; }
    int getSelectionEnd() const noexcept { return selectionEnd; }
    bool hasSelection() const noexcept { return selectionEnd > selectionStart; }
    /** Where a paste or an inserted silence goes when nothing is selected. */
    int getCursor() const noexcept { return cursor; }
    /** Selects [start, end) - snapped, if snapping is on - or sets the cursor
        when they are the same. */
    void setSelection(int start, int end);
    void setSnapToZeroCrossings(bool shouldSnap);
    bool isSnappingToZeroCrossings() const noexcept { return snapToZero; }
    /** The nearest zero crossing to `sample` within a few milliseconds, or
        `sample` itself when there is none that near. */
    int nearestZeroCrossing(int sample) const;

    enum class Command
    {
        cut, copy, paste, remove, trim, silence, insertSilence, normalise, reverse,
        selectAll, zoomToSelection, play, stop
    };
    /** Does `command` as its button or key would. False when it had nothing
        to do - nothing selected to cut, nothing copied to paste. */
    bool perform(Command command);
    /** Whether perform(command) would do something. */
    bool canPerform(Command command) const;
    /** Reads where playback is and moves the playhead there - a page on,
        when it reaches the window's edge, so it is never playing off screen.
        Run by a timer while playing; public so it can be driven by hand. */
    void followPlayhead();
    /** The source samples on screen: [first, first + count). */
    double getVisibleStart() const noexcept { return viewStartSample; }
    double getVisibleLength() const;

    /** What Copy and Cut last kept: shared by every editor window. */
    static const juce::AudioBuffer<float>& getClipboard();
    static double getClipboardSampleRate();

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseDoubleClick(const juce::MouseEvent& event) override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    void buttonClicked(juce::Button* button) override;
    /** Follows a drag off the send button and hands over where it ended. */
    void handleSendButtonDrag(const juce::MouseEvent& event);
    /** Ends the drag at `screenPosition` - once, whichever noticed first. */
    void finishSendDrag(juce::Point<int> screenPosition);
    /** Watches for the button being let go.

        A release outside this window does not always come back as a mouseUp:
        the pointer is over another window by then, and which one gets the
        event is the desktop's business. Asking the mouse itself is the one
        answer that does not depend on that.
    */
    void timerCallback() override;
    bool applyEdit(AudioClip::SampleEdit edit);
    /** A splice under `name`: snapshot, splice, write the audio out if there
        is a folder for it, tell the host. */
    bool applySplice(const juce::String& name, int first, int numToRemove, const juce::AudioBuffer<float>* insert, int numToInsert);
    /** The part an edit takes: the selection, or everything played. */
    void getEditRange(int& first, int& length) const;
    void getPlayedRegion(int& first, int& end) const;
    /** Keeps the selection and the cursor inside the played region. */
    void clampSelection();
    int snapped(int sample) const;
    void refreshButtons();
    void drawSelection(juce::Graphics& g, juce::Rectangle<int> area) const;
    void drawInfoLine(juce::Graphics& g, juce::Rectangle<int> area) const;
    juce::String formatPosition(double samples) const;
    bool showSamplesInInfo = false;
    /** Where the first row's buttons end and the title may start. */
    int titleLeft = 0;
    juce::Rectangle<int> getInfoArea() const;
    /** Asks where to write, then writes the played region there. */
    void exportSample();
    /** Reads a tempo and a pitch out of what is on screen and says so in the
        header. Both are guesses, and the wording keeps them guesses.
    */
    void detectTempoAndPitch();
    /** Writes `file`, picking the format from its extension. Empty on success,
        otherwise why it failed.
    */
    juce::String writeSampleTo(const juce::File& file);

    /** Where the waveform is drawn, below the header and the ruler. */
    juce::Rectangle<int> getWaveformArea() const;
    /** One channel's lane inside the waveform area. */
    juce::Rectangle<int> getChannelLane(int channel, int numChannels) const;
    void drawChannel(juce::Graphics& g, int channel, juce::Rectangle<int> lane) const;
    void drawRuler(juce::Graphics& g, juce::Rectangle<int> area) const;
    void drawEmptyState(juce::Graphics& g) const;
    /** The capture's state as one line, or empty when there is nothing to say. */
    juce::String getCaptureStatusText() const;

    /** Fits the whole source across the view, which is where it starts. */
    void zoomToFit();
    /** Pushes the view's position into the bar. */
    void refreshScrollBar();
    /** Applies what the bar was dragged to. */
    void applyViewRange(double start, double size);
    /** Multiplies the zoom, keeping whatever is under `anchorX` where it is -
        otherwise zooming in on a detail loses the detail.
    */
    void zoomBy(double factor, int anchorX);
    void scrollBy(int pixels);
    /** Keeps the view inside the audio after a zoom or a scroll. */
    void clampView();
    /** Samples per pixel at the fit-the-window zoom, the floor for zooming out. */
    double getFitSamplesPerPixel() const;
    int getTotalSamples() const;
    /** Source sample under a pixel, and the pixel a sample sits at. */
    double sampleAtX(int x) const;
    double xAtSample(double sample) const;

    /** Looks the clip up again. Called at the top of anything that uses it, so
        the pointer below is never older than the call it is used in.
    */
    void refreshClipPointer();

    std::function<AudioClip*()> clipSource;
    juce::String emptyMessage { TRANS("Double click an audio clip in the playlist to edit its samples.") };
    AudioClip* clip = nullptr;
    juce::String clipTitle;

    /** How much of the source one pixel covers. Below 1 the drawing switches
        from a peak envelope to the samples themselves.
    */
    double samplesPerPixel = 1.0;
    /** Leftmost source sample on screen, as a double so a zoomed-in view does
        not jitter by a whole sample every time it is scrolled.
    */
    double viewStartSample = 0.0;
    int dragStartX = 0;
    double dragStartSample = 0.0;
    enum class DragMode { none, select, pan, startEdge, endEdge };
    DragMode dragMode = DragMode::none;
    int selectionStart = 0, selectionEnd = 0, cursor = 0;
    int dragAnchor = 0;
    bool snapToZero = true;
    juce::File bakeFolder;
    std::function<void(int, int, bool)> playCallback;
    std::function<void()> stopCallback;
    std::function<double()> positionCallback;
    std::function<void()> undoCallback, redoCallback;
    std::function<bool()> canUndoCallback, canRedoCallback;
    double shownPlayhead = -1.0;
    /** Moves the playhead along while something plays. */
    juce::TimedCallback playheadTimer { [this] { followPlayhead(); } };

    /** Where in the sample the view is, and how much of it is showing. The
        same control the playlist and the piano roll use.
    */
    ZoomScrollBar horizontalBar { ZoomScrollBar::Orientation::horizontal };

    PillButton recordButton { "Record", Icon::record };
    PillButton clearButton { "Clear" };
    PillButton loadButton { "Load...", Icon::folder };
    PillButton sendButton { "To playlist", Icon::chevronRight };
    IconChipButton playButton { "Play the selection, or from the cursor (Space)", Icon::play };
    IconChipButton loopButton { "Loop: play the selection round and round", Icon::loop };
    IconChipButton stopButton { "Stop", Icon::stop };
    IconChipButton undoButton { "Undo (Ctrl+Z)", Icon::undo };
    IconChipButton redoButton { "Redo (Ctrl+Y)", Icon::redo };
    IconChipButton cutButton { "Cut (Ctrl+X)", Icon::cut };
    IconChipButton copyButton { "Copy (Ctrl+C)", Icon::copy };
    IconChipButton pasteButton { "Paste (Ctrl+V)", Icon::paste };
    IconChipButton deleteButton { "Delete (Del)", Icon::trash };
    IconChipButton trimButton { "Trim (Ctrl+Del)", Icon::trim };
    IconChipButton silenceButton { "Silence (Shift+Del)", Icon::speakerMute };
    IconChipButton insertSilenceButton { "Insert silence (Ins)", Icon::insertSilence };
    IconChipButton snapButton { "Snap the selection's edges to zero crossings, so cuts do not click", Icon::magnet };
    IconChipButton zoomSelectionButton { "Zoom to the selection", Icon::zoomSelection };
    PillButton detectButton { "Detect", Icon::search };
    IconChipButton normaliseButton { "Normalize", Icon::normalise };
    IconChipButton reverseButton { "Reverse", Icon::reverse };
    IconChipButton zoomInButton { "Zoom in", Icon::zoom };
    IconChipButton zoomOutButton { "Zoom out", Icon::zoom };
    PillButton fitButton { "Fit" };
    PillButton exportButton { "Export...", Icon::folder };

    juce::AudioFormatManager* exportFormats = nullptr;
    /** Where the last export actually landed, which is not always where it was
        asked to: an unwritable extension is turned into a wav.
    */
    juce::File exportedFile;
    juce::File exportFolder;
    /** Kept alive while the chooser is on screen; it runs asynchronously. */
    std::unique_ptr<juce::FileChooser> exportChooser;
    std::function<void(const juce::File&, const juce::String&)> exportCallback;

    std::function<void()> captureCallback;
    std::function<void()> clearCaptureCallback;
    std::function<void()> loadCallback;
    std::function<void()> sendCallback;
    std::function<void(juce::Point<int>)> dropAtCallback;
    /** Whether the pointer has moved far enough off the button for this to be
        a drag rather than a click that wobbled.
    */
    bool draggingToDrop = false;
    bool captureControlsVisible = false;
    bool captureActive = false;
    double captureSeconds = 0.0;
    int captureDropped = 0;
    bool captureLimitReached = false;
    juce::String notice;

    std::function<void(const juce::String&)> editCallback;
    std::function<void(const juce::String&)> beforeEditCallback;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SampleEditorView)
};

} // namespace djr
