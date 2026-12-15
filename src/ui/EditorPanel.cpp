#include "EditorPanel.h"

#include "app/SnapSetting.h"

#include "Icons.h"
#include "Theme.h"

#include <cmath>

namespace djr
{

namespace
{
    constexpr int tabStripHeight = Metrics::panelToolbarHeight;
    constexpr int minVelocityLaneHeight = 44;
    constexpr int maxVelocityLaneHeight = 600;
    // What the roll keeps however far up the lane is dragged: its ruler, its
    // scroll bar and a few rows.
    constexpr int minPianoRollHeight = 96;
    // The seam reaches further into the lane than into the roll, whose scroll
    // bar sits right above it and is dragged too.
    constexpr int resizerAbove = 2;
    constexpr int resizerHeight = 7;
    constexpr int keyboardHeight = 38;
    constexpr int toolButtonSize = 22;
    constexpr int toolButtonPitch = toolButtonSize + 2;
    constexpr int helperBadgeWidth = 116;
    constexpr int velocityToggleWidth = 64;
    constexpr int followButtonWidth = 22;
    constexpr int loopButtonWidth = 24;
    constexpr int fullGridWidth = 108;
    constexpr int compactGridWidth = 70;
}

void EditorPanel::KeyboardBridge::handleNoteOn(juce::MidiKeyboardState*, int channel, int note, float velocity)
{
    if (onMessage && ! muted)
        onMessage(juce::MidiMessage::noteOn(channel, note, velocity));
}

void EditorPanel::KeyboardBridge::handleNoteOff(juce::MidiKeyboardState*, int channel, int note, float velocity)
{
    if (onMessage && ! muted)
        onMessage(juce::MidiMessage::noteOff(channel, note, velocity));
}

EditorPanel::LaneResizer::LaneResizer(EditorPanel& ownerToUse)
    : owner(ownerToUse)
{
    setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
    setRepaintsOnMouseActivity(true);
}

void EditorPanel::LaneResizer::paint(juce::Graphics& g)
{
    if (! isMouseOverOrDragging())
        return;

    g.setColour(Theme::accent().withAlpha(isMouseButtonDown() ? 1.0f : 0.6f));
    g.fillRect(getLocalBounds().withTrimmedTop(resizerAbove).withHeight(2));
}

void EditorPanel::LaneResizer::mouseDown(const juce::MouseEvent& event)
{
    // From what is on screen, not from the height asked for: in a panel too
    // short for that one, the first pixels of the drag would do nothing.
    heightAtDown = owner.velocityLane.getHeight();
    // Kept here rather than asked of the drag: the resizer moves along with
    // the edge it drags, and JUCE works out where the mouse went down from
    // where the component is now.
    screenYAtDown = event.getScreenY();
}

void EditorPanel::LaneResizer::mouseDrag(const juce::MouseEvent& event)
{
    owner.setVelocityLaneHeight(juce::jmin(heightAtDown + screenYAtDown - event.getScreenY(),
                                           owner.velocityLane.getHeight() + owner.pianoRoll.getHeight() - minPianoRollHeight));
}

void EditorPanel::LaneResizer::mouseDoubleClick(const juce::MouseEvent& event)
{
    juce::ignoreUnused(event);
    owner.setVelocityLaneHeight(defaultVelocityLaneHeight);
}

EditorPanel::EditorPanel(PianoRollModel& modelToUse, Transport& transport)
    : model(modelToUse),
      pianoRoll(modelToUse, transport),
      velocityLane(modelToUse, pianoRoll),
      stepSequencer(modelToUse, transport)
{
    addChildComponent(patternNameEditor);

    for (auto* tab : { &pianoRollTab, &stepSequencerTab })
    {
        tab->addListener(this);
        addAndMakeVisible(tab);
    }

    velocityToggle.setCornerSize(5.0f);
    velocityToggle.addListener(this);
    velocityToggle.setTooltip("Tampilkan / sembunyikan velocity lane");
    addAndMakeVisible(velocityToggle);

    followButton.setIconInset(4.0f);
    followButton.addListener(this);
    followButton.setTooltip(TRANS("Follow playhead during playback"));
    addAndMakeVisible(followButton);

    loopButton.setIconInset(3.5f);
    loopButton.addListener(this);
    addAndMakeVisible(loopButton);
    pianoRoll.onPatternLoopChanged = [this] { refreshLoopButton(); };
    refreshLoopButton();

    gridButton.setCornerSize(3.0f);
    gridButton.addListener(this);
    gridButton.setTooltip(TRANS("Grid: where notes land when you draw or move them - the same as SNAP at the top. Ctrl+Q moves the notes onto it."));
    addAndMakeVisible(gridButton);

    // The roll only knows the chord stamp flipped; the badge showing that
    // lives here now, so this is the only way it finds out to repaint.
    pianoRoll.onChordStampChanged = [this] { repaint(); };

    addAndMakeVisible(pianoRoll);
    addAndMakeVisible(velocityLane);
    pianoRoll.onHorizontalViewChanged = [this] { velocityLane.repaint(); };

    laneResizer.setTooltip(TRANS("Drag to resize the velocity lane, double-click for the default height"));
    addAndMakeVisible(laneResizer);
    addChildComponent(stepSequencer);

    keyboard.setKeyWidth(13.0f);
    keyboard.setLowestVisibleKey(48);
    keyboard.setScrollButtonsVisible(false);
    keyboard.setColour(juce::MidiKeyboardComponent::shadowColourId, juce::Colours::transparentBlack);
    keyboard.setColour(juce::MidiKeyboardComponent::keySeparatorLineColourId, Theme::outline());
    keyboard.setColour(juce::MidiKeyboardComponent::keyDownOverlayColourId, Theme::accent());
    keyboard.setColour(juce::MidiKeyboardComponent::mouseOverKeyOverlayColourId, Theme::accent().withAlpha(0.35f));

    // MidiKeyboardComponent ships its own typing map (a w s e d f t g y h u j k
    // o l p ;) and asks for focus when clicked, so once you had touched the
    // strip with the mouse every letter played twice: once from TypingKeyboard's
    // map and once from JUCE's, on a different note. W gave D and C sharp
    // together, and A played a C the FL map does not even have. TypingKeyboard
    // polls regardless of focus, so this one has nothing left to do.
    keyboard.clearKeyMappings();
    keyboard.setWantsKeyboardFocus(false);

    keyboardState.addListener(&keyboardBridge);
    addAndMakeVisible(keyboard);
    pianoRoll.setHeldKeysState(&keyboardState);
    pianoRoll.setPreviewKeysState(&keyboardState);

    buildToolButtons();
    refreshFollowButton();

    model.addChangeListener(this);
    refreshTabs();
}

void EditorPanel::buildToolButtons()
{
    // The playlist's Slip has no meaning for a note, so this set is one shorter.
    static const ToolButton definitions[] = {
        { PianoRollView::Tool::select,   Icon::marquee,     "Select - pick and move notes" },
        { PianoRollView::Tool::draw,     Icon::pencil,      "Draw - place notes" },
        { PianoRollView::Tool::erase,    Icon::eraser,      "Delete - remove notes" },
        { PianoRollView::Tool::mute,     Icon::speakerMute, "Mute - silence a note" },
        { PianoRollView::Tool::slice,    Icon::slice,       "Slice - cut a note" },
        { PianoRollView::Tool::zoom,     Icon::zoom,        "Zoom - drag out an area" },
        { PianoRollView::Tool::playback, Icon::play,        "Playback - click to play" }
    };

    for (const auto& definition : definitions)
    {
        auto* button = toolButtons.add(new IconChipButton(juce::translate(definition.tooltip), definition.icon));
        // Small chips need a tighter inset or the glyph is unreadable: 2.5
        // gives a 14px glyph on the 19px chip.
        button->setIconInset(2.5f);
        button->addListener(this);
        addAndMakeVisible(button);
    }

    refreshToolButtons();
}

void EditorPanel::refreshToolButtons()
{
    static const PianoRollView::Tool order[] = {
        PianoRollView::Tool::select, PianoRollView::Tool::draw, PianoRollView::Tool::erase,
        PianoRollView::Tool::mute, PianoRollView::Tool::slice, PianoRollView::Tool::zoom,
        PianoRollView::Tool::playback
    };

    for (int i = 0; i < toolButtons.size(); ++i)
        if (auto* button = toolButtons[i])
        {
            button->setHighlighted(order[i] == pianoRoll.getTool());
            // The tools belong to the roll, so they go away with it.
            button->setVisible(pianoRollVisible);
        }
}

void EditorPanel::refreshFollowButton()
{
    followButton.setIcon(pianoRoll.isFollowingPlayhead() ? Icon::chevronRight : Icon::minimise);
    // Following only means anything while the roll itself is on screen.
    followButton.setVisible(pianoRollVisible);
    gridButton.setVisible(pianoRollVisible);
    loopButton.setVisible(pianoRollVisible);
}

void EditorPanel::refreshLoopButton()
{
    const auto on = pianoRoll.isPatternLoopEnabled();
    loopButton.setHighlighted(on);
    loopButton.setTooltip(on ? TRANS("Pattern loop region on - drag on the ruler to mark the part to loop, click to turn off")
                             : TRANS("Pattern loop region off - click to turn on, then drag on the ruler"));
}

EditorPanel::~EditorPanel()
{
    pianoRoll.setHeldKeysState(nullptr);
    pianoRoll.setPreviewKeysState(nullptr);
    keyboardState.removeListener(&keyboardBridge);
    model.removeChangeListener(this);
    for (auto* button : toolButtons)
        button->removeListener(this);

    pianoRollTab.removeListener(this);
    stepSequencerTab.removeListener(this);
    velocityToggle.removeListener(this);
    followButton.removeListener(this);
    gridButton.removeListener(this);
    loopButton.removeListener(this);
}

void EditorPanel::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    g.fillAll(Theme::panelDeep());

    auto strip = bounds.withHeight(getStripHeight());
    g.setColour(Theme::panel());
    g.fillRect(strip);
    g.setColour(Theme::outline());
    g.fillRect(strip.removeFromBottom(1));

    // Right hand info cluster ------------------------------------------------
    auto info = getToolRow().withTrimmedRight(8);

    if (! usesTwoRows())
        info.setLeft(juce::jmax(info.getX(), getPatternLengthBounds().getRight() + 8));

    const auto noteCount = model.getNotes().size();

    const auto drawDivider = [&g] (juce::Rectangle<int> area)
    {
        g.setColour(Theme::outlineStrong());
        g.fillRect(area.withSizeKeepingCentre(1, 11));
    };

    auto toggleArea = velocityToggle.getBounds();
    g.setColour(velocityLaneVisible ? Theme::accent() : Theme::mutedText());
    g.setFont(Theme::ui(12.5f));
    g.drawText("Velocity", toggleArea, juce::Justification::centred, false);

    // Drawn as a chip like the Key | Chord badge, so it reads as something
    // to press rather than another label in the info cluster.
    if (gridButton.isVisible())
    {
        const auto chip = gridButton.getBounds().toFloat();
        g.setColour(Theme::control());
        g.fillRoundedRectangle(chip, 3.0f);
        g.setColour(Theme::outlineStrong());
        g.drawRoundedRectangle(chip.reduced(0.5f), 3.0f, 1.0f);
        auto content = gridButton.getBounds().reduced(6, 0);
        const auto caret = content.removeFromRight(8).toFloat().withSizeKeepingCentre(8.0f, 8.0f);
        g.setColour(Theme::text());
        if (! compactGrid)
        {
            g.setColour(Theme::mutedText());
            g.setFont(Theme::caps(10.5f));
            g.drawText(TRANS("GRID"), content.removeFromLeft(32), juce::Justification::centredLeft, false);
        }

        g.setColour(Theme::text());
        g.setFont(Theme::ui(12.5f));
        g.drawText(getSnapUnitLabel(gridUnit), content, compactGrid ? juce::Justification::centred : juce::Justification::centredLeft, false);
        g.setColour(Theme::mutedText());
        Icons::draw(g, Icon::caretDown, caret, 1.4f);
    }

    // Stop short of the follow button too, whether or not it is shown for the
    // current tab - its slot in the strip is reserved either way.
    info = info.withRight(gridButton.getBounds().getX());
    drawDivider(info.removeFromRight(11));

    // Only an at-a-glance count, so it is the first thing to go when the
    // strip is too narrow - rather than being drawn under the Key | Chord badge.
    const auto notesText = juce::String(noteCount) + " notes";
    const auto notesWidth = Theme::textWidth(Theme::ui(12.5f), notesText);

    if (info.getRight() - notesWidth - 11 >= getLeftClusterRight() + 8)
    {
        g.setColour(Theme::mutedText());
        g.setFont(Theme::ui(12.5f));
        g.drawText(notesText, info.removeFromRight(notesWidth), juce::Justification::centredRight, false);

        drawDivider(info.removeFromRight(11));
    }

    // Pattern selector: which clip every editor here is looking at.
    const auto drawArrow = [&g] (juce::Rectangle<int> area, const juce::String& glyph, bool enabled)
    {
        g.setColour(enabled ? Theme::control() : Theme::control().withAlpha(0.4f));
        g.fillRoundedRectangle(area.toFloat(), 3.0f);
        g.setColour(enabled ? Theme::text() : Theme::faintText());
        g.setFont(Theme::mono(11.5f));
        g.drawText(glyph, area, juce::Justification::centred, false);
    };

    const auto nextArrow = getNextPatternBounds();
    drawArrow(getPreviousPatternBounds(), "<", activePattern > 0);
    drawArrow(nextArrow, ">", activePattern < 15);

    const auto nameArea = getPatternNameBounds();
    g.setColour(Theme::accent());
    g.setFont(Theme::mono(12.5f, true));
    g.drawText(patternName.isNotEmpty() ? patternName : "PAT " + juce::String(activePattern + 1),
               nameArea,
               juce::Justification::centredLeft,
               false);

    // Whose notes these are, dimmer than the pattern badge: the pattern is what
    // is being edited, the track is where it belongs.
    if (trackName.isNotEmpty())
    {
        g.setColour(Theme::mutedText());
        g.setFont(Theme::ui(12.0f));
        g.drawText(trackName,
                   nameArea.withX(nameArea.getRight() + 6).withWidth(110),
                   juce::Justification::centredLeft,
                   true);
    }

    // The pattern's loop length, and whether it follows the notes or is pinned.
    const auto lengthArea = getPatternLengthBounds();
    g.setColour(Theme::control());
    g.fillRoundedRectangle(lengthArea.toFloat(), 3.0f);
    g.setColour(patternLengthLocked ? Theme::amber() : Theme::mutedText());
    g.setFont(Theme::mono(11.5f));
    const auto barBeats = pianoRoll.getBeatsPerBar();
    g.drawText(juce::String(patternLengthBeats / barBeats, patternLengthBeats < barBeats ? 2 : 0) + " bar"
                   + (patternLengthLocked ? "*" : ""),
               lengthArea,
               juce::Justification::centred,
               false);

    // Scale + chord stamp badge: a piano-roll-only helper, gone with the
    // tools once the step sequencer takes over the strip.
    if (pianoRollVisible)
    {
        auto badge = getHelperBadgeBounds();
        g.setColour(Theme::control());
        g.fillRoundedRectangle(badge.toFloat(), 3.0f);
        g.setColour(Theme::outlineStrong());
        g.drawRoundedRectangle(badge.toFloat().reduced(0.5f), 3.0f, 1.0f);

        const auto& helperScale = pianoRoll.getScale();
        const auto scaleActive = helperScale.getType() != ScaleType::chromatic;
        const auto chordActive = pianoRoll.isChordStampEnabled();

        const auto scaleText = scaleActive
            ? Scale::pitchClassName(helperScale.getRoot()) + " " + Scale::shortNameFor(helperScale.getType())
            : juce::String(TRANS("Key"));
        const auto chordText = chordActive
            ? Chord::shortNameFor(pianoRoll.getActiveChordType())
            : juce::String(TRANS("Chord"));

        g.setFont(Theme::mono(11.5f));
        const auto scaleArea = badge.removeFromLeft(badge.getWidth() / 2);
        g.setColour(scaleActive ? Theme::accent() : Theme::mutedText());
        g.drawText(scaleText, scaleArea, juce::Justification::centred, false);

        g.setColour(Theme::outlineStrong());
        g.fillRect(badge.getX(), badge.getY() + 2, 1, badge.getHeight() - 4);

        g.setColour(chordActive ? Theme::accent() : Theme::mutedText());
        g.drawText(chordText, badge, juce::Justification::centred, false);
    }
}

juce::Rectangle<int> EditorPanel::getPatternNameBounds() const
{
    const auto next = getNextPatternBounds();
    const auto text = patternName.isNotEmpty() ? patternName : "PAT " + juce::String(activePattern + 1);
    const auto width = juce::jlimit(42, 150, Theme::textWidth(Theme::mono(12.5f, true), text) + 6);

    return juce::Rectangle<int>(next.getRight() + 5, next.getY(), width, next.getHeight());
}

juce::Rectangle<int> EditorPanel::getPatternLengthBounds() const
{
    // Past the track name when there is one, so the two never sit on top of
    // each other on a narrow panel.
    const auto name = trackName.isEmpty()
        ? getPatternNameBounds()
        : getPatternNameBounds().withWidth(getPatternNameBounds().getWidth() + 6
                                               + juce::jmin(110, Theme::textWidth(Theme::ui(12.0f), trackName) + 4));
    return juce::Rectangle<int>(name.getRight() + 8, name.getY(), 56, name.getHeight());
}
int EditorPanel::getLeftClusterRight() const
{
    // The tools and the Key | Chord badge only show on the piano roll; the
    // step sequencer's strip ends at the pattern length.
    return pianoRollVisible ? getHelperBadgeBounds().getRight()
                            : getPatternLengthBounds().getRight();
}

juce::Rectangle<int> EditorPanel::getHelperBadgeBounds() const
{
    // Right after the tool chips, level with the Piano Roll tab rather than
    // tucked into one of the roll's own cramped corners.
    const auto toolsRight = getToolsLeft() + toolButtons.size() * toolButtonPitch;
    return juce::Rectangle<int>(toolsRight + 8, getToolRow().getY() + 4, helperBadgeWidth, tabStripHeight - 8);
}

bool EditorPanel::usesTwoRows() const
{
    // Beside the mixer the editor is narrower than its strip: rather than the
    // tools running under the buttons on the right, they get a row of their
    // own. Only the roll has tools; the step sequencer's strip always fits.
    const auto needed = getPatternLengthBounds().getRight() + 10
                      + toolButtons.size() * toolButtonPitch + 8 + helperBadgeWidth + 8
                      + compactGridWidth + 6 + followButtonWidth + loopButtonWidth + velocityToggleWidth + 5;

    return pianoRollVisible && getWidth() < needed;
}

int EditorPanel::getStripHeight() const
{
    return usesTwoRows() ? tabStripHeight * 2 : tabStripHeight;
}

juce::Rectangle<int> EditorPanel::getToolRow() const
{
    return getLocalBounds().withHeight(tabStripHeight)
                           .withY(usesTwoRows() ? tabStripHeight : 0);
}

int EditorPanel::getToolsLeft() const
{
    return usesTwoRows() ? 5 : getPatternLengthBounds().getRight() + 10;
}

juce::Rectangle<int> EditorPanel::getInstrumentNameBounds() const
{
    const auto nameArea = getPatternNameBounds();

    // The same width getPatternLengthBounds measures to place the badge after
    // the name, so the two never overlap. A fixed width would sit underneath
    // the badge on a short name and only work because of the order the clicks
    // happen to be tested in. Empty on an audio track, where no name is drawn:
    // an invisible region that swallows clicks is worse than none at all.
    const auto width = trackName.isEmpty()
        ? 0
        : juce::jmin(110, Theme::textWidth(Theme::ui(12.0f), trackName) + 4);

    return juce::Rectangle<int>(nameArea.getRight() + 6, nameArea.getY(), width, nameArea.getHeight());
}

void EditorPanel::setPatternLengthBeats(double beats, bool locked)
{
    if (std::abs(patternLengthBeats - beats) < 1.0e-9 && patternLengthLocked == locked)
        return;

    patternLengthBeats = beats;
    patternLengthLocked = locked;

    // The step grid pages over the same span the pattern loops for.
    stepSequencer.setPatternLengthBeats(beats);
    repaint();
}

void EditorPanel::setPatternLengthChangedCallback(std::function<void(double)> callback)
{
    patternLengthChangedCallback = std::move(callback);
}

void EditorPanel::setSnapUnit(SnapUnit unit)
{
    pianoRoll.setSnapUnit(unit);
    gridUnit = unit;
    repaint(gridButton.getBounds());
}

void EditorPanel::showGridMenu()
{
    auto count = 0;
    const auto* units = getSnapMenuOrder(count);

    juce::PopupMenu menu;
    menu.addSectionHeader(TRANS("Grid for drawing and moving notes"));

    for (int i = 0; i < count; ++i)
        menu.addItem(i + 1, getSnapUnitLabel(units[i]), true, units[i] == gridUnit);

    juce::Component::SafePointer<EditorPanel> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options()
                           .withTargetComponent(&gridButton)
                           .withMinimumWidth(170)
                           .withStandardItemHeight(21),
                       [safe] (int chosen)
    {
        if (safe == nullptr || chosen <= 0)
            return;

        auto entries = 0;
        const auto* order = getSnapMenuOrder(entries);

        if (chosen > entries)
            return;

        const auto unit = order[chosen - 1];

        if (safe->onGridChosen)
            safe->onGridChosen(unit);
        else
            safe->setSnapUnit(unit);
    });
}

void EditorPanel::setScale(const Scale& newScale)
{
    pianoRoll.setScale(newScale);
}

const Scale& EditorPanel::getScale() const noexcept
{
    return pianoRoll.getScale();
}

void EditorPanel::setScaleChangedCallback(std::function<void(Scale)> callback)
{
    // The badge for this lives in this panel's own strip now, not on the
    // roll, so a pick needs to repaint here too before it reaches the host.
    pianoRoll.onScaleChanged = [this, callback] (Scale newScale)
    {
        repaint();

        if (callback)
            callback(newScale);
    };
}

void EditorPanel::setNoteGestureCallback(std::function<void(bool)> callback)
{
    pianoRoll.onEditGesture = callback;
    velocityLane.onEditGesture = std::move(callback);
}

void EditorPanel::setTrackName(const juce::String& name)
{
    if (name == trackName)
        return;

    trackName = name;
    resized();
    repaint();
}

void EditorPanel::setPatternName(const juce::String& name)
{
    if (patternName == name)
        return;

    patternName = name;
    // Its width moves the tools, the Key | Chord badge and whether
    // "Quantize" still fits beside them.
    resized();
    repaint();
}

bool EditorPanel::beginPatternRename(const juce::String& name, std::function<void(const juce::String&)> onNewName)
{
    if (! isShowing() || getWidth() < 260)
        return false;

    patternNameEditor.begin(name, std::move(onNewName), true);
    placePatternNameEditor();
    return true;
}

void EditorPanel::placePatternNameEditor()
{
    if (! patternNameEditor.isEditing())
        return;

    // Room for the text and the tick and cross, from where the name starts.
    const auto name = getPatternNameBounds();
    const auto width = juce::jmin(220, getWidth() - name.getX() - 6);
    patternNameEditor.setBounds(name.getX() - 2, name.getY() - 2, juce::jmax(120, width), name.getHeight() + 4);
}

void EditorPanel::setPatternRenameCallback(std::function<void()> callback)
{
    patternRenameCallback = std::move(callback);
}

void EditorPanel::setTrackListProvider(std::function<std::vector<PickableTrack>()> provider)
{
    trackListProvider = std::move(provider);
}

void EditorPanel::setSelectedTrackIndex(int trackIndex) noexcept
{
    selectedTrackIndex = trackIndex;
}

void EditorPanel::setTrackChangedCallback(std::function<void(int)> callback)
{
    trackChangedCallback = std::move(callback);
}

void EditorPanel::showPatternLengthMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader(TRANS("Pattern length"));
    menu.addItem(1, "Ikuti isi (auto)", true, ! patternLengthLocked);
    menu.addSeparator();

    const int bars[] = { 1, 2, 4, 8, 16 };

    // A bar is however long the time signature says, so 4 bars of 3/4 is 12 beats.
    const auto barBeats = pianoRoll.getBeatsPerBar();

    for (int i = 0; i < static_cast<int>(std::size(bars)); ++i)
        menu.addItem(2 + i,
                     juce::String(bars[i]) + " bar",
                     true,
                     patternLengthLocked && std::abs(patternLengthBeats - bars[i] * barBeats) < 1.0e-9);

    // Anchored to the badge that opened it, not to the whole panel: targeting
    // the component drops the menu at the panel's edge, nowhere near the click.
    menu.showMenuAsync(juce::PopupMenu::Options()
                           .withTargetScreenArea(localAreaToGlobal(getPatternLengthBounds()))
                           .withMinimumWidth(160)
                           .withStandardItemHeight(21),
        [this] (int result)
        {
            if (result <= 0 || ! patternLengthChangedCallback)
                return;

            const int chosen[] = { 1, 2, 4, 8, 16 };
            patternLengthChangedCallback(result == 1 ? 0.0
                                                     : chosen[result - 2] * pianoRoll.getBeatsPerBar());
        });
}

void EditorPanel::showTrackMenu()
{
    if (! trackListProvider)
        return;

    const auto tracks = trackListProvider();

    if (tracks.empty())
        return;

    juce::PopupMenu menu;
    menu.addSectionHeader(TRANS("Switch track"));

    for (int i = 0; i < static_cast<int>(tracks.size()); ++i)
    {
        const auto& track = tracks[static_cast<size_t>(i)];
        menu.addItem(i + 1, track.name, true, track.index == selectedTrackIndex);
    }

    // Anchored to the badge that opened it, like the pattern length menu.
    menu.showMenuAsync(juce::PopupMenu::Options()
                           .withTargetScreenArea(localAreaToGlobal(getInstrumentNameBounds()))
                           .withMinimumWidth(180)
                           .withStandardItemHeight(21),
        [this, tracks] (int result)
        {
            if (result <= 0 || ! trackChangedCallback)
                return;

            trackChangedCallback(tracks[static_cast<size_t>(result - 1)].index);
        });
}

juce::Rectangle<int> EditorPanel::getPreviousPatternBounds() const
{
    const auto strip = getLocalBounds().withHeight(tabStripHeight);
    const auto left = stepSequencerTab.getRight() + 10;
    return juce::Rectangle<int>(left, strip.getY() + 4, 15, tabStripHeight - 8);
}

juce::Rectangle<int> EditorPanel::getNextPatternBounds() const
{
    const auto previous = getPreviousPatternBounds();
    return previous.withX(previous.getRight() + 2);
}

void EditorPanel::setActivePattern(int patternIndex)
{
    const auto clamped = juce::jlimit(0, 15, patternIndex);

    if (clamped == activePattern)
        return;

    activePattern = clamped;
    // Its width moves the tools, the Key | Chord badge and whether
    // "Quantize" still fits beside them.
    resized();
    repaint();
}

void EditorPanel::setPatternChangedCallback(std::function<void(int)> callback)
{
    patternChangedCallback = std::move(callback);
}

void EditorPanel::mouseDown(const juce::MouseEvent& event)
{
    if (pianoRollVisible && getHelperBadgeBounds().contains(event.getPosition()))
    {
        // Left toggles the chord stamp with whatever type was last picked;
        // right opens the full scale + chord menu. The roll owns both
        // states, so it decides which; this badge just repaints after.
        pianoRoll.handleHelperBadgeClick(event.mods.isRightButtonDown(),
                                         localAreaToGlobal(getHelperBadgeBounds()));
        repaint();
        return;
    }

    if (getPatternLengthBounds().contains(event.getPosition()))
    {
        showPatternLengthMenu();
        return;
    }

    if (getPatternNameBounds().contains(event.getPosition()))
    {
        if (patternRenameCallback)
            patternRenameCallback();

        return;
    }
    if (getInstrumentNameBounds().contains(event.getPosition()))
    {
        showTrackMenu();
        return;
    }

    const auto step = getPreviousPatternBounds().contains(event.getPosition()) ? -1
                    : getNextPatternBounds().contains(event.getPosition())     ? 1
                                                                               : 0;

    if (step == 0)
        return;

    const auto target = juce::jlimit(0, 15, activePattern + step);

    if (target != activePattern && patternChangedCallback)
        patternChangedCallback(target);
}

void EditorPanel::resized()
{
    placePatternNameEditor();
    auto area = getLocalBounds();
    area.removeFromTop(getStripHeight());

    auto tabs = getLocalBounds().withHeight(tabStripHeight).reduced(5, 0);
    pianoRollTab.setBounds(tabs.removeFromLeft(pianoRollTab.getPreferredWidth()));
    tabs.removeFromLeft(2);
    stepSequencerTab.setBounds(tabs.removeFromLeft(stepSequencerTab.getPreferredWidth()));

    auto strip = getToolRow().reduced(5, 0);
    velocityToggle.setBounds(strip.removeFromRight(velocityToggleWidth).withSizeKeepingCentre(velocityToggleWidth, 18));
    followButton.setBounds(strip.removeFromRight(followButtonWidth).withSizeKeepingCentre(21, 21));
    loopButton.setBounds(strip.removeFromRight(loopButtonWidth).withSizeKeepingCentre(21, 21));
    strip.removeFromRight(2);

    // The right-hand cluster is laid out from the right and the tools and
    // Key | Chord badge from the left, so on a narrow panel (a 1366 px screen
    // with the browser and plugin panels open) they met and the badge was
    // painted over the middle of "Quantize". paint() drops the note count
    // first; if the full chip still does not fit, it shrinks to "Q".
    compactGrid = strip.getRight() - fullGridWidth < getLeftClusterRight() + 8;
    const auto gridWidth = compactGrid ? compactGridWidth : fullGridWidth;
    gridButton.setBounds(strip.removeFromRight(gridWidth).withSizeKeepingCentre(gridWidth, 18));
    strip.removeFromRight(4);

    // Tools sit after the pattern controls, in the gap before the note count.
    auto tools = strip.withX(getToolsLeft())
                      .withWidth(toolButtons.size() * toolButtonPitch);

    for (auto* button : toolButtons)
    {
        button->setBounds(tools.removeFromLeft(toolButtonSize).withSizeKeepingCentre(toolButtonSize, toolButtonSize));
        tools.removeFromLeft(2);
    }

    // The keyboard is how you audition an instrument without MIDI hardware, so
    // it stays available in both editor modes when there is room for it.
    if (area.getHeight() > keyboardHeight + 60)
        keyboard.setBounds(area.removeFromBottom(keyboardHeight));
    else
        keyboard.setBounds({});

    if (pianoRollVisible)
    {
        stepSequencer.setBounds({});

        if (velocityLaneVisible && area.getHeight() > defaultVelocityLaneHeight + 36)
        {
            const auto room = juce::jmax(defaultVelocityLaneHeight, area.getHeight() - minPianoRollHeight);
            velocityLane.setBounds(area.removeFromBottom(juce::jmin(velocityLaneHeight, room)));
            laneResizer.setBounds(velocityLane.getBounds().translated(0, -resizerAbove).withHeight(resizerHeight));
        }
        else
        {
            velocityLane.setBounds({});
            laneResizer.setBounds({});
        }

        pianoRoll.setBounds(area);
    }
    else
    {
        pianoRoll.setBounds({});
        velocityLane.setBounds({});
        laneResizer.setBounds({});
        stepSequencer.setBounds(area);
    }
}

void EditorPanel::showPianoRoll()
{
    if (pianoRollVisible)
        return;

    pianoRollVisible = true;
    refreshTabs();
}

void EditorPanel::showStepSequencer()
{
    if (! pianoRollVisible)
        return;

    pianoRollVisible = false;
    refreshTabs();
}

bool EditorPanel::isPianoRollVisible() const noexcept
{
    return pianoRollVisible;
}

void EditorPanel::setVelocityLaneVisible(bool shouldBeVisible)
{
    if (velocityLaneVisible == shouldBeVisible)
        return;

    velocityLaneVisible = shouldBeVisible;
    refreshTabs();
}

bool EditorPanel::isVelocityLaneVisible() const noexcept
{
    return velocityLaneVisible;
}

void EditorPanel::setVelocityLaneHeight(int newHeight)
{
    newHeight = juce::jlimit(minVelocityLaneHeight, maxVelocityLaneHeight, newHeight);

    if (velocityLaneHeight == newHeight)
        return;

    velocityLaneHeight = newHeight;
    resized();
}

int EditorPanel::getVelocityLaneHeight() const noexcept
{
    return velocityLaneHeight;
}

void EditorPanel::setViewChangedCallback(std::function<void()> callback)
{
    viewChangedCallback = std::move(callback);
}

juce::MidiKeyboardState& EditorPanel::getKeyboardState() noexcept
{
    return keyboardState;
}

void EditorPanel::showExternalMidi(const juce::MidiMessage& message)
{
    const juce::ScopedValueSetter<bool> mirroring(keyboardBridge.muted, true);

    if (message.isAllSoundOff())
        keyboardState.allNotesOff(message.getChannel());
    else
        keyboardState.processNextMidiEvent(message);

    if (message.isNoteOn())
        ensureKeyVisible(message.getNoteNumber());

    // Both keyboards would otherwise wait for their own timers (the strip's
    // runs at 20 Hz) - on top of the controller's own latency that read as
    // the keys lagging the sound. The strip paints straight from the state.
    keyboard.repaint();
    pianoRoll.refreshHeldKeys();
}

void EditorPanel::ensureKeyVisible(int note)
{
    const auto lowest = static_cast<int>(keyboard.getLowestVisibleKey());
    const auto span = juce::jmax(12, static_cast<int>(keyboard.getWidth() / juce::jmax(1.0f, keyboard.getKeyWidth())));

    if (note < lowest)
        keyboard.setLowestVisibleKey(juce::jmax(0, note - 2));
    else if (note >= lowest + span)
        keyboard.setLowestVisibleKey(juce::jlimit(0, 108, note - span + 3));
}

void EditorPanel::setKeyboardMessageCallback(std::function<void(const juce::MidiMessage&)> callback)
{
    keyboardBridge.onMessage = std::move(callback);
}

bool EditorPanel::handlePianoRollShortcut(const juce::KeyPress& key)
{
    return pianoRollVisible && pianoRoll.isShowing() && pianoRoll.handleShortcut(key);
}

void EditorPanel::setPianoRollTool(PianoRollView::Tool tool)
{
    pianoRoll.setTool(tool);
    refreshToolButtons();
}

void EditorPanel::quantizeNotes()
{
    pianoRoll.quantizeSelectedNotes();
}

void EditorPanel::setQuantizeCallback(std::function<void(int)> callback)
{
    pianoRoll.onQuantized = std::move(callback);
}

void EditorPanel::buttonClicked(juce::Button* button)
{
    if (button == &pianoRollTab)
        showPianoRoll();
    else if (button == &stepSequencerTab)
        showStepSequencer();
    else if (button == &velocityToggle)
    {
        setVelocityLaneVisible(! velocityLaneVisible);
    }
    else if (button == &loopButton)
    {
        pianoRoll.setPatternLoopEnabled(! pianoRoll.isPatternLoopEnabled());
    }
    else if (button == &gridButton)
    {
        showGridMenu();
    }
    else if (button == &followButton)
    {
        pianoRoll.setFollowPlayhead(! pianoRoll.isFollowingPlayhead());
        refreshFollowButton();
    }
    else
    {
        static const PianoRollView::Tool order[] = {
            PianoRollView::Tool::select, PianoRollView::Tool::draw, PianoRollView::Tool::erase,
            PianoRollView::Tool::mute, PianoRollView::Tool::slice, PianoRollView::Tool::zoom,
            PianoRollView::Tool::playback
        };

        for (int i = 0; i < toolButtons.size(); ++i)
        {
            if (toolButtons[i] != button)
                continue;

            pianoRoll.setTool(order[i]);
            refreshToolButtons();
            break;
        }
    }
}

void EditorPanel::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    juce::ignoreUnused(source);
    repaint(getLocalBounds().withHeight(getStripHeight()));
}

void EditorPanel::refreshTabs()
{
    refreshToolButtons();
    refreshFollowButton();

    pianoRollTab.setToggleState(pianoRollVisible, juce::dontSendNotification);
    stepSequencerTab.setToggleState(! pianoRollVisible, juce::dontSendNotification);

    pianoRoll.setVisible(pianoRollVisible);
    velocityLane.setVisible(pianoRollVisible && velocityLaneVisible);
    stepSequencer.setVisible(! pianoRollVisible);

    resized();
    repaint();

    if (viewChangedCallback)
        viewChangedCallback();
}

} // namespace djr
