#pragma once

#include "AudioEditorStyle.h"
#include "NoteEditorView.h"
#include "UiControls.h"

#include "audio/AudioAnalysis.h"
#include "audio/AudioClip.h"
#include "audio/PeakSummary.h"
#include "audio/SampleTools.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <vector>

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
                               public juce::FileDragAndDropTarget,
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
    void setCaptureState(bool capturing, double seconds, int droppedSamples, bool reachedLimit, bool waiting = false);
    /** Told whenever "Record when" or Append changes: the trigger as 0 now,
        1 on input, 2 on play, and whether a take continues what is there, and its length in seconds
        (0 = as long as allowed). */
    void setCaptureOptionsCallback(std::function<void(int, bool, double)> callback);

    /** Turns on the button that opens an audio file, and says what it drives.
        The panel edits a clip that is already on the timeline and has its own
        file; only the plugin has a reason to go looking for another one.
    */
    void setLoadCallback(std::function<void()> onLoad);
    /** Turns on the button that hands the edited audio back to the timeline. */
    void setSendCallback(std::function<void()> onSend);
    /** Told the notes heard in the audio, to be put in the piano roll: the notes,
        the sample rate they are counted in, and what the audio is called. */
    /** The info strip under the waveform as text, "Caption: value" per cell. */
    juce::StringArray getInfoText() const;
    void setNotesCallback(std::function<void(const std::vector<AudioAnalysis::Note>&, double, const juce::String&)> callback);
    /** Asked to send the marked regions on, to the playlist or to a sampler. */
    void setSendRegionsCallback(std::function<void(bool toSampler)> callback);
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

    /** Turns on the level meter: what is coming in while a capture runs,
        what is going out otherwise, as peak amplitudes since last asked. */
    void setLevelCallback(std::function<std::pair<float, float>()> levels);
    /** Lets the title field rename what is being edited. */
    void setTitleCallback(std::function<void(const juce::String&)> rename);
    /** Lets an audio file dropped on the editor be opened in it. */
    void setFileDropCallback(std::function<void(const juce::File&)> open);
    /** Offers "Set project tempo" with a detected tempo. */
    void setTempoCallback(std::function<void(double)> setTempo);
    /** The rate audio arrives at, for the info strip before there is any. */
    void setIdleSampleRate(double rate);
    /** Where a capture comes from - "Insert 2 - Audio 3" - for the info strip. */
    void setSourceLabel(const juce::String& source);

    /** The last detection, as the info strip and its card show it; empty
        until Detect has found something. */
    juce::String getDetectedTempoText() const { return detectedTempo; }
    juce::String getDetectedKeyText() const { return detectedKey; }
    /** "A3 +14 cents - 220.0 Hz", or empty. */
    juce::String getDetectedPitchText() const
    {
        return detectedPitchNote.isEmpty() ? juce::String() : detectedPitchNote + " " + detectedPitchDetail;
    }

    /** The Detect button: reads the tempo, the key and the pitch out of the
        selection - all of the sample with none - and says so in the header and
        in a card. All three are guesses, and the wording keeps them guesses.
    */
    void detectTempoAndPitch();

    /** The flag button: reads the tempo of the selection - all of the sample
        with none - and marks every beat on the waveform. With markers up and
        nothing selected it takes them away again.
    */
    void detectBeatMarkers();
    /** Where the beats were marked, in source samples; empty once the audio
        has been edited, since the beats no longer sit where they were. */
    std::vector<double> getBeatMarkers() const;
    double getDetectedBpm() const noexcept { return detectedBpm; }

    /** The chords button: reads the chords of the selection - all of the
        sample with none - and flags every place the chord changes, with its
        name. With flags up and nothing selected it takes them away again.
    */
    void detectChordMarkers();
    /** How readily the chords button calls a change: 0 for every shift in
        the notes up to 3 for only the clearest. Right-click the button. */
    int getChordSteadiness() const noexcept { return chordSteadiness; }
    void setChordSteadiness(int level);
    /** Where each chord begins, in source samples, with its name; empty once
        the audio has been edited, as for the beat markers. */
    std::vector<std::pair<double, juce::String>> getChordMarkers() const;

    // The note editor ------------------------------------------------------
    /** The "Edit notes" button: shows the notes of the audio, read now if
        they have not been - after asking how, unless that was remembered.
        Back with the editor's own Waveform button. */
    void openNoteEditor();
    /** Reads the notes of everything the clip plays, `detection`'s way, with
        a progress bar over the editor, then shows them. */
    void startNoteAnalysis(NoteDetection detection);
    bool isNoteEditorShown() const noexcept { return noteEditor != nullptr && noteEditor->isVisible(); }
    void showNoteEditor(bool shouldShow);
    NoteEditorView* getNoteEditor() noexcept { return noteEditor.get(); }
    NoteDetectDialog* getNoteDetectDialog() noexcept { return noteDialog.get(); }
    bool isReadingNotes() const noexcept { return noteJob != nullptr; }
    /** The way of reading chosen with "Remember for this track", if it was. */
    bool isNoteDetectionRemembered() const noexcept { return noteDetectionRemembered; }
    NoteDetection getNoteDetection() const noexcept { return noteDetection; }
    /** Where the note edits are kept: the plugin's, so they outlive this
        window. Until one is given the view keeps its own. */
    void setNoteSession(std::shared_ptr<NoteSession> session);
    const std::shared_ptr<NoteSession>& getNoteSession() const noexcept { return noteSession; }
    /** The tempo the note editor's time grid follows. */
    void setNoteTempoSource(std::function<double()> tempo);

    // FileDragAndDropTarget
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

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
        selectAll, zoomToSelection, play, stop,
        // Tools: on the selection, or all of it. Amplify and noise ask first.
        amplify, fadeIn, fadeOut, declick, removeDc, swapChannels, mono, noise,
        // Ask first, and change the length (stretch) or the pitch.
        stretch, pitchShift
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

    /** Amplify's and Noise's work once their dialog has been answered, for
        a test or a host to call straight: `gainDb` louder (or, below zero,
        quieter); noise peaking at `levelDb` over the selection, or a second
        of it put in at the cursor when nothing is selected. */
    bool amplifyBy(float gainDb);
    bool generateNoise(float levelDb, bool pink);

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
    void buttonStateChanged(juce::Button* button) override;
    /** How long an export of everything, or of the selection, plays for. */
    double getExportSeconds(bool selectionOnly) const;
    /** Closes the export card - later, as it may be its own button asking. */
    void closeExportCard();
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
    bool applyEdit(AudioClip::SampleEdit edit, const AudioClip::EditParams& params = AudioClip::EditParams());
    /** The small dialogs Amplify and Noise ask with. */
    // Noise tools: a gate, a spectral denoise from a profile of the noise alone, and a spectrum.
    void askForGate();
    void askForDenoise();
    void captureNoiseProfile();
    /** Runs `tool` over a copy of the edit range and puts the result back, same length. */
    bool applyBufferTool(const juce::String& name, const std::function<void(juce::AudioBuffer<float>&)>& tool);
    void drawSpectrum(juce::Graphics& g, juce::Rectangle<int> area) const;
    std::vector<float> noiseProfile;
    double noiseProfileRate = 0.0;
    bool spectrumShown = false;
    double lastGateDb = -45.0;
    double lastDenoiseDb = 18.0;
    /** The spectrum drawn last, kept while the audio and the range stay the same. */
    mutable std::vector<float> spectrumCache;
    mutable std::weak_ptr<const juce::AudioBuffer<float>> spectrumFor;
    mutable int spectrumFirst = -1, spectrumLength = -1;
    void askForAmplify();
    void askForStretch();
    void askForPitch();
    /** Replaces the edit range with its stretched or pitch-shifted self. */
    void applyTimeTool(bool pitch, double amount);
    double lastStretchPercent = 200.0;
    double lastPitchSemitones = 2.0;
    void askForNoise();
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
    void drawToolbar(juce::Graphics& g) const;
    void drawInfoStrip(juce::Graphics& g) const;
    void drawChannelLabels(juce::Graphics& g) const;
    void drawNotice(juce::Graphics& g) const;
    void drawBottomBar(juce::Graphics& g) const;
    void drawOverview(juce::Graphics& g, juce::Rectangle<int> area) const;
    void drawMeter(juce::Graphics& g) const;
    void drawFadePreview(juce::Graphics& g, juce::Rectangle<int> area) const;
    juce::String formatPosition(double samples) const;
    /** m:ss.t for a running capture. */
    static juce::String formatSeconds(double seconds, int decimals);
    bool showSamplesInInfo = false;
    /** The width resized() last laid out for. */
    int laidOutWidth = 0;
    /** The info strip's cells as they are drawn: a caption, a value, an accent. */
    struct InfoCell { juce::String caption, value; bool accent = false; };
    /** Whether the tempo, key and pitch found last were found in the audio on
        screen now - another file loaded since makes them someone else's. */
    bool detectionCurrent() const;
    juce::Array<InfoCell> getInfoCells() const;
    /** "24-bit - Stereo": the depth when the file behind the clip says it. */
    juce::String getFormatText() const;
    juce::Rectangle<int> getInfoArea() const;
    juce::Rectangle<int> getBottomBarArea() const;
    juce::Rectangle<int> getOverviewArea() const;
    juce::Rectangle<int> getRulerArea() const;
    /** The separators drawn between the toolbar's groups, and its divider. */
    juce::Array<juce::Rectangle<int>> separators;
    juce::Rectangle<int> meterArea;
    /** Where on the overview a press began, and what it took hold of. */
    double overviewGrabOffset = 0.0;
    void moveViewToOverview(int x);
    void hideDetectCard();
    void layoutDetectCard();
public:
    /** A named stretch of the audio, in source samples: a slice of a loop, a
        take, a part to send somewhere on its own. */
    struct Region
    {
        double start = 0.0;
        double end = 0.0;
        juce::String name;
    };

    /** The regions marked on the audio now on screen, in order. */
    std::vector<Region> getRegions() const;

    /** What the detectors found about the audio on screen - beats, chords and
        the tempo, key and pitch in the strip - as XML, or null when there is
        nothing current to keep. Parts that belong to audio since edited are
        left out: they would point at places that no longer mean anything.
    */
    std::unique_ptr<juce::XmlElement> exportMarks();
    /** Puts back what exportMarks wrote, onto the audio now on screen. */
    void importMarks(const juce::XmlElement& marks);

private:
    // Envelope: volume and pan curves drawn over the waveform, applied as one edit.
    /** 0 off, 1 volume, 2 pan. */
    int envelopeMode = 0;
    SampleTools::Envelope envelopeVolume, envelopePan;
    /** The stretch the curves span, fixed when the mode was entered. */
    int envelopeFirst = 0, envelopeLength = 0;
    int envelopeDragIndex = -1;
    void setEnvelopeMode(int mode);
    void applyEnvelopeCurves();
    SampleTools::Envelope& envelopeCurve() noexcept { return envelopeMode == 2 ? envelopePan : envelopeVolume; }
    const SampleTools::Envelope& envelopeCurve() const noexcept { return envelopeMode == 2 ? envelopePan : envelopeVolume; }
    float envelopeNeutral() const noexcept { return envelopeMode == 2 ? 0.0f : 1.0f; }
    juce::Point<float> envelopeToScreen(double position, float value) const;
    void screenToEnvelope(juce::Point<int> where, double& position, float& value) const;
    void pressEnvelope(const juce::MouseEvent& event);
    void dragEnvelope(const juce::MouseEvent& event);
    void drawEnvelope(juce::Graphics& g, juce::Rectangle<int> area) const;
    // Regions: marked by hand from a selection, or cut by Slice at the onsets.
    std::vector<Region> regions;
    std::weak_ptr<const juce::AudioBuffer<float>> regionsFor;
    /** How readily Slice takes a soft hit: 0 only the plain ones to 3 nearly all. */
    int sliceSensitivity = 1;
    bool regionsCurrent() const;
    std::function<void(const std::vector<AudioAnalysis::Note>&, double, const juce::String&)> notesCallback;
    /** The note editor's "To piano roll": its notes, as edited, into a new piano roll track. */
    void sendNotesToPianoRoll();
    std::function<void(bool)> sendRegionsCallback;
    void addRegionFromSelection();
    void sliceAudio();
    void deleteRegion(size_t index);
    void renameRegion(size_t index);
    void drawRegions(juce::Graphics& g, juce::Rectangle<int> area) const;
    /** The region whose strip is under the point, or -1. */
    int regionStripAt(juce::Point<int> where) const;
    bool pressRegion(const juce::MouseEvent& event);
    bool beatMarkersCurrent() const;
    void clearBeatMarkers();
    void drawBeatMarkers(juce::Graphics& g, juce::Rectangle<int> area) const;
    bool chordMarkersCurrent() const;
    void clearChordMarkers();
    void drawChordMarkers(juce::Graphics& g, juce::Rectangle<int> area) const;
    /** Opens the export card: range, format, depth, rate, then the file. */
    void exportSample();
    /** Writes the export card's choices out. Empty on success. */
    juce::String writeExport();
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
    /** Repaints the few pixels a playhead at `sample` covers, its ruler marker too. */
    void repaintPlayheadStrip(double sample);

    std::function<AudioClip*()> clipSource;
    juce::String emptyMessage { TRANS("Double click an audio clip in the playlist to edit its samples.") };
    AudioClip* clip = nullptr;
    juce::String clipTitle;
    /** The clip's audio summarised in blocks, for drawing it zoomed out:
        brought up to date at the top of paint(), read by what it draws.
    */
    PeakSummary peaks;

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
    enum class DragMode { none, select, pan, startEdge, endEdge, overview };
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

    using Glyph = EditorStyle::Glyph;
    using Kind = EditorButton::Kind;

    EditorButton recordButton { "Record", Kind::record };
    EditorButton modeButton { "Record when", Kind::dropdown, Glyph::none, "Now" };
    EditorButton lengthButton { "Length", Kind::dropdown, Glyph::none, "Max" };
    EditorButton appendButton { "Append", Kind::pill, Glyph::none, "Append" };
    EditorButton clearButton { "Clear", Kind::pill, Glyph::none, "Clear" };
    EditorButton loadButton { "Load", Kind::pill, Glyph::load, juce::String::fromUTF8("Load\xe2\x80\xa6") };
    EditorButton exportButton { "Export", Kind::pill, Glyph::exportFile, juce::String::fromUTF8("Export\xe2\x80\xa6") };
    EditorButton sendButton { "To playlist", Kind::pill, Glyph::send, "To playlist" };
    EditorButton playButton { "Play", Kind::chip, Glyph::play };
    EditorButton stopButton { "Stop", Kind::chip, Glyph::stop };
    EditorButton loopButton { "Loop selection", Kind::chip, Glyph::loop };
    EditorButton undoButton { "Undo", Kind::chip, Glyph::undo };
    EditorButton redoButton { "Redo", Kind::chip, Glyph::redo };
    EditorButton cutButton { "Cut", Kind::chip, Glyph::cut };
    EditorButton copyButton { "Copy", Kind::chip, Glyph::copy };
    EditorButton pasteButton { "Paste", Kind::chip, Glyph::paste };
    EditorButton deleteButton { "Delete", Kind::chip, Glyph::remove };
    EditorButton trimButton { "Trim", Kind::chip, Glyph::trim };
    EditorButton silenceButton { "Silence", Kind::chip, Glyph::silence };
    EditorButton insertSilenceButton { "Insert silence", Kind::chip, Glyph::insertSilence };
    EditorButton dcButton { "Center", Kind::chip, Glyph::dcCenter };
    EditorButton noiseButton { "Noise", Kind::chip, Glyph::noise };
    EditorButton gateButton { "Gate", Kind::chip, Glyph::gate };
    EditorButton denoiseButton { "Denoise", Kind::chip, Glyph::denoise };
    EditorButton profileButton { "Noise profile", Kind::chip, Glyph::noiseProfile };
    EditorButton spectrumButton { "Spectrum", Kind::chip, Glyph::spectrum };
    EditorButton editNotesButton { "Edit notes", Kind::pill, Glyph::editNotes, "Edit notes" };
    EditorButton regionButton { "Region", Kind::chip, Glyph::region };
    EditorButton sliceButton { "Slice", Kind::chip, Glyph::slice };
    EditorButton envelopeButton { "Envelope", Kind::chip, Glyph::envelope };
    EditorButton envelopeApplyButton { "Apply", Kind::pill, Glyph::none, "Apply" };
    EditorButton envelopeCancelButton { "Cancel", Kind::pill, Glyph::none, "Cancel" };
    EditorButton detectButton { "Detect", Kind::pill, Glyph::detect, "Detect" };
    EditorButton beatsButton { "Beat markers", Kind::chip, Glyph::flag };
    EditorButton chordsButton { "Chord markers", Kind::chip, Glyph::chords };
    EditorButton normaliseButton { "Normalize", Kind::chip, Glyph::normalise };
    EditorButton amplifyButton { "Gain", Kind::chip, Glyph::gain };
    EditorButton reverseButton { "Reverse", Kind::chip, Glyph::reverse };
    EditorButton fadeInButton { "Fade in", Kind::chip, Glyph::fadeIn };
    EditorButton fadeOutButton { "Fade out", Kind::chip, Glyph::fadeOut };
    EditorButton pitchButton { "Pitch shift", Kind::chip, Glyph::pitchShift };
    EditorButton stretchButton { "Time stretch", Kind::chip, Glyph::timeStretch };
    EditorButton swapButton { "Swap channels", Kind::chip, Glyph::swapChannels };
    EditorButton monoButton { "Mix to mono", Kind::chip, Glyph::mono };
    EditorButton declickButton { "Declick", Kind::chip, Glyph::declick };
    EditorButton snapButton { "Snap to zero crossings", Kind::chip, Glyph::snap };
    EditorButton zoomSelectionButton { "Zoom to selection", Kind::chip, Glyph::zoomSelection };
    EditorButton zoomOutButton { "Zoom out", Kind::chip, Glyph::zoomOut };
    EditorButton zoomInButton { "Zoom in", Kind::chip, Glyph::zoomIn };
    EditorButton fitButton { "Fit", Kind::pill, Glyph::none, "Fit" };
    /** What the title field holds; renames on Return or on leaving it. */
    juce::TextEditor titleField;
    class DetectCard;
    std::unique_ptr<DetectCard> detectCard;
    class ExportCard;
    std::unique_ptr<ExportCard> exportCard;

    std::unique_ptr<NoteEditorView> noteEditor;
    std::unique_ptr<NoteDetectDialog> noteDialog;
    std::unique_ptr<NoteProgressOverlay> noteProgress;
    std::unique_ptr<NoteAnalysisJob> noteJob;
    NoteDetection noteDetection = NoteDetection::melodic;
    bool noteDetectionRemembered = false;
    std::shared_ptr<NoteSession> noteSession = std::make_shared<NoteSession>();
    std::function<double()> noteTempoSource;
    /** Set while a render of the note edits is being put into the clip: the
        clip changes, and the note editor is not to take that as someone
        else's edit. */
    bool applyingNoteEdits = false;
    void closeNoteDialog();
    NoteEditorView& getOrMakeNoteEditor();
    /** The session's notes and edits into the note editor, shown. */
    void showNoteSession();
    /** Renders the note editor's edits from the audio as it was sung and puts
        the result into the clip, as an edit. */
    bool renderNoteEdits();
    /** "Apply edits now": the edits become the audio and the note editor
        closes; the notes are read afresh next time. */
    void applyNoteEditsNow();
    void finishNoteAnalysis(std::unique_ptr<NoteMap> map, std::weak_ptr<const juce::AudioBuffer<float>> readFrom);
    /** Leaves the note editor when the audio it shows is no longer the audio
        being edited: an edit, an undo, a new take. */
    void checkNoteEditorStillCurrent();
    /** "≈ 4 s for 3:37 of audio", from reading a moment of it. */
    juce::String estimateNoteReading(int first, int length) const;

    /** Every button the view owns, for wiring them up in one go. */
    juce::Array<juce::Button*> allButtons() ;

    std::function<std::pair<float, float>()> levelCallback;
    std::function<void(const juce::String&)> titleCallback;
    std::function<void(const juce::File&)> fileDropCallback;
    std::function<void(double)> tempoCallback;
    double idleSampleRate = 0.0;
    juce::String sourceLabel;
    /** Meter positions, smoothed, and the peak they last showed in dB. */
    float meterLeft = 0.0f, meterRight = 0.0f;
    juce::TimedCallback meterTimer { [this] { pollLevels(); } };
    void pollLevels();
    juce::String detectedTempo, detectedKey, detectedPitchNote, detectedPitchDetail;
    double detectedBpm = 0.0;
    /** The audio the tempo, key and pitch above were read from. */
    std::weak_ptr<const juce::AudioBuffer<float>> detectedFor;
    /** The beats the flag marked, in source samples, and the audio they were
        read from: edit the audio and its buffer is replaced, which is how the
        markers know to go. Weak, so a marked buffer is not kept alive by it.
    */
    std::vector<double> beatMarkers;
    std::weak_ptr<const juce::AudioBuffer<float>> beatMarkersFor;
    /** The same for the chords: where each begins, in source samples, and how
        long it lasts, with its name. */
    struct ChordMarker
    {
        double start = 0.0;
        double length = 0.0;
        juce::String name;
    };
    std::vector<ChordMarker> chordMarkers;
    int chordSteadiness = 1;
    bool readChordsAgain = false;
    std::weak_ptr<const juce::AudioBuffer<float>> chordMarkersFor;
    /** The bit depth of the file behind the clip, read once per file. */
    mutable juce::String formatFileRead;
    mutable int formatBits = 0;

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
    bool captureWaiting = false;
    int recordWhen = 0;
    int takeLengthChoice = 0;
    void showLengthMenu();
    static double takeLengthSeconds(int choice);
    std::function<void(int, bool, double)> captureOptionsCallback;
    void showRecordWhenMenu();
    void announceCaptureOptions();
    double captureSeconds = 0.0;
    int captureDropped = 0;
    bool captureLimitReached = false;
    juce::String notice;

    std::function<void(const juce::String&)> editCallback;
    std::function<void(const juce::String&)> beforeEditCallback;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SampleEditorView)
};

} // namespace djr
