#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <optional>

namespace djr
{

/** A plugin parameter's knob: a machined cap inside a ring of marks, with the
    value as a lit arc between the two.

    Works in the parameter's own 0 to 1, whatever the parameter means. Larger
    and more modelled than the channel's Knob because here it is an
    instrument's front panel, not a strip's corner.
*/
class ParameterKnob final : public juce::Slider
{
public:
    /** `steps` is how many positions the parameter has; anything that is not a
        small countable number turns smoothly.
    */
    ParameterKnob(int steps, bool fillsFromCentre);

    /** The lit colour. The theme's accent, unless the knob belongs to a
        section that has a colour of its own.
    */
    void setAccent(juce::Colour colour);

    void paint(juce::Graphics& g) override;

private:
    const bool bipolar;
    const int numMarks;
    std::optional<juce::Colour> accentColour;
};

} // namespace djr
