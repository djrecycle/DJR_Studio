#include "InsertChainPanel.h"

#include "Theme.h"

namespace djr
{

namespace
{
    constexpr int headerHeight = Metrics::panelToolbarHeight;
    constexpr int captionHeight = 17;
    constexpr int rowHeight = 25;
    constexpr int rowGap = 3;
    constexpr int contentPadding = 7;
}

InsertChainPanel::InsertChainPanel(Mixer& mixerToUse)
    : mixer(mixerToUse)
{
}

void InsertChainPanel::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    g.fillAll(Theme::panel());

    const auto* track = mixer.getTrackOrMaster(selectedTrack);
    const auto colour = isShowingMaster() ? Theme::accent() : Theme::trackColour(selectedTrack);

    auto header = bounds.withHeight(headerHeight);
    g.setColour(Theme::panelHeader());
    g.fillRect(header);
    g.setColour(Theme::outline());
    g.fillRect(header.withHeight(1).withY(header.getBottom() - 1));

    auto headerContent = header.reduced(contentPadding, 0);
    auto chip = headerContent.removeFromLeft(3).withSizeKeepingCentre(3, 12);
    g.setColour(colour);
    g.fillRoundedRectangle(chip.toFloat(), 1.5f);
    headerContent.removeFromLeft(6);

    const auto trackName = track != nullptr ? track->getName() : juce::String(TRANS("No track"));
    const auto nameFont = Theme::ui(13.0f, true);
    const auto nameWidth = Theme::textWidth(nameFont, trackName);

    g.setColour(Theme::text());
    g.setFont(nameFont);
    g.drawText(trackName, headerContent.removeFromLeft(nameWidth), juce::Justification::centredLeft, false);
    headerContent.removeFromLeft(7);

    if (track != nullptr)
    {
        const auto kind = isShowingMaster()
                              ? juce::String("WHOLE MIX")
                        : track->getKind() == TrackKind::midi
                              ? "MIDI - CH " + juce::String(selectedTrack + 1)
                        : track->getKind() == TrackKind::bus
                              ? juce::String("BUS")
                              : juce::String("AUDIO");

        g.setColour(Theme::faintText());
        g.setFont(Theme::mono(10.5f));
        g.drawText(kind, headerContent, juce::Justification::centredLeft, true);
    }

    if (track == nullptr)
        return;

    // Instrument slot -------------------------------------------------------
    if (! isShowingMaster())
    {
        Theme::drawCaption(g,
                           bounds.withTrimmedTop(headerHeight).withHeight(captionHeight).reduced(contentPadding, 0),
                           "Instrument");

        const auto row = getInstrumentRowBounds();
        const auto instrumentName = track->getInstrumentName();
        const auto empty = instrumentName.isEmpty();

        if (! empty)
        {
            g.setColour(Theme::purple().withAlpha(0.16f));
            g.fillRoundedRectangle(row.toFloat(), 4.0f);
        }

        juce::Path outline;
        outline.addRoundedRectangle(row.toFloat().reduced(0.5f), 4.0f);
        juce::Path dashed;
        const float dashes[] = { 3.0f, 2.5f };
        juce::PathStrokeType(1.0f).createDashedStroke(dashed, outline, dashes, 2);
        g.setColour(empty ? Theme::outlineStrong().withAlpha(0.8f) : Theme::purple());
        g.fillPath(dashed);

        auto content = row.reduced(7, 0);
        auto dot = content.removeFromLeft(5).withSizeKeepingCentre(5, 5);
        g.setColour(empty ? Theme::outlineStrong().brighter(0.2f) : Theme::purple());
        g.fillEllipse(dot.toFloat());
        content.removeFromLeft(6);

        if (! empty)
        {
            g.setColour(Theme::faintText());
            g.setFont(Theme::mono(10.5f));
            g.drawText("SYNTH", content.removeFromRight(38), juce::Justification::centredRight, false);
        }

        g.setColour(empty ? Theme::faintText() : Theme::text());
        g.setFont(Theme::ui(12.5f));
        g.drawText(empty ? TRANS("No instrument yet") : instrumentName,
                   content, juce::Justification::centredLeft, true);
    }

    Theme::drawCaption(g,
                       bounds.withTrimmedTop(getRowBounds(0).getY() - captionHeight)
                             .withHeight(captionHeight)
                             .reduced(contentPadding, 0),
                       "Insert chain");

    const auto pluginNames = track->getPluginNames();
    const auto pluginFormats = track->getPluginFormatNames();

    for (int i = 0; i < getNumRows(); ++i)
    {
        const auto row = getRowBounds(i);
        if (row.getBottom() > bounds.getBottom() - 6)
            break;

        const auto isDropSlot = i >= pluginNames.size();
        // A bypassed insert stays in the chain but is skipped when it runs -
        // dimmed here the same way, so the row reads as "off" without
        // looking like it is missing.
        const auto bypassed = ! isDropSlot && track->isPluginBypassed(i);
        const auto dim = bypassed ? 0.45f : 1.0f;

        g.setColour(isDropSlot ? juce::Colours::transparentBlack : Theme::panelAlt().withMultipliedAlpha(dim));
        if (! isDropSlot)
            g.fillRoundedRectangle(row.toFloat(), 4.0f);

        juce::Path outline;
        outline.addRoundedRectangle(row.toFloat().reduced(0.5f), 4.0f);

        juce::Path dashed;
        const float dashes[] = { 3.0f, 2.5f };
        juce::PathStrokeType(1.0f).createDashedStroke(dashed, outline, dashes, 2);

        g.setColour((isDropSlot ? Theme::outlineStrong().withAlpha(0.8f) : Theme::outlineStrong())
                        .withMultipliedAlpha(dim));
        g.fillPath(dashed);

        auto content = row.reduced(7, 0);
        auto dot = content.removeFromLeft(5).withSizeKeepingCentre(5, 5);
        g.setColour((isDropSlot ? Theme::outlineStrong().brighter(0.2f) : Theme::trackColour(i))
                        .withMultipliedAlpha(dim));
        g.fillEllipse(dot.toFloat());
        content.removeFromLeft(6);

        if (! isDropSlot)
        {
            // The real format, not a fixed label: with LV2 and VST3 side by side
            // it is the difference between a plugin's own editor and a generic one.
            g.setColour(Theme::faintText().withMultipliedAlpha(dim));
            g.setFont(Theme::mono(10.5f));
            g.drawText(i < pluginFormats.size() ? pluginFormats[i] : juce::String(),
                       content.removeFromRight(40), juce::Justification::centredRight, false);
        }

        g.setColour((isDropSlot ? Theme::faintText() : Theme::text()).withMultipliedAlpha(dim));
        g.setFont(Theme::ui(12.5f));
        g.drawText(isDropSlot ? TRANS("+ Load selected plugin")
                              : bypassed ? pluginNames[i] + " (" + TRANS("bypassed") + ")"
                                         : pluginNames[i],
                   content,
                   juce::Justification::centredLeft,
                   true);
    }
}

void InsertChainPanel::mouseDown(const juce::MouseEvent& event)
{
    auto* track = mixer.getTrackOrMaster(selectedTrack);
    if (track == nullptr)
        return;

    if (! isShowingMaster() && getInstrumentRowBounds().contains(event.getPosition()))
    {
        if (! track->hasInstrument())
        {
            if (loadSelectedPluginCallback)
                loadSelectedPluginCallback(selectedTrack);

            return;
        }

        if (event.mods.isRightButtonDown())
        {
            juce::PopupMenu menu;
            menu.addItem(1, TRANS("Open instrument editor"));
            menu.addItem(2, TRANS("Remove instrument"));
            menu.showMenuAsync(juce::PopupMenu::Options().withMousePosition().withStandardItemHeight(21),
                [this] (int result)
                {
                    auto* selected = mixer.getTrackOrMaster(selectedTrack);
                    if (selected == nullptr)
                        return;

                    if (result == 1 && openSlotCallback)
                        openSlotCallback(selectedTrack, -1);
                    else if (result == 2)
                        selected->clearInstrument();

                    repaint();
                });

            return;
        }

        if (openSlotCallback)
            openSlotCallback(selectedTrack, -1);

        return;
    }

    const auto pluginCount = track->getPluginNames().size();

    for (int i = 0; i < getNumRows(); ++i)
    {
        if (! getRowBounds(i).contains(event.getPosition()))
            continue;

        if (i >= pluginCount)
        {
            if (loadSelectedPluginCallback)
                loadSelectedPluginCallback(selectedTrack);

            return;
        }

        if (event.mods.isRightButtonDown())
        {
            juce::PopupMenu menu;
            menu.addItem(1, TRANS("Open plugin editor"));
            menu.addItem(6, TRANS("Bypass"), true, track->isPluginBypassed(i));
            menu.addSeparator();
            menu.addItem(2, TRANS("Remove"));
            menu.addItem(3, TRANS("Move up"), i > 0);
            menu.addItem(4, TRANS("Move down"), i < pluginCount - 1);
            menu.addSeparator();
            menu.addItem(5, TRANS("Remove all inserts"));
            menu.showMenuAsync(juce::PopupMenu::Options().withMousePosition().withStandardItemHeight(21),
                [this, i] (int result)
                {
                    auto* selected = mixer.getTrackOrMaster(selectedTrack);
                    if (selected == nullptr)
                        return;

                    if (result == 1 && openSlotCallback)
                    {
                        openSlotCallback(selectedTrack, i);
                        return;
                    }

                    if (result == 2)
                        selected->removePlugin(i);
                    else if (result == 3)
                        selected->movePlugin(i, i - 1);
                    else if (result == 4)
                        selected->movePlugin(i, i + 1);
                    else if (result == 5)
                        selected->clearPlugins();
                    else if (result == 6)
                        selected->setPluginBypassed(i, ! selected->isPluginBypassed(i));
                    else
                        return;

                    repaint();
                });

            return;
        }

        if (openSlotCallback)
            openSlotCallback(selectedTrack, i);

        return;
    }
}

void InsertChainPanel::setOpenSlotCallback(std::function<void(int, int)> callback)
{
    openSlotCallback = std::move(callback);
}

void InsertChainPanel::setSelectedTrack(int trackIndex)
{
    selectedTrack = trackIndex == Mixer::masterTrackIndex
                        ? trackIndex
                        : juce::jlimit(0, juce::jmax(0, mixer.getNumTracks() - 1), trackIndex);
    repaint();
}

int InsertChainPanel::getSelectedTrack() const noexcept
{
    return selectedTrack;
}

void InsertChainPanel::setLoadSelectedPluginCallback(std::function<void(int)> callback)
{
    loadSelectedPluginCallback = std::move(callback);
}

void InsertChainPanel::setOpenEditorCallback(std::function<void(int)> callback)
{
    openEditorCallback = std::move(callback);
}

void InsertChainPanel::refresh()
{
    repaint();
}

int InsertChainPanel::getPreferredHeight() const
{
    return getRowBounds(getNumRows() - 1).getBottom() + 7;
}

bool InsertChainPanel::isShowingMaster() const noexcept
{
    return selectedTrack == Mixer::masterTrackIndex;
}

juce::Rectangle<int> InsertChainPanel::getInstrumentRowBounds() const
{
    return { contentPadding, headerHeight + captionHeight, getWidth() - contentPadding * 2, rowHeight };
}

juce::Rectangle<int> InsertChainPanel::getRowBounds(int index) const
{
    // Sits below the instrument slot and its own caption, where there is one.
    const auto instrumentHeight = isShowingMaster() ? 0 : captionHeight + rowHeight + rowGap * 2;
    const auto top = headerHeight + instrumentHeight + captionHeight
                   + index * (rowHeight + rowGap);

    return juce::Rectangle<int>(contentPadding, top, getWidth() - contentPadding * 2, rowHeight);
}

int InsertChainPanel::getNumRows() const
{
    const auto* track = mixer.getTrackOrMaster(selectedTrack);
    return (track != nullptr ? track->getPluginNames().size() : 0) + 1;
}

} // namespace djr
