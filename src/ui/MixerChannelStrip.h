#pragma once

#include "audio/MasterBus.h"
#include "audio/Mixer.h"
#include "audio/Track.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <vector>

namespace djr
{

/** One mixer channel: pan knob, its insert effects, fader, stereo meters, its
    sends, mute/solo/arm and the level readout. Also renders the master bus when constructed with one.
*/
class MixerChannelStrip final : public juce::Component,
                                public juce::TooltipClient,
                                private juce::Timer
{
public:
    MixerChannelStrip(Track& track, int colourIndex);
    /** The master strip: `masterTrack` is where its inserts live. */
    MixerChannelStrip(MasterBus& masterBus, Track& masterTrack);
    ~MixerChannelStrip() override;

    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseDoubleClick(const juce::MouseEvent& event) override;
    void mouseMove(const juce::MouseEvent& event) override;
    void mouseExit(const juce::MouseEvent& event) override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;
    juce::String getTooltip() override;

    bool isMaster() const noexcept;

    /** The shortest the strip can be with every row readable and a fader
        still worth dragging. A mixer panel shorter than this scrolls rather
        than stacking the buttons over the readout.
    */
    int getMinimumHeight() const;
    static constexpr int minimumFaderHeight = 64;

    /** Highlights this strip as the one the rest of the session is following. */
    void setSelected(bool shouldBeSelected);

    /** Fired when the strip is clicked anywhere, so the owner can select it. */
    std::function<void()> onSelected;
    /** Fired after a lane is created or removed from this strip, so the playlist
        can grow the lane and the project can be marked unsaved.
    */
    std::function<void()> onAutomationChanged;

    /** Fired after this strip changes where its audio goes, so the owner can
        re-read the routing everywhere it is shown.
    */
    std::function<void()> onRoutingChanged;

    /** Double clicking the name opens the channel window, the way double
        clicking a channel does in FL. Never fired for the master strip: it has
        no track, and so no channel.
    */
    std::function<void()> onOpenChannel;

    /** "New bus" from a send slot's menu: the owner adds a bus and points
        `slot` at it. Called after the menu has closed; the owner rebuilds the
        strips, this one included, so it must not call back into the strip.
    */
    std::function<void(int slot)> onCreateBusForSend;

    /** "+ FX": the owner offers the plugin library and loads the choice as
        an insert on this strip's track.
    */
    std::function<void()> onAddInsert;
    /** Clicking an insert's name opens that plugin's window. */
    std::function<void(int insertIndex)> onOpenInsert;
    /** After an insert is bypassed, moved or removed from this strip, so other
        views of the chain (the Insert Chain panel) can catch up.
    */
    std::function<void()> onInsertsChanged;
    /** "... N more": the chain is longer than the strip shows. */
    std::function<void()> onShowInsertChain;
    /** After the channel EQ is changed from this strip - to mark the project. */
    std::function<void()> onEqChanged;

    /** How many insert rows a strip shows before folding the rest into a
        "... N more" row.
    */
    static constexpr int maxVisibleInserts = 4;
    /** Row markers in what getInsertRows() lists, besides insert indices. */
    static constexpr int addInsertRow = -1;
    static constexpr int moreInsertsRow = -2;
    /** What the insert section lists for a chain of `pluginCount`: the
        inserts (the first maxVisibleInserts - 1 and a "more" row past
        maxVisibleInserts), then "+ FX".
    */
    static std::vector<int> insertRowsFor(int pluginCount);

    /** The fader's dB taper: 0 dB at three quarters of the travel, the top
        at the same +3.5 dB as before. Position 0..1 from the bottom.
    */
    static float faderPositionToGain(float position) noexcept;
    static float gainToFaderPosition(float gain) noexcept;
    /** The dB values the fader's lines mark. */
    static std::vector<float> faderScaleMarks();

    /** The dB values the meter grid lines mark: every meterScaleStepDb from 0
        down to the meter's own floor (Theme::meterPositionToDecibels(0)), so
        the scale follows the meter if its range ever changes.
    */
    static constexpr float meterScaleStepDb = 6.0f;
    static std::vector<float> meterScaleMarks();
    /** Where `db` sits on a meter `height` pixels tall, from its top - the
        same mapping that fills the bar (Theme::meterPosition).
    */
    static float meterScaleY(float db, float height) noexcept;

    /** Send level limits: 1.5 is +3.5 dB, the same headroom as the fader. */
    static constexpr float maxSendLevel = 1.5f;
    /** Where a send row of `width` pixels fills up to for `level`, 0..1. */
    static float sendFillRatio(float level) noexcept;
    /** A drag of `deltaPixels` from `startLevel`: the full range is
        `pixelsForFullRange` (four times finer with `fine`), clamped to it.
    */
    static float sendLevelAfterDrag(float startLevel, int deltaPixels, bool fine) noexcept;
    /** One mouse-wheel notch: half a dB up or down, from silence up to unity. */
    static float sendLevelAfterWheel(float level, float wheelDelta) noexcept;

    /** The trim row: a drag of `deltaPixels` from `startDb`, a tenth of a dB
        a pixel (a fortieth with `fine`), clamped to the track's range; and one
        mouse-wheel notch, half a dB.
    */
    static float trimAfterDrag(float startDb, int deltaPixels, bool fine) noexcept;
    static float trimAfterWheel(float db, float wheelDelta) noexcept;

    /** The strip needs the mixer to change routing: only the mixer can see the
        whole graph and refuse a route that would feed back.
    */
    void setMixer(Mixer* mixerToRouteThrough, int trackIndex) noexcept;
    /** How many inputs the audio device has, so the input menu only ever offers
        sockets that actually exist.
    */
    void setDeviceInputCount(int count) noexcept;

private:
    void timerCallback() override;
    /** FL's "create automation clip", on the fader and on the pan knob. */
    void showAutomationMenu(bool forPan);
    /** Where this track's audio goes, and what its sends are doing. */
    void showRoutingMenu();
    /** Name, pan and - on a channel - the input row: everything above the EQ. */
    int getTopRowsHeight() const;
    /** The input row under pan, on a channel only: the polarity switch, then
        the trim, in the order the signal meets them.
    */
    juce::Rectangle<int> getInputRowBounds() const;
    juce::Rectangle<int> getPhaseButtonBounds() const;
    juce::Rectangle<int> getTrimBounds() const;

    /** The channel EQ row, between pan and the inserts. */
    juce::Rectangle<int> getEqRowBounds() const;
    /** Whose EQ the row shows: the strip's track, or on master the master's. */
    Track* getEqTrack() const noexcept;
    /** The master strip's limiter switch, where a channel has M S R. */
    juce::Rectangle<int> getLimiterBounds() const;
    void setLimiterEnabled(bool shouldBeOn);
    void showEqEditor();
    void showEqMenu();
    void setEqEnabled(bool shouldBeEnabled);

    /** The compressor row, under the EQ row and on the same track. */
    juce::Rectangle<int> getCompRowBounds() const;
    void showCompEditor();
    void showCompMenu();
    void setCompEnabled(bool shouldBeEnabled);
    /** Handles a press on the COMP row; false when it was not on it. */
    bool handleCompPress(const juce::MouseEvent& event);

    /** Name and pan rows plus the insert section: where the fader starts. */
    int getHeightAboveFader() const;
    std::vector<int> getInsertRows() const;
    int getInsertSectionHeight() const;
    juce::Rectangle<int> getInsertRowBounds(int rowIndex) const;
    /** Index into getInsertRows() under `position`, or -1. */
    int getInsertRowAt(juce::Point<int> position) const;
    /** The on/off dot at the left of an insert row. */
    static juce::Rectangle<int> getBypassDotArea(juce::Rectangle<int> row);
    void showInsertMenu(int insertIndex);
    /** Handles a press on the insert section; false when it was not on one. */
    bool handleInsertPress(const juce::MouseEvent& event);
    void notifyInsertsChanged();

    /** Slots that actually point somewhere, in slot order. */
    std::vector<int> getAssignedSends() const;
    /** What the send section lists, top to bottom: each assigned slot, then
        the first free slot as the "+ Send" row while one is left. Empty for
        the master strip.
    */
    std::vector<int> getSendRows() const;
    int getSendSectionHeight() const;
    juce::Rectangle<int> getSendRowBounds(int rowIndex) const;
    /** Index into getSendRows() under `position`, or -1. */
    int getSendRowAt(juce::Point<int> position) const;
    /** Destination, pre/post fader and remove, for an assigned slot. */
    void showSendMenu(int slot);
    /** Pick a bus (or make one) for the free slot behind "+ Send". */
    void showAddSendMenu(int slot);
    void applySend(int slot, const TrackSend& send);

    /** The fader/meter block absorbs whatever height the strip has spare. */
    int getFaderRowHeight() const;
    /** Everything but the fader/meter block. */
    int getFixedRowsHeight() const;
    juce::Rectangle<int> getFaderColumn() const;
    juce::Rectangle<int> getFaderHandle() const;
    /** Where the handle's centre sits for a taper position, and back. */
    float getFaderTravelY(float position) const;
    float getFaderPositionAt(int y) const;
    juce::Rectangle<int> getMeterArea() const;
    /** Accent lines across the meters at every meterScaleMarks() level. */
    void paintMeterGrid(juce::Graphics& g) const;
    juce::Rectangle<int> getPanKnobArea() const;
    /** The name plate at the top of the strip. */
    juce::Rectangle<int> getNameRowBounds() const;
    /** Everything under the fader, in one place, so the send row and the button
        row cannot be measured from opposite ends and land on each other.
    */
    juce::Rectangle<int> getRowsBelowFader() const;
    juce::Rectangle<int> getButtonRow() const;
    juce::Rectangle<int> getMuteBounds() const;
    juce::Rectangle<int> getSoloBounds() const;
    juce::Rectangle<int> getArmBounds() const;

    float getLevel() const;
    void setLevel(float newLevel);
    float getPan() const;
    juce::String getDisplayName() const;
    juce::Rectangle<int> getRoutingBounds() const;
    juce::String getOutputDestinationName() const;

    Track* track = nullptr;
    /** Whose inserts the strip shows: its own track's, or on the master strip
        - which has no track, only a bus - the master's.
    */
    Track* insertTrack = nullptr;
    MasterBus* masterBus = nullptr;
    juce::Colour colour;

    float smoothedLeft = 0.0f;
    float smoothedRight = 0.0f;
    /** Everything but the meters, as last painted - see timerCallback. */
    juce::String lastStateKey;
    /** Gain reduction as the COMP row last drew it, so only that row is
        redrawn while it moves. */
    float shownCompReductionDb = 0.0f;
    bool draggingFader = false;
    bool draggingPan = false;
    bool selected = false;
    float panDragStart = 0.0f;
    bool draggingTrim = false;
    float trimDragStart = 0.0f;
    /** Set when the strip belongs to a mixer track, so routing can be changed. */
    Mixer* mixer = nullptr;
    int deviceInputCount = 0;
    int trackIndex = -1;
    /** Send slot being dragged, or -1. */
    int draggingSend = -1;
    float sendDragStartLevel = 0.0f;
    juce::Point<int> hoverPosition { -1, -1 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MixerChannelStrip)
};

} // namespace djr
