#include "VelocityLane.h"

#include "Theme.h"

#include <cmath>
#include <cstdlib>

namespace djr
{

namespace
{
    // Stems rather than bars: a filled bar per note merges into one solid block
    // as soon as the notes sit close together.
    constexpr int stemWidth = 1;
    constexpr int maxHeadWidth = 6;
    constexpr int minHeadWidth = 2;
    constexpr int headHeight = 2;
    // A one pixel line is too thin to aim at, so it is grabbed from around it.
    constexpr int grabRight = 10;
    constexpr int grabLeft = 4;
    constexpr int grabAbove = 6;
    constexpr int verticalPadding = 5;
}

VelocityLane::VelocityLane(PianoRollModel& modelToUse, const PianoRollView& pianoRollToUse)
    : model(modelToUse), pianoRoll(pianoRollToUse)
{
    model.addChangeListener(this);
}

VelocityLane::~VelocityLane()
{
    model.removeChangeListener(this);
}

void VelocityLane::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    const auto keyboardWidth = pianoRoll.getKeyboardWidth();

    g.fillAll(Theme::inset());
    g.setColour(Theme::divider());
    g.fillRect(bounds.withHeight(1));
    g.fillRect(keyboardWidth - 1, 0, 1, bounds.getHeight());

    // Header column ----------------------------------------------------------
    auto header = bounds.withWidth(keyboardWidth).reduced(5, 4);
    Theme::drawCaption(g, header.removeFromTop(12), "Vel");
    g.setColour(Theme::faintText());
    g.setFont(Theme::mono(11.5f));
    g.drawText("127", header.removeFromTop(13), juce::Justification::topLeft, false);
    g.drawText("0", header.removeFromBottom(13), juce::Justification::bottomLeft, false);

    // Grid -------------------------------------------------------------------
    {
        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(bounds.withTrimmedLeft(keyboardWidth));

        const auto pixelsPerBeat = pianoRoll.getPixelsPerBeat();
        const auto scrollBeats = pianoRoll.getScrollBeats();
        const auto lastBeat = scrollBeats + (bounds.getWidth() - keyboardWidth) / pixelsPerBeat + 1.0;

        g.setColour(juce::Colour::fromString("ff1c2431"));

        for (auto beat = std::floor(scrollBeats / pianoRoll.getBeatsPerBar()) * pianoRoll.getBeatsPerBar(); beat <= lastBeat; beat += pianoRoll.getBeatsPerBar())
            g.fillRect(keyboardWidth + juce::roundToInt((beat - scrollBeats) * pixelsPerBeat), 0, 1, bounds.getHeight());

        for (int y = 0; y < bounds.getHeight(); y += 13)
            g.fillRect(keyboardWidth, y, bounds.getWidth() - keyboardWidth, 1);
    }

    // Stems ------------------------------------------------------------------
    {
        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(bounds.withTrimmedLeft(keyboardWidth));

        const auto notes = model.getNotes();
        for (int i = 0; i < notes.size(); ++i)
        {
            const auto stem = stemBounds(notes[i]);
            if (stem.getX() + maxHeadWidth < keyboardWidth || stem.getX() > bounds.getRight())
                continue;

            // The stem stays dimmer than its head, so the velocities read as a
            // row of heads instead of a row of lines.
            const auto colour = i == draggedNote ? Theme::text()
                                                 : PianoRollView::velocityColour(notes[i].velocity);
            g.setColour(colour.withMultipliedAlpha(0.6f));
            g.fillRect(stem);

            // No wider than the note itself, so zoomed out the heads of a run do
            // not join up into one line.
            const auto noteWidth = juce::roundToInt(notes[i].lengthBeats * pianoRoll.getPixelsPerBeat());
            g.setColour(colour);
            g.fillRect(stem.getX(), stem.getY(), juce::jlimit(minHeadWidth, maxHeadWidth, noteWidth - 1), headHeight);
        }

        if (notes.isEmpty())
        {
            g.setColour(Theme::faintText());
            g.setFont(Theme::ui(13.0f));
            g.drawText(TRANS("No notes yet"), bounds.withTrimmedLeft(keyboardWidth), juce::Justification::centred, false);
        }
    }
}

void VelocityLane::mouseDown(const juce::MouseEvent& event)
{
    if (onEditGesture)
        onEditGesture(true);

    draggedNote = noteAtPosition(event.getPosition());

    if (draggedNote >= 0)
        applyVelocityFromY(draggedNote, event.y);
}

void VelocityLane::mouseDrag(const juce::MouseEvent& event)
{
    if (draggedNote >= 0)
        applyVelocityFromY(draggedNote, event.y);
}

void VelocityLane::mouseUp(const juce::MouseEvent& event)
{
    juce::ignoreUnused(event);

    if (onEditGesture)
        onEditGesture(false);

    draggedNote = -1;
    repaint();
}

void VelocityLane::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    juce::ignoreUnused(source);
    repaint();
}

int VelocityLane::noteAtPosition(juce::Point<int> position) const
{
    const auto notes = model.getNotes();
    auto closest = -1;
    auto closestX = 0;
    auto closestY = 0;

    for (int i = 0; i < notes.size(); ++i)
    {
        const auto stem = stemBounds(notes[i]);
        const auto offsetX = position.x - stem.getX();

        if (offsetX < -grabLeft || offsetX > grabRight || position.y < stem.getY() - grabAbove)
            continue;

        // Grab areas of neighbouring notes overlap, so the nearest stem wins.
        // A chord shares one x; there the nearest head decides.
        const auto distanceX = std::abs(offsetX);
        const auto distanceY = std::abs(position.y - stem.getY());

        if (closest < 0 || distanceX < closestX || (distanceX == closestX && distanceY <= closestY))
        {
            closest = i;
            closestX = distanceX;
            closestY = distanceY;
        }
    }

    return closest;
}

juce::Rectangle<int> VelocityLane::stemBounds(const MidiNote& note) const
{
    const auto keyboardWidth = pianoRoll.getKeyboardWidth();
    const auto x = keyboardWidth + juce::roundToInt((note.startBeat - pianoRoll.getScrollBeats()) * pianoRoll.getPixelsPerBeat());
    const auto usableHeight = juce::jmax(1, getHeight() - verticalPadding);
    // Never shorter than the head, so a silent note can still be seen.
    const auto height = juce::jmax(headHeight, juce::roundToInt(juce::jlimit(0.0f, 1.0f, note.velocity) * static_cast<float>(usableHeight)));

    return { x, getHeight() - height, stemWidth, height };
}

void VelocityLane::applyVelocityFromY(int noteIndex, int y)
{
    const auto usableHeight = juce::jmax(1, getHeight() - verticalPadding);
    const auto velocity = 1.0f - static_cast<float>(y - verticalPadding) / static_cast<float>(usableHeight);
    model.setNoteVelocity(noteIndex, juce::jlimit(0.0f, 1.0f, velocity));
}

} // namespace djr
