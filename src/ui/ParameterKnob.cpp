#include "ParameterKnob.h"

#include "Theme.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <cmath>

namespace djr
{

namespace
{
    constexpr float startAngle = juce::MathConstants<float>::pi * 1.25f;
    constexpr float endAngle   = juce::MathConstants<float>::pi * 2.75f;

    /** Past this many positions the marks round the dial would run together,
        and an evenly divided scale says as much.
    */
    constexpr int maxStepMarks = 13;
    constexpr int plainMarks = 11;
}

ParameterKnob::ParameterKnob(int steps, bool fillsFromCentre)
    : bipolar(fillsFromCentre),
      numMarks(steps >= 2 && steps <= maxStepMarks ? steps : plainMarks)
{
    setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
    setRotaryParameters(startAngle, endAngle, true);
    setMouseDragSensitivity(180);
    // The wheel scrolls the panel: a knob that happened to pass under the
    // pointer must not change the sound.
    setScrollWheelEnabled(false);
    setRepaintsOnMouseActivity(true);
    setRange(0.0, 1.0, steps >= 2 && steps != juce::AudioProcessor::getDefaultNumParameterSteps()
                           ? 1.0 / (steps - 1.0) : 0.0);
}

void ParameterKnob::setAccent(juce::Colour colour)
{
    if (accentColour == colour)
        return;

    accentColour = colour;
    repaint();
}

void ParameterKnob::paint(juce::Graphics& g)
{
    const auto side = juce::jmin(getWidth(), getHeight());
    const auto outer = getLocalBounds().withSizeKeepingCentre(side, side).toFloat().reduced(1.0f);
    const auto centre = outer.getCentre();
    const auto radius = outer.getWidth() * 0.5f;
    // Drawn for a 62 px dial; the parts keep their proportions below that.
    const auto scale = juce::jlimit(0.6f, 1.0f, radius / 30.0f);
    const auto proportion = static_cast<float>(valueToProportionOfLength(getValue()));
    const auto angle = startAngle + proportion * (endAngle - startAngle);
    const auto lit = isMouseOverOrDragging();
    const auto colour = accentColour.value_or(Theme::accent());
    const auto accent = lit ? colour.brighter(0.25f) : colour;
    const auto fillFrom = bipolar ? (startAngle + endAngle) * 0.5f : startAngle;

    // Marks: the ones the value has passed light up with the arc.
    for (int i = 0; i < numMarks; ++i)
    {
        const auto markAngle = startAngle + (endAngle - startAngle) * static_cast<float>(i)
                                                / static_cast<float>(numMarks - 1);
        const auto passed = markAngle >= juce::jmin(fillFrom, angle) - 0.01f
                         && markAngle <= juce::jmax(fillFrom, angle) + 0.01f;
        g.setColour(passed ? accent.withAlpha(0.85f) : Theme::text().withAlpha(0.22f));
        g.drawLine({ centre.getPointOnCircumference(radius - 3.0f * scale, markAngle),
                     centre.getPointOnCircumference(radius, markAngle) }, 1.2f);
    }

    const auto strokeArc = [&] (float from, float to, float thickness, juce::Colour arcColour)
    {
        juce::Path arc;
        arc.addCentredArc(centre.x, centre.y, radius - 7.0f * scale, radius - 7.0f * scale, 0.0f, from, to, true);
        g.setColour(arcColour);
        g.strokePath(arc, juce::PathStrokeType(thickness, juce::PathStrokeType::curved,
                                               juce::PathStrokeType::rounded));
    };

    strokeArc(startAngle, endAngle, 3.0f * scale, Theme::meterTrack());

    if (std::abs(angle - fillFrom) > 0.001f)
    {
        const auto from = juce::jmin(fillFrom, angle);
        const auto to = juce::jmax(fillFrom, angle);
        strokeArc(from, to, 6.0f * scale, accent.withAlpha(0.18f));
        strokeArc(from, to, 3.0f * scale, accent);
    }

    const auto disc = [&] (float discRadius, juce::Colour top, juce::Colour bottom)
    {
        g.setGradientFill(juce::ColourGradient(top, centre.x, centre.y - discRadius,
                                               bottom, centre.x, centre.y + discRadius, false));
        g.fillEllipse(juce::Rectangle<float>(discRadius * 2.0f, discRadius * 2.0f).withCentre(centre));
    };

    // A soft drop shadow, the skirt, then the cap lit from above.
    const auto skirt = radius - 11.0f * scale;
    g.setColour(juce::Colours::black.withAlpha(0.35f));
    g.fillEllipse(juce::Rectangle<float>(skirt * 2.0f, skirt * 2.0f)
                      .withCentre(centre.translated(0.0f, 1.5f)).expanded(1.0f));

    const auto body = lit ? Theme::controlHover() : Theme::control();
    disc(skirt, body.brighter(0.75f), body.darker(0.7f));
    disc(skirt - 1.2f, body.brighter(0.08f), body.darker(0.45f));
    disc(skirt - 4.5f * scale, body.brighter(0.4f), body.darker(0.1f));

    juce::Path pointer;
    pointer.addRoundedRectangle(-1.3f, -skirt + 1.5f, 2.6f, skirt * 0.52f, 1.3f);
    g.setColour(Theme::text());
    g.fillPath(pointer, juce::AffineTransform::rotation(angle).translated(centre));
}

} // namespace djr
