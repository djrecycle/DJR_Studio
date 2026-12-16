#include "PianoRollView.h"

#include "LoopRegion.h"
#include "plugins/drums/DrumGrooves.h"
#include "Theme.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <vector>

namespace djr
{

namespace
{
    constexpr int noteHeightInset = 1;
    constexpr int resizeHandleWidth = 5;
    /** Delay between successive notes of a strum, in beats. A guitar-ish
        40ish milliseconds at a typical 120 bpm - felt as a strum, not heard
        as a separate note landing late.
    */
    constexpr double strumStepBeats = 0.06;

    /** How much of a note's right edge resizes rather than moves.

        A fixed five pixels is a third of a sixteenth note zoomed out, so a
        grab meant to move it resized it instead. Never more than a third of
        the note, so the middle is always the middle.
    */
    int resizeZoneFor(juce::Rectangle<int> noteBounds)
    {
        return juce::jlimit(2, resizeHandleWidth, noteBounds.getWidth() / 3);
    }
    /** The bar-number strip along the top, the same height as the playlist's so
        the two read as one timeline seen twice.
    */
    constexpr int rulerHeight = 21;
    /** How far ahead of the main note a flam's grace note lands, in beats. */
    constexpr double flamOffsetBeats = 0.08;
    /** A flam's grace note is struck softer than the one it leads into. */
    constexpr float flamVelocityScale = 0.65f;
}

PianoRollView::PianoRollView(PianoRollModel& modelToUse, Transport& transportToUse)
    : model(modelToUse), transport(transportToUse)
{
    setWantsKeyboardFocus(true);
    model.addChangeListener(this);

    horizontalBar.onRangeChanged = [this] (double start, double size) { applyHorizontalRange(start, size); };
    verticalBar.onRangeChanged = [this] (double start, double size) { applyVerticalRange(start, size); };
    addAndMakeVisible(horizontalBar);
    addAndMakeVisible(verticalBar);

    startTimerHz(30);
}

juce::Rectangle<int> PianoRollView::getRulerBounds() const
{
    return getContentBounds().withHeight(rulerHeight).withTrimmedLeft(keyboardWidth);
}

juce::Rectangle<int> PianoRollView::getContentBounds() const
{
    return getLocalBounds()
        .withTrimmedRight(ZoomScrollBar::thickness)
        .withTrimmedBottom(ZoomScrollBar::thickness);
}

void PianoRollView::resized()
{
    auto bottomStrip = getLocalBounds().removeFromBottom(ZoomScrollBar::thickness);
    auto rightStrip = getLocalBounds().removeFromRight(ZoomScrollBar::thickness);

    horizontalBar.setBounds(bottomStrip.withTrimmedLeft(keyboardWidth)
                                       .withTrimmedRight(ZoomScrollBar::thickness));
    verticalBar.setBounds(rightStrip.withTrimmedTop(rulerHeight)
                                    .withTrimmedBottom(ZoomScrollBar::thickness));
    refreshScrollBars();
}

double PianoRollView::getTimelineBeats() const
{
    // The pattern's own length, with room past it: a note can be written after
    // the last one there is.
    auto lastBeat = 16.0;

    for (const auto& note : model.getNotes())
        lastBeat = juce::jmax(lastBeat, note.startBeat + note.lengthBeats);

    return lastBeat * 1.25;
}

void PianoRollView::refreshScrollBars()
{
    const auto grid = juce::jmax(1, getContentBounds().getWidth() - keyboardWidth);
    const auto timeline = juce::jmax(1.0, getTimelineBeats());

    horizontalBar.setMinimumSize(juce::jlimit(0.0001, 1.0, 1.0 / timeline));
    horizontalBar.setRange(scrollBeats / timeline, (grid / pixelsPerBeat) / timeline);

    // Pitch runs the other way round: the top of the bar is the top of the
    // keyboard, which is the highest note.
    const auto visibleKeys = juce::jmax(1, (getContentBounds().getHeight() - rulerHeight)
                                              / juce::jmax(1, keyHeight));
    verticalBar.setRange((127.0 - topPitch) / 128.0, visibleKeys / 128.0);

    const auto moved = ! juce::exactlyEqual(reportedPixelsPerBeat, pixelsPerBeat)
                    || ! juce::exactlyEqual(reportedScrollBeats, scrollBeats);
    reportedPixelsPerBeat = pixelsPerBeat;
    reportedScrollBeats = scrollBeats;

    if (moved && onHorizontalViewChanged)
        onHorizontalViewChanged();
}

void PianoRollView::applyHorizontalRange(double start, double size)
{
    const auto grid = juce::jmax(1, getContentBounds().getWidth() - keyboardWidth);
    const auto timeline = juce::jmax(1.0, getTimelineBeats());

    pixelsPerBeat = juce::jlimit(6.0, 96.0, grid / juce::jmax(0.25, size * timeline));
    scrollBeats = juce::jmax(0.0, start * timeline);
    refreshScrollBars();
    repaint();
}

void PianoRollView::applyVerticalRange(double start, double size)
{
    const auto height = juce::jmax(1, getContentBounds().getHeight() - rulerHeight);
    const auto wantedKeys = juce::jlimit(4.0, 128.0, size * 128.0);

    keyHeight = juce::jlimit(4, 40, juce::roundToInt(height / wantedKeys));
    topPitch = juce::jlimit(11, 127, 127 - juce::roundToInt(start * 128.0));
    refreshScrollBars();
    repaint();
}

PianoRollView::~PianoRollView()
{
    stopPreview();
    model.removeChangeListener(this);
}

void PianoRollView::setPreviewKeysState(juce::MidiKeyboardState* state) noexcept
{
    stopPreview();
    previewKeysState = state;
}

void PianoRollView::startPreview(int pitch, float velocity)
{
    if (pitch == previewPitch)
        return;

    stopPreview();

    if (previewKeysState == nullptr || ! juce::isPositiveAndBelow(pitch, 128) || transport.isRecording())
        return;

    previewPitch = pitch;
    previewKeysState->noteOn(1, pitch, juce::jlimit(0.05f, 1.0f, velocity));
}

void PianoRollView::stopPreview()
{
    if (previewPitch >= 0 && previewKeysState != nullptr)
        previewKeysState->noteOff(1, previewPitch, 0.0f);

    previewPitch = -1;
}

void PianoRollView::previewDraggedNote()
{
    const auto notes = model.getNotes();

    if (juce::isPositiveAndBelow(draggedNote, notes.size()))
        startPreview(notes[draggedNote].pitch, notes[draggedNote].velocity);
}

void PianoRollView::setHeldKeysState(const juce::MidiKeyboardState* state) noexcept
{
    heldKeysState = state;
}

std::bitset<128> PianoRollView::readHeldKeys() const
{
    std::bitset<128> held;

    if (heldKeysState != nullptr)
        for (int pitch = 0; pitch < 128; ++pitch)
            held[static_cast<size_t>(pitch)] = heldKeysState->isNoteOnForChannels(0xffff, pitch);

    return held;
}

void PianoRollView::refreshHeldKeys()
{
    const auto held = readHeldKeys();

    if (held == requestedHeldKeys)
        return;

    requestedHeldKeys = held;
    repaint(getContentBounds().withWidth(keyboardWidth));
}

juce::Colour PianoRollView::velocityColour(float velocity)
{
    const auto clamped = juce::jlimit(0.0f, 1.0f, velocity);

    if (clamped > 0.87f)
        return Theme::pink();

    if (clamped > 0.67f)
        return Theme::purple();

    return Theme::cyan();
}

void PianoRollView::paint(juce::Graphics& g)
{
    const auto bounds = getContentBounds();
    g.fillAll(Theme::panelDeep());

    const auto heldKeys = readHeldKeys();

    const auto visibleRows = (bounds.getHeight() - rulerHeight) / keyHeight + 2;
    const auto scaleActive = scale.getType() != ScaleType::chromatic;

    // Key rows ---------------------------------------------------------------
    for (int row = 0; row < visibleRows; ++row)
    {
        const auto pitch = topPitch - row;
        if (pitch < 0)
            break;

        const auto y = rulerHeight + row * keyHeight;
        const auto black = juce::MidiMessage::isMidiNoteBlack(pitch);

        g.setColour(black ? juce::Colour::fromString("bf141922") : juce::Colour::fromString("731c232f"));
        g.fillRect(keyboardWidth, y, bounds.getWidth() - keyboardWidth, keyHeight);

        // Out-of-scale rows sink further into the background; the root comes
        // forward instead, so the key is legible without hiding which notes
        // are black or white underneath.
        if (scaleActive)
        {
            if (scale.isRoot(pitch))
            {
                g.setColour(Theme::accent().withAlpha(0.16f));
                g.fillRect(keyboardWidth, y, bounds.getWidth() - keyboardWidth, keyHeight);
            }
            else if (! scale.isInScale(pitch))
            {
                g.setColour(juce::Colours::black.withAlpha(0.4f));
                g.fillRect(keyboardWidth, y, bounds.getWidth() - keyboardWidth, keyHeight);
            }
        }

        g.setColour(juce::Colour::fromString("ff1b2230"));
        g.fillRect(0, y + keyHeight - 1, bounds.getWidth(), 1);

        g.setColour(black ? juce::Colour::fromString("ff171c26") : juce::Colour::fromString("ffe7edf7"));
        g.fillRect(0, y, keyboardWidth, keyHeight - 1);

        if (heldKeys[static_cast<size_t>(pitch)])
        {
            g.setColour(Theme::accent().withAlpha(black ? 0.85f : 0.7f));
            g.fillRect(0, y, keyboardWidth, keyHeight - 1);
        }

        const auto dimmed = scaleActive && ! scale.isInScale(pitch);
        g.setColour(scaleActive && scale.isRoot(pitch) ? Theme::accent()
                  : dimmed                             ? (black ? Theme::mutedText().withAlpha(0.5f)
                                                                 : juce::Colour::fromString("ff3a4152").withAlpha(0.45f))
                  : black                               ? Theme::mutedText()
                                                        : juce::Colour::fromString("ff3a4152"));
        g.setFont(Theme::mono(11.5f));
        g.drawText(juce::MidiMessage::getMidiNoteName(pitch, true, true, 3),
                   0, y, keyboardWidth - 4, keyHeight,
                   juce::Justification::centredRight, false);
    }

    // Vertical grid ----------------------------------------------------------
    {
        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(bounds.withTrimmedLeft(keyboardWidth));

        const auto firstBeat = std::floor(scrollBeats);
        const auto lastBeat = scrollBeats + (bounds.getWidth() - keyboardWidth) / pixelsPerBeat + 1.0;

        // Draw the snap the model is set to, so the lines match where notes land.
        const auto step = getGridStepBeats();

        for (auto beat = firstBeat; beat <= lastBeat; beat += step)
        {
            const auto isBar = std::abs(std::fmod(beat, transport.getBeatsPerBar())) < 1.0e-6;
            const auto isBeat = std::abs(beat - std::round(beat)) < 1.0e-6;

            g.setColour(isBar  ? juce::Colour::fromString("ff33405a")
                      : isBeat ? juce::Colour::fromString("ff242c3b")
                               : juce::Colour::fromString("ff1c2230"));
            g.fillRect(beatToX(beat), rulerHeight, 1, bounds.getHeight() - rulerHeight);
        }
    }

    drawGhostNotes(g, bounds);
    drawGrooveDrop(g, bounds);

    // Notes ------------------------------------------------------------------
    {
        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(bounds.withTrimmedLeft(keyboardWidth));

        const auto notes = model.getNotes();
        for (int i = 0; i < notes.size(); ++i)
        {
            const auto noteBounds = noteToBounds(notes[i]);
            if (! noteBounds.intersects(bounds))
                continue;

            const auto alpha = 0.35f + juce::jlimit(0.0f, 1.0f, notes[i].velocity) * 0.5f;

            // A muted note stays visible but drains of colour, like a muted clip.
            g.setColour(notes[i].muted ? Theme::mutedText().withAlpha(0.22f)
                                       : Theme::purple().withAlpha(alpha));
            g.fillRoundedRectangle(noteBounds.toFloat(), 2.0f);

            g.setColour(isNoteSelected(i)   ? Theme::text()
                      : i == draggedNote    ? Theme::green()
                      : notes[i].muted      ? Theme::mutedText()
                                            : juce::Colour::fromString("ffc79bff"));
            g.drawRoundedRectangle(noteBounds.toFloat().reduced(0.5f), 2.0f,
                                   isNoteSelected(i) ? 1.8f : 1.0f);

            // The note's own name written on it, as FL does, so a part can be
            // read without tracing every note back to the keyboard. Same
            // spelling as the keyboard labels; left out when the note is too
            // short or the rows too thin for the text to be legible.
            if (keyHeight >= 8)
            {
                const auto label = juce::MidiMessage::getMidiNoteName(notes[i].pitch, true, true, 3);
                const auto font = Theme::mono(juce::jmin(12.0f, static_cast<float>(keyHeight - 2)));

                // A note that starts left of the view keeps its name at the
                // visible edge, instead of scrolling it out of sight.
                const auto textArea = noteBounds.withLeft(juce::jmax(noteBounds.getX(), keyboardWidth))
                                                .reduced(3, 0);

                if (juce::GlyphArrangement::getStringWidth(font, label) <= static_cast<float>(textArea.getWidth()))
                {
                    g.setFont(font);
                    g.setColour(notes[i].muted ? Theme::mutedText() : Theme::text().withAlpha(0.92f));
                    g.drawText(label, textArea, juce::Justification::centredLeft, false);
                }
            }
        }
    }

    // Playhead ---------------------------------------------------------------
    {
        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(bounds.withTrimmedLeft(keyboardWidth));

        g.setColour(Theme::green().withAlpha(0.75f));
        g.fillRect(beatToX(transport.getPositionBeats()), rulerHeight, 1, bounds.getHeight() - rulerHeight);
    }

    // Ruler --------------------------------------------------------------------
    // Drawn after the notes: the grid scrolls under it, and a note dragged up
    // past the top edge should disappear behind the numbers rather than over them.
    {
        const auto ruler = getRulerBounds();

        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(ruler);

        g.setColour(Theme::panelHeader());
        g.fillRect(ruler);
        g.setColour(Theme::outline());
        g.fillRect(ruler.withHeight(1).withY(ruler.getBottom() - 1));

        const auto beatsPerBar = transport.getBeatsPerBar();
        const auto firstBeat = std::floor(scrollBeats);
        const auto lastBeat = scrollBeats + ruler.getWidth() / pixelsPerBeat + 1.0;

        for (auto beat = std::ceil(firstBeat); beat <= lastBeat; beat += 1.0)
        {
            const auto x = beatToX(beat);
            const auto isBar = std::abs(std::fmod(beat, beatsPerBar)) < 1.0e-6;

            // Beats get a short tick, bars a full one and a number - the same
            // reading FL gives, and the same the playlist gives here.
            g.setColour(isBar ? Theme::gridBar() : Theme::divider());
            g.fillRect(x, isBar ? ruler.getY() : ruler.getBottom() - 5,
                       1, isBar ? ruler.getHeight() : 4);

            if (! isBar)
                continue;

            g.setColour(Theme::mutedText());
            g.setFont(Theme::mono(12.0f));
            g.drawText(juce::String(static_cast<int>(std::round(beat / beatsPerBar)) + 1),
                       x + 4, ruler.getY(), 34, ruler.getHeight(),
                       juce::Justification::centredLeft, false);
        }

        // The playhead's own marker, so where it is can be read from the ruler
        // without hunting for the line down in the notes.
        const auto playheadX = beatToX(transport.getPositionBeats());

        if (ruler.contains(playheadX, ruler.getCentreY()))
        {
            juce::Path marker;
            marker.addTriangle(static_cast<float>(playheadX - 4), static_cast<float>(ruler.getBottom() - 7),
                               static_cast<float>(playheadX + 5), static_cast<float>(ruler.getBottom() - 7),
                               static_cast<float>(playheadX + 0.5f), static_cast<float>(ruler.getBottom() - 1));
            g.setColour(Theme::green());
            g.fillPath(marker);
        }
    }

    drawPatternLoop(g, bounds);

    // Rubber bands ------------------------------------------------------------
    if (! zoomDrag.isEmpty())
    {
        g.setColour(Theme::accent().withAlpha(0.18f));
        g.fillRect(zoomDrag);
        g.setColour(Theme::accent());
        g.drawRect(zoomDrag, 1);
    }

    if (marqueeActive && ! marquee.isEmpty())
    {
        g.setColour(Theme::text().withAlpha(0.10f));
        g.fillRect(marquee);
        g.setColour(Theme::text().withAlpha(0.8f));
        g.drawRect(marquee, 1);
    }

    g.setColour(Theme::divider());
    g.fillRect(keyboardWidth - 1, 0, 1, bounds.getHeight());
}

void PianoRollView::refreshCursor(juce::Point<int> position)
{
    // The keyboard and the ruler are not the grid: one plays notes, the other
    // moves the playhead, and neither is where a tool applies.
    if (position.x < keyboardWidth || getRulerBounds().contains(position))
    {
        setMouseCursor(juce::MouseCursor::NormalCursor);
        return;
    }

    if (activeTool == Tool::select)
    {
        const auto noteIndex = noteAtPosition(position);

        if (noteIndex >= 0)
        {
            const auto notes = model.getNotes();

            if (juce::isPositiveAndBelow(noteIndex, notes.size()))
            {
                const auto bounds = noteToBounds(notes[noteIndex]);
                const auto atEnd = position.x > bounds.getRight() - resizeZoneFor(bounds);

                setMouseCursor(atEnd ? juce::MouseCursor::LeftRightResizeCursor
                                     : juce::MouseCursor::DraggingHandCursor);
                return;
            }
        }

        setMouseCursor(juce::MouseCursor::NormalCursor);
        return;
    }

    // The rest say what they are: JUCE has no eraser or knife, so the ones
    // without a cursor of their own keep the crosshair - still a promise that
    // this click will not be an ordinary one.
    switch (activeTool)
    {
        case Tool::draw:     setMouseCursor(juce::MouseCursor::PointingHandCursor); break;
        case Tool::erase:
        case Tool::mute:
        case Tool::slice:    setMouseCursor(juce::MouseCursor::CrosshairCursor); break;
        case Tool::zoom:     setMouseCursor(juce::MouseCursor::CrosshairCursor); break;
        case Tool::playback: setMouseCursor(juce::MouseCursor::IBeamCursor); break;
        case Tool::select:   break;
    }
}

void PianoRollView::mouseMove(const juce::MouseEvent& event)
{
    refreshCursor(event.getPosition());
}

void PianoRollView::mouseDown(const juce::MouseEvent& event)
{
    const SelectionScope selectionScope(*this);
    // The key column plays its key, like a keyboard.
    if (event.x < keyboardWidth)
    {
        if (event.mods.isLeftButtonDown() && ! getRulerBounds().contains(event.getPosition()))
            startPreview(yToPitch(event.y), 0.85f);

        return;
    }

    // The ruler moves the playhead and does nothing else - no note is ever
    // written up there, whichever tool is chosen.
    if (getRulerBounds().contains(event.getPosition()))
    {
        if (event.mods.isPopupMenu())
        {
            showRulerMenu();
            return;
        }

        scrubbingRuler = true;
        rulerAnchorBeat = juce::jmax(0.0, xToBeat(event.x));
        rulerMarksLoop = transport.isPatternLoopEnabled();
        transport.setPositionBeats(rulerAnchorBeat);
        repaint();
        return;
    }

    grabKeyboardFocus();

    // Open the gesture before any edit, so a drag is one undo step.
    if (onEditGesture)
        onEditGesture(true);

    const auto beat = xToBeat(event.x);
    const auto noteIndex = noteAtPosition(event.getPosition());
    draggedNote = -1;
    resizingNote = false;

    // Zoom and Playback act on the timeline, never on the note under the cursor.
    if (activeTool == Tool::zoom)
    {
        zoomDrag = juce::Rectangle<int>(event.x, 0, 1, getContentBounds().getHeight());
        return;
    }

    if (activeTool == Tool::playback)
    {
        transport.setPositionBeats(juce::jmax(0.0, beat));

        if (! transport.isPlaying())
            transport.play();

        repaint();
        return;
    }

    // Right click always deletes, whichever tool is active.
    if (event.mods.isRightButtonDown())
    {
        if (noteIndex >= 0)
        {
            clearNoteSelection();
            model.deleteNoteAt(noteIndex);
        }

        return;
    }

    if (noteIndex >= 0)
    {
        // Clicking any note - not only resizing it - picks up its length as
        // the sticky draw length, so the next note drawn matches it.
        {
            const auto clickedNotes = model.getNotes();
            if (juce::isPositiveAndBelow(noteIndex, clickedNotes.size()))
                stickyNoteLengthBeats = clickedNotes[noteIndex].lengthBeats;
        }

        // Ctrl/shift click adds or removes one note from the selection.
        if (activeTool == Tool::select && (event.mods.isCtrlDown() || event.mods.isShiftDown()))
        {
            if (isNoteSelected(noteIndex))
                selectedNotes.removeFirstMatchingValue(noteIndex);
            else
                selectedNotes.add(noteIndex);

            repaint();
            return;
        }

        if (applyToolToNote(noteIndex))
            return;

        // Clicked, the note is heard - and goes on sounding while it is held.
        {
            const auto clickedNotes = model.getNotes();
            if (juce::isPositiveAndBelow(noteIndex, clickedNotes.size()))
                startPreview(clickedNotes[noteIndex].pitch, clickedNotes[noteIndex].velocity);
        }

        // Grabbing a note outside the selection starts a fresh one - unless
        // it belongs to a chord stamp, in which case the whole chord comes
        // along rather than just the one tone under the pointer.
        if (! isNoteSelected(noteIndex))
        {
            const auto notes = model.getNotes();
            const auto groupId = juce::isPositiveAndBelow(noteIndex, notes.size())
                                      ? notes[noteIndex].chordGroupId
                                      : -1;

            if (groupId >= 0)
                selectChordGroup(groupId);
            else
                clearNoteSelection();
        }

        const auto notes = model.getNotes();
        draggedNote = noteIndex;

        if (juce::isPositiveAndBelow(noteIndex, notes.size()))
        {
            const auto noteBounds = noteToBounds(notes[noteIndex]);
            resizingNote = event.x > noteBounds.getRight() - resizeZoneFor(noteBounds);
            dragGrabBeat = beat;
            dragGrabOffsetBeats = beat - notes[noteIndex].startBeat;
            dragGrabPitch = yToPitch(event.y);
        }

        // Origins are needed for a group resize too, not just a group drag.
        beginGroupDrag();

        return;
    }

    // Empty grid ------------------------------------------------------------
    if (activeTool == Tool::select)
    {
        if (! (event.mods.isCtrlDown() || event.mods.isShiftDown()))
            clearNoteSelection();

        marqueeActive = true;
        marquee = juce::Rectangle<int>(event.x, event.y, 1, 1);
        return;
    }

    if (activeTool == Tool::draw)
    {
        // FL's Draw: the click places one note (or one chord stamp), and as
        // long as the button is held that note follows the pointer - it is
        // put down where the button is let go. A drag never leaves a trail
        // of notes behind it.
        const auto countBefore = model.getNotes().size();
        drawNoteAt(event.getPosition());
        startPreview(yToPitch(event.y), 0.85f);

        const auto notes = model.getNotes();
        const auto pointerPitch = yToPitch(event.y);
        clearNoteSelection();

        // addNote / addNoteGroup append, so whatever is past the old count is new.
        for (int i = countBefore; i < notes.size(); ++i)
        {
            if (draggedNote < 0 || notes[i].pitch == pointerPitch)
                draggedNote = i;

            if (notes.size() - countBefore > 1)
                selectedNotes.add(i);
        }

        if (juce::isPositiveAndBelow(draggedNote, notes.size()))
        {
            carryingDrawnNotes = true;
            dragGrabBeat = beat;
            dragGrabOffsetBeats = beat - notes[draggedNote].startBeat;
            dragGrabPitch = pointerPitch;
            beginGroupDrag();
        }
    }
}

void PianoRollView::mouseDrag(const juce::MouseEvent& event)
{
    // Down the key column, each key in turn.
    if (previewPitch >= 0 && event.getMouseDownX() < keyboardWidth)
    {
        startPreview(yToPitch(event.y), 0.85f);
        return;
    }

    if (scrubbingRuler)
    {
        // With the loop button on, a clear pull along the ruler marks the
        // pattern's loop region; anything less is a click, or a scrub.
        if (rulerMarksLoop && std::abs(event.getDistanceFromDragStartX()) >= loopDragPixels)
        {
            const auto range = loopRegionFor(rulerAnchorBeat, juce::jmax(0.0, xToBeat(event.x)), model.getSnapBeats());
            transport.setPatternLoopRange(range.getStart(), range.getEnd());

            if (! transport.isPlaying())
                transport.setPositionBeats(range.getStart());

            if (onPatternLoopChanged)
                onPatternLoopChanged();
        }
        else if (! rulerMarksLoop)
        {
            transport.setPositionBeats(juce::jmax(0.0, xToBeat(event.x)));
        }

        repaint();
        return;
    }

    if (activeTool == Tool::zoom && ! zoomDrag.isEmpty())
    {
        const auto left = juce::jmin(event.getMouseDownPosition().x, event.x);
        const auto right = juce::jmax(event.getMouseDownPosition().x, event.x);
        zoomDrag = juce::Rectangle<int>(left, 0, right - left, getContentBounds().getHeight());
        repaint();
        return;
    }

    if (marqueeActive)
    {
        marquee = juce::Rectangle<int>(event.getMouseDownPosition(), event.getPosition());
        repaint();
        return;
    }

    if (activeTool == Tool::erase)
    {
        // Sweeping with the eraser takes out whatever it crosses.
        const auto noteIndex = noteAtPosition(event.getPosition());

        if (noteIndex >= 0)
        {
            // The indices after it all shift: a selection would point at other notes.
            clearNoteSelection();
            model.deleteNoteAt(noteIndex);
        }

        return;
    }

    if (draggedNote < 0)
        return;

    if (resizingNote)
    {
        // A resize on a note that is part of a selection - a chord stamp's
        // notes, or a manual multi-select - stretches all of them by the
        // same amount, keeping the shape the chord was stamped with.
        const auto originIndex = selectedNotes.indexOf(draggedNote);

        if (selectedNotes.size() > 1 && originIndex >= 0 && originIndex < groupDragOrigins.size())
        {
            const auto& origin = groupDragOrigins.getReference(originIndex);
            resizeSelectedNotes(xToBeat(event.x) - origin.startBeat - origin.lengthBeats);
            return;
        }

        const auto notes = model.getNotes();

        if (juce::isPositiveAndBelow(draggedNote, notes.size()))
        {
            model.setNoteLength(draggedNote, xToBeat(event.x) - notes[draggedNote].startBeat);

            // Whatever length that actually landed on - setNoteLength snaps
            // and clamps it - becomes the sticky draw length.
            const auto resized = model.getNotes();
            if (juce::isPositiveAndBelow(draggedNote, resized.size()))
                stickyNoteLengthBeats = resized[draggedNote].lengthBeats;
        }

        return;
    }

    // A grabbed note that is part of a selection carries the rest with it.
    if (selectedNotes.size() > 1 && isNoteSelected(draggedNote))
    {
        moveSelectedNotes(model.snapToGrid(xToBeat(event.x)) - model.snapToGrid(dragGrabBeat),
                          yToPitch(event.y) - dragGrabPitch);
        previewDraggedNote();
        repaint();
        return;
    }

    // Minus where the note was grabbed, so it moves with the pointer rather
    // than snapping its own start underneath it.
    model.dragNote(draggedNote, xToBeat(event.x) - dragGrabOffsetBeats, yToPitch(event.y));
    previewDraggedNote();
}

void PianoRollView::mouseUp(const juce::MouseEvent& event)
{
    // A gesture's own edits - a note drawn, one swept away - are not stale.
    struct Remember { PianoRollView& roll; ~Remember() { roll.rememberSelectionContext(); } } remember { *this };
    juce::ignoreUnused(event);
    stopPreview();

    if (scrubbingRuler)
    {
        scrubbingRuler = false;
        return;
    }

    if (activeTool == Tool::zoom && ! zoomDrag.isEmpty())
    {
        if (zoomDrag.getWidth() > 8)
        {
            const auto fromBeat = xToBeat(zoomDrag.getX());
            const auto beats = juce::jmax(0.5, xToBeat(zoomDrag.getRight()) - fromBeat);

            pixelsPerBeat = juce::jlimit(6.0, 96.0, (getContentBounds().getWidth() - keyboardWidth) / beats);
            scrollBeats = juce::jmax(0.0, fromBeat);
            refreshScrollBars();
        }

        zoomDrag = {};
    }

    if (marqueeActive)
    {
        marqueeActive = false;

        // A click with no drag only clears, which mouseDown already did.
        if (marquee.getWidth() > 3 || marquee.getHeight() > 3)
            selectNotesInMarquee();

        marquee = {};
    }

    if (onEditGesture)
        onEditGesture(false);

    // A chord just stamped was selected only so it could be carried as one;
    // once it is down it is an ordinary chord again, nothing left highlighted.
    if (carryingDrawnNotes)
        clearNoteSelection();

    carryingDrawnNotes = false;
    draggedNote = -1;
    resizingNote = false;
    repaint();
}


void PianoRollView::setTool(Tool tool)
{
    if (activeTool == tool)
        return;

    activeTool = tool;
    refreshCursor(getMouseXYRelative());
    marqueeActive = false;
    marquee = {};
    zoomDrag = {};
    carryingDrawnNotes = false;
    draggedNote = -1;
    repaint();
}

PianoRollView::Tool PianoRollView::getTool() const noexcept
{
    return activeTool;
}

bool PianoRollView::isNoteSelected(int noteIndex) const
{
    return selectedNotes.contains(noteIndex);
}

void PianoRollView::clearNoteSelection()
{
    if (selectedNotes.isEmpty())
        return;

    selectedNotes.clearQuick();
    repaint();
}

void PianoRollView::selectChordGroup(int groupId)
{
    selectedNotes.clearQuick();

    const auto notes = model.getNotes();
    for (int i = 0; i < notes.size(); ++i)
        if (notes[i].chordGroupId == groupId)
            selectedNotes.add(i);
}

void PianoRollView::ungroupSelectedNotes()
{
    const SelectionScope selectionScope(*this);
    if (selectedNotes.isEmpty())
        return;

    auto notes = model.getNotes();
    auto touchedAny = false;

    for (const auto index : selectedNotes)
    {
        if (! juce::isPositiveAndBelow(index, notes.size()))
            continue;

        if (notes.getReference(index).chordGroupId >= 0)
        {
            notes.getReference(index).chordGroupId = -1;
            touchedAny = true;
        }
    }

    if (! touchedAny)
        return;

    if (onEditGesture)
        onEditGesture(true);

    model.setNotes(notes);

    if (onEditGesture)
        onEditGesture(false);
}

void PianoRollView::selectNotesInMarquee()
{
    const auto notes = model.getNotes();

    for (int i = 0; i < notes.size(); ++i)
        if (noteToBounds(notes[i]).intersects(marquee) && ! isNoteSelected(i))
            selectedNotes.add(i);

    repaint();
}

void PianoRollView::beginGroupDrag()
{
    // Remember the notes themselves: indices alone would not survive an edit.
    groupDragOrigins.clearQuick();

    const auto notes = model.getNotes();

    for (const auto index : selectedNotes)
        if (juce::isPositiveAndBelow(index, notes.size()))
            groupDragOrigins.add(notes[index]);
}

void PianoRollView::moveSelectedNotes(double deltaBeats, int deltaPitch)
{
    if (selectedNotes.size() != groupDragOrigins.size())
        return;

    // The group keeps its shape: whatever is closest to bar one, or to the
    // edges of the keyboard, sets the limit.
    auto beats = deltaBeats;
    auto pitch = deltaPitch;

    for (const auto& origin : groupDragOrigins)
    {
        beats = juce::jmax(beats, -origin.startBeat);
        pitch = juce::jlimit(-origin.pitch, 127 - origin.pitch, pitch);
    }

    for (int i = 0; i < selectedNotes.size(); ++i)
    {
        const auto& origin = groupDragOrigins.getReference(i);
        model.dragNote(selectedNotes[i], origin.startBeat + beats, origin.pitch + pitch);
    }
}

void PianoRollView::resizeSelectedNotes(double deltaBeats)
{
    if (selectedNotes.size() != groupDragOrigins.size())
        return;

    constexpr double shortest = 0.03125;

    // Shrinking is limited by whichever note in the group is already
    // shortest, so the group keeps its relative shape instead of some notes
    // hitting the floor before others.
    for (const auto& origin : groupDragOrigins)
        deltaBeats = juce::jmax(deltaBeats, shortest - origin.lengthBeats);

    for (int i = 0; i < selectedNotes.size(); ++i)
    {
        const auto& origin = groupDragOrigins.getReference(i);
        model.setNoteLength(selectedNotes[i], origin.lengthBeats + deltaBeats);
    }
}

void PianoRollView::deleteSelectedNotes()
{
    const SelectionScope selectionScope(*this);
    if (selectedNotes.isEmpty())
        return;

    // Removing shifts the indices behind it, so delete back to front.
    auto ordered = selectedNotes;
    std::sort(ordered.begin(), ordered.end(), std::greater<int>());

    for (const auto index : ordered)
        model.deleteNoteAt(index);

    selectedNotes.clearQuick();
    repaint();
}

void PianoRollView::selectAllNotes()
{
    const SelectionScope selectionScope(*this);
    selectedNotes.clearQuick();

    for (int i = 0; i < model.getNotes().size(); ++i)
        selectedNotes.add(i);

    repaint();
}

void PianoRollView::duplicateSelectedNotes()
{
    const SelectionScope selectionScope(*this);
    auto notes = model.getNotes();

    if (notes.isEmpty())
        return;

    juce::Array<int> sources = selectedNotes;

    if (sources.isEmpty())
        for (int i = 0; i < notes.size(); ++i)
            sources.add(i);

    auto first = std::numeric_limits<double>::max();
    auto last = 0.0;

    for (const auto index : sources)
    {
        first = juce::jmin(first, notes[index].startBeat);
        last = juce::jmax(last, notes[index].startBeat + notes[index].lengthBeats);
    }

    // Moved on by its own length, rounded up so the copy stays in time: a
    // whole bar for anything longer than a beat - a one-bar beat whose last
    // hat stops short of the bar line still repeats on the next bar - a beat
    // for a few steps, a grid step for one short note.
    const auto span = last - first;
    const auto grid = model.getSnapBeats() > 0.0 ? model.getSnapBeats() : 0.25;
    const auto unit = span > 1.0 + 1.0e-9 ? getBeatsPerBar() : span > grid + 1.0e-9 ? 1.0 : grid;
    const auto offset = std::ceil(span / unit - 1.0e-9) * unit;

    if (onEditGesture)
        onEditGesture(true);

    juce::Array<int> copies;

    for (const auto index : sources)
    {
        auto copy = notes[index];
        copy.startBeat += offset;
        copies.add(notes.size());
        notes.add(copy);
    }

    model.setNotes(notes);

    if (onEditGesture)
        onEditGesture(false);

    selectedNotes = std::move(copies);
    repaint();
}

void PianoRollView::nudgeSelectedNotes(double deltaBeats, int deltaPitch)
{
    const SelectionScope selectionScope(*this);

    if (selectedNotes.isEmpty())
        return;

    if (onEditGesture)
        onEditGesture(true);

    beginGroupDrag();
    moveSelectedNotes(deltaBeats, deltaPitch);

    if (onEditGesture)
        onEditGesture(false);

    repaint();
}

void PianoRollView::zoomBy(double factor)
{
    const auto gridWidth = juce::jmax(1, getContentBounds().getWidth() - keyboardWidth);
    const auto middle = scrollBeats + gridWidth / pixelsPerBeat / 2.0;

    pixelsPerBeat = juce::jlimit(6.0, 96.0, pixelsPerBeat * factor);
    scrollBeats = juce::jmax(0.0, middle - gridWidth / pixelsPerBeat / 2.0);
    refreshScrollBars();
    repaint();

    if (onHorizontalViewChanged)
        onHorizontalViewChanged();
}

void PianoRollView::copySelectedNotes()
{
    const SelectionScope selectionScope(*this);
    if (selectedNotes.isEmpty())
        return;

    const auto notes = model.getNotes();
    clipboardNotes.clearQuick();

    for (const auto index : selectedNotes)
        if (juce::isPositiveAndBelow(index, notes.size()))
            clipboardNotes.add(notes[index]);
}

void PianoRollView::pasteNotes()
{
    const SelectionScope selectionScope(*this);
    if (clipboardNotes.isEmpty())
        return;

    if (onEditGesture)
        onEditGesture(true);

    auto notes = model.getNotes();
    juce::Array<int> pastedIndices;

    for (const auto& note : clipboardNotes)
    {
        pastedIndices.add(notes.size());
        notes.add(note);
    }

    model.setNotes(notes);

    if (onEditGesture)
        onEditGesture(false);

    // Select the copies, not the originals, so the obvious next move -
    // dragging them to another octave or beat - only touches what was pasted.
    selectedNotes = std::move(pastedIndices);
    repaint();
}

void PianoRollView::shiftSelectedNotesByOctave(int direction)
{
    const SelectionScope selectionScope(*this);
    if (selectedNotes.isEmpty())
        return;

    if (onEditGesture)
        onEditGesture(true);

    beginGroupDrag();
    moveSelectedNotes(0.0, direction * 12);

    if (onEditGesture)
        onEditGesture(false);

    repaint();
}

void PianoRollView::strumSelectedNotes()
{
    const SelectionScope selectionScope(*this);
    if (selectedNotes.size() < 2)
        return;

    if (onEditGesture)
        onEditGesture(true);

    model.strumNotes(selectedNotes, strumStepBeats);

    if (onEditGesture)
        onEditGesture(false);

    repaint();
}

void PianoRollView::flamSelectedNotes()
{
    const SelectionScope selectionScope(*this);
    if (selectedNotes.isEmpty())
        return;

    if (onEditGesture)
        onEditGesture(true);

    model.flamNotes(selectedNotes, flamOffsetBeats, flamVelocityScale);

    if (onEditGesture)
        onEditGesture(false);

    repaint();
}

int PianoRollView::quantizeSelectedNotes()
{
    const SelectionScope selectionScope(*this);
    // Onto the grid. With snap off there is none to pull towards, so a
    // sixteenth - FL's own default step - stands in rather than doing nothing.
    const auto snap = model.getSnapBeats();
    const auto grid = snap > 0.0 ? snap : 0.25;

    if (onEditGesture)
        onEditGesture(true);

    const auto moved = model.quantizeNotes(selectedNotes, grid);

    if (onEditGesture)
        onEditGesture(false);

    repaint();

    if (onQuantized)
        onQuantized(moved);

    return moved;
}

void PianoRollView::arpeggiateSelectedNotes()
{
    const SelectionScope selectionScope(*this);
    if (selectedNotes.size() < 2)
        return;

    if (onEditGesture)
        onEditGesture(true);

    model.arpeggiateNotes(selectedNotes);

    if (onEditGesture)
        onEditGesture(false);

    repaint();
}

bool PianoRollView::applyToolToNote(int noteIndex)
{
    auto notes = model.getNotes();

    if (! juce::isPositiveAndBelow(noteIndex, notes.size()))
        return false;

    switch (activeTool)
    {
        case Tool::erase:
            clearNoteSelection();
            model.deleteNoteAt(noteIndex);
            return true;

        case Tool::mute:
            notes.getReference(noteIndex).muted = ! notes.getReference(noteIndex).muted;
            model.setNotes(notes);
            return true;

        case Tool::slice:
        {
            // Cut where the pointer is, and refuse slivers on either side.
            const auto& note = notes.getReference(noteIndex);
            const auto cut = model.snapToGrid(xToBeat(getMouseXYRelative().x));
            constexpr double minimumLength = 0.03125;

            if (cut <= note.startBeat + minimumLength
                || cut >= note.startBeat + note.lengthBeats - minimumLength)
                return true;   // handled: a refused cut must not start a drag

            auto right = note;
            right.startBeat = cut;
            right.lengthBeats = note.startBeat + note.lengthBeats - cut;

            notes.getReference(noteIndex).lengthBeats = cut - note.startBeat;
            notes.add(right);

            clearNoteSelection();
            model.setNotes(notes);
            return true;
        }

        case Tool::select:
        case Tool::draw:
        case Tool::zoom:
        case Tool::playback:
        default:
            return false;
    }
}

bool PianoRollView::drawNoteAt(juce::Point<int> position)
{
    if (position.x < keyboardWidth)
        return false;

    const auto beat = model.snapToGrid(xToBeat(position.x));
    const auto pitch = yToPitch(position.y);
    const auto length = stickyNoteLengthBeats > 0.0 ? stickyNoteLengthBeats
                                                    : juce::jmax(0.25, model.getSnapBeats() * 4.0);
    auto wroteAny = false;

    if (chordModeEnabled)
    {
        // Each interval that already has something there is skipped rather
        // than aborting the whole chord - one clashing tone should not
        // swallow the rest of the stamp.
        const auto groupId = nextChordGroupId(model.getNotes());
        juce::Array<MidiNote> chordNotes;

        for (const auto interval : Chord::intervalsFor(activeChordType))
        {
            const auto chordPitch = juce::jlimit(0, 127, pitch + interval);

            if (hasNoteAt(chordPitch, beat))
                continue;

            MidiNote note;
            note.pitch = chordPitch;
            note.velocity = 0.85f;
            note.startBeat = beat;
            note.lengthBeats = length;
            note.chordGroupId = groupId;
            chordNotes.add(note);
        }

        if (! chordNotes.isEmpty())
        {
            // A single surviving tone is not a chord any more, so it needs
            // no group tag - nothing left to drag along with it.
            if (chordNotes.size() == 1)
                chordNotes.getReference(0).chordGroupId = -1;

            model.addNoteGroup(chordNotes);
            wroteAny = true;
        }
    }
    else if (noteAtPosition(position) < 0)
    {
        model.addNote(pitch, beat, length, 0.85f);
        wroteAny = true;
    }

    return wroteAny;
}

bool PianoRollView::hasNoteAt(int pitch, double beat) const
{
    for (const auto& note : model.getNotes())
        if (note.pitch == pitch && beat >= note.startBeat && beat < note.startBeat + note.lengthBeats)
            return true;

    return false;
}

int PianoRollView::nextChordGroupId(const juce::Array<MidiNote>& notes) const
{
    auto highest = -1;

    for (const auto& note : notes)
        highest = juce::jmax(highest, note.chordGroupId);

    return highest + 1;
}

void PianoRollView::toggleChordStamp()
{
    chordModeEnabled = ! chordModeEnabled;

    if (onChordStampChanged)
        onChordStampChanged();
}

bool PianoRollView::isChordStampEnabled() const noexcept
{
    return chordModeEnabled;
}

ChordType PianoRollView::getActiveChordType() const noexcept
{
    return activeChordType;
}

void PianoRollView::handleHelperBadgeClick(bool isRightClick, juce::Rectangle<int> screenAnchor)
{
    if (isRightClick)
        showHelperMenu(screenAnchor);
    else
        toggleChordStamp();
}

void PianoRollView::showHelperMenu(juce::Rectangle<int> screenAnchor)
{
    const SelectionScope selectionScope(*this);
    // Scale ids: 1 = off, 100-111 = root, 200+ScaleType = scale type.
    // Chord ids: 300 = off, 301+ChordType = chord type. Kept far apart so
    // the one result handler below can tell which section fired.
    static const ChordType triads[] { ChordType::major, ChordType::minor, ChordType::diminished,
                                       ChordType::augmented, ChordType::sus2, ChordType::sus4 };
    static const ChordType sevenths[] { ChordType::major7, ChordType::minor7, ChordType::dominant7,
                                         ChordType::diminished7, ChordType::halfDiminished7,
                                         ChordType::minorMajor7 };

    juce::PopupMenu menu;

    // --- Scale section: root highlighting for the key rows -----------------
    juce::PopupMenu scaleMenu;
    scaleMenu.addItem(1, TRANS("Off (chromatic)"), true, scale.getType() == ScaleType::chromatic);
    scaleMenu.addSeparator();

    juce::PopupMenu rootMenu;
    for (int i = 0; i < 12; ++i)
        rootMenu.addItem(100 + i, Scale::pitchClassName(i), true, i == scale.getRoot());
    scaleMenu.addSubMenu(TRANS("Root"), rootMenu);

    juce::PopupMenu scaleTypeMenu;
    for (int i = 1; i < static_cast<int>(ScaleType::count); ++i)
        scaleTypeMenu.addItem(200 + i, Scale::nameFor(static_cast<ScaleType>(i)), true,
                              static_cast<int>(scale.getType()) == i);
    scaleMenu.addSubMenu(TRANS("Scale"), scaleTypeMenu);

    menu.addSubMenu(TRANS("Scale"), scaleMenu, true, nullptr, scale.getType() != ScaleType::chromatic);
    menu.addSeparator();

    // --- Chord section: what the draw tool stamps down ---------------------
    juce::PopupMenu chordMenu;
    chordMenu.addItem(300, TRANS("Off - single notes"), true, ! chordModeEnabled);
    chordMenu.addSeparator();

    // Triads and sevenths grouped under their own headings, the way FL's
    // own chord picker sorts its (much longer) list into categories.
    const auto addCategory = [this, &chordMenu] (const juce::String& heading, const ChordType* types, int count)
    {
        juce::PopupMenu sub;

        for (int i = 0; i < count; ++i)
            sub.addItem(301 + static_cast<int>(types[i]), Chord::nameFor(types[i]), true,
                        chordModeEnabled && activeChordType == types[i]);

        chordMenu.addSubMenu(heading, sub);
    };

    addCategory(TRANS("Triads"), triads, juce::numElementsInArray(triads));
    addCategory(TRANS("Seventh chords"), sevenths, juce::numElementsInArray(sevenths));

    menu.addSubMenu(TRANS("Chord stamp"), chordMenu, true, nullptr, chordModeEnabled);

    // Anchored to the badge that opened it - now the host toolbar's, since
    // the roll's own corners are too small to read a chord name in.
    menu.showMenuAsync(juce::PopupMenu::Options()
                           .withTargetScreenArea(screenAnchor)
                           .withMinimumWidth(190)
                           .withStandardItemHeight(21),
        [this] (int result)
        {
            if (result <= 0)
                return;

            if (result < 300)
            {
                auto updated = scale;

                if (result == 1)
                    updated = Scale(scale.getRoot(), ScaleType::chromatic);
                else if (result < 200)
                    // Picking a root while off implies wanting highlighting,
                    // not a root that changes nothing visible.
                    updated = Scale(result - 100,
                                    scale.getType() == ScaleType::chromatic ? ScaleType::major : scale.getType());
                else
                    updated = Scale(scale.getRoot(), static_cast<ScaleType>(result - 200));

                setScale(updated);

                if (onScaleChanged)
                    onScaleChanged(updated);
            }
            else
            {
                chordModeEnabled = result != 300;

                if (chordModeEnabled)
                    activeChordType = static_cast<ChordType>(result - 301);

                if (onChordStampChanged)
                    onChordStampChanged();
            }
        });
}

bool PianoRollView::keyPressed(const juce::KeyPress& key)
{
    const SelectionScope selectionScope(*this);
    if (key.getModifiers().isCtrlDown() || key.getModifiers().isCommandDown())
    {
        // Not getTextCharacter(): with ctrl held, X11 reports a control code,
        // so matching on the letter never fires on Linux. getKeyCode() gives
        // the plain uppercase key regardless of modifiers.
        const auto character = juce::CharacterFunctions::toLowerCase(
            static_cast<juce::juce_wchar>(key.getKeyCode()));

        // FL's own: select all, deselect, cut, duplicate.
        if (character == 'a')
        {
            selectAllNotes();
            return true;
        }

        if (character == 'd')
        {
            clearNoteSelection();
            return true;
        }

        if (character == 'x')
        {
            copySelectedNotes();

            if (onEditGesture)
                onEditGesture(true);

            deleteSelectedNotes();

            if (onEditGesture)
                onEditGesture(false);

            return true;
        }

        if (character == 'b')
        {
            duplicateSelectedNotes();
            return true;
        }

        if (character == 'c')
        {
            copySelectedNotes();
            return true;
        }

        if (character == 'v')
        {
            pasteNotes();
            return true;
        }

        if (character == 'j')
        {
            strumSelectedNotes();
            return true;
        }

        if (character == 'f')
        {
            flamSelectedNotes();
            return true;
        }

        if (character == 'k')
        {
            arpeggiateSelectedNotes();
            return true;
        }

        if (character == 'q')
        {
            quantizeSelectedNotes();
            return true;
        }

        // Breaks a chord stamp's notes apart so each can be dragged or
        // resized on its own again.
        if (character == 'u')
        {
            ungroupSelectedNotes();
            return true;
        }

        // Only steals the typing keyboard's octave shortcut (MainComponent's
        // job otherwise) when there is a note block here to move instead.
        if (! selectedNotes.isEmpty()
            && (key.isKeyCode(juce::KeyPress::upKey) || key.isKeyCode(juce::KeyPress::downKey)))
        {
            shiftSelectedNotesByOctave(key.isKeyCode(juce::KeyPress::upKey) ? 1 : -1);
            return true;
        }
    }

    // Alt as in FL: strum, flam, arpeggiate. The typing keyboard lets go of
    // a letter while alt is held, so none of them plays a note on the way.
    if (key.getModifiers().isAltDown())
    {
        const auto character = juce::CharacterFunctions::toLowerCase(static_cast<juce::juce_wchar>(key.getKeyCode()));

        if (character == 's') { strumSelectedNotes(); return true; }
        if (character == 'f') { flamSelectedNotes(); return true; }
        if (character == 'a') { arpeggiateSelectedNotes(); return true; }
    }

    if (key.isKeyCode(juce::KeyPress::pageUpKey) || key.isKeyCode(juce::KeyPress::pageDownKey))
    {
        zoomBy(key.isKeyCode(juce::KeyPress::pageUpKey) ? 1.25 : 0.8);
        return true;
    }

    // Shift+arrows move the selection, as FL does: a semitone up or down, a
    // grid step left or right.
    if (key.getModifiers().isShiftDown() && ! key.getModifiers().isCtrlDown() && ! key.getModifiers().isCommandDown()
        && ! selectedNotes.isEmpty())
    {
        const auto grid = model.getSnapBeats() > 0.0 ? model.getSnapBeats() : 0.25;

        if (key.isKeyCode(juce::KeyPress::upKey))    { nudgeSelectedNotes(0.0, 1); return true; }
        if (key.isKeyCode(juce::KeyPress::downKey))  { nudgeSelectedNotes(0.0, -1); return true; }
        if (key.isKeyCode(juce::KeyPress::leftKey))  { nudgeSelectedNotes(-grid, 0); return true; }
        if (key.isKeyCode(juce::KeyPress::rightKey)) { nudgeSelectedNotes(grid, 0); return true; }
    }

    if (selectedNotes.isEmpty())
        return false;

    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
    {
        if (onEditGesture)
            onEditGesture(true);

        deleteSelectedNotes();

        if (onEditGesture)
            onEditGesture(false);

        return true;
    }

    if (key == juce::KeyPress::escapeKey)
    {
        clearNoteSelection();
        return true;
    }

    // Everything else is the window's: space, record, save.
    return false;
}

void PianoRollView::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (event.mods.isCtrlDown() || event.mods.isCommandDown())
    {
        pixelsPerBeat = juce::jlimit(6.0, 96.0, pixelsPerBeat * (wheel.deltaY > 0.0f ? 1.12 : 0.89));
        refreshScrollBars();
        repaint();
        return;
    }

    if (event.mods.isShiftDown())
    {
        scrollBeats = juce::jmax(0.0, scrollBeats - wheel.deltaY * 6.0);
        refreshScrollBars();
        repaint();
        return;
    }

    topPitch = juce::jlimit(11, 127, topPitch + juce::roundToInt(wheel.deltaY * 4.0f));
    refreshScrollBars();
    repaint();
}

void PianoRollView::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    juce::ignoreUnused(source);

    // Mid-gesture the roll's own edits are still landing.
    if (! isMouseButtonDown())
        dropStaleSelection();

    repaint();
}

void PianoRollView::rememberSelectionContext()
{
    selectionClip = model.getTargetClip();
    selectionNoteCount = model.getNotes().size();
}

void PianoRollView::dropStaleSelection()
{
    if (selectedNotes.isEmpty())
        return;

    const auto count = model.getNotes().size();

    if (model.getTargetClip() != selectionClip || count != selectionNoteCount)
    {
        selectedNotes.clearQuick();
        groupDragOrigins.clearQuick();
        repaint();
        return;
    }

    selectedNotes.removeIf([count] (int index) { return ! juce::isPositiveAndBelow(index, count); });
}

void PianoRollView::timerCallback()
{
    // Other tracks' notes change without telling the roll; three times a
    // second is plenty for a guide, and spares a copy of every pattern per frame.
    if (++ghostRefreshTicks >= 10)
    {
        ghostRefreshTicks = 0;
        refreshGhostNotes();
    }

    // A project opened can switch the loop without passing through here.
    if (lastSeenPatternLoop != transport.isPatternLoopEnabled())
    {
        lastSeenPatternLoop = transport.isPatternLoopEnabled();
        repaint();

        if (onPatternLoopChanged)
            onPatternLoopChanged();
    }

    // The mouse and the typing keyboard change the shared key state without
    // telling the roll, so it is looked at on every tick as well.
    refreshHeldKeys();

    if (transport.isPlaying())
    {
        // Follow the playhead, so it does not simply run off the right edge.
        // Only once it actually leaves the visible range, and it lands a little
        // in from the left so the next bar is already on screen. Gated on
        // followPlayhead so scrolling to look elsewhere during playback sticks
        // instead of snapping back thirty times a second.
        if (followPlayhead)
        {
            const auto visibleWidth = getContentBounds().getWidth() - keyboardWidth;

            if (visibleWidth > 0)
            {
                const auto visibleBeats = visibleWidth / pixelsPerBeat;
                const auto position = transport.getPositionBeats();

                if (position < scrollBeats || position > scrollBeats + visibleBeats * 0.85)
                {
                    scrollBeats = juce::jmax(0.0, position - visibleBeats * 0.15);
                    refreshScrollBars();
                }
            }
        }

        repaint();
    }
}

int PianoRollView::noteAtPosition(juce::Point<int> position) const
{
    const auto notes = model.getNotes();

    for (int i = notes.size(); --i >= 0;)
        if (noteToBounds(notes[i]).contains(position))
            return i;

    return -1;
}

juce::Rectangle<int> PianoRollView::noteToBounds(const MidiNote& note) const
{
    const auto left = beatToX(note.startBeat);
    const auto right = beatToX(note.startBeat + note.lengthBeats);

    return {
        left,
        pitchToY(note.pitch) + noteHeightInset,
        juce::jmax(8, right - left - 1),
        keyHeight - noteHeightInset * 2
    };
}

double PianoRollView::xToBeat(int x) const
{
    return juce::jmax(0.0, scrollBeats + (x - keyboardWidth) / pixelsPerBeat);
}

int PianoRollView::beatToX(double beat) const
{
    return keyboardWidth + juce::roundToInt((beat - scrollBeats) * pixelsPerBeat);
}

int PianoRollView::yToPitch(int y) const
{
    // Measured from under the ruler, so a note lands on the row it was drawn on.
    return juce::jlimit(0, 127, topPitch - ((y - rulerHeight) / keyHeight));
}

int PianoRollView::pitchToY(int pitch) const
{
    return rulerHeight + (topPitch - pitch) * keyHeight;
}

double PianoRollView::getGridStepBeats() const noexcept
{
    // Line opens up from the finest division until the lines can be read; a
    // piano roll cell is one step; none still draws a beat grid to work against.
    auto step = snapUnit == SnapUnit::line ? stepBeats / 4.0
              : snapUnit == SnapUnit::cell ? stepBeats
              : snapUnit == SnapUnit::none ? 1.0
                                           : getSnapUnitBeats(snapUnit);

    if (step <= 0.0)
        step = 1.0;

    while (step * pixelsPerBeat < 5.0 && step < transport.getBeatsPerBar())
        step *= 2.0;

    return step;
}

void PianoRollView::applySnapToModel()
{
    // Zero switches snapping off in the model.
    const auto snap = snapUnit == SnapUnit::none ? 0.0
                    : snapUnit == SnapUnit::line ? getGridStepBeats()
                    : snapUnit == SnapUnit::cell ? stepBeats
                                                 : getSnapUnitBeats(snapUnit);

    model.setSnapBeats(snap);
}

void PianoRollView::setSnapUnit(SnapUnit unit)
{
    snapUnit = unit;
    applySnapToModel();
    repaint();
}

int PianoRollView::getKeyboardWidth() const noexcept
{
    return keyboardWidth;
}

double PianoRollView::getPixelsPerBeat() const noexcept
{
    return pixelsPerBeat;
}

double PianoRollView::getBeatsPerBar() const noexcept
{
    return transport.getBeatsPerBar();
}

double PianoRollView::getScrollBeats() const noexcept
{
    return scrollBeats;
}

void PianoRollView::setFollowPlayhead(bool shouldFollow)
{
    followPlayhead = shouldFollow;
}

bool PianoRollView::isFollowingPlayhead() const noexcept
{
    return followPlayhead;
}

void PianoRollView::setScale(const Scale& newScale)
{
    if (scale == newScale)
        return;

    scale = newScale;
    repaint();
}

const Scale& PianoRollView::getScale() const noexcept
{
    return scale;
}

//==============================================================================
namespace
{
    juce::String grooveIdFrom(const juce::var& description)
    {
        const auto text = description.toString();
        return text.startsWith(drums::grooveDragPrefix) ? text.fromFirstOccurrenceOf(drums::grooveDragPrefix, false, false)
                                                        : juce::String();
    }
}

bool PianoRollView::isInterestedInDragSource(const SourceDetails& details)
{
    return model.getTargetClip() != nullptr && drums::findGroove(grooveIdFrom(details.description)) != nullptr;
}

void PianoRollView::itemDragEnter(const SourceDetails& details)
{
    itemDragMove(details);
}

void PianoRollView::itemDragMove(const SourceDetails& details)
{
    const auto id = grooveIdFrom(details.description);

    if (id != hoverGroove || details.localPosition.x != hoverGrooveX)
    {
        hoverGroove = id;
        hoverGrooveX = details.localPosition.x;
        repaint();
    }
}

void PianoRollView::itemDragExit(const SourceDetails&)
{
    hoverGroove = {};
    repaint();
}

void PianoRollView::itemDropped(const SourceDetails& details)
{
    hoverGroove = {};
    dropGroove(grooveIdFrom(details.description), details.localPosition.x);
    repaint();
}

double PianoRollView::grooveDropBeat(int x) const
{
    const auto beatsPerBar = juce::jmax(1.0, transport.getBeatsPerBar());
    return juce::jmax(0.0, std::floor(xToBeat(juce::jmax(keyboardWidth, x)) / beatsPerBar) * beatsPerBar);
}

bool PianoRollView::dropGroove(const juce::String& grooveId, int x)
{
    const auto* groove = drums::findGroove(grooveId);

    if (groove == nullptr || model.getTargetClip() == nullptr)
        return false;

    // Laid down as written - its swing too, which snapping would undo - next
    // to the notes already there, as one undo step.
    auto notes = model.getNotes();
    notes.addArray(drums::grooveNotes(*groove, grooveDropBeat(x)));
    model.setNotes(notes);

    // Drum notes sit low: bring them into view if the roll looks elsewhere.
    const auto visibleRows = juce::jmax(1, (getHeight() - rulerHeight) / juce::jmax(1, keyHeight));

    if (topPitch < 57 || topPitch - visibleRows > 36)
        topPitch = juce::jlimit(11, 127, 57 + juce::jmax(0, (visibleRows - 22) / 2));

    repaint();

    if (onGrooveDropped)
        onGrooveDropped(groove->name);

    return true;
}

void PianoRollView::drawGrooveDrop(juce::Graphics& g, juce::Rectangle<int> bounds) const
{
    const auto* groove = hoverGroove.isNotEmpty() ? drums::findGroove(hoverGroove) : nullptr;

    if (groove == nullptr)
        return;

    juce::Graphics::ScopedSaveState state(g);
    const auto area = bounds.withTrimmedLeft(keyboardWidth).withTrimmedTop(rulerHeight);
    g.reduceClipRegion(area);

    const auto start = grooveDropBeat(hoverGrooveX);
    const auto left = beatToX(start);
    const auto right = beatToX(start + groove->lengthBeats);
    const auto accent = juce::Colour(0xffd19a45);

    // The span it will take, and each hit where it will land.
    g.setColour(accent.withAlpha(0.08f));
    g.fillRect(juce::Rectangle<int>::leftTopRightBottom(left, area.getY(), right, area.getBottom()));
    g.setColour(accent.withAlpha(0.7f));
    g.fillRect(left, area.getY(), 2, area.getHeight());

    for (const auto& note : drums::grooveNotes(*groove, start))
    {
        const auto box = noteToBounds(note).toFloat();
        g.setColour(accent.withAlpha(0.25f + 0.35f * note.velocity));
        g.fillRoundedRectangle(box, 2.0f);
    }

    g.setColour(accent);
    g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
    g.drawText(groove->name, left + 6, area.getY() + 4, 220, 16, juce::Justification::centredLeft, true);
}

} // namespace djr

namespace djr
{

void PianoRollView::setPatternLoopEnabled(bool shouldLoop)
{
    transport.setPatternLoopEnabled(shouldLoop);
    lastSeenPatternLoop = shouldLoop;
    repaint();

    if (onPatternLoopChanged)
        onPatternLoopChanged();
}

bool PianoRollView::isPatternLoopEnabled() const noexcept
{
    return transport.isPatternLoopEnabled();
}

void PianoRollView::showRulerMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader(TRANS("Pattern loop region"));
    menu.addItem(3, TRANS("Loop on"), true, transport.isPatternLoopEnabled());
    menu.addSeparator();
    menu.addItem(1, TRANS("Remove loop region"), transport.hasPatternLoop());
    menu.addItem(2, TRANS("Loop the whole pattern"), true);
    menu.addSeparator();
    menu.addItem(4, TRANS("Show ghost notes (other instruments)"), true, ghostNotesVisible);

    menu.showMenuAsync(juce::PopupMenu::Options()
                           .withMousePosition()
                           .withMinimumWidth(190)
                           .withStandardItemHeight(21),
        [safe = juce::Component::SafePointer<PianoRollView>(this)] (int result)
        {
            if (safe == nullptr || result == 0)
                return;

            auto& roll = *safe;

            if (result == 1)
            {
                roll.transport.clearPatternLoop();
            }
            else if (result == 2)
            {
                // The pattern's own loop length, which the transport holds.
                roll.transport.setPatternLoopRange(0.0, roll.transport.getLoopEndBeats());
                roll.transport.setPatternLoopEnabled(true);
            }
            else if (result == 3)
            {
                roll.transport.setPatternLoopEnabled(! roll.transport.isPatternLoopEnabled());
            }
            else if (result == 4)
            {
                roll.setGhostNotesVisible(! roll.ghostNotesVisible);
                return;
            }

            roll.lastSeenPatternLoop = roll.transport.isPatternLoopEnabled();
            roll.repaint();

            if (roll.onPatternLoopChanged)
                roll.onPatternLoopChanged();
        });
}

void PianoRollView::drawPatternLoop(juce::Graphics& g, juce::Rectangle<int> bounds) const
{
    if (! transport.hasPatternLoop())
        return;

    const auto ruler = getRulerBounds();
    const auto left = juce::jmax(ruler.getX(), beatToX(transport.getPatternLoopStartBeats()));
    const auto right = juce::jmin(ruler.getRight(), beatToX(transport.getPatternLoopEndBeats()));

    if (right <= left)
        return;

    // Off, in song mode, or past the pattern's end it waits, dimmed.
    const auto live = transport.isPatternLoopPlaying();
    const auto colour = Theme::accent();

    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(bounds.withTrimmedLeft(keyboardWidth));

    g.setColour(colour.withAlpha(live ? 0.30f : 0.14f));
    g.fillRect(left, ruler.getY(), right - left, ruler.getHeight());
    g.setColour(colour.withAlpha(live ? 0.95f : 0.45f));
    g.fillRect(left, ruler.getY(), right - left, 3);

    const juce::Rectangle<int> wash(left, ruler.getBottom(), right - left, bounds.getBottom() - ruler.getBottom());
    g.setColour(colour.withAlpha(live ? 0.06f : 0.025f));
    g.fillRect(wash);
    g.setColour(colour.withAlpha(live ? 0.55f : 0.25f));

    if (beatToX(transport.getPatternLoopStartBeats()) >= ruler.getX())
        g.fillRect(left, ruler.getY(), 1, bounds.getBottom() - ruler.getY());

    if (beatToX(transport.getPatternLoopEndBeats()) <= ruler.getRight())
        g.fillRect(right - 1, ruler.getY(), 1, bounds.getBottom() - ruler.getY());
}

} // namespace djr

namespace djr
{

void PianoRollView::setGhostNotesProvider(std::function<std::vector<GhostNote>()> provider)
{
    ghostNotesProvider = std::move(provider);
    refreshGhostNotes();
}

void PianoRollView::setGhostNotesVisible(bool shouldShow)
{
    if (ghostNotesVisible == shouldShow)
        return;

    ghostNotesVisible = shouldShow;
    repaint();
}

void PianoRollView::refreshGhostNotes()
{
    auto fresh = ghostNotesProvider ? ghostNotesProvider() : std::vector<GhostNote>();

    if (fresh == ghostNotes)
        return;

    ghostNotes = std::move(fresh);

    if (ghostNotesVisible)
        repaint();
}

void PianoRollView::drawGhostNotes(juce::Graphics& g, juce::Rectangle<int> bounds) const
{
    if (! ghostNotesVisible || ghostNotes.empty())
        return;

    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(bounds.withTrimmedLeft(keyboardWidth).withTrimmedTop(rulerHeight));

    for (const auto& ghost : ghostNotes)
    {
        MidiNote note;
        note.pitch = ghost.pitch;
        note.startBeat = ghost.startBeat;
        note.lengthBeats = ghost.lengthBeats;
        const auto area = noteToBounds(note).toFloat();

        if (! area.toNearestInt().intersects(bounds))
            continue;

        // Faint enough never to be taken for a note of this track: a wash of
        // the other track's colour and a thin outline, nothing written on it.
        g.setColour(ghost.colour.withAlpha(0.16f));
        g.fillRoundedRectangle(area, 2.0f);
        g.setColour(ghost.colour.withAlpha(0.45f));
        g.drawRoundedRectangle(area.reduced(0.5f), 2.0f, 1.0f);
    }
}

} // namespace djr
