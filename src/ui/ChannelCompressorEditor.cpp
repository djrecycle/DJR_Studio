#include "ChannelCompressorEditor.h"

#include "Theme.h"

#include <cmath>

namespace djr
{

namespace
{
    constexpr float curveFloorDb = -60.0f;
    constexpr int padding = 10;
    constexpr int headerHeight = 22;
    constexpr int graphHeight = 92;
    constexpr int meterWidth = 14;

    juce::String describeDb(double db)
    {
        return (db > 0.05 ? "+" : "") + juce::String(db, 1) + " dB";
    }

    juce::String describeMs(double ms)
    {
        return ms < 10.0 ? juce::String(ms, 1) + " ms" : juce::String(juce::roundToInt(ms)) + " ms";
    }
}

juce::String ChannelCompressorEditor::describeRatio(double ratio)
{
    return juce::String(ratio, ratio < 10.0 && std::abs(ratio - std::round(ratio)) > 0.05 ? 1 : 0) + ":1";
}

ChannelCompressorEditor::ChannelCompressorEditor(ChannelCompressor& compressorToEdit, const juce::String& name, juce::Colour accentColour)
    : compressor(compressorToEdit), trackName(name), accent(accentColour),
      shownReductionDb(compressorToEdit.getGainReductionDb())
{
    using C = ChannelCompressor;

    thresholdKnob.setRange(C::minThresholdDb, C::maxThresholdDb, 0.1);
    thresholdKnob.setDoubleClickReturnValue(true, C::defaultThresholdDb);
    thresholdKnob.textFromValueFunction = [] (double value) { return describeDb(value); };

    ratioKnob.setRange(C::minRatio, C::maxRatio, 0.1);
    ratioKnob.setSkewFactorFromMidPoint(4.0);
    ratioKnob.setDoubleClickReturnValue(true, C::defaultRatio);
    ratioKnob.textFromValueFunction = [] (double value) { return describeRatio(value); };

    attackKnob.setRange(C::minAttackMs, C::maxAttackMs, 0.1);
    attackKnob.setSkewFactorFromMidPoint(10.0);
    attackKnob.setDoubleClickReturnValue(true, C::defaultAttackMs);
    attackKnob.textFromValueFunction = [] (double value) { return describeMs(value); };

    releaseKnob.setRange(C::minReleaseMs, C::maxReleaseMs, 1.0);
    releaseKnob.setSkewFactorFromMidPoint(120.0);
    releaseKnob.setDoubleClickReturnValue(true, C::defaultReleaseMs);
    releaseKnob.textFromValueFunction = [] (double value) { return describeMs(value); };

    makeupKnob.setRange(C::minMakeupDb, C::maxMakeupDb, 0.1);
    makeupKnob.setDoubleClickReturnValue(true, 0.0);
    makeupKnob.textFromValueFunction = [] (double value) { return describeDb(value); };

    for (auto* knob : { &thresholdKnob, &ratioKnob, &attackKnob, &releaseKnob, &makeupKnob })
    {
        knob->setPopupDisplayEnabled(true, true, this);
        knob->onValueChange = [this] { pushSettings(true); };
        addAndMakeVisible(knob);
    }

    onSwitch.addListener(this);
    resetButton.addListener(this);
    resetButton.setCornerSize(5.0f);
    addAndMakeVisible(onSwitch);
    addAndMakeVisible(resetButton);

    pullSettings();
    setSize(preferredWidth, preferredHeight);

    // The level is measured while this is open, even with the compressor
    // off, so the threshold can be set against what is coming in.
    compressor.setMetering(true);
    compressor.takeInputPeakDb();
    startTimerHz(24);
}

ChannelCompressorEditor::~ChannelCompressorEditor()
{
    compressor.setMetering(false);
    onSwitch.removeListener(this);
    resetButton.removeListener(this);
}

void ChannelCompressorEditor::pullSettings()
{
    const auto settings = compressor.getSettings();
    onSwitch.setToggleState(settings.enabled, juce::dontSendNotification);
    thresholdKnob.setValue(settings.thresholdDb, juce::dontSendNotification);
    ratioKnob.setValue(settings.ratio, juce::dontSendNotification);
    attackKnob.setValue(settings.attackMs, juce::dontSendNotification);
    releaseKnob.setValue(settings.releaseMs, juce::dontSendNotification);
    makeupKnob.setValue(settings.makeupDb, juce::dontSendNotification);
}

void ChannelCompressorEditor::pushSettings(bool fromKnob)
{
    if (fromKnob && ! onSwitch.getToggleState())
        onSwitch.setToggleState(true, juce::dontSendNotification);

    ChannelCompressor::Settings settings;
    settings.enabled = onSwitch.getToggleState();
    settings.thresholdDb = static_cast<float>(thresholdKnob.getValue());
    settings.ratio = static_cast<float>(ratioKnob.getValue());
    settings.attackMs = static_cast<float>(attackKnob.getValue());
    settings.releaseMs = static_cast<float>(releaseKnob.getValue());
    settings.makeupDb = static_cast<float>(makeupKnob.getValue());
    compressor.setSettings(settings);

    repaint();

    if (onChange)
        onChange();
}

void ChannelCompressorEditor::buttonClicked(juce::Button* button)
{
    if (button == &resetButton)
    {
        ChannelCompressor::Settings defaults;
        defaults.enabled = onSwitch.getToggleState();
        compressor.setSettings(defaults);
        pullSettings();
        pushSettings(false);
        return;
    }

    if (button == &onSwitch)
        pushSettings(false);
}

void ChannelCompressorEditor::timerCallback()
{
    // Only the meter and the dot move on their own; they alone are redrawn.
    const auto reduction = compressor.getGainReductionDb();

    if (std::abs(reduction - shownReductionDb) > 0.05f)
    {
        shownReductionDb = reduction;
        repaint(getMeterBounds().expanded(2, 14));
    }

    // Jumps up to a peak, falls back at about 36 dB a second: quick enough
    // to follow a drum, slow enough to see where each hit landed.
    constexpr float fallPerTick = 1.5f;
    const auto peak = compressor.takeInputPeakDb();
    const auto input = juce::jmax(peak, shownInputDb - fallPerTick);

    if (std::abs(input - shownInputDb) > 0.05f)
    {
        shownInputDb = input;
        repaint(getCurveBounds());
    }
}

juce::Rectangle<int> ChannelCompressorEditor::getCurveBounds() const
{
    auto area = getLocalBounds().reduced(padding).withTrimmedTop(headerHeight + 4).withHeight(graphHeight);
    area.removeFromRight(meterWidth + 8);
    return area;
}

juce::Rectangle<int> ChannelCompressorEditor::getMeterBounds() const
{
    const auto curve = getCurveBounds();
    return { curve.getRight() + 8, curve.getY(), meterWidth, curve.getHeight() - 12 };
}

void ChannelCompressorEditor::paint(juce::Graphics& g)
{
    g.fillAll(Theme::panel());

    auto header = getLocalBounds().reduced(padding).withHeight(headerHeight);
    g.setColour(accent);
    g.fillRoundedRectangle(header.removeFromLeft(3).withSizeKeepingCentre(3, 12).toFloat(), 1.5f);
    header.removeFromLeft(6);
    g.setColour(Theme::text());
    g.setFont(Theme::ui(12.0f, true));
    g.drawText("Comp - " + trackName, header, juce::Justification::centredLeft, true);

    const auto settings = compressor.getSettings();
    const auto curve = getCurveBounds();
    g.setColour(Theme::inset());
    g.fillRoundedRectangle(curve.toFloat(), 4.0f);
    const auto graph = curve.toFloat().reduced(3.0f);
    drawCurve(g, graph, settings, accent);

    // The level coming in right now, on the curve: left of the threshold
    // line nothing is being turned down, and attack and release do nothing.
    if (shownInputDb > curveFloorDb)
    {
        const auto dot = curvePoint(graph, settings, juce::jmin(0.0f, shownInputDb));
        g.setColour(accent.withAlpha(0.25f));
        g.drawVerticalLine(juce::roundToInt(dot.x), dot.y, graph.getBottom());
        g.setColour(Theme::text());
        g.fillEllipse(juce::Rectangle<float>(9.0f, 9.0f).withCentre(dot));
        g.setColour(settings.enabled ? accent : Theme::faintText());
        g.fillEllipse(juce::Rectangle<float>(6.0f, 6.0f).withCentre(dot));
    }

    // Gain reduction, filling down from the top as a console's GR meter does.
    const auto meter = getMeterBounds();
    g.setColour(Theme::inset());
    g.fillRoundedRectangle(meter.toFloat(), 3.0f);

    const auto proportion = juce::jlimit(0.0f, 1.0f, shownReductionDb / meterRangeDb);

    if (proportion > 0.0f)
    {
        g.setColour(accent.withAlpha(settings.enabled ? 0.85f : 0.35f));
        g.fillRoundedRectangle(meter.toFloat().reduced(2.0f).withHeight((meter.getHeight() - 4) * proportion), 2.0f);
    }

    g.setFont(Theme::mono(9.0f));
    g.setColour(Theme::textSoft());
    g.drawText(shownReductionDb >= 0.05f ? "-" + juce::String(shownReductionDb, 1) : "GR",
               meter.withY(meter.getBottom()).withHeight(12).expanded(6, 0), juce::Justification::centred, false);

    // Values under the knobs: a knob's angle alone does not say "4:1".
    g.setFont(Theme::mono(9.0f));
    g.setColour(Theme::textSoft());

    for (auto* knob : { &thresholdKnob, &ratioKnob, &attackKnob, &releaseKnob, &makeupKnob })
        g.drawText(knob->getTextFromValue(knob->getValue()),
                   knob->getBounds().withY(knob->getBottom()).withHeight(12).expanded(4, 0),
                   juce::Justification::centred, false);
}

void ChannelCompressorEditor::resized()
{
    auto header = getLocalBounds().reduced(padding).withHeight(headerHeight);
    resetButton.setBounds(header.removeFromRight(resetButton.getPreferredWidth()).withSizeKeepingCentre(resetButton.getPreferredWidth(), 20));
    header.removeFromRight(8);
    onSwitch.setBounds(header.removeFromRight(36).withSizeKeepingCentre(36, 18));

    auto knobRow = getLocalBounds().reduced(padding);
    knobRow.removeFromTop(getCurveBounds().getBottom() - padding + 6);
    knobRow = knobRow.withHeight(Knob::preferredSize);

    const auto width = knobRow.getWidth() / 5;

    for (auto* knob : { &thresholdKnob, &ratioKnob, &attackKnob, &releaseKnob, &makeupKnob })
        knob->setBounds(knobRow.removeFromLeft(width).withSizeKeepingCentre(Knob::preferredSize, Knob::preferredSize));
}

juce::Point<float> ChannelCompressorEditor::curvePoint(juce::Rectangle<float> area,
                                                      const ChannelCompressor::Settings& settings,
                                                      float inputDb)
{
    const auto across = (juce::jlimit(curveFloorDb, 0.0f, inputDb) - curveFloorDb) / -curveFloorDb;
    const auto outputDb = inputDb - ChannelCompressor::staticReductionDb(settings, inputDb) + settings.makeupDb;
    const auto up = (juce::jlimit(curveFloorDb, 0.0f, outputDb) - curveFloorDb) / -curveFloorDb;
    return { area.getX() + area.getWidth() * across, area.getBottom() - area.getHeight() * up };
}

void ChannelCompressorEditor::drawCurve(juce::Graphics& g,
                                        juce::Rectangle<float> area,
                                        const ChannelCompressor::Settings& settings,
                                        juce::Colour colour)
{
    if (area.isEmpty())
        return;

    const auto xFor = [area] (float db) { return area.getX() + area.getWidth() * (db - curveFloorDb) / -curveFloorDb; };
    const auto yFor = [area] (float db)
    {
        return area.getBottom() - area.getHeight() * (juce::jlimit(curveFloorDb, 0.0f, db) - curveFloorDb) / -curveFloorDb;
    };

    g.setColour(Theme::outline().withAlpha(0.6f));

    for (const auto db : { -48.0f, -36.0f, -24.0f, -12.0f })
    {
        g.drawVerticalLine(juce::roundToInt(xFor(db)), area.getY(), area.getBottom());
        g.drawHorizontalLine(juce::roundToInt(yFor(db)), area.getX(), area.getRight());
    }

    g.setColour(Theme::outlineStrong().withAlpha(0.5f));
    g.drawLine(area.getX(), area.getBottom(), area.getRight(), area.getY(), 1.0f);

    // The threshold, so the knee has something to be read against.
    g.setColour(colour.withAlpha(0.35f));
    g.drawVerticalLine(juce::roundToInt(xFor(settings.thresholdDb)), area.getY(), area.getBottom());

    juce::Path path;
    const auto steps = juce::jmax(16, juce::roundToInt(area.getWidth() / 2.0f));

    for (int i = 0; i <= steps; ++i)
    {
        const auto inputDb = curveFloorDb + -curveFloorDb * static_cast<float>(i) / static_cast<float>(steps);
        const auto point = curvePoint(area, settings, inputDb);

        if (i == 0)
            path.startNewSubPath(point);
        else
            path.lineTo(point);
    }

    g.setColour(settings.enabled ? colour : Theme::faintText());
    g.strokePath(path, juce::PathStrokeType(settings.enabled ? 1.5f : 1.0f));
}

} // namespace djr
