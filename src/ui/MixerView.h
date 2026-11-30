#pragma once

#include "InsertChainPanel.h"
#include "MixerChannelStrip.h"

#include "audio/Mixer.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace djr
{

/** Horizontal mixer rack: one strip per track, scrolling sideways when they do
    not fit, and beside them two columns that stay put - the master strip, and
    the insert chain of whichever strip is selected.
*/
class MixerView final : public juce::Component,
                        private juce::Timer
{
public:
    /** Shows `insertChain` as its last column; does not own it. */
    MixerView(Mixer& mixer, InsertChainPanel& insertChain);

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;

    /** The insert chain column. Hidden, the strips get its room. */
    void setInsertChainVisible(bool shouldBeVisible);
    bool isInsertChainVisible() const noexcept;

    void refreshStrips();
    /** Passed down to every strip so the input menu matches the real device. */
    void setDeviceInputCount(int count);

    /** How tall the view needs to be for every strip to show whole - its
        header, padding and the tallest strip's minimum - without scrolling.
    */
    int getPreferredHeight() const;
    /** How wide it needs to be for every strip to show without scrolling. */
    int getPreferredWidth() const;

    /** A track index, or Mixer::masterTrackIndex. Scrolls to a strip that is
        newly selected and out of sight.
    */
    void setSelectedTrack(int trackIndex);
    /** Fired with a track index, or Mixer::masterTrackIndex for the master. */
    void setTrackSelectedCallback(std::function<void(int)> callback);
    /** Fired when a strip creates or removes an automation lane. */
    void setAutomationChangedCallback(std::function<void()> callback);
    /** Fired when a strip's name is double clicked: open that channel. */
    void setOpenChannelCallback(std::function<void(int)> callback);
    /** A strip's "+ Send" > "New bus": add a bus and point (track, slot) at
        it. Called on a later message-loop turn, after the strip's menu has
        gone, because doing it rebuilds every strip.
    */
    void setCreateBusForSendCallback(std::function<void(int trackIndex, int slot)> callback);

    /** A strip's insert section, reported with the strip's track index -
        Mixer::masterTrackIndex from the master's.
    */
    struct InsertCallbacks
    {
        std::function<void(int trackIndex)> add;
        std::function<void(int trackIndex, int insertIndex)> open;
        std::function<void(int trackIndex)> changed;
        std::function<void(int trackIndex)> showChain;
    };
    void setInsertCallbacks(InsertCallbacks callbacks);

private:
    void timerCallback() override;
    /** Reports `strip`'s insert section as `trackIndex` - a track's, or
        Mixer::masterTrackIndex.
    */
    void wireInserts(MixerChannelStrip& strip, int trackIndex);
    /** The header's live master readout - "MASTER -12.3 dB". */
    juce::String getMasterReadout() const;

    class StripHolder final : public juce::Component
    {
    public:
        void resized() override;
        juce::OwnedArray<MixerChannelStrip> strips;
    };

    /** Tells the master strip when the strips beside it scroll up or down. */
    class StripViewport final : public juce::Viewport
    {
    public:
        std::function<void()> onScrolled;
        void visibleAreaChanged(const juce::Rectangle<int>&) override { if (onScrolled) onScrolled(); }
    };

    void layOutMaster();
    void layOutInsertChain();
    void scrollToStrip(int trackIndex);
    bool isSelectedMaster() const noexcept;

    Mixer& mixer;
    InsertChainPanel& insertChain;
    StripViewport viewport;
    /** Cuts the master strip off where the strips beside it are cut off. */
    juce::Component masterClip;
    std::unique_ptr<MixerChannelStrip> masterStrip;
    juce::Viewport insertViewport;
    bool insertChainVisible = true;
    StripHolder holder;
    std::function<void(int)> trackSelectedCallback;
    std::function<void()> automationChangedCallback;
    std::function<void(int)> openChannelCallback;
    std::function<void(int, int)> createBusForSendCallback;
    InsertCallbacks insertCallbacks;
    int selectedTrack = 0;

    int deviceInputCount = 0;
    /** The tallest strip's minimum, as the strips were last laid out for. */
    int laidOutMinimumHeight = 0;
    int getStripsMinimumHeight() const;
    juce::String lastMasterReadout;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MixerView)
};

} // namespace djr
