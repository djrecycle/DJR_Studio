#include "MixerView.h"

#include "PanelWindow.h"
#include "Theme.h"

namespace djr
{

namespace
{
    constexpr int mixerHeaderHeight = 22;
    constexpr int stripWidth = 84;
    constexpr int stripGap = 3;
    constexpr int insertColumnWidth = 204;
    /** Space around the two columns that do not scroll. */
    constexpr int columnGap = 6;
}

void MixerView::StripHolder::resized()
{
    auto area = getLocalBounds();

    for (auto* strip : strips)
    {
        strip->setBounds(area.removeFromLeft(stripWidth));
        area.removeFromLeft(stripGap);
    }
}

MixerView::MixerView(Mixer& mixerToUse, InsertChainPanel& insertChainToShow)
    : mixer(mixerToUse), insertChain(insertChainToShow)
{
    viewport.setViewedComponent(&holder, false);
    // Vertical too, when the panel is shorter than a strip can be: inserts,
    // EQ and sends added rows, and squeezed they stacked onto each other.
    viewport.setScrollBarsShown(true, true);
    viewport.setScrollBarThickness(8);
    viewport.onScrolled = [this] { layOutMaster(); };
    addAndMakeVisible(viewport);

    masterClip.setInterceptsMouseClicks(false, true);
    addAndMakeVisible(masterClip);

    // A chain longer than the mixer is tall scrolls on its own.
    insertViewport.setViewedComponent(&insertChain, false);
    insertViewport.setScrollBarsShown(true, false);
    insertViewport.setScrollBarThickness(8);
    addAndMakeVisible(insertViewport);

    refreshStrips();
    startTimerHz(10);
}

void MixerView::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    g.fillAll(Theme::panelDeep());

    auto header = bounds.withHeight(mixerHeaderHeight);
    g.setColour(Theme::panel());
    g.fillRect(header);
    g.setColour(Theme::outline());
    g.fillRect(header.removeFromBottom(1));

    auto content = header.reduced(8, 0);

    // Buses used to be a fixed count of one - the master. Now that a session can
    // hold real ones, counting them as channels made the header say "7 channels"
    // for six channels and a bus.
    auto busCount = 1;

    for (int i = 0; i < mixer.getNumTracks(); ++i)
        if (const auto* track = mixer.getTrack(i); track != nullptr && track->getKind() == TrackKind::bus)
            ++busCount;

    g.setColour(Theme::faintText());
    g.setFont(Theme::mono(11.5f));
    g.drawText(juce::String(mixer.getNumTracks() - busCount + 1) + " channels - "
                   + juce::String(busCount) + " bus",
               content.removeFromLeft(180),
               juce::Justification::centredLeft,
               false);

    g.setColour(Theme::mutedText());
    g.setFont(Theme::mono(11.5f));
    g.drawText(getMasterReadout(), content, juce::Justification::centredRight, false);
}

juce::String MixerView::getMasterReadout() const
{
    const auto masterPeak = mixer.getMasterBus().getPeakLevel();
    const auto db = masterPeak <= 0.0001f ? juce::String("-inf")
                                          : juce::String(juce::Decibels::gainToDecibels(masterPeak), 1);
    return "MASTER " + db + " dB";
}

void MixerView::timerCallback()
{
    // The header used to be painted only when the strips were rebuilt, so it
    // said "-inf" through a whole song. Only its own row is repainted, and only
    // when the text it shows has changed.
    // A send or insert added on a strip changes how tall it needs to be.
    if (getStripsMinimumHeight() != laidOutMinimumHeight)
    {
        resized();
        holder.resized();
    }

    layOutInsertChain();

    const auto readout = getMasterReadout();

    if (readout == lastMasterReadout || isCoveredByPanelAbove(*this))
        return;

    lastMasterReadout = readout;
    repaint(getLocalBounds().withHeight(mixerHeaderHeight));
}

int MixerView::getPreferredHeight() const
{
    // Header, the viewport's 5 px inset top and bottom, and the strips with
    // the few pixels resized() keeps clear under them.
    return mixerHeaderHeight + 10 + getStripsMinimumHeight() + 9;
}

int MixerView::getPreferredWidth() const
{
    // The strips and their scroll bar, the master, the insert chain, and the
    // 6 px inset either side.
    auto width = holder.strips.size() * (stripWidth + stripGap) + viewport.getScrollBarThickness()
               + columnGap + stripWidth + 12;

    if (insertChainVisible)
        width += columnGap + insertColumnWidth;

    return width;
}

int MixerView::getStripsMinimumHeight() const
{
    auto minimum = masterStrip != nullptr ? masterStrip->getMinimumHeight() : 1;

    for (auto* strip : holder.strips)
        minimum = juce::jmax(minimum, strip->getMinimumHeight());

    return minimum;
}

void MixerView::resized()
{
    auto area = getLocalBounds().withTrimmedTop(mixerHeaderHeight).reduced(6, 5);

    // Narrower than one strip, the master and the column, the column is what
    // goes: the chain is still reachable from the strips, the strips from
    // nowhere else.
    const auto columnFits = area.getWidth() >= insertColumnWidth + stripWidth * 2 + columnGap * 2;
    insertViewport.setVisible(insertChainVisible && columnFits);

    if (insertViewport.isVisible())
    {
        insertViewport.setBounds(area.removeFromRight(insertColumnWidth));
        area.removeFromRight(columnGap);
    }

    masterClip.setBounds(area.removeFromRight(juce::jmin(stripWidth, area.getWidth())));
    area.removeFromRight(juce::jmin(columnGap, area.getWidth()));
    viewport.setBounds(area);

    const auto count = holder.strips.size();
    laidOutMinimumHeight = getStripsMinimumHeight();
    holder.setSize(juce::jmax(1, count * (stripWidth + stripGap)),
                   juce::jmax(laidOutMinimumHeight, viewport.getHeight() - 9));

    layOutMaster();
    layOutInsertChain();
}

void MixerView::layOutMaster()
{
    // In step with the strips: as tall as they are, and scrolled as far up.
    if (masterStrip != nullptr)
        masterStrip->setBounds(0, -viewport.getViewPositionY(), masterClip.getWidth(), holder.getHeight());
}

void MixerView::layOutInsertChain()
{
    if (! insertViewport.isVisible())
        return;

    const auto needed = insertChain.getPreferredHeight();
    const auto scrolls = needed > insertViewport.getHeight();

    insertChain.setSize(insertViewport.getWidth() - (scrolls ? insertViewport.getScrollBarThickness() : 0),
                        juce::jmax(needed, insertViewport.getHeight()));
}

void MixerView::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    // Over the master, the header or the gaps: scroll the strips from there too.
    if (! viewport.useMouseWheelMoveIfNeeded(event.getEventRelativeTo(&viewport), wheel))
        juce::Component::mouseWheelMove(event, wheel);
}

void MixerView::setInsertChainVisible(bool shouldBeVisible)
{
    if (insertChainVisible == shouldBeVisible)
        return;

    insertChainVisible = shouldBeVisible;
    resized();
    scrollToStrip(selectedTrack);
    repaint();
}

bool MixerView::isInsertChainVisible() const noexcept
{
    return insertChainVisible;
}

bool MixerView::isSelectedMaster() const noexcept
{
    return selectedTrack == Mixer::masterTrackIndex;
}

void MixerView::scrollToStrip(int trackIndex)
{
    if (! juce::isPositiveAndBelow(trackIndex, holder.strips.size()))
        return;

    const auto left = holder.strips[trackIndex]->getX();
    const auto right = left + stripWidth;
    const auto view = viewport.getViewPosition();

    if (left < view.x)
        viewport.setViewPosition(left, view.y);
    else if (right > view.x + viewport.getViewWidth())
        viewport.setViewPosition(right - viewport.getViewWidth(), view.y);
}

void MixerView::setDeviceInputCount(int count)
{
    if (deviceInputCount == count)
        return;

    deviceInputCount = count;

    for (auto* strip : holder.strips)
        strip->setDeviceInputCount(count);
}

void MixerView::refreshStrips()
{
    holder.strips.clear();

    for (int i = 0; i < mixer.getNumTracks(); ++i)
    {
        if (auto* track = mixer.getTrack(i))
        {
            auto* strip = holder.strips.add(new MixerChannelStrip(*track, i));
            strip->onSelected = [this, i]
            {
                if (trackSelectedCallback)
                    trackSelectedCallback(i);
            };

            strip->onAutomationChanged = [this]
            {
                if (automationChangedCallback)
                    automationChangedCallback();
            };

            strip->onCreateBusForSend = [this, i] (int slot)
            {
                juce::MessageManager::callAsync([safeThis = juce::Component::SafePointer<MixerView>(this), i, slot]
                {
                    if (safeThis != nullptr && safeThis->createBusForSendCallback)
                        safeThis->createBusForSendCallback(i, slot);
                });
            };

            strip->onEqChanged = [this]
            {
                if (automationChangedCallback)
                    automationChangedCallback();
            };

            wireInserts(*strip, i);

            strip->onOpenChannel = [this, i]
            {
                if (openChannelCallback)
                    openChannelCallback(i);
            };

            // Routing is set through the mixer, which is the only thing that can
            // see the whole graph and refuse a route that would feed back.
            strip->setMixer(&mixer, i);
            strip->setDeviceInputCount(deviceInputCount);
            strip->onRoutingChanged = [this]
            {
                if (automationChangedCallback)
                    automationChangedCallback();

                repaint();
            };
            strip->setSelected(i == selectedTrack);
            holder.addAndMakeVisible(strip);
        }
    }

    if (masterStrip == nullptr)
    {
        masterStrip = std::make_unique<MixerChannelStrip>(mixer.getMasterBus(), mixer.getMasterTrack());
        wireInserts(*masterStrip, Mixer::masterTrackIndex);
        masterStrip->onSelected = [this]
        {
            if (trackSelectedCallback)
                trackSelectedCallback(Mixer::masterTrackIndex);
        };
        // The master EQ and limiter are part of the project, like a channel's EQ.
        masterStrip->onEqChanged = [this]
        {
            if (automationChangedCallback)
                automationChangedCallback();
        };
        masterClip.addAndMakeVisible(*masterStrip);
    }

    masterStrip->setSelected(isSelectedMaster());

    resized();
    holder.resized();

    // The header counts channels and buses, so it goes stale the moment the
    // track list changes - laying the strips out again does not redraw it.
    repaint();
}

void MixerView::wireInserts(MixerChannelStrip& strip, int trackIndex)
{
    strip.onAddInsert = [this, trackIndex] { if (insertCallbacks.add) insertCallbacks.add(trackIndex); };
    strip.onOpenInsert = [this, trackIndex] (int insert) { if (insertCallbacks.open) insertCallbacks.open(trackIndex, insert); };
    strip.onInsertsChanged = [this, trackIndex] { if (insertCallbacks.changed) insertCallbacks.changed(trackIndex); };
    strip.onShowInsertChain = [this, trackIndex] { if (insertCallbacks.showChain) insertCallbacks.showChain(trackIndex); };
}

void MixerView::setSelectedTrack(int trackIndex)
{
    const auto changed = selectedTrack != trackIndex;
    selectedTrack = trackIndex;

    for (int i = 0; i < holder.strips.size(); ++i)
        holder.strips[i]->setSelected(i == selectedTrack);

    if (masterStrip != nullptr)
        masterStrip->setSelected(isSelectedMaster());

    // Only for a new selection: this is also called to refresh the same one,
    // and that must not pull the strips back from wherever they were scrolled.
    if (changed)
        scrollToStrip(selectedTrack);
}

void MixerView::setTrackSelectedCallback(std::function<void(int)> callback)
{
    trackSelectedCallback = std::move(callback);
}

void MixerView::setInsertCallbacks(InsertCallbacks callbacks)
{
    insertCallbacks = std::move(callbacks);
}

void MixerView::setCreateBusForSendCallback(std::function<void(int, int)> callback)
{
    createBusForSendCallback = std::move(callback);
}

void MixerView::setOpenChannelCallback(std::function<void(int)> callback)
{
    openChannelCallback = std::move(callback);
}

void MixerView::setAutomationChangedCallback(std::function<void()> callback)
{
    automationChangedCallback = std::move(callback);
}

} // namespace djr
