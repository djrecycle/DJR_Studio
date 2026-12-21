#include "NoteEditorView.h"

#include <algorithm>
#include <cmath>

namespace djr
{

namespace
{
    namespace Style = EditorStyle;

    // The editor's frame, in the design's pixels.
    constexpr int toolbarPad = 10;
    constexpr int toolbarSidePad = 14;
    constexpr int rowHeight = 30;
    constexpr int rowGap = 6;
    constexpr int toolbarHeight = toolbarPad + 2 * rowHeight + rowGap + toolbarPad + 1;
    constexpr int infoHeight = 33;
    constexpr int footerHeight = 22;
    constexpr int inspectorWidth = 220;
    constexpr int rulerHeight = 22;
    constexpr int keysWidth = 52;
    constexpr int overviewBarHeight = 43;

    /** The grid's lowest and highest notes: a piano's. */
    constexpr float lowestPitch = 21.0f;
    constexpr float highestPitch = 108.0f;
    /** How long the grid shows when the notes are first opened: a phrase or
        two, wide enough to read a blob's curve. */
    constexpr double openingSeconds = 12.0;
    /** How close the zoom goes: two milliseconds a pixel. */
    constexpr double finestSecondsPerPixel = 0.002;
    /** Cents off the note before a blob counts as not on it. */
    constexpr float offPitchCents = 15.0f;

    // The design's colours that the waveform editor has no name for.
    const juce::Colour laneInScale { 0xff26282c };
    const juce::Colour laneOutOfScale { 0xff1d1e21 };
    const juce::Colour laneLine { 0xff2a2c31 };
    const juce::Colour laneLineC { 0xff3a3f48 };
    const juce::Colour gridMajor { 0xff3a3e46 };
    const juce::Colour gridMinor { 0xff2a2c31 };
    const juce::Colour whiteKey { 0xffc9ced6 };
    const juce::Colour blackKey { 0xff2a2d33 };
    const juce::Colour keyInk { 0xff1f2022 };
    const juce::Colour keyLabel { 0xff8b919b };
    const juce::Colour blobFill { 0xffa9b4c7 };
    const juce::Colour blobHover { 0xffbcc6d6 };
    const juce::Colour blobCurve { 0xff2b2f36 };
    const juce::Colour panel { 0xff1f2022 };
    const juce::Colour footer { 0xff1c1c1c };
    const juce::Colour barTrack { 0xff2d3139 };
    const juce::Colour dim { 0xb80e0f11 };
    const juce::Colour card { 0xff232529 };
    const juce::Colour cardBorder { 0xff3a3f48 };
    const juce::Colour subtle { 0xffa3a9b3 };

    const juce::String dot = juce::String::fromUTF8(" \xc2\xb7 ");
    const juce::String minus = juce::String::fromUTF8("\xe2\x88\x92");
    /** The Amplitude bar: this many decibels either side of as sung. */
    constexpr double amplitudeBarRange = 12.0;

    /** "+3.0 dB", "−2.5 dB", "0.0 dB". */
    juce::String gainText(double decibels)
    {
        if (std::abs(decibels) < 0.05)
            return "0.0 dB";

        return (decibels > 0.0 ? juce::String("+") : minus) + juce::String(std::abs(decibels), 1) + " dB";
    }

    bool isBlackKey(int midi)
    {
        const auto pitchClass = ((midi % 12) + 12) % 12;
        return pitchClass == 1 || pitchClass == 3 || pitchClass == 6 || pitchClass == 8 || pitchClass == 10;
    }

    juce::String keyName(int tonic, bool minor)
    {
        if (tonic < 0)
            return TRANS("None");

        static const char* names[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        return juce::String(names[tonic % 12]) + (minor ? TRANS(" minor") : TRANS(" major"));
    }

    juce::String formatTime(double seconds)
    {
        const auto total = juce::jmax(0.0, seconds);
        const auto minutes = static_cast<int>(total / 60.0);
        const auto rest = total - minutes * 60.0;
        return juce::String(minutes) + ":" + juce::String(rest, 3).paddedLeft('0', 6);
    }

    /** "48 000": thousands set apart by a thin space, as the design writes them. */
    juce::String grouped(int value)
    {
        const auto digits = juce::String(std::abs(value));
        juce::String out;

        for (int i = 0; i < digits.length(); ++i)
        {
            if (i > 0 && (digits.length() - i) % 3 == 0)
                out << juce::String::fromUTF8("\xe2\x80\x89");

            out << digits[i];
        }

        return out;
    }

    void fillCard(juce::Graphics& g, juce::Rectangle<float> area, float radius)
    {
        juce::Path shape;
        shape.addRoundedRectangle(area, radius);
        juce::DropShadow(juce::Colours::black.withAlpha(0.55f), 40, { 0, 18 }).drawForPath(g, shape);
        g.setColour(card);
        g.fillPath(shape);
        g.setColour(cardBorder);
        g.strokePath(shape, juce::PathStrokeType(1.0f));
    }
}

//==============================================================================
NoteEditorView::NoteEditorView()
{
    const auto tip = [] (EditorButton& button, const juce::String& what, const juce::String& key = {})
    {
        button.setTooltip(key.isNotEmpty() ? what + dot + key : what);
    };
    const auto later = TRANS(" (comes in a later step)");

    tip(playButton, TRANS("Play from the selected note, or from the left of the view"), "Space");
    tip(stopButton, TRANS("Stop"));
    tip(loopButton, TRANS("Loop the selected notes"));
    tip(backButton, TRANS("Back to the waveform"));
    tip(mainToolButton, TRANS("Main tool: drag a note up or down for its pitch, sideways for its time, its ends for its length; double-click snaps it onto its note"), "1");
    tip(pitchToolButton, TRANS("Pitch tool: drag a note up or down to widen or flatten its vibrato, Alt+drag for its slow drift; double-click straightens it"), "2");
    tip(formantToolButton, TRANS("Formant tool") + later, "3");
    tip(amplitudeToolButton, TRANS("Amplitude tool: drag a note up or down to make it louder or quieter; double-click mutes it"), "4");
    tip(timingToolButton, TRANS("Timing tool: drag a note sideways to move it in time, or its ends to make it longer or shorter"), "5");
    tip(separationToolButton, TRANS("Note separation tool: click a note to split it there, double-click between two notes to join them"), "6");
    tip(sibilantToolButton, TRANS("Sibilant tool") + later, "7");
    tip(correctPitchButton, TRANS("Correct pitch: move the selected notes - or all of them - onto their notes, as far as you choose"));
    tip(quantizeButton, TRANS("Quantize time: move the starts of the selected notes - or all of them - toward the grid"));
    tip(levelingButton, TRANS("Leveling: bring the volumes of the selected notes - or all of them - closer to their average"));
    tip(snapOffButton, TRANS("Snap off: notes move freely"));
    tip(snapChromaticButton, TRANS("Snap to every semitone"));
    tip(snapScaleButton, TRANS("Snap to the notes of the key"));
    tip(snapChordButton, TRANS("Snap to the chord") + later);
    tip(keyButton, TRANS("The key: which lanes are in the scale, and what Scale snaps to"));
    tip(detectButton, TRANS("How the audio is read: changing it reads the notes again"));
    tip(gridButton, TRANS("The time grid notes snap to when moved: at the project tempo, from the start of the audio. Alt moves freely"));
    tip(undoButton, TRANS("Undo the last note edit"), "Ctrl+Z");
    tip(redoButton, TRANS("Redo"), "Ctrl+Y");
    tip(pianoRollButton, TRANS("The notes, as edited here, into a new piano roll track"));
    tip(keepButton, TRANS("When the project closes: ask, keep the notes editable (the audio as it was sung is saved beside the project), or apply the edits"));
    tip(snapToNoteButton, TRANS("Move the selected notes onto their nearest semitone"));
    tip(resetAllButton, TRANS("Put the selected notes - or, with none selected, all of them - back as they were sung"));

    for (auto* button : allButtons())
    {
        button->addListener(this);
        addAndMakeVisible(button);
    }

    playButton.setBright(true);
    mainToolButton.setOn(true);
    pianoRollButton.setVisible(false);
    gridButton.setMinimumWidth(70);
    gridButton.setButtonText(TRANS("Off"));
    detectButton.setMinimumWidth(120);
    keyButton.setMinimumWidth(100);
    keepButton.setMinimumWidth(110);
    snapToNoteButton.setFilled(true);

    // There, as the design has them, but not offered until they do something.
    for (auto* button : { &formantToolButton, &sibilantToolButton, &snapChordButton })
        button->setEnabled(false);

    setWantsKeyboardFocus(true);
    refreshButtons();
}

NoteEditorView::~NoteEditorView()
{
    for (auto* button : allButtons())
        button->removeListener(this);
}

juce::Array<EditorButton*> NoteEditorView::allButtons()
{
    return { &playButton, &stopButton, &loopButton, &backButton, &mainToolButton, &pitchToolButton, &formantToolButton,
             &amplitudeToolButton, &timingToolButton, &separationToolButton, &sibilantToolButton, &correctPitchButton,
             &quantizeButton, &levelingButton, &pianoRollButton, &snapOffButton, &snapChromaticButton, &snapScaleButton, &snapChordButton,
             &keyButton, &detectButton, &gridButton, &undoButton, &redoButton, &keepButton, &snapToNoteButton, &resetAllButton };
}

void NoteEditorView::setNoteMap(std::unique_ptr<NoteMap> map, const std::shared_ptr<const juce::AudioBuffer<float>>& audio)
{
    noteMap = std::move(map);
    noteMapFor = audio;
    channels = audio != nullptr ? audio->getNumChannels() : 0;
    edits.assign(noteMap != nullptr ? noteMap->notes.size() : 0, {});
    undoStack.clear();
    redoStack.clear();
    drag = Drag::none;
    selection.clear();
    hoveredNote = -1;
    shownPlayhead = -1.0;
    macroCard.reset();

    if (noteMap != nullptr)
    {
        setKey(noteMap->key.tonic, noteMap->key.minor);
        viewStart = noteMap->firstSample;
        needsOpeningView = true;
    }

    refreshButtons();
    resized();
    repaint();
}

bool NoteEditorView::isShowing(const std::shared_ptr<const juce::AudioBuffer<float>>& audio) const
{
    return noteMap != nullptr && audio != nullptr && ! noteMapFor.expired() && noteMapFor.lock() == audio;
}

void NoteEditorView::clear()
{
    noteMap.reset();
    noteMapFor.reset();
    edits.clear();
    undoStack.clear();
    redoStack.clear();
    drag = Drag::none;
    selection.clear();
    hoveredNote = -1;
    macroCard.reset();
    refreshButtons();
    repaint();
}

void NoteEditorView::adoptAudio(const std::shared_ptr<const juce::AudioBuffer<float>>& audio)
{
    if (noteMap != nullptr)
        noteMapFor = audio;
}

//==============================================================================
double NoteEditorView::shiftOf(int index) const
{
    return index >= 0 && index < static_cast<int>(edits.size()) ? edits[static_cast<size_t>(index)].pitchShift : 0.0;
}

float NoteEditorView::getShownPitch(int index) const
{
    if (noteMap == nullptr || index < 0 || index >= static_cast<int>(noteMap->notes.size()))
        return -1.0f;

    const auto& note = noteMap->notes[static_cast<size_t>(index)];
    return note.isPitched() ? note.pitch + static_cast<float>(shiftOf(index)) : note.pitch;
}

void NoteEditorView::setEdits(std::vector<NoteEdit> newEdits)
{
    newEdits.resize(noteMap != nullptr ? noteMap->notes.size() : 0);
    edits = std::move(newEdits);
    undoStack.clear();
    redoStack.clear();
    refreshButtons();
    repaint();
}

NoteEdit NoteEditorView::editOf(int index) const
{
    return index >= 0 && index < static_cast<int>(edits.size()) ? edits[static_cast<size_t>(index)] : NoteEdit {};
}

NoteEditorView::Snapshot NoteEditorView::snapshot() const
{
    return { noteMap != nullptr ? noteMap->notes : std::vector<NoteMap::Note> {}, edits };
}

void NoteEditorView::restoreSnapshot(Snapshot state)
{
    if (noteMap != nullptr)
        noteMap->notes = std::move(state.notes);

    edits = std::move(state.edits);
    edits.resize(noteMap != nullptr ? noteMap->notes.size() : 0);
    selection.erase(std::remove_if(selection.begin(), selection.end(),
                                   [this] (int index) { return index >= static_cast<int>(edits.size()); }),
                    selection.end());
    hoveredNote = -1;
}

double NoteEditorView::getPlacedStart(int index) const
{
    if (noteMap == nullptr || index < 0 || index >= static_cast<int>(noteMap->notes.size()))
        return 0.0;

    return NoteRender::placedStart(noteMap->notes[static_cast<size_t>(index)], editOf(index));
}

double NoteEditorView::getPlacedEnd(int index) const
{
    if (noteMap == nullptr || index < 0 || index >= static_cast<int>(noteMap->notes.size()))
        return 0.0;

    return NoteRender::placedEnd(noteMap->notes[static_cast<size_t>(index)], editOf(index));
}

void NoteEditorView::commitEdits(std::vector<NoteEdit> before, const juce::String& name)
{
    commitSnapshot({ noteMap != nullptr ? noteMap->notes : std::vector<NoteMap::Note> {}, std::move(before) }, name);
}

void NoteEditorView::commitSnapshot(Snapshot before, const juce::String& name)
{
    const auto sameNotes = noteMap != nullptr && before.notes.size() == noteMap->notes.size()
                        && std::equal(before.notes.begin(), before.notes.end(), noteMap->notes.begin(),
                                      [] (const NoteMap::Note& a, const NoteMap::Note& b)
                                      { return a.firstFrame == b.firstFrame && a.numFrames == b.numFrames
                                            && std::abs(a.start - b.start) < 0.5 && std::abs(a.length - b.length) < 0.5; });

    if (sameNotes && before.edits == edits)
        return;

    // Enough to undo an evening of tuning, and no more than a few hundred
    // kilobytes even on a long take.
    undoStack.push_back({ std::move(before), name });

    if (undoStack.size() > 200)
        undoStack.erase(undoStack.begin());

    redoStack.clear();
    refreshButtons();
    repaint();

    if (onEditsChanged)
        onEditsChanged();
}
void NoteEditorView::shiftNotes(const std::vector<int>& notes, double semitones)
{
    if (noteMap == nullptr || std::abs(semitones) < 1.0e-6)
        return;

    auto before = edits;

    for (const auto index : notes)
        if (index >= 0 && index < static_cast<int>(edits.size()) && noteMap->notes[static_cast<size_t>(index)].isPitched())
            edits[static_cast<size_t>(index)].pitchShift += semitones;

    commitEdits(std::move(before), TRANS("Move pitch"));
}

void NoteEditorView::snapNotesToPitch(const std::vector<int>& notes)
{
    if (noteMap == nullptr)
        return;

    auto before = edits;

    for (const auto index : notes)
    {
        if (index < 0 || index >= static_cast<int>(edits.size()) || ! noteMap->notes[static_cast<size_t>(index)].isPitched())
            continue;

        // Onto the semitone it is nearest to now, wherever an earlier edit left it.
        const auto& note = noteMap->notes[static_cast<size_t>(index)];
        edits[static_cast<size_t>(index)].pitchShift = std::round(getShownPitch(index)) - note.pitch;
    }

    commitEdits(std::move(before), TRANS("Snap to note"));
}

void NoteEditorView::resetNotes(const std::vector<int>& notes)
{
    auto before = edits;

    for (const auto index : notes)
        if (index >= 0 && index < static_cast<int>(edits.size()))
            edits[static_cast<size_t>(index)] = {};

    commitEdits(std::move(before), TRANS("Reset"));
}

double NoteEditorView::snappedShift(float fromPitch, double rawSemitones, bool free) const
{
    if (free || snap == Snap::off)
        return rawSemitones;

    const auto target = fromPitch + rawSemitones;
    auto landing = std::round(target);

    // The nearest note of the key; with no key, every semitone is one.
    if (snap == Snap::scale && keyTonic >= 0)
    {
        auto best = landing;
        auto bestDistance = std::numeric_limits<double>::max();

        for (int step = -2; step <= 2; ++step)
        {
            const auto candidate = std::round(target) + step;

            if (isInScale(static_cast<int>(candidate)) && std::abs(candidate - target) < bestDistance)
            {
                best = candidate;
                bestDistance = std::abs(candidate - target);
            }
        }

        landing = best;
    }

    return landing - fromPitch;
}

void NoteEditorView::undo()
{
    if (undoStack.empty())
        return;

    redoStack.push_back({ snapshot(), undoStack.back().name });
    restoreSnapshot(std::move(undoStack.back().state));
    undoStack.pop_back();
    refreshButtons();
    repaint();

    if (onEditsChanged)
        onEditsChanged();
}
void NoteEditorView::redo()
{
    if (redoStack.empty())
        return;

    undoStack.push_back({ snapshot(), redoStack.back().name });
    restoreSnapshot(std::move(redoStack.back().state));
    redoStack.pop_back();
    refreshButtons();
    repaint();

    if (onEditsChanged)
        onEditsChanged();
}
double NoteEditorView::shortestNote() const
{
    return noteMap != nullptr ? 0.03 * noteMap->sampleRate : 1.0;
}

juce::Range<double> NoteEditorView::movableRange(const std::vector<int>& notes, const std::vector<NoteEdit>& from) const
{
    if (noteMap == nullptr || notes.empty())
        return {};

    const auto count = static_cast<int>(noteMap->notes.size());
    const auto placedStartOf = [&] (int i) { return NoteRender::placedStart(noteMap->notes[static_cast<size_t>(i)], from[static_cast<size_t>(i)]); };
    const auto placedEndOf = [&] (int i) { return NoteRender::placedEnd(noteMap->notes[static_cast<size_t>(i)], from[static_cast<size_t>(i)]); };
    const auto moving = [&] (int i) { return std::find(notes.begin(), notes.end(), i) != notes.end(); };
    auto earliest = -std::numeric_limits<double>::max();
    auto latest = std::numeric_limits<double>::max();

    // Up to a neighbour that stays where it is, or the edge of what was read:
    // never over one, which would fold time back on itself.
    for (const auto i : notes)
    {
        if (i < 0 || i >= count)
            continue;

        const auto before = i == 0 ? static_cast<double>(noteMap->firstSample) : moving(i - 1) ? -std::numeric_limits<double>::max() : placedEndOf(i - 1);
        const auto after = i == count - 1 ? static_cast<double>(noteMap->firstSample + noteMap->numSamples)
                                          : moving(i + 1) ? std::numeric_limits<double>::max() : placedStartOf(i + 1);
        earliest = juce::jmax(earliest, before - placedStartOf(i));
        latest = juce::jmin(latest, after - placedEndOf(i));
    }

    if (earliest > latest)
        return {};

    return { juce::jmin(0.0, earliest), juce::jmax(0.0, latest) };
}

void NoteEditorView::moveNotes(const std::vector<int>& notes, double samples)
{
    if (noteMap == nullptr || notes.empty())
        return;

    auto before = edits;
    const auto delta = std::round(movableRange(notes, edits).clipValue(samples));

    for (const auto index : notes)
        if (index >= 0 && index < static_cast<int>(edits.size()))
            edits[static_cast<size_t>(index)].timeShift += delta;

    commitEdits(std::move(before), TRANS("Move time"));
}

NoteEdit NoteEditorView::withEnd(int index, const std::vector<NoteEdit>& from, double placed) const
{
    const auto& note = noteMap->notes[static_cast<size_t>(index)];
    auto edit = from[static_cast<size_t>(index)];
    const auto start = NoteRender::placedStart(note, edit);
    const auto count = static_cast<int>(noteMap->notes.size());
    const auto limit = index + 1 < count ? NoteRender::placedStart(noteMap->notes[static_cast<size_t>(index + 1)], from[static_cast<size_t>(index + 1)])
                                         : static_cast<double>(noteMap->firstSample + noteMap->numSamples);
    // A quarter of its length to four times it: past that a voice stops
    // sounding like the one that sang it.
    const auto shortest = start + juce::jmax(shortestNote(), note.length * 0.25);
    const auto longest = juce::jmax(shortest, juce::jmin(limit, start + note.length * 4.0));
    edit.stretch = (juce::jlimit(shortest, longest, placed) - start) / note.length;
    return edit;
}

NoteEdit NoteEditorView::withStart(int index, const std::vector<NoteEdit>& from, double placed) const
{
    const auto& note = noteMap->notes[static_cast<size_t>(index)];
    auto edit = from[static_cast<size_t>(index)];
    const auto end = NoteRender::placedEnd(note, edit);
    const auto limit = index > 0 ? NoteRender::placedEnd(noteMap->notes[static_cast<size_t>(index - 1)], from[static_cast<size_t>(index - 1)])
                                 : static_cast<double>(noteMap->firstSample);
    const auto latest = end - juce::jmax(shortestNote(), note.length * 0.25);
    const auto earliest = juce::jmin(latest, juce::jmax(limit, end - note.length * 4.0));
    const auto start = std::round(juce::jlimit(earliest, latest, placed));
    edit.timeShift = start - note.start;
    edit.stretch = (end - start) / note.length;
    return edit;
}

void NoteEditorView::setNoteEnd(int index, double placedEnd)
{
    if (noteMap == nullptr || index < 0 || index >= static_cast<int>(noteMap->notes.size()))
        return;

    auto before = edits;
    edits[static_cast<size_t>(index)] = withEnd(index, edits, placedEnd);
    commitEdits(std::move(before), TRANS("Note length"));
}
namespace
{
    /** The middle pitch of the pitched frames [first, first + count), or below 0. */
    float pitchOverFrames(const NoteMap& map, int first, int count)
    {
        std::vector<float> pitches;

        for (int f = juce::jmax(0, first); f < juce::jmin(map.track.size(), first + count); ++f)
            if (map.track.pitch[static_cast<size_t>(f)] >= 0.0f)
                pitches.push_back(map.track.pitch[static_cast<size_t>(f)]);

        if (pitches.empty())
            return -1.0f;

        std::nth_element(pitches.begin(), pitches.begin() + static_cast<std::ptrdiff_t>(pitches.size() / 2), pitches.end());
        return pitches[pitches.size() / 2];
    }

    float levelOverFrames(const NoteMap& map, int first, int count)
    {
        auto loudest = 0.0f;

        for (int f = juce::jmax(0, first); f < juce::jmin(map.track.size(), first + count); ++f)
            loudest = juce::jmax(loudest, map.track.level[static_cast<size_t>(f)]);

        return juce::jlimit(0.0f, 1.0f, loudest / juce::jmax(1.0e-6f, map.track.loudest));
    }
}

bool NoteEditorView::splitNote(int index, double placedSample)
{
    if (noteMap == nullptr || index < 0 || index >= static_cast<int>(noteMap->notes.size()))
        return false;

    const auto note = noteMap->notes[static_cast<size_t>(index)];
    const auto edit = editOf(index);
    const auto& track = noteMap->track;

    // Where in the note as sung that is: the edit's stretch undone.
    const auto at = std::round(note.start + (placedSample - NoteRender::placedStart(note, edit)) / edit.stretch);

    if (at - note.start < shortestNote() || note.end() - at < shortestNote() || track.frameSamples <= 0.0)
        return false;

    const auto frame = juce::jlimit(note.firstFrame + 1, note.firstFrame + note.numFrames - 1,
                                    juce::roundToInt((at - noteMap->firstSample - track.firstFrameSamples) / track.frameSamples));

    if (note.numFrames < 2)
        return false;

    const auto before = snapshot();
    auto left = note;
    auto right = note;
    left.length = at - note.start;
    left.numFrames = frame - note.firstFrame;
    right.start = at;
    right.length = note.end() - at;
    right.firstFrame = frame;
    right.numFrames = note.firstFrame + note.numFrames - frame;

    // Each half named for its own pitch and loudness - one half of a slide
    // is not the other.
    for (auto* part : { &left, &right })
    {
        if (note.isPitched())
        {
            const auto pitch = pitchOverFrames(*noteMap, part->firstFrame, part->numFrames);
            part->pitch = pitch >= 0.0f ? pitch : note.pitch;
        }

        part->level = levelOverFrames(*noteMap, part->firstFrame, part->numFrames);
    }

    auto rightEdit = edit;
    rightEdit.timeShift = NoteRender::placedStart(note, edit) + left.length * edit.stretch - right.start;

    noteMap->notes[static_cast<size_t>(index)] = left;
    noteMap->notes.insert(noteMap->notes.begin() + index + 1, right);
    edits.insert(edits.begin() + index + 1, rightEdit);
    selection = { index + 1 };
    commitSnapshot(before, TRANS("Split note"));
    return true;
}

bool NoteEditorView::joinNotes(int index)
{
    if (noteMap == nullptr || index < 0 || index + 1 >= static_cast<int>(noteMap->notes.size()))
        return false;

    const auto before = snapshot();
    const auto a = noteMap->notes[static_cast<size_t>(index)];
    const auto b = noteMap->notes[static_cast<size_t>(index + 1)];
    const auto editA = editOf(index);
    const auto editB = editOf(index + 1);
    const auto placedFrom = NoteRender::placedStart(a, editA);
    const auto placedTo = NoteRender::placedEnd(b, editB);

    auto joined = a;
    joined.length = b.end() - a.start;
    joined.numFrames = b.firstFrame + b.numFrames - a.firstFrame;

    if (a.isPitched() || b.isPitched())
    {
        const auto pitch = pitchOverFrames(*noteMap, joined.firstFrame, joined.numFrames);
        joined.pitch = pitch >= 0.0f ? pitch : (a.isPitched() ? a.pitch : b.pitch);
    }

    joined.level = levelOverFrames(*noteMap, joined.firstFrame, joined.numFrames);

    // Where the two were put, kept; the pitch of the longer of them.
    NoteEdit edit;
    edit.pitchShift = a.length >= b.length ? editA.pitchShift : editB.pitchShift;
    edit.timeShift = placedFrom - joined.start;
    edit.stretch = (placedTo - placedFrom) / joined.length;

    noteMap->notes[static_cast<size_t>(index)] = joined;
    noteMap->notes.erase(noteMap->notes.begin() + index + 1);
    edits[static_cast<size_t>(index)] = edit;
    edits.erase(edits.begin() + index + 1);
    selection = { index };
    commitSnapshot(before, TRANS("Join notes"));
    return true;
}

//==============================================================================
float NoteEditorView::blobHeight(const NoteMap::Note& note, const NoteEdit& edit) const
{
    // As loud as it is heard: its gain counted, a muted one as it was.
    const auto factor = edit.muted ? 1.0 : juce::Decibels::decibelsToGain(edit.gain);
    return 13.0f + 5.0f * juce::jlimit(0.0f, 1.6f, note.level * static_cast<float>(factor));
}

void NoteEditorView::changeGain(const std::vector<int>& notes, double decibels)
{
    if (noteMap == nullptr || std::abs(decibels) < 1.0e-6)
        return;

    auto before = edits;

    for (const auto index : notes)
        if (index >= 0 && index < static_cast<int>(edits.size()))
            edits[static_cast<size_t>(index)].gain = juce::jlimit(quietestGain, loudestGain, edits[static_cast<size_t>(index)].gain + decibels);

    commitEdits(std::move(before), TRANS("Amplitude"));
}

void NoteEditorView::toggleMute(const std::vector<int>& notes)
{
    if (noteMap == nullptr || notes.empty())
        return;

    auto allMuted = true;

    for (const auto index : notes)
        if (index >= 0 && index < static_cast<int>(edits.size()))
            allMuted = allMuted && edits[static_cast<size_t>(index)].muted;

    auto before = edits;

    for (const auto index : notes)
        if (index >= 0 && index < static_cast<int>(edits.size()))
            edits[static_cast<size_t>(index)].muted = ! allMuted;

    commitEdits(std::move(before), allMuted ? TRANS("Unmute") : TRANS("Mute"));
}

std::vector<int> NoteEditorView::macroNotes() const
{
    if (noteMap == nullptr)
        return {};

    if (! selection.empty())
        return selection;

    std::vector<int> all(noteMap->notes.size());

    for (size_t i = 0; i < all.size(); ++i)
        all[i] = static_cast<int>(i);

    return all;
}

double NoteEditorView::nearestTarget(double pitch, bool toScale) const
{
    const auto nearest = std::round(pitch);

    if (! toScale || keyTonic < 0)
        return nearest;

    auto best = nearest;
    auto bestDistance = std::numeric_limits<double>::max();

    for (int step = -2; step <= 2; ++step)
    {
        const auto candidate = nearest + step;

        if (isInScale(static_cast<int>(candidate)) && std::abs(candidate - pitch) < bestDistance)
        {
            best = candidate;
            bestDistance = std::abs(candidate - pitch);
        }
    }

    return best;
}

void NoteEditorView::correctPitch(const std::vector<int>& notes, double centre, double drift, bool toScale)
{
    if (noteMap == nullptr)
        return;

    centre = juce::jlimit(0.0, 1.0, centre);
    drift = juce::jlimit(0.0, 1.0, drift);
    auto before = edits;

    for (const auto index : notes)
    {
        if (index < 0 || index >= static_cast<int>(edits.size()) || ! noteMap->notes[static_cast<size_t>(index)].isPitched())
            continue;

        // From wherever an earlier edit left it, part of the way to its note.
        auto& edit = edits[static_cast<size_t>(index)];
        const auto shown = static_cast<double>(getShownPitch(index));
        edit.pitchShift += (nearestTarget(shown, toScale) - shown) * centre;
        edit.drift *= 1.0 - drift;
    }

    commitEdits(std::move(before), TRANS("Correct pitch"));
}

double NoteEditorView::beatSamples(double beats) const
{
    if (noteMap == nullptr || beats <= 0.0)
        return 0.0;

    const auto bpm = tempoSource ? tempoSource() : 120.0;
    return beats * 60.0 / juce::jlimit(20.0, 999.0, bpm > 0.0 ? bpm : 120.0) * noteMap->sampleRate;
}

void NoteEditorView::quantizeTime(const std::vector<int>& notes, double beats, double intensity)
{
    const auto step = beatSamples(beats);

    if (noteMap == nullptr || step <= 0.0)
        return;

    intensity = juce::jlimit(0.0, 1.0, intensity);
    auto sorted = notes;
    sorted.erase(std::remove_if(sorted.begin(), sorted.end(), [this] (int index) { return index < 0 || index >= static_cast<int>(edits.size()); }),
                 sorted.end());
    std::sort(sorted.begin(), sorted.end());
    auto before = edits;

    const auto moveTowardGrid = [&] (int index, bool earlier)
    {
        const auto start = getPlacedStart(index);
        const auto wanted = (std::round(start / step) * step - start) * intensity;

        if ((earlier && wanted >= 0.0) || (! earlier && wanted <= 0.0))
            return;

        // Each on its own, as far as its neighbours - where they are now - let it.
        const auto delta = std::round(movableRange({ index }, edits).clipValue(wanted));
        edits[static_cast<size_t>(index)].timeShift += delta;
    };

    // The ones going earlier first, from the left, then the ones going later
    // from the right: a note never waits on a neighbour that is about to move
    // out of its way.
    for (const auto index : sorted)
        moveTowardGrid(index, true);

    for (auto index = sorted.rbegin(); index != sorted.rend(); ++index)
        moveTowardGrid(*index, false);

    commitEdits(std::move(before), TRANS("Quantize time"));
}

void NoteEditorView::levelNotes(const std::vector<int>& notes, double loud, double quiet)
{
    if (noteMap == nullptr)
        return;

    loud = juce::jlimit(0.0, 1.0, loud);
    quiet = juce::jlimit(0.0, 1.0, quiet);

    // Each note's level as heard, in decibels; the muted and the silent left out.
    std::vector<std::pair<int, double>> heard;

    for (const auto index : notes)
    {
        if (index < 0 || index >= static_cast<int>(edits.size()))
            continue;

        const auto& note = noteMap->notes[static_cast<size_t>(index)];
        const auto& edit = edits[static_cast<size_t>(index)];

        if (! edit.muted && note.level > 1.0e-4f)
            heard.emplace_back(index, juce::Decibels::gainToDecibels(static_cast<double>(note.level)) + edit.gain);
    }

    if (heard.size() < 2)
        return;

    auto average = 0.0;

    for (const auto& [index, decibels] : heard)
        average += decibels;

    average /= static_cast<double>(heard.size());
    auto before = edits;

    for (const auto& [index, decibels] : heard)
    {
        auto& edit = edits[static_cast<size_t>(index)];
        const auto towards = average - decibels;
        edit.gain = juce::jlimit(quietestGain, loudestGain, edit.gain + towards * (towards < 0.0 ? loud : quiet));
    }

    commitEdits(std::move(before), TRANS("Leveling"));
}

void NoteEditorView::showMacro(Macro macro)
{
    if (noteMap == nullptr || noteMap->notes.empty())
        return;

    const auto notes = macroNotes();
    const auto notesText = selection.empty() ? TRANS("all notes")
                         : notes.size() == 1 ? TRANS("1 note") : juce::String(static_cast<int>(notes.size())) + TRANS(" notes");
    const auto scaleText = keyTonic >= 0 ? TRANS("Scale") + dot + keyName(keyTonic, keyMinor) : juce::String();

    macroCard = std::make_unique<NoteMacroCard>(macro, notesText, scaleText);

    if (macro == Macro::correctPitch)
    {
        macroCard->setValue(0, correctCentre);
        macroCard->setValue(1, correctDrift);
        macroCard->setToScale(correctToScale);
    }
    else if (macro == Macro::quantizeTime)
    {
        macroCard->setGridBeats(gridBeats > 0.0 ? gridBeats : quantizeBeats);
        macroCard->setValue(0, quantizeIntensity);
    }
    else
    {
        macroCard->setValue(0, levelLoud);
        macroCard->setValue(1, levelQuiet);
    }

    macroCard->onCancel = [this] { closeMacro(); };
    macroCard->onApply = [this]
    {
        auto* card = macroCard.get();
        const auto notesNow = macroNotes();

        if (card->getMacro() == Macro::correctPitch)
        {
            correctCentre = card->getValue(0);
            correctDrift = card->getValue(1);
            correctToScale = card->isToScale();
            correctPitch(notesNow, correctCentre, correctDrift, correctToScale);
        }
        else if (card->getMacro() == Macro::quantizeTime)
        {
            quantizeBeats = card->getGridBeats();
            quantizeIntensity = card->getValue(0);
            quantizeTime(notesNow, quantizeBeats, quantizeIntensity);
        }
        else
        {
            levelLoud = card->getValue(0);
            levelQuiet = card->getValue(1);
            levelNotes(notesNow, levelLoud, levelQuiet);
        }

        closeMacro();
    };

    addAndMakeVisible(*macroCard);
    macroCard->setBounds(getLocalBounds());

    if (juce::Component::isShowing())
        macroCard->grabKeyboardFocus();
}

void NoteEditorView::closeMacro()
{
    if (macroCard == nullptr)
        return;

    // Not deleted from inside its own callback: put aside, and let go of
    // once that has returned - or with this view, whichever comes first.
    macroCard->setVisible(false);
    retiredMacroCard = std::move(macroCard);
    juce::Component::SafePointer<NoteEditorView> safe(this);
    juce::MessageManager::callAsync([safe] { if (safe != nullptr) safe->retiredMacroCard.reset(); });

    if (juce::Component::isShowing())
        grabKeyboardFocus();
}

void NoteEditorView::setTool(Tool newTool)
{
    tool = newTool;
    refreshButtons();
    repaint();
}

void NoteEditorView::setGrid(double beats)
{
    gridBeats = juce::jmax(0.0, beats);
    gridButton.setButtonText(gridBeats <= 0.0 ? TRANS("Off") : "1/" + juce::String(juce::roundToInt(4.0 / gridBeats)));
    resized();
    repaint();
}

void NoteEditorView::setTempoSource(std::function<double()> tempo)
{
    tempoSource = std::move(tempo);
    repaint();
}

double NoteEditorView::gridSamples() const
{
    if (gridBeats <= 0.0 || noteMap == nullptr)
        return 0.0;

    const auto bpm = tempoSource ? tempoSource() : 120.0;
    return gridBeats * 60.0 / juce::jlimit(20.0, 999.0, bpm > 0.0 ? bpm : 120.0) * noteMap->sampleRate;
}

double NoteEditorView::snapToGrid(double sample) const
{
    const auto step = gridSamples();
    return step > 0.0 ? std::round(sample / step) * step : sample;
}

juce::String NoteEditorView::shiftText(double semitones)
{
    const auto sign = semitones >= 0.0 ? juce::String("+") : minus;
    const auto amount = std::abs(semitones);

    if (std::abs(amount - std::round(amount)) < 0.005)
        return sign + juce::String(juce::roundToInt(amount)) + " st";

    if (amount < 1.0)
        return sign + juce::String(juce::roundToInt(amount * 100.0)) + " c";

    return sign + juce::String(amount, 2) + " st";
}

void NoteEditorView::setCanSendToPianoRoll(bool canSend)
{
    pianoRollButton.setVisible(canSend);
}

void NoteEditorView::setKeepChoice(NoteKeepChoice choice)
{
    keepChoice = choice;
    keepButton.setButtonText(choice == NoteKeepChoice::keepEditable ? TRANS("Keep editable")
                             : choice == NoteKeepChoice::applyEdits ? TRANS("Apply edits") : TRANS("Ask"));
    resized();
    repaint();
}

void NoteEditorView::setPlaybackCallbacks(std::function<void(int, int, bool)> play, std::function<void()> stop,
                                          std::function<double()> position)
{
    playCallback = std::move(play);
    stopCallback = std::move(stop);
    positionCallback = std::move(position);
    refreshButtons();
}

void NoteEditorView::setKey(int tonic, bool minor)
{
    keyTonic = tonic >= 0 ? tonic % 12 : -1;
    keyMinor = minor;
    keyButton.setButtonText(keyName(keyTonic, keyMinor));
    resized();
    repaint();
}

void NoteEditorView::setSnap(Snap newSnap)
{
    snap = newSnap;
    refreshButtons();
    repaint();
}

void NoteEditorView::setSelection(std::vector<int> notes)
{
    const auto count = noteMap != nullptr ? static_cast<int>(noteMap->notes.size()) : 0;
    notes.erase(std::remove_if(notes.begin(), notes.end(), [count] (int index) { return index < 0 || index >= count; }), notes.end());
    std::sort(notes.begin(), notes.end());
    notes.erase(std::unique(notes.begin(), notes.end()), notes.end());

    if (notes != selection)
    {
        selection = std::move(notes);
        refreshButtons();
        repaint();
    }
}

void NoteEditorView::refreshButtons()
{
    const auto hasNotes = noteMap != nullptr && ! noteMap->notes.empty();
    playButton.setEnabled(hasNotes && playCallback != nullptr);
    stopButton.setEnabled(stopCallback != nullptr);
    loopButton.setEnabled(hasNotes && playCallback != nullptr && ! selection.empty());
    snapOffButton.setFilled(snap == Snap::off);
    snapChromaticButton.setFilled(snap == Snap::chromatic);
    snapScaleButton.setFilled(snap == Snap::scale);
    snapChordButton.setFilled(snap == Snap::chord);
    detectButton.setButtonText(noteMap != nullptr ? NoteDetections::getName(noteMap->detection) : TRANS("Melodic"));
    pianoRollButton.setEnabled(noteMap != nullptr && std::any_of(noteMap->notes.begin(), noteMap->notes.end(),
                                                                 [] (const NoteMap::Note& note) { return note.isPitched(); }));
    undoButton.setEnabled(canUndo());
    redoButton.setEnabled(canRedo());
    mainToolButton.setOn(tool == Tool::main);
    pitchToolButton.setOn(tool == Tool::pitch);
    amplitudeToolButton.setOn(tool == Tool::amplitude);
    timingToolButton.setOn(tool == Tool::timing);
    separationToolButton.setOn(tool == Tool::separation);

    auto pitchedSelected = false;

    for (const auto index : selection)
        pitchedSelected = pitchedSelected || noteMap->notes[static_cast<size_t>(index)].isPitched();

    auto anyEdited = false;

    if (selection.empty())
        anyEdited = std::any_of(edits.begin(), edits.end(), [] (const NoteEdit& edit) { return ! edit.isNeutral(); });
    else
        for (const auto index : selection)
            anyEdited = anyEdited || ! edits[static_cast<size_t>(index)].isNeutral();

    snapToNoteButton.setEnabled(pitchedSelected);

    // The macros, on the selection or - with none - every note.
    auto pitchedToCorrect = false;

    if (noteMap != nullptr)
        for (const auto index : macroNotes())
            pitchedToCorrect = pitchedToCorrect || noteMap->notes[static_cast<size_t>(index)].isPitched();

    correctPitchButton.setEnabled(pitchedToCorrect);
    quantizeButton.setEnabled(hasNotes);
    levelingButton.setEnabled(hasNotes);
    resetAllButton.setEnabled(anyEdited);
    resetAllButton.setButtonText(selection.empty() ? TRANS("Reset all") : TRANS("Reset selected"));
}

//==============================================================================
juce::String NoteEditorView::noteName(int midi)
{
    static const char* names[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const auto pitchClass = ((midi % 12) + 12) % 12;
    return juce::String(names[pitchClass]) + juce::String(midi / 12 - 1);
}

juce::String NoteEditorView::centsText(float pitch)
{
    const auto cents = juce::roundToInt((pitch - std::round(pitch)) * 100.0f);

    if (cents == 0)
        return juce::String::fromUTF8("\xc2\xb1") + "0 c";

    return (cents > 0 ? "+" : minus) + juce::String(std::abs(cents)) + " c";
}

juce::String NoteEditorView::getSelectedNoteText() const
{
    if (noteMap == nullptr || selection.empty())
        return {};

    const auto& note = noteMap->notes[static_cast<size_t>(selection.front())];

    if (! note.isPitched())
        return TRANS("Hit");

    const auto pitch = getShownPitch(selection.front());
    return noteName(juce::roundToInt(pitch)) + " " + centsText(pitch);
}

juce::String NoteEditorView::getStatusText() const
{
    if (noteMap == nullptr)
        return {};

    const auto count = static_cast<int>(noteMap->notes.size());
    auto text = NoteDetections::getName(noteMap->detection) + dot + juce::String(count)
              + (noteMap->detection == NoteDetection::percussive ? (count == 1 ? TRANS(" hit") : TRANS(" hits"))
                                                                  : (count == 1 ? TRANS(" note") : TRANS(" notes")))
              + TRANS(" detected");

    if (keyTonic >= 0 && noteMap->detection != NoteDetection::percussive)
        text << dot << keyName(keyTonic, keyMinor);

    return text;
}

juce::StringArray NoteEditorView::getInfoText() const
{
    juce::StringArray cells;

    if (noteMap == nullptr)
        return cells;

    const auto snapName = snap == Snap::off ? TRANS("Off") : snap == Snap::chromatic ? TRANS("Chromatic")
                        : snap == Snap::scale ? TRANS("Scale") : TRANS("Chord");
    const auto selected = getSelectedNoteText();
    cells.add(TRANS("Sample rate") + ": " + grouped(juce::roundToInt(noteMap->sampleRate)) + " Hz");
    cells.add(TRANS("Format") + ": " + (channels == 1 ? TRANS("Mono") : channels == 2 ? TRANS("Stereo")
                                                                                     : juce::String(channels) + TRANS(" channels")));
    cells.add(TRANS("Length") + ": " + formatTime(noteMap->numSamples / noteMap->sampleRate));
    cells.add(TRANS("Detection") + ": " + NoteDetections::getName(noteMap->detection));
    cells.add(TRANS("Key") + ": " + keyName(keyTonic, keyMinor));
    cells.add(TRANS("Snap") + ": " + snapName);
    cells.add(TRANS("Note") + ": " + (selected.isNotEmpty() ? selected : juce::String::fromUTF8("\xe2\x80\x94")));
    return cells;
}

//==============================================================================
juce::Rectangle<int> NoteEditorView::getToolbarArea() const { return getLocalBounds().withHeight(toolbarHeight); }
juce::Rectangle<int> NoteEditorView::getInfoArea() const { return getLocalBounds().withY(toolbarHeight).withHeight(infoHeight); }
juce::Rectangle<int> NoteEditorView::getFooterArea() const { return getLocalBounds().removeFromBottom(footerHeight); }

juce::Rectangle<int> NoteEditorView::getInspectorArea() const
{
    auto content = getLocalBounds().withTrimmedTop(toolbarHeight + infoHeight).withTrimmedBottom(footerHeight);
    return content.removeFromRight(juce::jmin(inspectorWidth, getWidth() / 3));
}

juce::Rectangle<int> NoteEditorView::getRulerArea() const
{
    const auto grid = getGridArea();
    return { grid.getX(), toolbarHeight + infoHeight, grid.getWidth(), rulerHeight };
}

juce::Rectangle<int> NoteEditorView::getKeysArea() const
{
    const auto grid = getGridArea();
    return { 0, grid.getY(), keysWidth, grid.getHeight() };
}

juce::Rectangle<int> NoteEditorView::getGridArea() const
{
    auto content = getLocalBounds().withTrimmedTop(toolbarHeight + infoHeight).withTrimmedBottom(footerHeight);
    content.removeFromRight(getInspectorArea().getWidth());
    content.removeFromTop(rulerHeight);
    content.removeFromBottom(overviewBarHeight);
    content.removeFromLeft(keysWidth);
    return content;
}

juce::Rectangle<int> NoteEditorView::getOverviewBarArea() const
{
    auto content = getLocalBounds().withTrimmedTop(toolbarHeight + infoHeight).withTrimmedBottom(footerHeight);
    content.removeFromRight(getInspectorArea().getWidth());
    return content.removeFromBottom(overviewBarHeight);
}

juce::Rectangle<int> NoteEditorView::getOverviewArea() const
{
    return getOverviewBarArea().withTrimmedTop(1).withTrimmedLeft(keysWidth + 12).withTrimmedRight(12).reduced(0, 3);
}

//==============================================================================
double NoteEditorView::getVisibleLength() const
{
    return getGridArea().getWidth() * samplesPerPixel;
}

double NoteEditorView::xAtSample(double sample) const
{
    return getGridArea().getX() + (sample - viewStart) / samplesPerPixel;
}

double NoteEditorView::sampleAtX(double x) const
{
    return viewStart + (x - getGridArea().getX()) * samplesPerPixel;
}

float NoteEditorView::yAtPitch(float pitch) const
{
    return static_cast<float>(getGridArea().getY()) + (topPitch - pitch) * laneHeight();
}

float NoteEditorView::pitchAtY(float y) const
{
    return topPitch - (y - static_cast<float>(getGridArea().getY())) / laneHeight();
}

float NoteEditorView::percussionPitch() const
{
    return std::round(topPitch - getGridArea().getHeight() / laneHeight() * 0.5f);
}

bool NoteEditorView::isInScale(int midi) const
{
    if (keyTonic < 0)
        return ! isBlackKey(midi);

    static const int major[] { 0, 2, 4, 5, 7, 9, 11 };
    static const int minor[] { 0, 2, 3, 5, 7, 8, 10 };
    const auto degree = ((midi - keyTonic) % 12 + 12) % 12;
    const auto* steps = keyMinor ? minor : major;
    return std::find(steps, steps + 7, degree) != steps + 7;
}

void NoteEditorView::showRange(double start, double length)
{
    const auto width = getGridArea().getWidth();

    if (width <= 0 || length <= 0.0)
        return;

    samplesPerPixel = length / width;
    viewStart = start;
    clampView();
    repaint();
}

void NoteEditorView::clampView()
{
    const auto width = getGridArea().getWidth();

    if (noteMap != nullptr && width > 0 && noteMap->sampleRate > 0.0)
    {
        const auto first = static_cast<double>(noteMap->firstSample);
        const auto total = static_cast<double>(juce::jmax(1, noteMap->numSamples));
        const auto finest = finestSecondsPerPixel * noteMap->sampleRate;
        samplesPerPixel = juce::jlimit(juce::jmin(finest, total / width), juce::jmax(finest, total / width), samplesPerPixel);
        viewStart = juce::jlimit(first, juce::jmax(first, first + total - width * samplesPerPixel), viewStart);
    }

    const auto lanes = getGridArea().getHeight() / laneHeight();
    topPitch = juce::jlimit(juce::jmin(highestPitch + 0.5f, lowestPitch - 0.5f + lanes), highestPitch + 0.5f, topPitch);
}

void NoteEditorView::zoomBy(double factor, double anchorX)
{
    const auto anchor = sampleAtX(anchorX);
    samplesPerPixel *= factor;
    clampView();
    viewStart = anchor - (anchorX - getGridArea().getX()) * samplesPerPixel;
    clampView();
    repaint();
}

void NoteEditorView::centrePitches()
{
    if (noteMap == nullptr)
        return;

    std::vector<float> pitches;

    for (int i = 0; i < static_cast<int>(noteMap->notes.size()); ++i)
    {
        const auto& note = noteMap->notes[static_cast<size_t>(i)];

        if (note.isPitched() && note.end() >= viewStart && note.start <= viewStart + getVisibleLength())
            pitches.push_back(getShownPitch(i));
    }

    if (pitches.empty())
        for (int i = 0; i < static_cast<int>(noteMap->notes.size()); ++i)
            if (noteMap->notes[static_cast<size_t>(i)].isPitched())
                pitches.push_back(getShownPitch(i));

    auto middle = 64.0f;

    if (! pitches.empty())
    {
        std::nth_element(pitches.begin(), pitches.begin() + static_cast<std::ptrdiff_t>(pitches.size() / 2), pitches.end());
        middle = pitches[pitches.size() / 2];
    }

    topPitch = std::round(middle) + 0.5f + std::floor(getGridArea().getHeight() / laneHeight() * 0.5f);
    clampView();
}

//==============================================================================
void NoteEditorView::resized()
{
    captions.clear();
    separators.clear();

    const auto rowAt = [] (int row) { return toolbarPad + row * (rowHeight + rowGap); };

    // A row of buttons `gap` apart: a null puts a separator between two
    // groups, a string a caption before the next button.
    struct Item
    {
        Item() = default;
        Item(juce::Component* c) : component(c) {}
        Item(std::nullptr_t, const juce::String& text) : caption(text) {}
        Item(juce::Component* c, int gap) : component(c), gapBefore(gap) {}

        juce::Component* component = nullptr;
        juce::String caption;
        int gapBefore = -1;
    };

    const auto layoutRow = [this] (std::initializer_list<Item> items, int x, int y, int gap)
    {
        const auto rowStart = x;
        auto pendingSeparator = false;

        for (const auto& item : items)
        {
            if (item.component == nullptr && item.caption.isEmpty())
            {
                pendingSeparator = true;
                continue;
            }

            if (pendingSeparator)
            {
                separators.add({ x + 6, y + (rowHeight - 22) / 2, 1, 22 });
                x += 14;
                pendingSeparator = false;
            }

            if (item.component == nullptr)
            {
                // A caption starts a group of its own: set apart from the last.
                if (x > rowStart)
                    x += 14 - gap;

                const auto width = Style::captionWidth(item.caption);
                captions.add({ item.caption, { x, y, width, rowHeight } });
                x += width + 8;
                continue;
            }

            if (item.gapBefore >= 0)
                x += item.gapBefore - gap;

            auto* button = dynamic_cast<EditorButton*>(item.component);
            const auto width = button != nullptr ? button->getPreferredWidth() : item.component->getWidth();
            item.component->setBounds(x, y, width, rowHeight);
            x += width + gap;
        }
    };

    layoutRow({ { &playButton }, { &stopButton }, { &loopButton }, {}, { &backButton }, {},
                { &mainToolButton }, { &pitchToolButton }, { &formantToolButton }, { &amplitudeToolButton },
                { &timingToolButton }, { &separationToolButton }, { &sibilantToolButton }, {},
                { &correctPitchButton }, { &quantizeButton }, { &levelingButton }, {}, { &pianoRollButton } },
              toolbarSidePad, rowAt(0), 4);

    layoutRow({ { nullptr, TRANS("Snap") }, { &snapOffButton }, { &snapChromaticButton }, { &snapScaleButton }, { &snapChordButton },
                { nullptr, TRANS("Key") }, { &keyButton },
                { nullptr, TRANS("Detect") }, { &detectButton },
                { nullptr, TRANS("Grid") }, { &gridButton }, { &undoButton, 14 }, { &redoButton } },
              toolbarSidePad, rowAt(1), 3);

    // The inspector's two actions at its foot, and above them what happens
    // to the edits when the project closes.
    {
        auto inspector = getInspectorArea().reduced(16, 16);
        resetAllButton.setBounds(inspector.removeFromBottom(rowHeight));
        inspector.removeFromBottom(6);
        snapToNoteButton.setBounds(inspector.removeFromBottom(rowHeight));
        inspector.removeFromBottom(10);
        auto keepRow = inspector.removeFromBottom(rowHeight);
        keepButton.setBounds(keepRow.removeFromRight(juce::jmin(keepRow.getWidth() - 60, juce::jmax(110, keepButton.getPreferredWidth()))));
    }

    if (needsOpeningView && noteMap != nullptr && getGridArea().getWidth() > 0)
    {
        needsOpeningView = false;
        const auto seconds = juce::jmin(openingSeconds, noteMap->numSamples / noteMap->sampleRate);
        viewStart = noteMap->firstSample;

        // From the first note, a little before it, rather than a long intro of nothing.
        if (! noteMap->notes.empty())
            viewStart = juce::jmax(static_cast<double>(noteMap->firstSample), noteMap->notes.front().start - 0.5 * noteMap->sampleRate);

        samplesPerPixel = seconds * noteMap->sampleRate / getGridArea().getWidth();
        clampView();
        centrePitches();
    }

    if (macroCard != nullptr)
        macroCard->setBounds(getLocalBounds());

    clampView();
}

//==============================================================================
void NoteEditorView::paint(juce::Graphics& g)
{
    g.fillAll(panel);
    drawToolbar(g);
    drawInfoStrip(g);

    const auto grid = getGridArea();

    if (g.clipRegionIntersects(grid.withLeft(0).withTop(getRulerArea().getY())))
    {
        drawRuler(g);
        drawKeys(g);
        drawGrid(g);

        if (noteMap != nullptr)
        {
            juce::Graphics::ScopedSaveState state(g);
            g.reduceClipRegion(grid);

            for (int i = 0; i < static_cast<int>(noteMap->notes.size()); ++i)
            {
                if (xAtSample(getPlacedEnd(i)) >= grid.getX() - 2 && xAtSample(getPlacedStart(i)) <= grid.getRight() + 2)
                    drawNote(g, i);
            }
        }

        drawPlayhead(g);
    }

    drawOverview(g);
    drawInspector(g);
    drawFooter(g);
}

void NoteEditorView::drawToolbar(juce::Graphics& g)
{
    auto bar = getToolbarArea();
    g.setColour(Style::toolbar());
    g.fillRect(bar);
    g.setColour(Style::divider());
    g.fillRect(bar.removeFromBottom(1));

    for (const auto& separator : separators)
        g.fillRect(separator);

    for (const auto& caption : captions)
        Style::drawCaption(g, caption.text, caption.area);
}

void NoteEditorView::drawInfoStrip(juce::Graphics& g) const
{
    auto strip = getInfoArea();
    g.setColour(Style::strip());
    g.fillRect(strip);
    g.setColour(Style::divider());
    g.fillRect(strip.removeFromBottom(1));

    const auto cells = getInfoText();

    for (int i = 0; i < cells.size(); ++i)
    {
        const auto caption = cells[i].upToFirstOccurrenceOf(": ", false, false);
        const auto value = cells[i].fromFirstOccurrenceOf(": ", false, false);
        const auto valueFont = Style::mono(11.0f, 500);
        const auto width = 24 + juce::jmax(Style::captionWidth(caption),
                                           juce::roundToInt(juce::GlyphArrangement::getStringWidth(valueFont, value)) + 2);
        auto area = strip.removeFromLeft(width);
        g.setColour(Style::divider());
        g.fillRect(area.removeFromRight(1));
        area = area.reduced(12, 0);
        const auto top = area.getCentreY() - 12;
        Style::drawCaption(g, caption, { area.getX(), top + 1, area.getWidth(), 10 });
        // The note picked last is the thing being read: the accent, as the design has it.
        g.setColour(i == cells.size() - 1 && ! selection.empty() ? Style::accent() : Style::text());
        g.setFont(valueFont);
        g.drawText(value, juce::Rectangle<int>(area.getX(), top + 11, area.getWidth() + 4, 14), juce::Justification::centredLeft, false);
    }
}

double NoteEditorView::rulerStepSeconds() const
{
    if (noteMap == nullptr || noteMap->sampleRate <= 0.0)
        return 1.0;

    const auto secondsPerPixel = samplesPerPixel / noteMap->sampleRate;

    for (const auto step : { 0.05, 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0, 120.0, 300.0 })
        if (step / secondsPerPixel >= 80.0)
            return step;

    return 600.0;
}

void NoteEditorView::drawRuler(juce::Graphics& g) const
{
    auto area = getRulerArea();
    g.setColour(panel);
    g.fillRect(area.withLeft(0));
    g.setColour(Style::divider());
    g.fillRect(area.withLeft(0).removeFromBottom(1));
    g.fillRect(keysWidth - 1, area.getY(), 1, area.getHeight());

    if (noteMap == nullptr)
        return;

    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(area);
    const auto rate = noteMap->sampleRate;
    const auto step = rulerStepSeconds();
    const auto minor = step / 4.0;
    const auto firstTick = std::floor(viewStart / rate / minor) * minor;
    const auto lastSecond = (viewStart + getVisibleLength()) / rate;
    g.setFont(Style::mono(10.0f));

    for (auto seconds = firstTick; seconds <= lastSecond + minor; seconds += minor)
    {
        const auto x = static_cast<float>(xAtSample(seconds * rate));
        const auto major = std::abs(std::remainder(seconds, step)) < minor * 0.01;
        g.setColour(juce::Colour(0xff4a4f58));
        g.fillRect(x, static_cast<float>(area.getBottom() - (major ? 12 : 5)), 1.0f, major ? 12.0f : 5.0f);

        if (major)
        {
            const auto whole = std::abs(seconds - std::round(seconds)) < 1.0e-6;
            const auto minutes = static_cast<int>(std::floor(seconds / 60.0 + 1.0e-9));
            const auto rest = seconds - minutes * 60.0;
            const auto label = juce::String(minutes) + ":" + (whole ? juce::String(juce::roundToInt(rest)).paddedLeft('0', 2)
                                                                     : juce::String(rest, step < 0.1 ? 2 : 1).paddedLeft('0', step < 0.1 ? 5 : 4));
            g.setColour(keyLabel);
            g.drawText(label, juce::Rectangle<float>(x + 4.0f, static_cast<float>(area.getY() + 3), 70.0f, 12.0f),
                       juce::Justification::centredLeft, false);
        }
    }

    // The playhead's marker.
    if (shownPlayhead >= 0.0)
    {
        const auto x = static_cast<float>(xAtSample(shownPlayhead));
        juce::Path marker;
        marker.addTriangle(x - 6.0f, area.getY() + 4.0f, x + 6.0f, area.getY() + 4.0f, x, area.getY() + 13.0f);
        g.setColour(Style::text());
        g.fillPath(marker);
    }
}

void NoteEditorView::drawKeys(juce::Graphics& g) const
{
    const auto keys = getKeysArea();
    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(keys);
    const auto lowest = static_cast<int>(std::floor(pitchAtY(static_cast<float>(keys.getBottom()))));
    const auto highest = static_cast<int>(std::ceil(topPitch));

    for (int midi = lowest; midi <= highest; ++midi)
    {
        const auto top = yAtPitch(midi + 0.5f);
        const auto lane = juce::Rectangle<float>(static_cast<float>(keys.getX()), top, static_cast<float>(keys.getWidth()) - 1.0f, laneHeight());
        const auto black = isBlackKey(midi);
        g.setColour(black ? blackKey : whiteKey);
        g.fillRect(lane);
        g.setColour(cardBorder);
        g.fillRect(lane.withTop(lane.getBottom() - 1.0f));

        const auto pitchClass = ((midi % 12) + 12) % 12;

        if (pitchClass == 0 || pitchClass == 9)
        {
            g.setColour(black ? keyLabel : keyInk);
            g.setFont(Style::mono(9.0f, 500));
            g.drawText(noteName(midi), lane.withTrimmedRight(5.0f), juce::Justification::centredRight, false);
        }
    }

    g.setColour(Style::divider());
    g.fillRect(keys.getRight() - 1, keys.getY(), 1, keys.getHeight());
}

void NoteEditorView::drawGrid(juce::Graphics& g) const
{
    const auto grid = getGridArea();
    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(grid);
    const auto lowest = static_cast<int>(std::floor(pitchAtY(static_cast<float>(grid.getBottom()))));
    const auto highest = static_cast<int>(std::ceil(topPitch));

    // The lanes: the notes of the key brighter, every C's line stronger.
    for (int midi = lowest; midi <= highest; ++midi)
    {
        const auto top = yAtPitch(midi + 0.5f);
        const auto lane = juce::Rectangle<float>(static_cast<float>(grid.getX()), top, static_cast<float>(grid.getWidth()), laneHeight());
        g.setColour(isInScale(midi) ? laneInScale : laneOutOfScale);
        g.fillRect(lane);
        g.setColour(((midi % 12) + 12) % 12 == 0 ? laneLineC : laneLine);
        g.fillRect(lane.withTop(lane.getBottom() - 1.0f));
    }

    if (noteMap == nullptr)
        return;

    // Time lines: the grid's when there is one and its lines are far enough
    // apart to see, the ruler's steps otherwise.
    if (gridSamples() > 0.0 && gridSamples() / samplesPerPixel >= 5.0)
    {
        drawTimeGrid(g);
    }
    else
    {
    const auto rate = noteMap->sampleRate;
    const auto step = rulerStepSeconds();
    const auto minor = step / 4.0;
    const auto lastSecond = (viewStart + getVisibleLength()) / rate;

    for (auto seconds = std::floor(viewStart / rate / minor) * minor; seconds <= lastSecond + minor; seconds += minor)
    {
        const auto major = std::abs(std::remainder(seconds, step)) < minor * 0.01;
        g.setColour(major ? gridMajor : gridMinor);
        g.fillRect(static_cast<float>(xAtSample(seconds * rate)), static_cast<float>(grid.getY()), 1.0f, static_cast<float>(grid.getHeight()));
    }
    }

    // Outside the part that was read, dimmed.
    const auto readFrom = xAtSample(noteMap->firstSample);
    const auto readTo = xAtSample(noteMap->firstSample + static_cast<double>(noteMap->numSamples));
    g.setColour(panel.withAlpha(0.7f));

    if (readFrom > grid.getX())
        g.fillRect(juce::Rectangle<double>(grid.getX(), grid.getY(), readFrom - grid.getX(), grid.getHeight()).toFloat());

    if (readTo < grid.getRight())
        g.fillRect(juce::Rectangle<double>(readTo, grid.getY(), grid.getRight() - readTo, grid.getHeight()).toFloat());
}

void NoteEditorView::drawTimeGrid(juce::Graphics& g) const
{
    const auto grid = getGridArea();
    const auto step = gridSamples();
    const auto perBeat = juce::jmax(1, juce::roundToInt(1.0 / juce::jmin(1.0, gridBeats)));
    const auto end = viewStart + getVisibleLength();

    for (auto line = static_cast<juce::int64>(std::floor(viewStart / step)); line * step <= end + step; ++line)
    {
        // Every beat stronger than the lines between, every bar (of four) strongest.
        const auto beat = line % perBeat == 0;
        const auto bar = beat && (line / perBeat) % 4 == 0;
        g.setColour(bar ? laneLineC.brighter(0.2f) : beat ? gridMajor : gridMinor);
        g.fillRect(static_cast<float>(xAtSample(static_cast<double>(line) * step)), static_cast<float>(grid.getY()), 1.0f,
                   static_cast<float>(grid.getHeight()));
    }
}

void NoteEditorView::buildNoteShape(int index, const NoteEdit& edit, juce::Path& outline, juce::Path& curve) const
{
    const auto& note = noteMap->notes[static_cast<size_t>(index)];
    const auto& track = noteMap->track;
    const auto moved = static_cast<float>(edit.pitchShift);
    const auto centre = yAtPitch(note.isPitched() ? note.pitch + moved : percussionPitch());
    const auto height = blobHeight(note, edit);
    const auto placedStart = NoteRender::placedStart(note, edit);
    const auto left = static_cast<float>(xAtSample(placedStart));
    const auto right = juce::jmax(left + 3.0f, static_cast<float>(xAtSample(NoteRender::placedEnd(note, edit))) - 2.0f);
    const auto width = right - left;
    const auto lastFrame = juce::jmin(track.size(), note.firstFrame + note.numFrames) - 1;

    auto loudest = 1.0e-6f;

    for (int f = note.firstFrame; f <= lastFrame; ++f)
        loudest = juce::jmax(loudest, track.level[static_cast<size_t>(f)]);

    // The outline: as thick as the note is loud at each moment, rounded off at
    // both ends so a blob reads as one sound.
    const auto points = juce::jlimit(8, 600, juce::roundToInt(width / 3.0f));
    std::vector<juce::Point<float>> lower;
    lower.reserve(static_cast<size_t>(points + 1));

    for (int i = 0; i <= points; ++i)
    {
        const auto t = static_cast<float>(i) / points;
        const auto frame = juce::jlimit(note.firstFrame, juce::jmax(note.firstFrame, lastFrame),
                                        note.firstFrame + static_cast<int>(t * note.numFrames));
        const auto loud = frame <= lastFrame ? track.level[static_cast<size_t>(frame)] / loudest : 1.0f;
        const auto ends = juce::jmin(1.0f, t / 0.06f) * juce::jmin(1.0f, (1.0f - t) / 0.1f);
        const auto half = height * 0.5f * juce::jmax(0.3f, juce::jmin(1.0f, (0.35f + 0.65f * loud)) * ends);
        const auto x = left + t * width;

        if (i == 0)
            outline.startNewSubPath(x, centre - half);
        else
            outline.lineTo(x, centre - half);

        lower.push_back({ x, centre + half });
    }

    for (auto point = lower.rbegin(); point != lower.rend(); ++point)
        outline.lineTo(*point);

    outline.closeSubPath();

    if (! note.isPitched())
        return;

    // The pitch as sung, frame by frame, broken where nothing was pitched:
    // inside the blob, as the design draws it, so a deep vibrato or one wild
    // frame never runs across the lanes around it.
    const auto pixelsPerFrame = track.frameSamples * edit.stretch / samplesPerPixel;
    const auto stride = juce::jmax(1, static_cast<int>(1.0 / juce::jmax(1.0e-6, pixelsPerFrame)));
    auto drawing = false;
    const auto reach = height * 0.5f - 1.5f;
    const auto reshaped = std::abs(edit.modulation - 1.0) >= 1.0e-6 || std::abs(edit.drift - 1.0) >= 1.0e-6;
    const auto curveAsEdited = reshaped ? NoteRender::pitchCurve(*noteMap, index, edit) : std::vector<float> {};

    for (int f = note.firstFrame; f <= lastFrame; f += stride)
    {
        const auto relative = static_cast<size_t>(f - note.firstFrame);
        const auto pitch = reshaped ? (relative < curveAsEdited.size() ? curveAsEdited[relative] - moved : -1.0f)
                                    : track.pitch[static_cast<size_t>(f)];

        if (pitch < 0.0f)
        {
            drawing = false;
            continue;
        }

        const auto x = juce::jlimit(left, right, static_cast<float>(xAtSample(placedStart + (noteMap->timeOfFrame(f) + track.frameSamples * 0.5 - note.start) * edit.stretch)));
        const auto y = juce::jlimit(centre - reach, centre + reach, yAtPitch(pitch + moved));

        if (! drawing)
            curve.startNewSubPath(x, y);
        else
            curve.lineTo(x, y);

        drawing = true;
    }
}

juce::Rectangle<float> NoteEditorView::getNoteArea(int index) const
{
    if (noteMap == nullptr || index < 0 || index >= static_cast<int>(noteMap->notes.size()))
        return {};

    const auto& note = noteMap->notes[static_cast<size_t>(index)];
    const auto centre = yAtPitch(note.isPitched() ? getShownPitch(index) : percussionPitch());
    const auto height = blobHeight(note, editOf(index));
    const auto left = static_cast<float>(xAtSample(getPlacedStart(index)));
    const auto right = juce::jmax(left + 3.0f, static_cast<float>(xAtSample(getPlacedEnd(index))) - 2.0f);
    return { left, centre - height * 0.5f, right - left, height };
}

int NoteEditorView::getNoteAt(juce::Point<int> position) const
{
    if (noteMap == nullptr || ! getGridArea().contains(position))
        return -1;

    // The nearest of the notes under the point, a little room given around
    // each: a thin blob is still easy to hit.
    auto best = -1;
    auto bestDistance = std::numeric_limits<float>::max();

    for (int i = 0; i < static_cast<int>(noteMap->notes.size()); ++i)
    {
        const auto area = getNoteArea(i).expanded(6.0f, 3.0f);

        if (! area.contains(position.toFloat()))
            continue;

        const auto distance = std::abs(area.getCentreY() - static_cast<float>(position.y));

        if (distance < bestDistance)
        {
            bestDistance = distance;
            best = i;
        }
    }

    return best;
}

void NoteEditorView::drawNote(juce::Graphics& g, int index) const
{
    const auto& note = noteMap->notes[static_cast<size_t>(index)];
    const auto selected = std::binary_search(selection.begin(), selection.end(), index);
    const auto hovered = index == hoveredNote;
    const auto area = getNoteArea(index);
    juce::Path outline, curve;
    buildNoteShape(index, editOf(index), outline, curve);
    const auto carrying = (drag == Drag::pitch || drag == Drag::time || drag == Drag::start || drag == Drag::end
                           || drag == Drag::modulation || drag == Drag::drift || drag == Drag::gain) && dragMoved;
    const auto dragging = carrying && (selected || index == dragNote);

    // Where it was before this drag, as an outline: what letting go leaves behind.
    if (dragging && index < static_cast<int>(editsBeforeDrag.size()) && editsBeforeDrag[static_cast<size_t>(index)] != editOf(index))
    {
        juce::Path ghost, ghostCurve;
        buildNoteShape(index, editsBeforeDrag[static_cast<size_t>(index)], ghost, ghostCurve);
        const float dashes[] { 3.0f, 3.0f };
        juce::Path dashed;
        juce::PathStrokeType(1.0f).createDashedStroke(dashed, ghost, dashes, 2);
        g.setColour(Style::text().withAlpha(0.45f));
        g.fillPath(dashed);
    }

    if (hovered && ! selected)
    {
        // A frame round it and a handle at each end: where its length will be taken hold of.
        g.setColour(Style::text().withAlpha(0.55f));
        g.drawRoundedRectangle(area.expanded(4.0f, 4.0f), 6.0f, 1.0f);
        g.setColour(Style::text());
        g.fillRoundedRectangle(area.getX() - 6.0f, area.getCentreY() - 7.0f, 4.0f, 14.0f, 2.0f);
        g.fillRoundedRectangle(area.getRight() + 2.0f, area.getCentreY() - 7.0f, 4.0f, 14.0f, 2.0f);
    }

    const auto fill = selected ? Style::accent() : hovered ? blobHover : blobFill;

    if (editOf(index).muted)
    {
        // Muted: only its outline, and the pitch faint inside it.
        g.setColour(fill.withAlpha(0.16f));
        g.fillPath(outline);
        g.setColour(fill.withAlpha(0.75f));
        g.strokePath(outline, juce::PathStrokeType(1.2f));
        g.setColour(fill.withAlpha(0.5f));
        g.strokePath(curve, juce::PathStrokeType(1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    else
    {
        g.setColour(fill);
        g.fillPath(outline);
        g.setColour(selected ? Style::accent().withMultipliedBrightness(0.35f) : blobCurve);
        g.strokePath(curve, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    const auto drawTip = [&] (const juce::String& text)
    {
        const auto font = Style::mono(10.0f, 500);
        const auto width = juce::GlyphArrangement::getStringWidth(font, text) + 14.0f;
        const auto tip = juce::Rectangle<float>(area.getX(), area.getY() - 23.0f, width, 19.0f);
        g.setColour(card);
        g.fillRoundedRectangle(tip, 4.0f);
        g.setColour(Style::accent());
        g.drawRoundedRectangle(tip, 4.0f, 1.0f);
        g.setColour(Style::text());
        g.setFont(font);
        g.drawText(text, tip, juce::Justification::centred, false);
    };

    // Where the separation tool would cut it.
    if (tool == Tool::separation && hovered && area.expanded(0.0f, 4.0f).contains(pointer.toFloat())
        && getSeparationAt(pointer) < 0)
    {
        g.setColour(Style::accent());
        g.fillRect(static_cast<float>(pointer.x), area.getY() - 4.0f, 1.5f, area.getHeight() + 8.0f);
    }

    // How far in time, or how much of its wobble, while it is carried.
    if (dragging && index == dragNote && drag != Drag::pitch && index < static_cast<int>(editsBeforeDrag.size()))
    {
        const auto rate = noteMap->sampleRate;
        const auto& was = editsBeforeDrag[static_cast<size_t>(index)];

        if (drag == Drag::gain)
        {
            drawTip(gainText(editOf(index).gain));
        }
        else if (drag == Drag::modulation || drag == Drag::drift)
        {
            const auto value = drag == Drag::modulation ? editOf(index).modulation : editOf(index).drift;
            drawTip((drag == Drag::modulation ? TRANS("Modulation ") : TRANS("Drift ")) + juce::String(juce::roundToInt(value * 100.0)) + " %");
        }
        else if (drag == Drag::time)
        {
            const auto moved = (editOf(index).timeShift - was.timeShift) / rate;
            drawTip((moved >= 0.0 ? juce::String("+") : minus) + juce::String(std::abs(moved), 3) + " s");
        }
        else
        {
            const auto length = (getPlacedEnd(index) - getPlacedStart(index)) / rate;
            drawTip(juce::String(length, 2) + " s" + dot + juce::String::fromUTF8("\xc3\x97") + juce::String(editOf(index).stretch, 2));
        }
    }

    if (! note.isPitched())
        return;

    const auto pitch = getShownPitch(index);
    const auto cents = (pitch - std::round(pitch)) * 100.0f;

    if (dragging && index == dragNote && drag == Drag::pitch)
    {
        // From where to where, while it is carried.
        const auto from = note.pitch + static_cast<float>(editsBeforeDrag[static_cast<size_t>(index)].pitchShift);
        const auto arrow = juce::String::fromUTF8(" \xe2\x86\x92 ");
        drawTip(noteName(juce::roundToInt(from)) + arrow + noteName(juce::roundToInt(pitch)) + dot + shiftText(dragShift));
    }
    else if (selected && ! (dragging && index == dragNote))
    {
        // Its name and how far off, above it - not while a time drag's own
        // tip is there.
        const auto text = noteName(juce::roundToInt(pitch)) + " " + centsText(pitch);
        const auto font = Style::mono(10.0f, 500);
        const auto width = juce::GlyphArrangement::getStringWidth(font, text) + 12.0f;
        const auto tag = juce::Rectangle<float>(area.getX(), area.getY() - 21.0f, width, 17.0f);
        g.setColour(Style::accent());
        g.fillRoundedRectangle(tag, 4.0f);
        g.setColour(keyInk);
        g.setFont(font);
        g.drawText(text, tag, juce::Justification::centred, false);
    }
    else if (hovered && std::abs(cents) >= offPitchCents)
    {
        // Off its note: the lane's middle, and by how much.
        const auto middle = yAtPitch(std::round(pitch));
        juce::Path line;
        line.startNewSubPath(area.getX() - 8.0f, middle);
        line.lineTo(area.getRight() + 8.0f, middle);
        juce::Path dashed;
        const float dashes[] { 4.0f, 4.0f };
        juce::PathStrokeType(1.0f).createDashedStroke(dashed, line, dashes, 2);
        g.setColour(Style::accent().withAlpha(0.7f));
        g.fillPath(dashed);

        const auto text = centsText(pitch);
        const auto font = Style::mono(10.0f, 500);
        const auto width = juce::GlyphArrangement::getStringWidth(font, text) + 12.0f;
        const auto badge = juce::Rectangle<float>(area.getRight() - width, area.getBottom() + 4.0f, width, 17.0f);
        g.setColour(Style::record());
        g.fillRoundedRectangle(badge, 4.0f);
        g.setColour(keyInk);
        g.setFont(font);
        g.drawText(text, badge, juce::Justification::centred, false);
    }
}

void NoteEditorView::drawPlayhead(juce::Graphics& g) const
{
    if (shownPlayhead < 0.0)
        return;

    const auto grid = getGridArea();
    const auto x = static_cast<float>(xAtSample(shownPlayhead));

    if (x < grid.getX() || x > grid.getRight())
        return;

    g.setColour(Style::text().withAlpha(0.85f));
    g.fillRect(x, static_cast<float>(grid.getY()), 1.0f, static_cast<float>(grid.getHeight()));
}

void NoteEditorView::drawOverview(juce::Graphics& g) const
{
    const auto bar = getOverviewBarArea();
    g.setColour(Style::strip());
    g.fillRect(bar);
    g.setColour(Style::divider());
    g.fillRect(bar.withHeight(1));

    if (noteMap == nullptr || noteMap->track.size() == 0)
        return;

    // The whole of what was read, as its loudness, and the part on screen.
    const auto area = getOverviewArea().toFloat();
    const auto& track = noteMap->track;
    const auto columns = juce::jmax(1, static_cast<int>(area.getWidth()));
    juce::Path shape;
    std::vector<juce::Point<float>> lower;

    for (int column = 0; column <= columns; ++column)
    {
        const auto from = column * track.size() / (columns + 1);
        const auto to = juce::jmax(from + 1, (column + 1) * track.size() / (columns + 1));
        auto loud = 0.0f;

        for (int f = from; f < juce::jmin(to, track.size()); ++f)
            loud = juce::jmax(loud, track.level[static_cast<size_t>(f)]);

        const auto half = area.getHeight() * 0.5f * juce::jmin(1.0f, loud / juce::jmax(1.0e-6f, track.loudest));
        const auto x = area.getX() + column * area.getWidth() / columns;

        if (column == 0)
            shape.startNewSubPath(x, area.getCentreY() - half);
        else
            shape.lineTo(x, area.getCentreY() - half);

        lower.push_back({ x, area.getCentreY() + half });
    }

    for (auto point = lower.rbegin(); point != lower.rend(); ++point)
        shape.lineTo(*point);

    shape.closeSubPath();
    g.setColour(blobFill.withAlpha(0.55f));
    g.fillPath(shape);

    const auto total = static_cast<double>(juce::jmax(1, noteMap->numSamples));
    const auto left = area.getX() + static_cast<float>((viewStart - noteMap->firstSample) / total) * area.getWidth();
    const auto width = juce::jmax(6.0f, static_cast<float>(getVisibleLength() / total) * area.getWidth());
    const auto window = juce::Rectangle<float>(left, area.getY() - 2.0f, juce::jmin(width, area.getRight() - left), area.getHeight() + 4.0f);
    g.setColour(Style::accent().withAlpha(0.12f));
    g.fillRoundedRectangle(window, 3.0f);
    g.setColour(Style::accent());
    g.drawRoundedRectangle(window, 3.0f, 1.5f);
}

juce::Rectangle<int> NoteEditorView::getParameterRow(int row) const
{
    // Below the inspector's caption and the note's name: a row of 16 for the
    // name and value, the bar under it, 35 a row.
    const auto area = getInspectorArea().reduced(16, 16);
    const auto top = area.getY() + 12 + 10 + 36 + 10 + row * 35;

    if (row < 0 || row >= numParameters || top + 26 > keepButton.getY() - 60)
        return {};

    return { area.getX(), top, area.getWidth(), 25 };
}

juce::Rectangle<int> NoteEditorView::getParameterBar(int row) const
{
    const auto area = getParameterRow(row);
    return area.isEmpty() ? area : juce::Rectangle<int>(area.getX(), area.getY() + 21, area.getWidth(), 4);
}

juce::Rectangle<int> NoteEditorView::getParameterReset(int row) const
{
    const auto area = getParameterRow(row);
    return area.isEmpty() ? area : juce::Rectangle<int>(area.getRight() - 18, area.getY() - 1, 18, 18);
}

double NoteEditorView::parameterAtX(int row, int x) const
{
    const auto bar = getParameterBar(row);
    const auto t = bar.getWidth() > 0 ? juce::jlimit(0.0, 1.0, (x - bar.getX()) / static_cast<double>(bar.getWidth())) : 0.5;

    if (row == 0)
        return std::round(t * 100.0 - 50.0);

    // Decibels, 0 - as sung - in the middle, and caught there.
    if (row == amplitudeRow)
    {
        const auto decibels = std::round((t * 2.0 * amplitudeBarRange - amplitudeBarRange) * 10.0) / 10.0;
        return std::abs(decibels) < 0.5 ? 0.0 : decibels;
    }

    // 100 % - as sung - in the middle, and caught there.
    const auto value = std::round(t * 200.0) / 100.0;
    return std::abs(value - 1.0) < 0.04 ? 1.0 : value;
}

void NoteEditorView::applyParameter(int row, double value, const std::vector<NoteEdit>& from)
{
    if (noteMap == nullptr || from.size() != edits.size())
        return;

    edits = from;

    for (const auto index : selection)
    {
        const auto& note = noteMap->notes[static_cast<size_t>(index)];
        auto& edit = edits[static_cast<size_t>(index)];

        // A hit's level can change; it has no pitch to.
        if (row == amplitudeRow)
        {
            edit.gain = juce::jlimit(quietestGain, loudestGain, value);
            continue;
        }

        if (! note.isPitched())
            continue;

        if (row == 0)
        {
            // The same semitone, this many cents off it.
            const auto semitone = std::round(note.pitch + from[static_cast<size_t>(index)].pitchShift);
            edit.pitchShift = semitone + juce::jlimit(-50.0, 50.0, value) / 100.0 - note.pitch;
        }
        else if (row == 1)
        {
            edit.modulation = juce::jlimit(0.0, 2.0, value);
        }
        else if (row == 2)
        {
            edit.drift = juce::jlimit(0.0, 2.0, value);
        }
    }

    refreshButtons();
    repaint();
}

void NoteEditorView::setParameter(int row, double value)
{
    if (! isEditable(row))
        return;

    auto before = edits;
    applyParameter(row, value, before);
    commitEdits(std::move(before), row == 0 ? TRANS("Pitch center") : row == 1 ? TRANS("Pitch modulation")
                                   : row == 2 ? TRANS("Pitch drift") : TRANS("Amplitude"));
}

void NoteEditorView::resetParameter(int row)
{
    if (noteMap == nullptr || ! isEditable(row))
        return;

    auto before = edits;

    for (const auto index : selection)
    {
        auto& edit = edits[static_cast<size_t>(index)];

        if (row == 0)
            edit.pitchShift = 0.0;
        else if (row == 1)
            edit.modulation = 1.0;
        else if (row == 2)
            edit.drift = 1.0;
        else
        {
            edit.gain = 0.0;
            edit.muted = false;
        }
    }

    commitEdits(std::move(before), TRANS("Reset"));
}

void NoteEditorView::drawInspector(juce::Graphics& g) const
{
    const auto bounds = getInspectorArea();
    g.setColour(panel);
    g.fillRect(bounds);
    g.setColour(Style::divider());
    g.fillRect(bounds.withWidth(1));

    auto area = bounds.reduced(16, 16);
    auto head = area.removeFromTop(12);
    Style::drawCaption(g, TRANS("Inspector"), head);
    g.setColour(keyLabel);
    g.setFont(Style::mono(10.0f));
    const auto count = static_cast<int>(selection.size());
    g.drawText(count == 0 ? TRANS("No note") : count == 1 ? TRANS("1 note") : juce::String(count) + TRANS(" notes"),
               head, juce::Justification::centredRight, false);
    area.removeFromTop(10);

    const NoteMap::Note* note = noteMap != nullptr && ! selection.empty() ? &noteMap->notes[static_cast<size_t>(selection.front())]
                                                                          : nullptr;

    // The note's name, large, and how far off it is.
    auto title = area.removeFromTop(36);

    if (note == nullptr)
    {
        g.setColour(Style::label());
        g.setFont(Style::sans(12.0f));
        g.drawFittedText(TRANS("Click a note to see it here."), title, juce::Justification::centredLeft, 2);
    }
    else
    {
        const auto shown = getShownPitch(selection.front());
        const auto name = note->isPitched() ? noteName(juce::roundToInt(shown)) : TRANS("Hit");
        const auto nameFont = Style::sans(30.0f, 700);
        const auto nameWidth = juce::roundToInt(juce::GlyphArrangement::getStringWidth(nameFont, name)) + 2;
        g.setColour(Style::accent());
        g.setFont(nameFont);
        g.drawText(name, title.removeFromLeft(nameWidth), juce::Justification::centredLeft, false);

        if (note->isPitched())
        {
            g.setColour(Style::soft());
            g.setFont(Style::mono(13.0f));
            const auto shift = shiftOf(selection.front());
            g.drawText(centsText(shown) + (std::abs(shift) > 1.0e-6 ? dot + shiftText(shift) : juce::String()),
                       title.withTrimmedLeft(10).withTrimmedTop(6), juce::Justification::centredLeft, false);
        }
    }

    area.removeFromTop(10);

    // What each tool has changed, as it stands.
    struct Parameter { juce::String name, value; float fill; bool editable; };
    const auto shownPitch = note != nullptr ? getShownPitch(selection.front()) : 0.0f;
    const auto cents = note != nullptr && note->isPitched() ? (shownPitch - std::round(shownPitch)) * 100.0f : 0.0f;
    const auto blank = note == nullptr;
    const auto pitched = note != nullptr && note->isPitched();
    const auto edit = note != nullptr ? editOf(selection.front()) : NoteEdit {};
    const auto dash = juce::String::fromUTF8("\xe2\x80\x94");
    const auto percent = [] (double value) { return juce::String(juce::roundToInt(value * 100.0)) + " %"; };
    const Parameter parameters[] {
        { TRANS("Pitch center"), pitched ? centsText(shownPitch) : dash, 0.5f + cents / 100.0f, true },
        { TRANS("Pitch modulation"), pitched ? percent(edit.modulation) : dash, static_cast<float>(edit.modulation * 0.5), true },
        { TRANS("Pitch drift"), pitched ? percent(edit.drift) : dash, static_cast<float>(edit.drift * 0.5), true },
        { TRANS("Formant"), blank ? dash : "0.0 st", 0.5f, false },
        { TRANS("Amplitude"), blank ? dash : edit.muted ? TRANS("Muted") : gainText(edit.gain),
          static_cast<float>(0.5 + edit.gain / (2.0 * amplitudeBarRange)), true },
        { TRANS("Sibilant"), blank ? dash : "0 %", 0.5f, false },
    };

    Style::drawCaption(g, TRANS("On close"), keepButton.getBounds().withX(area.getX()).withRight(keepButton.getX() - 6));

    for (int i = 0; i < numParameters; ++i)
    {
        const auto& parameter = parameters[i];
        auto row = getParameterRow(i);

        if (row.isEmpty())
            break;

        // The rows a later step brings, dimmer: there, but not yet changed here.
        const auto live = parameter.editable && (pitched || (i == amplitudeRow && ! blank));
        auto label = row.removeFromTop(16);
        g.setColour(Style::soft().withMultipliedAlpha(parameter.editable ? 1.0f : 0.55f));
        g.setFont(Style::sans(12.0f));
        g.drawText(parameter.name, label, juce::Justification::centredLeft, false);

        const auto reset = getParameterReset(i).toFloat();
        g.setColour(barTrack);
        g.fillRoundedRectangle(reset, 4.0f);
        Style::drawGlyph(g, Style::Glyph::reset, reset.reduced(4.0f), live ? Style::text().withAlpha(0.8f) : keyLabel.withAlpha(0.4f));
        label.removeFromRight(24);
        g.setColour(live ? Style::text() : Style::soft().withMultipliedAlpha(0.6f));
        g.setFont(Style::mono(11.0f));
        g.drawText(parameter.value, label, juce::Justification::centredRight, false);

        const auto track = getParameterBar(i).toFloat();
        g.setColour(barTrack);
        g.fillRoundedRectangle(track, 2.0f);

        if (! blank)
        {
            g.setColour(live ? Style::accent().withAlpha(0.85f) : blobFill.withAlpha(0.5f));
            g.fillRoundedRectangle(track.withWidth(track.getWidth() * juce::jlimit(0.0f, 1.0f, parameter.fill)), 2.0f);

            // The middle - as sung - marked on the bars that scale.
            if (i == 1 || i == 2 || i == amplitudeRow)
            {
                g.setColour(Style::text().withAlpha(0.5f));
                g.fillRect(track.getCentreX() - 0.5f, track.getY() - 2.0f, 1.0f, track.getHeight() + 4.0f);
            }
        }
    }

    auto shownRows = 0;

    while (shownRows < numParameters && ! getParameterRow(shownRows).isEmpty())
        ++shownRows;

    if (shownRows == 0)
        return;

    area.setY(getParameterRow(0).getY() + 35 * shownRows);

    // Where and how long.
    if (area.getY() + 40 <= keepButton.getY() - 8)
    {
        g.setColour(Style::divider());
        g.fillRect(area.removeFromTop(1));
        area.removeFromTop(10);
        auto row = area.removeFromTop(28);
        auto start = row.removeFromLeft(row.getWidth() / 2);
        Style::drawCaption(g, TRANS("Start"), start.removeFromTop(10));
        Style::drawCaption(g, TRANS("Length"), row.removeFromTop(10));
        g.setColour(Style::text());
        g.setFont(Style::mono(11.0f));

        if (note != nullptr)
        {
            const auto index = selection.front();
            g.drawText(formatTime(getPlacedStart(index) / noteMap->sampleRate), start.withTrimmedTop(3), juce::Justification::centredLeft, false);
            g.drawText(juce::String((getPlacedEnd(index) - getPlacedStart(index)) / noteMap->sampleRate, 2) + " s", row.withTrimmedTop(3),
                       juce::Justification::centredLeft, false);
        }
        else
        {
            g.drawText(dash, start.withTrimmedTop(3), juce::Justification::centredLeft, false);
            g.drawText(dash, row.withTrimmedTop(3), juce::Justification::centredLeft, false);
        }
    }
}

void NoteEditorView::drawFooter(juce::Graphics& g) const
{
    auto bar = getFooterArea();
    g.setColour(footer);
    g.fillRect(bar);
    g.setColour(Style::divider());
    g.fillRect(bar.removeFromTop(1));
    bar = bar.reduced(16, 0);
    g.setColour(keyLabel);
    g.setFont(Style::sans(10.0f));
    const auto hints = tool == Tool::pitch ? TRANS("Drag modulation") + dot + TRANS("Alt+drag drift") + dot + TRANS("Double-click straighten") + dot + TRANS("Space play")
                     : tool == Tool::amplitude ? TRANS("Drag louder or quieter") + dot + TRANS("Double-click mute") + dot + TRANS("Space play")
                     : tool == Tool::separation ? TRANS("Click split") + dot + TRANS("Double-click between notes join") + dot + TRANS("Space play")
                     : tool == Tool::timing ? TRANS("Drag time") + dot + TRANS("Drag ends length") + dot + TRANS("Alt free") + dot + TRANS("Space play")
                     : TRANS("Drag pitch or time") + dot + TRANS("Ends length") + dot + TRANS("Alt free") + dot + TRANS("Double-click snap")
                           + dot + TRANS("Space play");
    const auto hintsWidth = juce::roundToInt(juce::GlyphArrangement::getStringWidth(Style::sans(10.0f), hints)) + 4;
    g.drawText(hints, bar.removeFromRight(hintsWidth), juce::Justification::centredRight, false);
    g.drawText(getStatusText(), bar, juce::Justification::centredLeft, true);
}

//==============================================================================
NoteEditorView::Grip NoteEditorView::getGripAt(int index, juce::Point<int> position) const
{
    const auto area = getNoteArea(index);

    if (area.isEmpty() || ! area.expanded(6.0f, 3.0f).contains(position.toFloat()))
        return Grip::none;

    // Its ends, where its length is taken hold of - only on a note wide
    // enough to have a middle left to drag by.
    if (area.getWidth() >= 16.0f)
    {
        if (static_cast<float>(position.x) <= area.getX() + 4.0f)
            return Grip::start;

        if (static_cast<float>(position.x) >= area.getRight() - 4.0f)
            return Grip::end;
    }

    return Grip::body;
}

int NoteEditorView::getSeparationAt(juce::Point<int> position) const
{
    if (noteMap == nullptr || ! getGridArea().contains(position))
        return -1;

    // Two notes close enough to be one: no more than a short consonant apart.
    const auto widest = 0.15 * noteMap->sampleRate;

    for (int i = 0; i + 1 < static_cast<int>(noteMap->notes.size()); ++i)
    {
        const auto end = getPlacedEnd(i);
        const auto next = getPlacedStart(i + 1);

        if (next - end > widest)
            continue;

        if (position.x < xAtSample(end) - 5.0 || position.x > xAtSample(next) + 5.0)
            continue;

        const auto a = getNoteArea(i);
        const auto b = getNoteArea(i + 1);

        if (position.y >= juce::jmin(a.getY(), b.getY()) - 4.0f && position.y <= juce::jmax(a.getBottom(), b.getBottom()) + 4.0f)
            return i;
    }

    return -1;
}

void NoteEditorView::mouseMove(const juce::MouseEvent& event)
{
    const auto note = getNoteAt(event.getPosition());
    const auto moved = pointer != event.getPosition();
    pointer = event.getPosition();

    // What a press would take hold of, as the pointer says.
    auto cursor = juce::MouseCursor::NormalCursor;

    if (tool == Tool::separation)
    {
        if (getSeparationAt(pointer) >= 0)
            cursor = juce::MouseCursor::PointingHandCursor;
        else if (note >= 0)
            cursor = juce::MouseCursor::IBeamCursor;
    }
    else if (note >= 0)
    {
        const auto grip = getGripAt(note, pointer);

        if (grip == Grip::start || grip == Grip::end)
            cursor = juce::MouseCursor::LeftRightResizeCursor;
        else if (tool == Tool::timing)
            cursor = juce::MouseCursor::DraggingHandCursor;
    }

    setMouseCursor(cursor);

    if (note != hoveredNote || (tool == Tool::separation && moved))
    {
        hoveredNote = note;
        repaint(getGridArea());
    }
}
void NoteEditorView::mouseExit(const juce::MouseEvent&)
{
    if (hoveredNote >= 0)
    {
        hoveredNote = -1;
        repaint(getGridArea());
    }
}

void NoteEditorView::mouseDown(const juce::MouseEvent& event)
{
    grabKeyboardFocus();

    if (noteMap == nullptr)
        return;

    if (getOverviewBarArea().contains(event.getPosition()))
    {
        const auto area = getOverviewArea().toFloat();
        const auto total = static_cast<double>(juce::jmax(1, noteMap->numSamples));
        const auto left = area.getX() + (viewStart - noteMap->firstSample) / total * area.getWidth();
        const auto width = getVisibleLength() / total * area.getWidth();
        const auto x = static_cast<double>(event.x);

        // Inside the window it is carried; outside, it jumps there, centred.
        overviewGrabOffset = x >= left && x <= left + width ? x - left : width * 0.5;
        drag = Drag::overview;
        moveViewToOverview(event.x);
        return;
    }

    // The inspector's bars set the selected notes, and its buttons reset them.
    if (getInspectorArea().contains(event.getPosition()))
    {
        for (int row = 0; row < numParameters; ++row)
        {
            if (selection.empty())
                break;

            if (! isEditable(row))
                continue;

            if (getParameterReset(row).contains(event.getPosition()))
            {
                resetParameter(row);
                return;
            }

            if (getParameterRow(row).contains(event.getPosition()))
            {
                drag = Drag::parameter;
                dragParameter = row;
                dragMoved = true;
                editsBeforeDrag = edits;
                applyParameter(row, parameterAtX(row, event.x), editsBeforeDrag);
                return;
            }
        }

        return;
    }

    if (! getGridArea().contains(event.getPosition()))
        return;

    const auto note = getNoteAt(event.getPosition());
    const auto adding = event.mods.isShiftDown() || event.mods.isCtrlDown() || event.mods.isCommandDown();

    // The separation tool cuts where it is pressed - except on a boundary,
    // which a double-click joins.
    if (tool == Tool::separation)
    {
        if (note >= 0 && getSeparationAt(event.getPosition()) < 0)
            splitNote(note, sampleAtX(event.x));

        return;
    }

    if (note < 0)
    {
        if (! adding)
            setSelection({});

        return;
    }

    if (adding)
    {
        auto next = selection;

        if (const auto found = std::find(next.begin(), next.end(), note); found != next.end())
            next.erase(found);
        else
            next.push_back(note);

        setSelection(next);
    }
    else if (std::binary_search(selection.begin(), selection.end(), note))
    {
        // Already one of the selected: they all go with it if it is dragged.
        narrowOnRelease = selection.size() > 1;
    }
    else
    {
        setSelection({ note });
    }

    // Taken hold of: by an end for its length; otherwise sideways for its
    // time and - with the Main tool - up or down for its pitch, the others
    // selected going with it.
    if (std::binary_search(selection.begin(), selection.end(), note))
    {
        const auto grip = getGripAt(note, event.getPosition());
        drag = tool == Tool::amplitude ? Drag::gain
             : tool == Tool::pitch ? (noteMap->notes[static_cast<size_t>(note)].isPitched()
                                          ? (event.mods.isAltDown() ? Drag::drift : Drag::modulation) : Drag::none)
             : grip == Grip::start ? Drag::start : grip == Grip::end ? Drag::end
             : tool == Tool::timing ? Drag::time : Drag::undecided;
        dragNote = note;
        dragStartX = event.x;
        dragStartY = event.y;
        dragMoved = false;
        dragShift = 0.0;
        editsBeforeDrag = edits;
    }
}

void NoteEditorView::mouseDrag(const juce::MouseEvent& event)
{
    if (drag == Drag::overview)
    {
        moveViewToOverview(event.x);
        return;
    }

    if (drag == Drag::parameter)
    {
        applyParameter(dragParameter, parameterAtX(dragParameter, event.x), editsBeforeDrag);
        return;
    }

    if (drag == Drag::none || noteMap == nullptr || dragNote < 0 || dragNote >= static_cast<int>(edits.size()))
        return;

    const auto dx = event.x - dragStartX;
    const auto dy = event.y - dragStartY;

    // A few pixels before it counts: a click that wobbles is still a click.
    if (! dragMoved && juce::jmax(std::abs(dx), std::abs(dy)) < 4)
        return;

    // The Main tool goes the way the drag started, and stays that way.
    if (drag == Drag::undecided)
    {
        if (std::abs(dy) > std::abs(dx))
            drag = noteMap->notes[static_cast<size_t>(dragNote)].isPitched() ? Drag::pitch : Drag::none;
        else
            drag = Drag::time;

        if (drag == Drag::none)
            return;
    }

    dragMoved = true;
    narrowOnRelease = false;
    const auto free = event.mods.isAltDown();
    const auto raw = dx * samplesPerPixel;
    const auto& grabbed = noteMap->notes[static_cast<size_t>(dragNote)];
    edits = editsBeforeDrag;

    if (drag == Drag::pitch)
    {
        const auto from = grabbed.pitch + static_cast<float>(editsBeforeDrag[static_cast<size_t>(dragNote)].pitchShift);
        dragShift = snappedShift(from, (dragStartY - event.y) / static_cast<double>(laneHeight()), free);

        for (const auto index : selection)
            if (noteMap->notes[static_cast<size_t>(index)].isPitched())
                edits[static_cast<size_t>(index)].pitchShift += dragShift;
    }
    else if (drag == Drag::time)
    {
        // The grabbed note's start onto the grid; the others the same distance.
        const auto start = NoteRender::placedStart(grabbed, editsBeforeDrag[static_cast<size_t>(dragNote)]);
        const auto target = free ? start + raw : snapToGrid(start + raw);
        const auto delta = std::round(movableRange(selection, editsBeforeDrag).clipValue(target - start));

        for (const auto index : selection)
            edits[static_cast<size_t>(index)].timeShift += delta;
    }
    else if (drag == Drag::end)
    {
        const auto end = NoteRender::placedEnd(grabbed, editsBeforeDrag[static_cast<size_t>(dragNote)]) + raw;
        edits[static_cast<size_t>(dragNote)] = withEnd(dragNote, editsBeforeDrag, free ? end : snapToGrid(end));
    }
    else if (drag == Drag::modulation || drag == Drag::drift)
    {
        // A percent a pixel, the same for every selected note; 100 % holds a
        // moment on the way past, so as sung is easy to come back to.
        auto change = (dragStartY - event.y) / 100.0;

        if (std::abs(editsBeforeDrag[static_cast<size_t>(dragNote)].*(drag == Drag::modulation ? &NoteEdit::modulation : &NoteEdit::drift)
                     + change - 1.0) < 0.03)
            change = 1.0 - editsBeforeDrag[static_cast<size_t>(dragNote)].*(drag == Drag::modulation ? &NoteEdit::modulation : &NoteEdit::drift);

        dragShift = change;
        const auto member = drag == Drag::modulation ? &NoteEdit::modulation : &NoteEdit::drift;

        for (const auto index : selection)
            if (noteMap->notes[static_cast<size_t>(index)].isPitched())
                edits[static_cast<size_t>(index)].*member = juce::jlimit(0.0, 2.0, editsBeforeDrag[static_cast<size_t>(index)].*member + change);
    }
    else if (drag == Drag::gain)
    {
        // A tenth of a decibel a pixel, the same for every selected note;
        // 0 dB holds a moment on the way past.
        auto change = (dragStartY - event.y) / 10.0;
        const auto grabbedGain = editsBeforeDrag[static_cast<size_t>(dragNote)].gain;

        if (std::abs(grabbedGain + change) < 0.3 && std::abs(grabbedGain) >= 0.3)
            change = -grabbedGain;

        dragShift = change;

        for (const auto index : selection)
            edits[static_cast<size_t>(index)].gain = juce::jlimit(quietestGain, loudestGain, editsBeforeDrag[static_cast<size_t>(index)].gain + change);
    }
    else if (drag == Drag::start)
    {
        const auto start = NoteRender::placedStart(grabbed, editsBeforeDrag[static_cast<size_t>(dragNote)]) + raw;
        edits[static_cast<size_t>(dragNote)] = withStart(dragNote, editsBeforeDrag, free ? start : snapToGrid(start));
    }

    repaint();
}
void NoteEditorView::mouseUp(const juce::MouseEvent& event)
{
    const auto was = drag;
    drag = Drag::none;

    if (dragMoved && was != Drag::none && was != Drag::overview && was != Drag::undecided)
    {
        // Only now does the audio follow: rendering on every pixel of a drag
        // would make the drag itself stutter.
        dragMoved = false;
        commitEdits(std::move(editsBeforeDrag), was == Drag::pitch ? TRANS("Move pitch")
                                                : was == Drag::time ? TRANS("Move time")
                                                : was == Drag::modulation ? TRANS("Pitch modulation")
                                                : was == Drag::drift ? TRANS("Pitch drift")
                                                : was == Drag::gain ? TRANS("Amplitude")
                                                : was == Drag::parameter ? TRANS("Inspector") : TRANS("Note length"));
        editsBeforeDrag.clear();
        repaint();
        return;
    }

    dragMoved = false;
    editsBeforeDrag.clear();

    if (narrowOnRelease)
    {
        narrowOnRelease = false;

        if (const auto note = getNoteAt(event.getPosition()); note >= 0)
            setSelection({ note });
    }
}
void NoteEditorView::mouseDoubleClick(const juce::MouseEvent& event)
{
    if (noteMap == nullptr)
        return;

    if (tool == Tool::separation)
    {
        if (const auto boundary = getSeparationAt(event.getPosition()); boundary >= 0)
            joinNotes(boundary);

        return;
    }

    // An inspector row double-clicked goes back to as sung.
    if (getInspectorArea().contains(event.getPosition()))
    {
        for (int row = 0; row < numParameters; ++row)
            if (isEditable(row) && getParameterRow(row).contains(event.getPosition()))
                resetParameter(row);

        return;
    }

    const auto note = getNoteAt(event.getPosition());

    if (note < 0 || (tool != Tool::main && tool != Tool::pitch && tool != Tool::amplitude))
        return;

    // The note double-clicked, and the others selected with it: snapped onto
    // its semitone, or - with the Pitch tool - straightened, or - with the
    // Amplitude tool - muted.
    const auto notes = std::binary_search(selection.begin(), selection.end(), note) ? selection : std::vector<int> { note };

    if (tool == Tool::amplitude)
    {
        toggleMute(notes);
        return;
    }

    if (tool == Tool::main)
    {
        snapNotesToPitch(notes);
        return;
    }

    auto before = edits;

    for (const auto index : notes)
    {
        if (! noteMap->notes[static_cast<size_t>(index)].isPitched())
            continue;

        edits[static_cast<size_t>(index)].modulation = 0.0;
        edits[static_cast<size_t>(index)].drift = 0.0;
    }

    commitEdits(std::move(before), TRANS("Straighten"));
}
void NoteEditorView::moveViewToOverview(int x)
{
    if (noteMap == nullptr)
        return;

    const auto area = getOverviewArea().toFloat();
    const auto total = static_cast<double>(juce::jmax(1, noteMap->numSamples));
    viewStart = noteMap->firstSample + (x - overviewGrabOffset - area.getX()) / juce::jmax(1.0f, area.getWidth()) * total;
    clampView();
    repaint();
}

void NoteEditorView::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (noteMap == nullptr)
        return;

    const auto delta = std::abs(wheel.deltaY) > std::abs(wheel.deltaX) ? wheel.deltaY : -wheel.deltaX;

    if (event.mods.isCtrlDown() || event.mods.isCommandDown())
    {
        zoomBy(std::pow(0.8, delta * 4.0), juce::jlimit(static_cast<double>(getGridArea().getX()),
                                                       static_cast<double>(getGridArea().getRight()), static_cast<double>(event.x)));
        return;
    }

    const auto overGrid = getGridArea().contains(event.getPosition()) || getKeysArea().contains(event.getPosition());

    if (event.mods.isShiftDown() || ! overGrid || std::abs(wheel.deltaX) > std::abs(wheel.deltaY))
    {
        viewStart -= delta * getVisibleLength() * 0.25;
        clampView();
        repaint();
        return;
    }

    // Up and down the notes, a few semitones at a click.
    topPitch += delta * 12.0f;
    clampView();
    repaint();
}

bool NoteEditorView::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::spaceKey)
    {
        togglePlayback();
        return true;
    }

    if (noteMap == nullptr || noteMap->notes.empty())
        return false;

    const auto count = static_cast<int>(noteMap->notes.size());

    if (key == juce::KeyPress::escapeKey)
    {
        // A drag under way goes back where it started; otherwise the selection goes.
        if (drag != Drag::none && drag != Drag::overview && drag != Drag::undecided && dragMoved)
        {
            edits = editsBeforeDrag;
            drag = Drag::none;
            dragMoved = false;
            repaint();
            return true;
        }

        setSelection({});
        return true;
    }

    // The next note along, or the one before, kept on screen.
    if (key.getKeyCode() == juce::KeyPress::rightKey || key.getKeyCode() == juce::KeyPress::leftKey)
    {
        const auto forward = key.getKeyCode() == juce::KeyPress::rightKey;
        auto next = selection.empty() ? (forward ? noteMap->noteAt(viewStart) : count - 1)
                                      : (forward ? selection.back() + 1 : selection.front() - 1);

        if (selection.empty() && next < 0)
        {
            next = 0;

            while (next < count && getPlacedEnd(next) < viewStart)
                ++next;
        }

        next = juce::jlimit(0, count - 1, next);
        setSelection({ next });
        const auto& note = noteMap->notes[static_cast<size_t>(next)];

        if (getPlacedStart(next) < viewStart || getPlacedEnd(next) > viewStart + getVisibleLength())
        {
            viewStart = getPlacedStart(next) - getVisibleLength() * 0.2;
            clampView();
        }

        if (note.isPitched() && (yAtPitch(getShownPitch(next)) < getGridArea().getY() || yAtPitch(getShownPitch(next)) > getGridArea().getBottom()))
            centrePitches();

        repaint();
        return true;
    }

    const auto keyCode = key.getKeyCode() >= 'A' && key.getKeyCode() <= 'Z' ? key.getKeyCode() - 'A' + 'a' : key.getKeyCode();
    const auto command = key.getModifiers().isCtrlDown() || key.getModifiers().isCommandDown();

    if (command && (keyCode == 'z' || keyCode == 'y'))
    {
        if (keyCode == 'y' || key.getModifiers().isShiftDown())
            redo();
        else
            undo();

        return true;
    }

    // A semitone at a press, or a cent at a press with Alt.
    if ((key.getKeyCode() == juce::KeyPress::upKey || key.getKeyCode() == juce::KeyPress::downKey) && ! selection.empty())
    {
        const auto step = key.getModifiers().isAltDown() ? 0.01 : 1.0;
        shiftNotes(selection, key.getKeyCode() == juce::KeyPress::upKey ? step : -step);
        return true;
    }

    if (! command && ! key.getModifiers().isAltDown() && (keyCode == '1' || keyCode == '2' || keyCode == '4' || keyCode == '5' || keyCode == '6'))
    {
        setTool(keyCode == '1' ? Tool::main : keyCode == '2' ? Tool::pitch : keyCode == '4' ? Tool::amplitude
                : keyCode == '5' ? Tool::timing : Tool::separation);
        return true;
    }

    if (keyCode == 'a' && command)
    {
        std::vector<int> all(static_cast<size_t>(count));

        for (int i = 0; i < count; ++i)
            all[static_cast<size_t>(i)] = i;

        setSelection(all);
        return true;
    }

    if (key.getTextCharacter() == '+' || key.getTextCharacter() == '=')
    {
        zoomBy(0.5, getGridArea().getCentreX());
        return true;
    }

    if (key.getTextCharacter() == '-')
    {
        zoomBy(2.0, getGridArea().getCentreX());
        return true;
    }

    return false;
}

void NoteEditorView::togglePlayback()
{
    if (positionCallback && positionCallback() >= 0.0)
    {
        if (stopCallback)
            stopCallback();

        return;
    }

    if (! playCallback || noteMap == nullptr)
        return;

    auto from = static_cast<int>(viewStart);
    auto to = noteMap->firstSample + noteMap->numSamples;

    if (! selection.empty())
        from = static_cast<int>(getPlacedStart(selection.front()));

    playCallback(from, to, false);
    playheadTimer.startTimerHz(30);
}

void NoteEditorView::followPlayhead()
{
    const auto position = positionCallback ? positionCallback() : -1.0;

    if (position < 0.0)
    {
        playheadTimer.stopTimer();

        if (shownPlayhead >= 0.0)
        {
            shownPlayhead = -1.0;
            repaint();
        }

        return;
    }

    shownPlayhead = position;

    // A page on at the right edge, with the playhead a little in from the left.
    if (position > viewStart + getVisibleLength() || position < viewStart)
    {
        viewStart = position - getVisibleLength() * 0.05;
        clampView();
    }

    repaint();
}

//==============================================================================
void NoteEditorView::buttonClicked(juce::Button* button)
{
    if (button == &backButton)
    {
        if (onBackToWaveform)
            onBackToWaveform();
    }
    else if (button == &playButton)
    {
        if (! positionCallback || positionCallback() < 0.0)
            togglePlayback();
    }
    else if (button == &stopButton)
    {
        if (stopCallback)
            stopCallback();
    }
    else if (button == &loopButton)
    {
        if (playCallback && noteMap != nullptr && ! selection.empty())
        {
            playCallback(static_cast<int>(getPlacedStart(selection.front())), static_cast<int>(getPlacedEnd(selection.back())), true);
            playheadTimer.startTimerHz(30);
        }
    }
    else if (button == &mainToolButton) setTool(Tool::main);
    else if (button == &pitchToolButton) setTool(Tool::pitch);
    else if (button == &amplitudeToolButton) setTool(Tool::amplitude);
    else if (button == &timingToolButton) setTool(Tool::timing);
    else if (button == &correctPitchButton) showMacro(Macro::correctPitch);
    else if (button == &quantizeButton) showMacro(Macro::quantizeTime);
    else if (button == &levelingButton) showMacro(Macro::leveling);
    else if (button == &separationToolButton) setTool(Tool::separation);
    else if (button == &gridButton) showGridMenu();
    else if (button == &undoButton) undo();
    else if (button == &redoButton) redo();
    else if (button == &snapToNoteButton) snapNotesToPitch(selection);
    else if (button == &resetAllButton)
    {
        if (selection.empty())
        {
            std::vector<int> all(edits.size());

            for (size_t i = 0; i < all.size(); ++i)
                all[i] = static_cast<int>(i);

            resetNotes(all);
        }
        else
        {
            resetNotes(selection);
        }
    }
    else if (button == &snapOffButton) setSnap(Snap::off);
    else if (button == &snapChromaticButton) setSnap(Snap::chromatic);
    else if (button == &snapScaleButton) setSnap(Snap::scale);
    else if (button == &keyButton) showKeyMenu();
    else if (button == &detectButton) showDetectionMenu();
    else if (button == &keepButton) showKeepMenu();
    else if (button == &pianoRollButton)
    {
        if (onSendToPianoRoll)
            onSendToPianoRoll();
    }
}

void NoteEditorView::showKeyMenu()
{
    juce::PopupMenu menu;
    menu.addItem(1, TRANS("None"), true, keyTonic < 0);
    menu.addSeparator();

    for (int tonic = 0; tonic < 12; ++tonic)
        menu.addItem(100 + tonic, keyName(tonic, false), true, keyTonic == tonic && ! keyMinor);

    menu.addSeparator();

    for (int tonic = 0; tonic < 12; ++tonic)
        menu.addItem(200 + tonic, keyName(tonic, true), true, keyTonic == tonic && keyMinor);

    juce::Component::SafePointer<NoteEditorView> self(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&keyButton), [self] (int result)
    {
        if (self == nullptr || result == 0)
            return;

        if (result == 1)
            self->setKey(-1, false);
        else
            self->setKey(result % 100, result >= 200);
    });
}

void NoteEditorView::showGridMenu()
{
    juce::PopupMenu menu;
    const auto bpm = tempoSource ? tempoSource() : 120.0;
    menu.addSectionHeader(TRANS("Time grid at ") + juce::String(bpm, 1) + " BPM");
    const double beats[] { 0.0, 1.0, 0.5, 0.25, 0.125 };

    for (int i = 0; i < 5; ++i)
        menu.addItem(i + 1, i == 0 ? TRANS("Off") : "1/" + juce::String(juce::roundToInt(4.0 / beats[i])), true,
                     std::abs(gridBeats - beats[i]) < 1.0e-9);

    juce::Component::SafePointer<NoteEditorView> self(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&gridButton), [self, beats] (int result)
    {
        if (self != nullptr && result > 0)
            self->setGrid(beats[result - 1]);
    });
}

void NoteEditorView::showKeepMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader(TRANS("When the project closes"));
    menu.addItem(1, TRANS("Ask"), true, keepChoice == NoteKeepChoice::ask);
    menu.addItem(2, TRANS("Keep editable"), true, keepChoice == NoteKeepChoice::keepEditable);
    menu.addItem(3, TRANS("Apply edits"), true, keepChoice == NoteKeepChoice::applyEdits);
    menu.addSeparator();
    menu.addItem(4, TRANS("Apply edits now"), noteMap != nullptr);

    juce::Component::SafePointer<NoteEditorView> self(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&keepButton), [self] (int result)
    {
        if (self == nullptr || result <= 0)
            return;

        if (result == 4)
        {
            if (self->onApplyNow)
                self->onApplyNow();

            return;
        }

        const auto choice = result == 2 ? NoteKeepChoice::keepEditable : result == 3 ? NoteKeepChoice::applyEdits : NoteKeepChoice::ask;

        if (self->onKeepChoiceChosen)
            self->onKeepChoiceChosen(choice);
        else
            self->setKeepChoice(choice);
    });
}

void NoteEditorView::showDetectionMenu()
{
    juce::PopupMenu menu;
    const auto current = noteMap != nullptr ? noteMap->detection : NoteDetection::melodic;
    const NoteDetection ways[] { NoteDetection::melodic, NoteDetection::percussivePitched, NoteDetection::percussive,
                                 NoteDetection::universal };

    for (int i = 0; i < 4; ++i)
        menu.addItem(i + 1, NoteDetections::getName(ways[i]) + (NoteDetections::isAvailable(ways[i]) ? juce::String() : TRANS(" (later)")),
                     NoteDetections::isAvailable(ways[i]), ways[i] == current);

    juce::Component::SafePointer<NoteEditorView> self(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&detectButton), [self, current, ways] (int result)
    {
        if (self == nullptr || result <= 0 || ways[result - 1] == current)
            return;

        if (self->onDetectionChosen)
            self->onDetectionChosen(ways[result - 1]);
    });
}

//==============================================================================
NoteMacroCard::NoteMacroCard(Macro kind, const juce::String& notes, const juce::String& scale)
    : macro(kind), notesText(notes), scaleText(scale)
{
    applyButton.setFilled(true);
    cancelButton.onClick = [this] { if (onCancel) onCancel(); };
    applyButton.onClick = [this] { if (onApply) onApply(); };
    addAndMakeVisible(cancelButton);
    addAndMakeVisible(applyButton);

    if (macro == Macro::correctPitch)
    {
        addAndMakeVisible(targetButton);
        targetButton.setEnabled(scaleText.isNotEmpty());
        targetButton.setTooltip(TRANS("What the notes are moved onto: the notes of the key, or every semitone"));
        targetButton.onClick = [this]
        {
            juce::PopupMenu menu;
            menu.addItem(1, scaleText, true, toScale);
            menu.addItem(2, TRANS("Chromatic"), true, ! toScale);
            juce::Component::SafePointer<NoteMacroCard> safe(this);
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&targetButton), [safe] (int picked)
            {
                if (safe != nullptr && picked > 0)
                    safe->setToScale(picked == 1);
            });
        };
    }

    if (macro == Macro::quantizeTime)
    {
        const double beats[] { 1.0, 0.5, 0.25, 0.125 };

        for (int i = 0; i < 4; ++i)
        {
            addAndMakeVisible(gridButtons[i]);
            gridButtons[i].onClick = [this, beat = beats[i]] { setGridBeats(beat); };
        }
    }

    if (macro == Macro::correctPitch)
    {
        values[0] = 0.7;
        values[1] = 0.3;
    }
    else if (macro == Macro::quantizeTime)
    {
        values[0] = 0.6;
    }
    else
    {
        values[0] = values[1] = 0.4;
    }

    setToScale(scaleText.isNotEmpty());
    setWantsKeyboardFocus(true);
    refreshButtons();
}

double NoteMacroCard::getValue(int slider) const
{
    return slider >= 0 && slider < getNumSliders() ? values[slider] : 0.0;
}

void NoteMacroCard::setValue(int slider, double value)
{
    if (slider < 0 || slider >= getNumSliders())
        return;

    values[slider] = juce::jlimit(0.0, 1.0, std::round(value * 100.0) / 100.0);
    repaint();
}

void NoteMacroCard::setToScale(bool shouldSnapToScale)
{
    toScale = shouldSnapToScale && scaleText.isNotEmpty();
    refreshButtons();
}

void NoteMacroCard::setGridBeats(double beats)
{
    gridBeats = beats >= 0.75 ? 1.0 : beats >= 0.375 ? 0.5 : beats >= 0.1875 ? 0.25 : 0.125;
    refreshButtons();
}

void NoteMacroCard::refreshButtons()
{
    targetButton.setButtonText(toScale ? scaleText : TRANS("Chromatic"));
    const double beats[] { 1.0, 0.5, 0.25, 0.125 };

    for (int i = 0; i < 4; ++i)
        gridButtons[i].setFilled(std::abs(beats[i] - gridBeats) < 1.0e-9);

    resized();
    repaint();
}

juce::Rectangle<int> NoteMacroCard::getCardArea() const
{
    const auto width = juce::jmin(360, getWidth() - 32);
    const auto height = juce::jmin(440, getHeight() - 24);
    return getLocalBounds().withSizeKeepingCentre(width, height);
}

juce::Rectangle<int> NoteMacroCard::getPreviewArea() const
{
    auto area = getCardArea().reduced(20);
    area.removeFromTop(22 + 12);
    return area.removeFromTop(64);
}

juce::Rectangle<int> NoteMacroCard::getSliderRow(int slider) const
{
    if (slider < 0 || slider >= getNumSliders())
        return {};

    const auto top = getPreviewArea().getBottom() + 16;
    const auto area = getCardArea().reduced(20);
    const auto y = macro == Macro::quantizeTime ? top + 16 + 6 + rowHeight + 16 : top + slider * 52;
    return { area.getX(), y, area.getWidth(), 38 };
}

juce::Rectangle<int> NoteMacroCard::getSliderBar(int slider) const
{
    const auto row = getSliderRow(slider);
    return row.isEmpty() ? row : juce::Rectangle<int>(row.getX(), row.getBottom() - 14, row.getWidth(), 14);
}

void NoteMacroCard::resized()
{
    auto row = getCardArea().reduced(20).removeFromBottom(rowHeight);
    applyButton.setBounds(row.removeFromRight(juce::jmax(80, applyButton.getPreferredWidth())));
    row.removeFromRight(8);
    cancelButton.setBounds(row.removeFromRight(juce::jmax(80, cancelButton.getPreferredWidth())));

    const auto top = getPreviewArea().getBottom() + 16;
    const auto inner = getCardArea().reduced(20);

    if (macro == Macro::correctPitch)
    {
        const auto targetRow = juce::Rectangle<int>(inner.getX(), top + 2 * 52 + 4, inner.getWidth(), rowHeight);
        targetButton.setBounds(targetRow.withTrimmedLeft(targetRow.getWidth() - juce::jmax(150, targetButton.getPreferredWidth())));
    }

    if (macro == Macro::quantizeTime)
    {
        auto buttons = juce::Rectangle<int>(inner.getX(), top + 16 + 6, inner.getWidth(), rowHeight);
        const auto each = buttons.getWidth() / 4;

        for (int i = 0; i < 4; ++i)
            gridButtons[i].setBounds((i == 3 ? buttons : buttons.removeFromLeft(each)).reduced(2, 0));
    }
}

void NoteMacroCard::drawPreview(juce::Graphics& g, juce::Rectangle<float> area) const
{
    g.setColour(panel);
    g.fillRoundedRectangle(area, 6.0f);
    g.setColour(cardBorder.withAlpha(0.6f));
    g.drawRoundedRectangle(area.reduced(0.5f), 6.0f, 1.0f);

    const auto inner = area.reduced(10.0f, 8.0f);
    const auto accent = Style::accent();

    if (macro == Macro::correctPitch)
    {
        // The note's line, dashed; the pitch as sung under it; and where the
        // settings take it - nearer the line, the drift flattened, the vibrato kept.
        const auto target = inner.getCentreY() - 6.0f;
        juce::Path line, dashed;
        line.startNewSubPath(inner.getX(), target);
        line.lineTo(inner.getRight(), target);
        const float dashes[] { 4.0f, 3.0f };
        juce::PathStrokeType(1.0f).createDashedStroke(dashed, line, dashes, 2);
        g.setColour(accent.withAlpha(0.8f));
        g.fillPath(dashed);

        const auto wave = [&] (double centre, double drift)
        {
            juce::Path path;

            for (int i = 0; i <= 80; ++i)
            {
                const auto t = i / 80.0f;
                const auto x = inner.getX() + t * inner.getWidth();
                const auto sag = static_cast<float>(14.0 * (1.0 - centre)) + static_cast<float>((t - 0.5f) * -10.0f * (1.0 - drift));
                const auto y = target + sag + 2.5f * std::sin(t * 30.0f);

                if (i == 0)
                    path.startNewSubPath(x, y);
                else
                    path.lineTo(x, y);
            }

            return path;
        };

        g.setColour(Style::label().withAlpha(0.6f));
        g.strokePath(wave(0.0, 0.0), juce::PathStrokeType(1.2f));
        g.setColour(Style::text());
        g.strokePath(wave(values[0], values[1]), juce::PathStrokeType(1.6f));
    }
    else if (macro == Macro::quantizeTime)
    {
        // Grid lines, and notes that sat a little off them pulled toward them.
        const float offsets[] { -9.0f, 7.0f, -6.0f, 10.0f };
        const auto cell = inner.getWidth() / 4.0f;

        for (int i = 0; i < 4; ++i)
        {
            const auto lineX = inner.getX() + cell * (static_cast<float>(i) + 0.3f);
            g.setColour(gridMajor);
            g.fillRect(lineX, area.getY() + 4.0f, 1.0f, area.getHeight() - 8.0f);

            for (int half = 0; half < 2; ++half)
            {
                const auto offset = offsets[(i + half) % 4] * (half == 0 ? 1.0f : -0.8f);
                const auto from = lineX + (half == 0 ? 0.0f : cell * 0.45f);
                const auto y = inner.getY() + (half == 0 ? 8.0f : 26.0f);
                const auto block = juce::Rectangle<float>(from + offset, y, cell * 0.32f, 10.0f);
                g.setColour(Style::label().withAlpha(0.5f));
                g.drawRect(block, 1.0f);
                g.setColour(blobFill);
                g.fillRect(block.withX(from + offset * static_cast<float>(1.0 - values[0])));
            }
        }
    }
    else
    {
        // Bars at the notes' levels, as they were (outlined) and as leveled.
        const float heights[] { 0.9f, 0.45f, 0.7f, 1.0f, 0.5f, 0.78f, 0.35f, 0.95f, 0.62f, 0.58f };
        auto average = 0.0f;

        for (const auto h : heights)
            average += h / 10.0f;

        const auto gap = 6.0f;
        const auto width = (inner.getWidth() - gap * 9.0f) / 10.0f;

        for (int i = 0; i < 10; ++i)
        {
            const auto was = heights[i];
            const auto amount = static_cast<float>(was > average ? values[0] : values[1]);
            const auto now = was + (average - was) * amount;
            const auto x = inner.getX() + static_cast<float>(i) * (width + gap);
            g.setColour(Style::label().withAlpha(0.6f));
            g.drawRect(juce::Rectangle<float>(x, inner.getBottom() - was * inner.getHeight(), width, was * inner.getHeight()), 1.0f);
            g.setColour(blobFill);
            g.fillRect(juce::Rectangle<float>(x + 2.0f, inner.getBottom() - now * inner.getHeight(), width - 4.0f, now * inner.getHeight()));
        }
    }
}

void NoteMacroCard::paint(juce::Graphics& g)
{
    g.fillAll(dim);
    const auto cardArea = getCardArea();
    fillCard(g, cardArea.toFloat(), 12.0f);

    auto area = cardArea.reduced(20);
    auto head = area.removeFromTop(22);
    const auto title = macro == Macro::correctPitch ? TRANS("Correct pitch") : macro == Macro::quantizeTime ? TRANS("Quantize time") : TRANS("Leveling");
    g.setColour(Style::text());
    g.setFont(Style::sans(16.0f, 700));
    g.drawText(title, head, juce::Justification::centredLeft, false);
    g.setColour(keyLabel);
    g.setFont(Style::mono(10.0f));
    g.drawText(notesText, head, juce::Justification::centredRight, false);

    drawPreview(g, getPreviewArea().toFloat());

    const juce::String names[2] {
        macro == Macro::correctPitch ? TRANS("Pitch center") : macro == Macro::quantizeTime ? TRANS("Intensity") : TRANS("Even out loud notes"),
        macro == Macro::correctPitch ? TRANS("Pitch drift") : TRANS("Even out quiet notes"),
    };

    for (int i = 0; i < getNumSliders(); ++i)
    {
        auto row = getSliderRow(i);
        auto label = row.removeFromTop(16);
        g.setColour(Style::soft());
        g.setFont(Style::sans(12.0f));
        g.drawText(names[i], label, juce::Justification::centredLeft, false);
        g.setColour(Style::text());
        g.setFont(Style::mono(11.0f, 600));
        g.drawText(juce::String(juce::roundToInt(values[i] * 100.0)) + " %", label, juce::Justification::centredRight, false);

        const auto bar = getSliderBar(i).toFloat();
        const auto track = bar.withSizeKeepingCentre(bar.getWidth() - 14.0f, 4.0f);
        g.setColour(barTrack);
        g.fillRoundedRectangle(track, 2.0f);
        const auto thumbX = track.getX() + track.getWidth() * static_cast<float>(values[i]);
        g.setColour(Style::accent());
        g.fillRoundedRectangle(track.withRight(thumbX), 2.0f);
        g.fillEllipse(juce::Rectangle<float>(14.0f, 14.0f).withCentre({ thumbX, bar.getCentreY() }));
    }

    const auto top = getPreviewArea().getBottom() + 16;
    const auto inner = cardArea.reduced(20);
    auto textTop = 0;
    juce::String description;

    if (macro == Macro::correctPitch)
    {
        const auto targetRow = targetButton.getBounds().withX(inner.getX()).withRight(targetButton.getX() - 8);
        g.setColour(Style::soft());
        g.setFont(Style::sans(12.0f));
        g.drawText(TRANS("Target"), targetRow, juce::Justification::centredLeft, false);
        textTop = targetRow.getBottom() + 14;
        description = TRANS("0 % keeps the note as sung. 100 % puts it right on the note. Vibrato stays.");
    }
    else if (macro == Macro::quantizeTime)
    {
        g.setColour(Style::soft());
        g.setFont(Style::sans(12.0f));
        g.drawText(TRANS("Grid"), juce::Rectangle<int>(inner.getX(), top, inner.getWidth(), 16), juce::Justification::centredLeft, false);
        textTop = getSliderRow(0).getBottom() + 14;
        description = TRANS("Moves note starts toward the grid, at the project tempo. Lower values keep the feel of the take.");
    }
    else
    {
        textTop = getSliderRow(1).getBottom() + 14;
        description = TRANS("Brings note volumes closer to the average without touching pitch or timing.");
    }

    const auto textArea = juce::Rectangle<int>(inner.getX(), textTop, inner.getWidth(), juce::jmax(0, cancelButton.getY() - 10 - textTop));
    g.setColour(subtle);
    g.setFont(Style::sans(12.0f));
    g.drawFittedText(description, textArea, juce::Justification::topLeft, juce::jmax(1, textArea.getHeight() / 16), 1.0f);
}

void NoteMacroCard::mouseDown(const juce::MouseEvent& event)
{
    for (int i = 0; i < getNumSliders(); ++i)
    {
        if (getSliderRow(i).contains(event.getPosition()))
        {
            draggedSlider = i;
            mouseDrag(event);
            return;
        }
    }

    // A click on the dimmed editor around it is a change of mind.
    if (! getCardArea().contains(event.getPosition()) && onCancel)
        onCancel();
}

void NoteMacroCard::mouseDrag(const juce::MouseEvent& event)
{
    if (draggedSlider < 0)
        return;

    const auto track = getSliderBar(draggedSlider).toFloat().reduced(7.0f, 0.0f);
    setValue(draggedSlider, track.getWidth() > 0.0f ? (event.position.x - track.getX()) / track.getWidth() : 0.0);
}

void NoteMacroCard::mouseUp(const juce::MouseEvent&)
{
    draggedSlider = -1;
}

bool NoteMacroCard::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        if (onCancel)
            onCancel();

        return true;
    }

    if (key == juce::KeyPress::returnKey)
    {
        if (onApply)
            onApply();

        return true;
    }

    return false;
}

//==============================================================================
NoteDetectDialog::NoteDetectDialog()
{
    analyseButton.setFilled(true);
    cancelButton.onClick = [this] { if (onCancel) onCancel(); };
    analyseButton.onClick = [this] { if (onAnalyse) onAnalyse(detection, remember); };
    addAndMakeVisible(cancelButton);
    addAndMakeVisible(analyseButton);
    setWantsKeyboardFocus(true);
}

void NoteDetectDialog::setDetection(NoteDetection newDetection)
{
    detection = NoteDetections::isAvailable(newDetection) ? newDetection : NoteDetection::melodic;
    repaint();
}

void NoteDetectDialog::setRemember(bool shouldRememberChoice)
{
    remember = shouldRememberChoice;
    repaint();
}

void NoteDetectDialog::setEstimate(const juce::String& text)
{
    estimate = text;
    repaint();
}

juce::Rectangle<int> NoteDetectDialog::getCardArea() const
{
    const auto width = juce::jmin(560, getWidth() - 32);
    const auto height = juce::jmin(432, getHeight() - 24);
    return getLocalBounds().withSizeKeepingCentre(width, height);
}

juce::Rectangle<int> NoteDetectDialog::getOptionArea(int index) const
{
    auto area = getCardArea().reduced(24);
    area.removeFromTop(78);
    return area.removeFromTop(52 * 4 + 8 * 3).withHeight(52).translated(0, index * 60);
}

juce::Rectangle<int> NoteDetectDialog::getRememberArea() const
{
    return getOptionArea(3).translated(0, 60).withHeight(18).withWidth(220);
}

void NoteDetectDialog::resized()
{
    auto row = getCardArea().reduced(24).removeFromBottom(rowHeight);
    analyseButton.setBounds(row.removeFromRight(juce::jmax(90, analyseButton.getPreferredWidth())));
    row.removeFromRight(8);
    cancelButton.setBounds(row.removeFromRight(juce::jmax(80, cancelButton.getPreferredWidth())));
}

void NoteDetectDialog::paint(juce::Graphics& g)
{
    g.fillAll(dim);
    const auto cardArea = getCardArea();
    fillCard(g, cardArea.toFloat(), 12.0f);

    auto area = cardArea.reduced(24);
    g.setColour(Style::text());
    g.setFont(Style::sans(18.0f, 700));
    g.drawText(TRANS("Detect notes"), area.removeFromTop(24), juce::Justification::centredLeft, false);
    area.removeFromTop(6);
    g.setColour(subtle);
    g.setFont(Style::sans(13.0f));
    g.drawFittedText(TRANS("Choose how DJR reads this audio. You can change it later from the Detect menu in the Note Editor."),
                     area.removeFromTop(40), juce::Justification::topLeft, 2, 1.0f);

    const NoteDetection ways[] { NoteDetection::melodic, NoteDetection::percussivePitched, NoteDetection::percussive,
                                 NoteDetection::universal };
    const juce::String descriptions[] {
        TRANS("Vocals, lead lines, bass, solo instruments. One note at a time."),
        TRANS("Tuned drums, toms, 808 and other short pitched hits."),
        TRANS("Drums and loops. Timing and level only, no pitch."),
        TRANS("Full mixes and complex audio. Overall pitch, timing and formant."),
    };

    for (int i = 0; i < 4; ++i)
    {
        const auto option = getOptionArea(i).toFloat();
        const auto picked = ways[i] == detection;
        const auto available = NoteDetections::isAvailable(ways[i]);
        const auto alpha = available ? 1.0f : 0.45f;

        g.setColour(picked ? panel.interpolatedWith(Style::accent(), 0.1f) : panel);
        g.fillRoundedRectangle(option, 8.0f);
        g.setColour(picked ? Style::accent() : cardBorder);
        g.drawRoundedRectangle(option.reduced(0.5f), 8.0f, 1.0f);

        // The radio.
        const auto dotArea = juce::Rectangle<float>(option.getX() + 12.0f, option.getY() + 13.0f, 16.0f, 16.0f);
        g.setColour((picked ? Style::accent() : Style::label()).withMultipliedAlpha(alpha));
        g.drawEllipse(dotArea.reduced(0.75f), 1.5f);

        if (picked)
            g.fillEllipse(dotArea.reduced(4.5f));

        auto text = option.withTrimmedLeft(40.0f).withTrimmedRight(12.0f).reduced(0.0f, 9.0f);
        auto nameRow = text.removeFromTop(18.0f);
        const auto nameFont = Style::sans(14.0f, 600);
        const auto name = NoteDetections::getName(ways[i]);
        const auto nameWidth = juce::GlyphArrangement::getStringWidth(nameFont, name) + 2.0f;
        g.setColour(Style::text().withMultipliedAlpha(alpha));
        g.setFont(nameFont);
        g.drawText(name, nameRow.removeFromLeft(nameWidth), juce::Justification::centredLeft, false);

        // A badge: the one to start with, or not there yet.
        const auto badgeText = i == 0 ? TRANS("RECOMMENDED") : available ? juce::String() : TRANS("LATER");

        if (badgeText.isNotEmpty())
        {
            const auto badgeFont = Style::sans(10.0f, 700).withExtraKerningFactor(0.08f);
            const auto badgeWidth = juce::GlyphArrangement::getStringWidth(badgeFont, badgeText) + 12.0f;
            const auto badge = juce::Rectangle<float>(nameRow.getX() + 8.0f, nameRow.getCentreY() - 8.0f, badgeWidth, 16.0f);
            g.setColour(i == 0 ? Style::accent() : Style::label().withAlpha(0.35f));
            g.fillRoundedRectangle(badge, 4.0f);
            g.setColour(i == 0 ? keyInk : Style::text());
            g.setFont(badgeFont);
            g.drawText(badgeText, badge, juce::Justification::centred, false);
        }

        g.setColour(subtle.withMultipliedAlpha(alpha));
        g.setFont(Style::sans(12.0f));
        g.drawText(descriptions[i], text.withTrimmedTop(3.0f), juce::Justification::topLeft, true);
    }

    // Remember for this track.
    const auto rememberArea = getRememberArea().toFloat();
    const auto box = rememberArea.withWidth(16.0f).withSizeKeepingCentre(16.0f, 16.0f);
    g.setColour(remember ? Style::accent() : Style::label());

    if (remember)
    {
        g.fillRoundedRectangle(box, 3.0f);
        juce::Path tick;
        tick.startNewSubPath(box.getX() + 3.5f, box.getCentreY());
        tick.lineTo(box.getX() + 6.5f, box.getBottom() - 4.0f);
        tick.lineTo(box.getRight() - 3.5f, box.getY() + 4.0f);
        g.setColour(keyInk);
        g.strokePath(tick, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    else
    {
        g.drawRoundedRectangle(box.reduced(0.5f), 3.0f, 1.2f);
    }

    g.setColour(whiteKey);
    g.setFont(Style::sans(13.0f));
    g.drawText(TRANS("Remember for this track"), rememberArea.withTrimmedLeft(26.0f), juce::Justification::centredLeft, false);

    // How long it will take.
    g.setColour(keyLabel);
    g.setFont(Style::mono(11.0f));
    g.drawText(estimate, cardArea.reduced(24).removeFromBottom(rowHeight).withTrimmedRight(200), juce::Justification::centredLeft, true);
}

void NoteDetectDialog::mouseDown(const juce::MouseEvent& event)
{
    const NoteDetection ways[] { NoteDetection::melodic, NoteDetection::percussivePitched, NoteDetection::percussive,
                                 NoteDetection::universal };

    for (int i = 0; i < 4; ++i)
    {
        if (getOptionArea(i).contains(event.getPosition()))
        {
            if (NoteDetections::isAvailable(ways[i]))
                setDetection(ways[i]);

            return;
        }
    }

    if (getRememberArea().contains(event.getPosition()))
    {
        setRemember(! remember);
        return;
    }

    // A click on the dimmed editor around it is a change of mind.
    if (! getCardArea().contains(event.getPosition()) && onCancel)
        onCancel();
}

bool NoteDetectDialog::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        if (onCancel)
            onCancel();

        return true;
    }

    if (key == juce::KeyPress::returnKey)
    {
        if (onAnalyse)
            onAnalyse(detection, remember);

        return true;
    }

    return true;
}

//==============================================================================
NoteProgressOverlay::NoteProgressOverlay(std::function<double()> progress)
    : progressSource(std::move(progress))
{
    cancelButton.onClick = [this] { if (onCancel) onCancel(); };
    addAndMakeVisible(cancelButton);
    // Keys go nowhere while the audio is read: an undo now would edit what
    // is being read.
    setWantsKeyboardFocus(true);
    startTimerHz(20);
}

NoteProgressOverlay::~NoteProgressOverlay()
{
    stopTimer();
}

void NoteProgressOverlay::setTitle(const juce::String& text)
{
    title = text;
    repaint();
}

juce::Rectangle<int> NoteProgressOverlay::getCardArea() const
{
    return getLocalBounds().withSizeKeepingCentre(juce::jmin(420, getWidth() - 32), 132);
}

void NoteProgressOverlay::resized()
{
    auto row = getCardArea().reduced(24).removeFromBottom(rowHeight);
    cancelButton.setBounds(row.removeFromRight(juce::jmax(80, cancelButton.getPreferredWidth())));
}

void NoteProgressOverlay::timerCallback()
{
    const auto now = progressSource ? juce::jlimit(0.0, 1.0, progressSource()) : 0.0;

    if (std::abs(now - shown) > 0.001)
    {
        shown = now;
        repaint(getCardArea());
    }
}

void NoteProgressOverlay::paint(juce::Graphics& g)
{
    g.fillAll(dim);
    const auto cardArea = getCardArea();
    fillCard(g, cardArea.toFloat(), 12.0f);

    auto area = cardArea.reduced(24);
    auto head = area.removeFromTop(22);
    g.setColour(Style::text());
    g.setFont(Style::sans(15.0f, 700));
    g.drawText(title, head, juce::Justification::centredLeft, true);
    g.setColour(Style::soft());
    g.setFont(Style::mono(12.0f));
    g.drawText(juce::String(juce::roundToInt(shown * 100.0)) + " %", head, juce::Justification::centredRight, false);

    area.removeFromTop(14);
    const auto bar = area.removeFromTop(6).toFloat();
    g.setColour(barTrack);
    g.fillRoundedRectangle(bar, 3.0f);
    g.setColour(Style::accent());
    g.fillRoundedRectangle(bar.withWidth(juce::jmax(6.0f, bar.getWidth() * static_cast<float>(shown))), 3.0f);
}

//==============================================================================
namespace
{
    constexpr int keepRowHeight = 28;
    constexpr int keepNameWidth = 150;
}

NoteKeepPrompt::NoteKeepPrompt(const juce::StringArray& trackNames)
    : remember(TRANS("Remember for this project"))
{
    for (int i = 0; i < trackNames.size(); ++i)
    {
        Row row;
        row.name = trackNames[i];
        row.keep = std::make_unique<juce::ToggleButton>(TRANS("Keep editable"));
        row.apply = std::make_unique<juce::ToggleButton>(TRANS("Apply edits"));
        row.keep->setRadioGroupId(1000 + i);
        row.apply->setRadioGroupId(1000 + i);
        row.keep->setToggleState(true, juce::dontSendNotification);
        addAndMakeVisible(*row.keep);
        addAndMakeVisible(*row.apply);
        rows.push_back(std::move(row));
    }

    remember.setTooltip(TRANS("Ask no more for these tracks: the answer is saved with the project, and can be changed in the Note Editor's On close list"));
    addAndMakeVisible(remember);

    // A row per track, a few at most in any real project; past a dozen the
    // window would leave the screen, so those beyond share the last answer.
    const auto shown = juce::jmin(12, static_cast<int>(rows.size()));
    setSize(440, shown * keepRowHeight + 12 + keepRowHeight);
}

NoteKeepChoice NoteKeepPrompt::getChoice(int row) const
{
    if (row < 0 || row >= static_cast<int>(rows.size()))
        return NoteKeepChoice::keepEditable;

    row = juce::jmin(row, 11);
    return rows[static_cast<size_t>(row)].apply->getToggleState() ? NoteKeepChoice::applyEdits : NoteKeepChoice::keepEditable;
}

void NoteKeepPrompt::setChoice(int row, NoteKeepChoice choice)
{
    if (row < 0 || row >= static_cast<int>(rows.size()))
        return;

    auto& target = rows[static_cast<size_t>(row)];
    (choice == NoteKeepChoice::applyEdits ? target.apply : target.keep)->setToggleState(true, juce::sendNotificationSync);
}

void NoteKeepPrompt::paint(juce::Graphics& g)
{
    g.setColour(findColour(juce::Label::textColourId, true));
    g.setFont(Style::sans(13.0f, 600));

    for (size_t i = 0; i < rows.size() && i < 12; ++i)
        g.drawFittedText(rows[i].name, 0, static_cast<int>(i) * keepRowHeight, keepNameWidth - 8, keepRowHeight,
                         juce::Justification::centredLeft, 1);
}

void NoteKeepPrompt::resized()
{
    const auto optionWidth = (getWidth() - keepNameWidth) / 2;

    for (size_t i = 0; i < rows.size(); ++i)
    {
        // Those past the twelfth are not shown, and follow the last that is.
        const auto visible = i < 12;
        rows[i].keep->setVisible(visible);
        rows[i].apply->setVisible(visible);

        if (! visible)
            continue;

        const auto y = static_cast<int>(i) * keepRowHeight;
        rows[i].keep->setBounds(keepNameWidth, y, optionWidth, keepRowHeight);
        rows[i].apply->setBounds(keepNameWidth + optionWidth, y, optionWidth, keepRowHeight);
    }

    remember.setBounds(0, getHeight() - keepRowHeight, getWidth(), keepRowHeight);
}

} // namespace djr
