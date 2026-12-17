#pragma once

#include "Knob.h"
#include "UiControls.h"
#include "audio/ChannelCompressor.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace djr
{

/** The editor a mixer strip's COMP row opens in a call-out: the static curve
    with a gain-reduction meter beside it, Threshold / Ratio / Attack /
    Release / Make-up knobs, an on switch and a reset.

    Writes straight to the track's ChannelCompressor and tells the owner, so
    the strip redraws and the project is marked unsaved. Turning a knob while
    the compressor is off switches it on: nobody turns a knob to hear nothing.
*/
class ChannelCompressorEditor final : public juce::Component,
                                      private juce::Button::Listener,
                                      private juce::Timer
{
public:
    ChannelCompressorEditor(ChannelCompressor& compressor, const juce::String& trackName, juce::Colour accent);
    ~ChannelCompressorEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    std::function<void()> onChange;

    /** Input level against output level, -60 to 0 dB on both axes, with the
        unity diagonal faint behind it - the editor's graph.
    */
    static void drawCurve(juce::Graphics& g,
                          juce::Rectangle<float> area,
                          const ChannelCompressor::Settings& settings,
                          juce::Colour colour);

    /** "4:1", and "20:1" at the top of the range. */
    static juce::String describeRatio(double ratio);

    static constexpr int preferredWidth = 316;
    static constexpr int preferredHeight = 214;
    /** The gain-reduction meter's full scale, in dB. */
    static constexpr float meterRangeDb = 24.0f;

private:
    void buttonClicked(juce::Button* button) override;
    void timerCallback() override;
    void pushSettings(bool fromKnob);
    void pullSettings();
    juce::Rectangle<int> getCurveBounds() const;
    juce::Rectangle<int> getMeterBounds() const;

    ChannelCompressor& compressor;
    juce::String trackName;
    juce::Colour accent;
    float shownReductionDb = 0.0f;

    SwitchButton onSwitch { "Compressor on" };
    PillButton resetButton { TRANS("Reset") };
    Knob thresholdKnob { "Thresh" };
    Knob ratioKnob { "Ratio" };
    Knob attackKnob { "Attack" };
    Knob releaseKnob { "Release" };
    Knob makeupKnob { "Gain" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ChannelCompressorEditor)
};

} // namespace djr
