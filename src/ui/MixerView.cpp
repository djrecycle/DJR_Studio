#include "MixerView.h"

#include "PanelWindow.h"
#include "Theme.h"

namespace djr
{

namespace
{
    constexpr int mixerHeaderHeight = 20;
    constexpr int stripWidth = 72;
    constexpr int stripGap = 3;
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

MixerView::MixerView(Mixer& mixerToUse)
    : mixer(mixerToUse)
{
    viewport.setViewedComponent(&holder, false);
    // Vertical too, when the panel is shorter than a strip can be: inserts,
    // EQ and sends added rows, and squeezed they stacked onto each other.
    viewport.setScrollBarsShown(true, true);
    viewport.setScrollBarThickness(8);
    addAndMakeVisible(viewport);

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
    g.setFont(Theme::mono(10.0f));
    g.drawText(juce::String(mixer.getNumTracks() - busCount + 1) + " channels - "
                   + juce::String(busCount) + " bus",
               content.removeFromLeft(140),
               juce::Justification::centredLeft,
               false);

    g.setColour(Theme::mutedText());
    g.setFont(Theme::mono(10.0f));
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

int MixerView::getStripsMinimumHeight() const
{
    auto minimum = 1;

    for (auto* strip : holder.strips)
        minimum = juce::jmax(minimum, strip->getMinimumHeight());

    return minimum;
}

void MixerView::resized()
{
    viewport.setBounds(getLocalBounds().withTrimmedTop(mixerHeaderHeight).reduced(6, 5));

    const auto count = holder.strips.size();
    laidOutMinimumHeight = getStripsMinimumHeight();
    holder.setSize(juce::jmax(1, count * (stripWidth + stripGap)),
                   juce::jmax(laidOutMinimumHeight, viewport.getHeight() - 9));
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

    auto* master = holder.strips.add(new MixerChannelStrip(mixer.getMasterBus(), mixer.getMasterTrack()));
    wireInserts(*master, Mixer::masterTrackIndex);
    holder.addAndMakeVisible(master);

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
    selectedTrack = trackIndex;

    for (int i = 0; i < holder.strips.size(); ++i)
        if (auto* strip = holder.strips[i])
            strip->setSelected(! strip->isMaster() && i == selectedTrack);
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
