#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace djr
{

/** What is on screen while the studio starts: the logo, what is being done,
    and how far along it is - in place of the black window there used to be.

    The work of starting up runs on the message thread, so nothing is drawn
    while it does. Each step is therefore handed over with afterDrawn(): it
    runs only once the screen has shown what that step is about to do.
*/
class LoadingScreen final : public juce::Component,
                            private juce::Timer
{
public:
    LoadingScreen();
    ~LoadingScreen() override;

    /** `progress` from 0 to 1; below 0 the bar sweeps instead - for a wait of
        no known length, which is the one time it can move at all. */
    void setStatus(const juce::String& text, float progress);

    /** Runs `step` once the screen has been drawn since this was called. */
    void afterDrawn(std::function<void()> step);

    /** Calls `done` once `isReady` answers true - checked a few times a
        second - or `limitMs` has passed, and never before the screen has been
        up for `minimumShownMs`. */
    void waitUntil(std::function<bool()> isReady, int limitMs, int minimumShownMs, std::function<void()> done);

    /** Grows to cover `screenArea` - where the studio's window is about to
        appear - with the logo kept in the middle: a window's first paint
        takes a moment, and until then it is black. */
    void cover(juce::Rectangle<int> screenArea);

    void paint(juce::Graphics& g) override;

    static constexpr int stripHeight = 40;

private:
    void timerCallback() override;

    juce::Image logo;
    juce::Colour background;
    juce::String status;
    float progress = 0.0f;
    float sweep = 0.0f;

    int paints = 0;
    int paintsWhenAsked = 0;
    std::function<void()> pendingStep;

    std::function<bool()> readyCheck;
    std::function<void()> whenReady;
    juce::uint32 waitStarted = 0, waitLimit = 0, minimumUntil = 0;
    juce::uint32 createdAt = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LoadingScreen)
};

} // namespace djr
