#include "StepSequencerView.h"

#include "Theme.h"
#include "plugins/drums/DrumEngine.h"

#include <algorithm>
#include <cmath>

namespace djr
{

namespace
{
    constexpr int padSize = 32;
    /** Smallest a pad gets before the rows scroll instead. */
    constexpr int minPadSize = 20;
    constexpr int padGap = 4;
    constexpr int cardWidth = 122;
    constexpr int contentPaddingX = 8;
    constexpr int contentPaddingY = 7;
    constexpr int numbersHeight = 18;
    constexpr int laneGap = 5;
    constexpr double stepBeats = 0.25;
}

static juce::String noteLabel(int pitch)
{
    return juce::MidiMessage::getMidiNoteName(pitch, true, true, 3) + " - note " + juce::String(pitch);
}

std::vector<StepSequencerView::Lane> StepSequencerView::defaultLanes()
{
    return { { "Kick", noteLabel(36), 36, 0 }, { "Snare", noteLabel(38), 38, 1 },
             { "Hat", noteLabel(42), 42, 2 }, { "Clap", noteLabel(39), 39, 3 } };
}

namespace
{
    /** General MIDI's drum names, notes 35 to 81. */
    const char* const gmDrums[] {
        "Acoustic Bass Drum", "Bass Drum", "Side Stick", "Acoustic Snare", "Hand Clap", "Electric Snare",
        "Low Floor Tom", "Closed Hi-Hat", "High Floor Tom", "Pedal Hi-Hat", "Low Tom", "Open Hi-Hat",
        "Low-Mid Tom", "Hi-Mid Tom", "Crash Cymbal 1", "High Tom", "Ride Cymbal 1", "Chinese Cymbal",
        "Ride Bell", "Tambourine", "Splash Cymbal", "Cowbell", "Crash Cymbal 2", "Vibraslap",
        "Ride Cymbal 2", "Hi Bongo", "Low Bongo", "Mute Hi Conga", "Open Hi Conga", "Low Conga",
        "High Timbale", "Low Timbale", "High Agogo", "Low Agogo", "Cabasa", "Maracas",
        "Short Whistle", "Long Whistle", "Short Guiro", "Long Guiro", "Claves", "Hi Wood Block",
        "Low Wood Block", "Mute Cuica", "Open Cuica", "Mute Triangle", "Open Triangle",
    };

    constexpr int firstGmDrum = 35, lastGmDrum = 81;

    /** One colour to a family: kick, snare and hands, hats, toms, cymbals, the rest. */
    int familyColour(int pitch)
    {
        switch (pitch)
        {
            case 35: case 36:                               return 0;
            case 37: case 38: case 39: case 40:             return 1;
            case 42: case 44: case 46:                      return 2;
            case 41: case 43: case 45: case 47: case 48: case 50: return 3;
            case 49: case 51: case 52: case 53: case 55: case 57: case 59: return 4;
            default:                                        return 5;
        }
    }
}

StepSequencerView::Lane StepSequencerView::laneFor(int pitch, bool djrDrums)
{
    juce::String name;

    if (djrDrums)
        for (int voice = 0; voice < drums::numVoices && name.isEmpty(); ++voice)
            if (drums::noteForVoice(voice) == pitch)
                name = drums::voiceName(voice);

    if (name.isEmpty())
        name = pitch >= firstGmDrum && pitch <= lastGmDrum ? juce::String(gmDrums[pitch - firstGmDrum])
                                                           : "Note " + juce::MidiMessage::getMidiNoteName(pitch, true, true, 3);

    return { name, noteLabel(pitch), pitch, familyColour(pitch) };
}

std::vector<StepSequencerView::Lane> StepSequencerView::drumKitLanes()
{
    namespace dr = drums;
    // Top to bottom the way a beat is written: kick and snare first, the
    // cymbals after the toms.
    constexpr int rows[] {
        dr::kick, dr::snare, dr::rim, dr::clap, dr::closedHat, dr::openHat,
        dr::tomHigh, dr::tomMid, dr::tomLow, dr::crash, dr::crash2, dr::ride, dr::percussion,
    };

    std::vector<Lane> result;

    for (const auto voice : rows)
        result.push_back(laneFor(dr::noteForVoice(voice), true));

    return result;
}

juce::var StepSequencerView::lanesToVar(const std::vector<Lane>& rows)
{
    juce::Array<juce::var> list;

    for (const auto& lane : rows)
    {
        auto* row = new juce::DynamicObject();
        row->setProperty("name", lane.name);
        row->setProperty("pitch", lane.pitch);
        list.add(juce::var(row));
    }

    return list;
}

std::vector<StepSequencerView::Lane> StepSequencerView::lanesFromVar(const juce::var& rows, bool djrDrums)
{
    std::vector<Lane> result;

    if (const auto* list = rows.getArray())
        for (const auto& row : *list)
        {
            const auto pitch = static_cast<int>(row.getProperty("pitch", -1));

            if (! juce::isPositiveAndBelow(pitch, 128))
                continue;

            auto lane = laneFor(pitch, djrDrums);

            if (const auto name = row.getProperty("name", {}).toString(); name.isNotEmpty())
                lane.name = name;

            result.push_back(lane);
        }

    return result;
}

void StepSequencerView::addLane(int pitch)
{
    lanes.push_back(laneFor(pitch, kitNames));

    if (onLanesEdited)
        onLanesEdited(lanes);

    // Down to where it went.
    setScroll(getMaxScroll());
    repaint();
}

void StepSequencerView::removeLane(int lane)
{
    if (! juce::isPositiveAndBelow(lane, static_cast<int>(lanes.size())) || lanes.size() <= 1)
        return;

    lanes.erase(lanes.begin() + lane);
    hoverLane = -1;

    if (onLanesEdited)
        onLanesEdited(lanes);

    setScroll(scroll);
    repaint();
}

void StepSequencerView::showAddMenu()
{
    const auto shown = [this] (int pitch)
    {
        return std::any_of(lanes.begin(), lanes.end(), [pitch] (const Lane& lane) { return lane.pitch == pitch; });
    };

    juce::PopupMenu menu;
    constexpr int resetId = 1000;

    if (kitNames)
    {
        menu.addSectionHeader(TRANS("DJR DRUMS"));

        for (const auto& lane : drumKitLanes())
            menu.addItem(lane.pitch + 1, lane.name + "   " + juce::MidiMessage::getMidiNoteName(lane.pitch, true, true, 3),
                         ! shown(lane.pitch), shown(lane.pitch));
    }

    juce::PopupMenu general;

    for (int pitch = firstGmDrum; pitch <= lastGmDrum; ++pitch)
        general.addItem(pitch + 1, juce::String(gmDrums[pitch - firstGmDrum]) + "   " + juce::MidiMessage::getMidiNoteName(pitch, true, true, 3),
                        ! shown(pitch), shown(pitch));

    if (kitNames)
        menu.addSubMenu(TRANS("General MIDI drums"), general);
    else
    {
        menu.addSectionHeader(TRANS("GENERAL MIDI DRUMS"));

        for (int pitch = firstGmDrum; pitch <= lastGmDrum; ++pitch)
            menu.addItem(pitch + 1, juce::String(gmDrums[pitch - firstGmDrum]) + "   " + juce::MidiMessage::getMidiNoteName(pitch, true, true, 3),
                         ! shown(pitch), shown(pitch));
    }

    menu.addSeparator();
    menu.addItem(resetId, kitNames ? TRANS("Back to DJR Drums' rows") : TRANS("Back to the four rows"));

    juce::Component::SafePointer<StepSequencerView> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(getAddButtonBounds())),
                       [safe] (int chosen)
    {
        if (safe == nullptr || chosen == 0)
            return;

        if (chosen == resetId)
        {
            if (safe->onLanesEdited)
                safe->onLanesEdited({});

            safe->pollLanes();
            return;
        }

        safe->addLane(chosen - 1);
    });
}

juce::Rectangle<int> StepSequencerView::getAddButtonBounds() const
{
    const auto size = getPadSize();
    const auto y = getLanesArea().getY() + static_cast<int>(lanes.size()) * (size + getLaneGap()) - scroll;
    return { contentPaddingX, y, cardWidth, juce::jmin(size, 26) };
}

juce::Rectangle<int> StepSequencerView::getRemoveButtonBounds(int lane) const
{
    const auto card = getLaneCardBounds(lane);
    return juce::Rectangle<int>(18, 18).withCentre({ card.getRight() - 13, card.getCentreY() });
}

void StepSequencerView::mouseMove(const juce::MouseEvent& event)
{
    auto lane = -1;

    for (int i = 0; i < static_cast<int>(lanes.size()) && lane < 0; ++i)
        if (getLaneCardBounds(i).contains(event.getPosition()) && getLanesArea().contains(event.getPosition()))
            lane = i;

    const auto add = getAddButtonBounds().contains(event.getPosition()) && getLanesArea().contains(event.getPosition());

    if (lane != hoverLane || add != hoverAdd)
    {
        hoverLane = lane;
        hoverAdd = add;
        repaint();
    }
}

void StepSequencerView::mouseExit(const juce::MouseEvent&)
{
    if (hoverLane >= 0 || hoverAdd)
    {
        hoverLane = -1;
        hoverAdd = false;
        repaint();
    }
}

int StepSequencerView::getStepsPerBeat() const
{
    return juce::jmax(1, juce::roundToInt(1.0 / stepBeats));
}

void StepSequencerView::setLanesProvider(std::function<std::vector<Lane>()> provider)
{
    lanesProvider = std::move(provider);
    pollLanes();
}

void StepSequencerView::setLanes(std::vector<Lane> newLanes)
{
    if (newLanes.empty())
        newLanes = defaultLanes();

    const auto same = newLanes.size() == lanes.size()
        && std::equal(newLanes.begin(), newLanes.end(), lanes.begin(),
                      [] (const Lane& a, const Lane& b) { return a.pitch == b.pitch && a.name == b.name; });

    if (same)
        return;

    lanes = std::move(newLanes);
    setScroll(scroll);
    repaint();
}

void StepSequencerView::pollLanes()
{
    if (lanesProvider)
        setLanes(lanesProvider());
}

void StepSequencerView::resized()
{
    setScroll(scroll);
}

juce::Rectangle<int> StepSequencerView::getLanesArea() const
{
    const auto top = contentPaddingY + numbersHeight;
    return { 0, top, getWidth(), juce::jmax(0, getHeight() - top - contentPaddingY) };
}

int StepSequencerView::getLanesHeight() const
{
    // And the + under the rows.
    const auto count = static_cast<int>(lanes.size()) + 1;
    return count * getPadSize() + juce::jmax(0, count - 1) * getLaneGap();
}

int StepSequencerView::getMaxScroll() const
{
    return juce::jmax(0, getLanesHeight() - getLanesArea().getHeight());
}

void StepSequencerView::setScroll(int newScroll)
{
    const auto clamped = juce::jlimit(0, getMaxScroll(), newScroll);

    if (clamped != scroll)
    {
        scroll = clamped;
        repaint();
    }
}

juce::Rectangle<int> StepSequencerView::getScrollbarBounds() const
{
    const auto area = getLanesArea();

    if (getMaxScroll() <= 0 || area.getHeight() <= 0)
        return {};

    const auto track = area.withLeft(getWidth() - 7).withWidth(4);
    const auto thumbHeight = juce::jmax(16, track.getHeight() * area.getHeight() / juce::jmax(1, getLanesHeight()));
    const auto thumbY = track.getY() + (track.getHeight() - thumbHeight) * scroll / juce::jmax(1, getMaxScroll());
    return track.withY(thumbY).withHeight(thumbHeight);
}

void StepSequencerView::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (getMaxScroll() <= 0)
    {
        juce::Component::mouseWheelMove(event, wheel);
        return;
    }

    const auto row = getPadSize() + getLaneGap();
    setScroll(scroll - juce::roundToInt(wheel.deltaY * static_cast<float>(row) * 6.0f));
}

StepSequencerView::StepSequencerView(PianoRollModel& modelToUse, Transport& transportToUse)
    : model(modelToUse), transport(transportToUse)
{
    model.addChangeListener(this);
    startTimerHz(30);
}

StepSequencerView::~StepSequencerView()
{
    model.removeChangeListener(this);
}

void StepSequencerView::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    juce::ignoreUnused(source);
    repaint();
}

double StepSequencerView::getPageStartBeat() const noexcept
{
    return page * getNumSteps() * stepBeats;
}

bool StepSequencerView::isStepOn(const juce::Array<MidiNote>& notes, int lane, int step) const
{
    if (! juce::isPositiveAndBelow(lane, static_cast<int>(lanes.size())))
        return false;

    const auto pitch = lanes[static_cast<size_t>(lane)].pitch;
    const auto stepStart = getPageStartBeat() + static_cast<double>(step) * stepBeats;

    for (const auto& note : notes)
        if (note.pitch == pitch && std::abs(note.startBeat - stepStart) < stepBeats * 0.5)
            return true;

    return false;
}

int StepSequencerView::getNumSteps() const
{
    // A page is one bar wide; sixteenth note steps, so 4/4 gives sixteen pads.
    return juce::jmax(1, juce::roundToInt(transport.getBeatsPerBar() / stepBeats));
}

int StepSequencerView::getNumPages() const
{
    const auto beatsPerPage = getNumSteps() * stepBeats;
    return juce::jmax(1, static_cast<int>(std::ceil(patternLengthBeats / beatsPerPage - 1.0e-9)));
}

void StepSequencerView::setPatternLengthBeats(double beats)
{
    const auto clamped = juce::jmax(1.0, beats);

    if (std::abs(patternLengthBeats - clamped) < 1.0e-9)
        return;

    patternLengthBeats = clamped;
    setPage(juce::jmin(page, getNumPages() - 1));
    repaint();
}

void StepSequencerView::setFollowPlayhead(bool shouldFollow)
{
    followPlayhead = shouldFollow;
}

void StepSequencerView::setPage(int newPage)
{
    const auto clamped = juce::jlimit(0, getNumPages() - 1, newPage);

    if (clamped == page)
        return;

    page = clamped;
    repaint();
}

void StepSequencerView::toggleStep(int lane, int step)
{
    if (! model.hasTargetClip() || ! juce::isPositiveAndBelow(lane, static_cast<int>(lanes.size())))
        return;

    // What a drag from here goes on doing to the steps it passes.
    paintingOn = ! isStepOn(model.getNotes(), lane, step);
    paintedLane = lane;
    paintedStep = step;

    const auto pitch = lanes[static_cast<size_t>(lane)].pitch;
    const auto stepStart = getPageStartBeat() + static_cast<double>(step) * stepBeats;

    auto notes = model.getNotes();

    for (int i = notes.size(); --i >= 0;)
    {
        const auto& note = notes.getReference(i);

        if (note.pitch == pitch && std::abs(note.startBeat - stepStart) < stepBeats * 0.5)
        {
            notes.remove(i);
            model.setNotes(notes);
            return;
        }
    }

    notes.add({ pitch, 0.9f, stepStart, stepBeats });
    model.setNotes(notes);
}

void StepSequencerView::paint(juce::Graphics& g)
{
    g.fillAll(Theme::panelDeep());

    const auto notes = model.getNotes();
    const auto hasClip = model.hasTargetClip();
    const auto currentStep = transport.isPlaying() ? getCurrentStep() : -1;

    if (! hasClip)
    {
        g.setColour(Theme::faintText());
        g.setFont(Theme::ui(13.5f));
        g.drawText(TRANS("Select a MIDI track to use the step sequencer"),
                   getLocalBounds(), juce::Justification::centred, true);
        return;
    }

    // Bar navigation, so the grid can reach the whole timeline ---------------
    const auto drawBarButton = [&g] (juce::Rectangle<int> area, const juce::String& glyph, bool enabled)
    {
        g.setColour(enabled ? Theme::control() : Theme::control().withAlpha(0.4f));
        g.fillRoundedRectangle(area.toFloat(), 3.0f);
        g.setColour(enabled ? Theme::text() : Theme::faintText());
        g.setFont(Theme::mono(11.5f));
        g.drawText(glyph, area, juce::Justification::centred, false);
    };

    drawBarButton(getPreviousBarBounds(), "<", page > 0);
    drawBarButton(getNextBarBounds(), ">", page + 1 < getNumPages());

    g.setColour(Theme::mutedText());
    g.setFont(Theme::mono(11.5f));
    g.drawText("BAR " + juce::String(page + 1) + "/" + juce::String(getNumPages()),
               juce::Rectangle<int>(contentPaddingX + 45, contentPaddingY, 70, numbersHeight - 3),
               juce::Justification::centredLeft,
               false);

    // Every other beat a shade lighter, so a bar reads as its beats: three
    // groups in 3/4, four in 4/4.
    const auto perBeat = getStepsPerBeat();

    for (int beat = 1; beat * perBeat < getNumSteps(); beat += 2)
    {
        const auto first = getPadBounds(0, beat * perBeat);
        const auto last = getPadBounds(0, juce::jmin(getNumSteps(), (beat + 1) * perBeat) - 1);
        g.setColour(juce::Colours::white.withAlpha(0.03f));
        g.fillRoundedRectangle(juce::Rectangle<int>(first.getX() - 3, contentPaddingY - 2, last.getRight() - first.getX() + 6,
                                                    getLanesArea().getBottom() - contentPaddingY + 2).toFloat(), 5.0f);
    }

    // Step numbers, from 1 in every bar ------------------------------------------
    for (int step = 0; step < getNumSteps(); ++step)
    {
        const auto pad = getPadBounds(0, step);
        g.setColour(step % perBeat == 0 ? Theme::text() : Theme::faintText());
        g.setFont(Theme::mono(11.5f));
        g.drawText(juce::String(step + 1),
                   pad.withY(contentPaddingY).withHeight(numbersHeight - 6),
                   juce::Justification::centred,
                   false);
    }

    juce::Graphics::ScopedSaveState clipToLanes(g);
    g.reduceClipRegion(getLanesArea());

    for (int lane = 0; lane < static_cast<int>(lanes.size()); ++lane)
    {
        const auto colour = Theme::trackColour(lanes[static_cast<size_t>(lane)].colourIndex);
        const auto card = getLaneCardBounds(lane);

        if (! card.intersects(getLanesArea()))
            continue;

        Theme::drawCard(g, card, Theme::panelHeader(), Theme::divider(), 4.0f);

        auto cardContent = card.reduced(7, 0);
        auto chip = cardContent.removeFromLeft(4).withSizeKeepingCentre(4, juce::jmin(13, card.getHeight() - 6));
        g.setColour(colour);
        g.fillRoundedRectangle(chip.toFloat(), 1.5f);
        cardContent.removeFromLeft(6);

        if (card.getHeight() >= 28)
        {
            g.setColour(Theme::text());
            g.setFont(Theme::ui(13.5f, true));
            g.drawText(lanes[static_cast<size_t>(lane)].name,
                       cardContent.removeFromTop(card.getHeight() / 2).withTrimmedTop(2),
                       juce::Justification::bottomLeft, true);
            g.setColour(Theme::faintText());
            g.setFont(Theme::mono(11.0f));
            g.drawText(lanes[static_cast<size_t>(lane)].note, cardContent, juce::Justification::topLeft, true);
        }
        else
        {
            // One line when the rows are short: the name, and its note small after.
            g.setColour(Theme::faintText());
            g.setFont(Theme::mono(10.5f));
            const auto pitchText = juce::MidiMessage::getMidiNoteName(lanes[static_cast<size_t>(lane)].pitch, true, true, 3);
            g.drawText(pitchText, cardContent, juce::Justification::centredRight, false);
            g.setColour(Theme::text());
            g.setFont(Theme::ui(12.5f, true));
            g.drawText(lanes[static_cast<size_t>(lane)].name, cardContent.withTrimmedRight(30), juce::Justification::centredLeft, true);
        }

        if (lane == hoverLane && lanes.size() > 1)
        {
            const auto cross = getRemoveButtonBounds(lane).toFloat();
            g.setColour(Theme::panelDeep());
            g.fillRoundedRectangle(cross, 3.0f);
            g.setColour(Theme::text());
            g.drawLine(cross.getX() + 5.0f, cross.getY() + 5.0f, cross.getRight() - 5.0f, cross.getBottom() - 5.0f, 1.4f);
            g.drawLine(cross.getRight() - 5.0f, cross.getY() + 5.0f, cross.getX() + 5.0f, cross.getBottom() - 5.0f, 1.4f);
        }

        for (int step = 0; step < getNumSteps(); ++step)
        {
            const auto pad = getPadBounds(lane, step);
            const auto on = isStepOn(notes, lane, step);
            const auto isDownbeat = step % getStepsPerBeat() == 0;

            auto background = on ? colour
                                 : (isDownbeat ? juce::Colour::fromString("ff1c2231")
                                               : juce::Colour::fromString("ff161b25"));

            if (step == currentStep)
                background = background.brighter(on ? 0.25f : 0.35f);

            g.setColour(background);
            g.fillRoundedRectangle(pad.toFloat(), 4.0f);
            g.setColour(on ? colour : (step == currentStep ? Theme::accent() : Theme::divider()));
            g.drawRoundedRectangle(pad.toFloat().reduced(0.5f), 4.0f, 1.0f);

            const auto accent = on ? Theme::windowBackground().withAlpha(0.55f)
                                   : (isDownbeat ? Theme::gridBar() : juce::Colours::transparentBlack);

            if (! accent.isTransparent())
            {
                g.setColour(accent);
                g.fillRoundedRectangle(juce::Rectangle<int>(pad.getCentreX() - 5, pad.getBottom() - 5, 10, 2).toFloat(), 1.0f);
            }
        }
    }

    {
        // The + that adds a row.
        const auto add = getAddButtonBounds().toFloat();
        g.setColour(hoverAdd ? Theme::panelHeader() : Theme::panelDeep());
        g.fillRoundedRectangle(add, 4.0f);
        g.setColour(hoverAdd ? Theme::accent() : Theme::divider());
        const float dashes[] { 4.0f, 3.0f };
        juce::Path outline;
        outline.addRoundedRectangle(add.reduced(0.5f), 4.0f);
        juce::Path dashed;
        juce::PathStrokeType(1.0f).createDashedStroke(dashed, outline, dashes, 2);
        g.fillPath(dashed);
        g.setColour(hoverAdd ? Theme::text() : Theme::mutedText());
        g.setFont(Theme::ui(12.5f, true));
        g.drawText(TRANS("+  Add row"), add, juce::Justification::centred, false);
    }

    if (const auto thumb = getScrollbarBounds(); ! thumb.isEmpty())
    {
        g.setColour(Theme::divider());
        g.fillRoundedRectangle(thumb.withY(getLanesArea().getY()).withHeight(getLanesArea().getHeight()).toFloat(), 2.0f);
        g.setColour(Theme::mutedText());
        g.fillRoundedRectangle(thumb.toFloat(), 2.0f);
    }
}

void StepSequencerView::mouseDown(const juce::MouseEvent& event)
{
    if (getPreviousBarBounds().contains(event.getPosition()))
    {
        setPage(page - 1);
        return;
    }

    if (getNextBarBounds().contains(event.getPosition()))
    {
        setPage(page + 1);
        return;
    }

    paintedLane = paintedStep = -1;

    if (! getLanesArea().contains(event.getPosition()))
        return;

    if (getAddButtonBounds().contains(event.getPosition()))
    {
        showAddMenu();
        return;
    }

    for (int lane = 0; lane < static_cast<int>(lanes.size()); ++lane)
    {
        if (lanes.size() > 1 && getRemoveButtonBounds(lane).contains(event.getPosition()))
        {
            removeLane(lane);
            return;
        }

        if (getLaneCardBounds(lane).contains(event.getPosition()))
        {
            if (onAudition)
                onAudition(lanes[static_cast<size_t>(lane)].pitch);

            return;
        }

        for (int step = 0; step < getNumSteps(); ++step)
        {
            if (! getPadBounds(lane, step).contains(event.getPosition()))
                continue;

            toggleStep(lane, step);
            repaint();
            return;
        }
    }
}

void StepSequencerView::mouseDrag(const juce::MouseEvent& event)
{
    // Dragging on from a pad sets every pad it crosses the way the first went.
    if (paintedLane < 0 || ! model.hasTargetClip() || ! getLanesArea().contains(event.getPosition()))
        return;

    for (int lane = 0; lane < static_cast<int>(lanes.size()); ++lane)
        for (int step = 0; step < getNumSteps(); ++step)
        {
            if (! getPadBounds(lane, step).contains(event.getPosition()) || (lane == paintedLane && step == paintedStep))
                continue;

            paintedLane = lane;
            paintedStep = step;

            if (isStepOn(model.getNotes(), lane, step) != paintingOn)
            {
                const auto keepOn = paintingOn;
                toggleStep(lane, step);
                paintingOn = keepOn;
                repaint();
            }

            return;
        }
}

void StepSequencerView::timerCallback()
{
    // A kit loaded onto the track, or another track picked: a few times a second is plenty.
    if (--pollCountdown <= 0)
    {
        pollCountdown = 10;
        pollLanes();
    }

    // Page along with playback so the lit step is always the one you hear.
    if (followPlayhead && transport.isPlaying())
    {
        const auto beatsPerPage = getNumSteps() * stepBeats;
        const auto wrapped = std::fmod(juce::jmax(0.0, transport.getPositionBeats()), patternLengthBeats);
        const auto playingPage = juce::jlimit(0, getNumPages() - 1,
                                              static_cast<int>(std::floor(wrapped / beatsPerPage)));

        if (playingPage != page)
        {
            page = playingPage;
            repaint();
        }
    }

    const auto step = transport.isPlaying() ? getCurrentStep() : -1;

    if (step == lastPaintedStep)
        return;

    lastPaintedStep = step;
    repaint();
}

int StepSequencerView::getPadSize() const
{
    // The rows and the + under them.
    const auto count = static_cast<int>(lanes.size()) + 1;
    const auto available = getHeight() - contentPaddingY * 2 - numbersHeight - (count - 1) * 3;
    // The bar has to fit across as well: beside the mixer the editor can be
    // narrower than sixteen full-size pads.
    const auto beats = (getNumSteps() - 1) / juce::jmax(1, juce::roundToInt(1.0 / stepBeats));
    const auto across = (getWidth() - contentPaddingX * 2 - cardWidth - 8 - beats * beatGap) / getNumSteps() - padGap;
    // Down to a size still easy to click; any more rows than fit, scroll.
    const auto down = juce::jmax(minPadSize, available / count);
    return juce::jlimit(14, padSize, juce::jmin(across, down));
}

int StepSequencerView::getLaneGap() const
{
    return getPadSize() < padSize ? 3 : laneGap;
}

juce::Rectangle<int> StepSequencerView::getPadBounds(int lane, int step) const
{
    const auto size = getPadSize();
    const auto x = contentPaddingX + cardWidth + padGap + step * (size + padGap) + (step / getStepsPerBeat()) * beatGap;
    const auto y = getLanesArea().getY() + lane * (size + getLaneGap()) - scroll;
    return { x, y, size, size };
}

juce::Rectangle<int> StepSequencerView::getLaneCardBounds(int lane) const
{
    const auto size = getPadSize();
    const auto y = getLanesArea().getY() + lane * (size + getLaneGap()) - scroll;
    return { contentPaddingX, y, cardWidth, size };
}

int StepSequencerView::getCurrentStep() const
{
    // Pattern mode loops, so the lit step follows the wrapped position.
    const auto wrapped = std::fmod(juce::jmax(0.0, transport.getPositionBeats()), patternLengthBeats);
    const auto stepsFromOrigin = static_cast<int>(std::floor(wrapped / stepBeats));
    const auto relative = stepsFromOrigin - page * getNumSteps();

    return juce::isPositiveAndBelow(relative, getNumSteps()) ? relative : -1;
}

juce::Rectangle<int> StepSequencerView::getPreviousBarBounds() const
{
    return { contentPaddingX, contentPaddingY, 18, numbersHeight - 3 };
}

juce::Rectangle<int> StepSequencerView::getNextBarBounds() const
{
    return { contentPaddingX + 21, contentPaddingY, 18, numbersHeight - 3 };
}

} // namespace djr
