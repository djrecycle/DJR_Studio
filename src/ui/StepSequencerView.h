#pragma once

#include "audio/Transport.h"
#include "midi/PianoRollModel.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include <vector>

namespace djr
{

/** 16 step drum grid. The pads are a second view onto the same clip the piano
    roll edits, so toggling one writes a real note and is heard immediately.

    One row per drum of whatever plays the track: four General MIDI ones -
    kick, snare, hat, clap - for most instruments, every drum of DJR Drums on
    a track it plays. Rows that do not fit scroll.
*/
class StepSequencerView final : public juce::Component,
                                private juce::ChangeListener,
                                private juce::Timer
{
public:
    StepSequencerView(PianoRollModel& model, Transport& transport);
    ~StepSequencerView() override;

    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;
    void resized() override;
    void mouseMove(const juce::MouseEvent& event) override;
    void mouseExit(const juce::MouseEvent& event) override;

    /** One row: a drum and the note that plays it. */
    struct Lane
    {
        juce::String name;
        juce::String note;
        int pitch = 36;
        int colourIndex = 0;
    };

    /** The four rows every track gets unless told otherwise. */
    static std::vector<Lane> defaultLanes();
    /** A row for every drum of DJR Drums, kick to percussion. */
    static std::vector<Lane> drumKitLanes();

    /** Asked now and then which rows the selected track wants - DJR Drums'
        thirteen, or the four - so they follow a kit loaded or taken away.
    */
    void setLanesProvider(std::function<std::vector<Lane>()> provider);
    void setLanes(std::vector<Lane> newLanes);
    int getNumLanes() const noexcept { return static_cast<int>(lanes.size()); }
    const Lane& getLane(int lane) const { return lanes[static_cast<size_t>(lane)]; }

    /** A row's name clicked: play its drum, to hear which one it is. */
    std::function<void(int pitch)> onAudition;

    /** The rows changed by hand - one added with the + under them, one taken
        away with its x - for the track to keep. Empty means back to the
        instrument's own.
    */
    std::function<void(const std::vector<Lane>&)> onLanesEdited;
    /** The drums on offer when adding a row: DJR Drums' own, for its track. */
    void setKitNames(bool djrDrums) noexcept { kitNames = djrDrums; }

    /** A row for `pitch`, named and coloured by the drum it plays. */
    static Lane laneFor(int pitch, bool djrDrums);
    /** Rows as a track keeps them, and back. */
    static juce::var lanesToVar(const std::vector<Lane>& rows);
    static std::vector<Lane> lanesFromVar(const juce::var& rows, bool djrDrums);

    void addLane(int pitch);
    void removeLane(int lane);
    juce::Rectangle<int> getAddButtonBounds() const;
    juce::Rectangle<int> getRemoveButtonBounds(int lane) const;

    /** Where a pad is drawn, for the tests: scrolled with its row. */
    juce::Rectangle<int> getPadBoundsForTest(int lane, int step) const { return getPadBounds(lane, step); }

    /** Bars the pattern loops for, so the grid never pages past its end. */
    void setPatternLengthBeats(double beats);
    /** Follow the playhead while the transport rolls, like FL's step view. */
    void setFollowPlayhead(bool shouldFollow);

private:
    /** Steps in one page. A page is one bar, so this follows the time
        signature: sixteen in 4/4, twelve in 3/4.
    */
    int getNumSteps() const;
    int getNumPages() const;
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void timerCallback() override;
    int getPadSize() const;
    /** Steps in a beat, and the room between one beat's steps and the next's. */
    int getStepsPerBeat() const;
    static constexpr int beatGap = 7;
    void showAddMenu();
    int getLaneGap() const;
    /** The rows' area under the step numbers, and how far they are scrolled. */
    juce::Rectangle<int> getLanesArea() const;
    int getLanesHeight() const;
    int getMaxScroll() const;
    void setScroll(int newScroll);
    juce::Rectangle<int> getScrollbarBounds() const;
    void pollLanes();
    juce::Rectangle<int> getPadBounds(int lane, int step) const;
    juce::Rectangle<int> getLaneCardBounds(int lane) const;
    juce::Rectangle<int> getPreviousBarBounds() const;
    juce::Rectangle<int> getNextBarBounds() const;
    int getCurrentStep() const;
    /** Beat the first pad of the visible bar sits on. */
    double getPageStartBeat() const noexcept;
    bool isStepOn(const juce::Array<MidiNote>& notes, int lane, int step) const;
    void toggleStep(int lane, int step);
    void setPage(int newPage);

    PianoRollModel& model;
    Transport& transport;

    std::vector<Lane> lanes = defaultLanes();
    std::function<std::vector<Lane>()> lanesProvider;
    int pollCountdown = 0;
    int scroll = 0;
    /** While a drag paints steps: what it sets them to, and the last one. */
    bool paintingOn = false;
    int paintedLane = -1, paintedStep = -1;
    int hoverLane = -1;
    bool hoverAdd = false;
    bool kitNames = false;

    int lastPaintedStep = -1;
    int page = 0;
    double patternLengthBeats = 4.0;
    bool followPlayhead = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StepSequencerView)
};

} // namespace djr
