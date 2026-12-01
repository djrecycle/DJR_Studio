#include "SynthEditor.h"

#include "Icons.h"
#include "ParameterKnob.h"
#include "Theme.h"
#include "UiControls.h"

#include "plugins/SynthProcessor.h"

#include <array>
#include <cmath>
#include <complex>

namespace djr
{

namespace
{
    using namespace synth;

    constexpr int panelWidth = 940;
    constexpr int panelHeight = 582;
    constexpr int margin = 8;
    constexpr int gap = 6;
    constexpr int headerHeight = 58;
    constexpr int topRowHeight = 184;
    constexpr int middleRowHeight = 164;
    constexpr int bottomRowHeight = 88;
    constexpr int titleHeight = 20;
    constexpr int dialSize = 42;
    constexpr int captionHeight = 14;
    constexpr int knobHeight = dialSize + captionHeight;
    constexpr int stripHeight = 18;

    juce::Colour masterColour() { return Theme::accent(); }
    juce::Colour voiceColour() { return Theme::textSoft(); }

    /** The recessed glass every small display sits in, with its grid. */
    void drawScreen(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour)
    {
        g.setColour(Theme::meterTrack().darker(0.25f));
        g.fillRoundedRectangle(area, 4.0f);

        g.setColour(colour.withAlpha(0.07f));

        for (int i = 1; i < 8; ++i)
            g.fillRect(area.getX() + area.getWidth() * static_cast<float>(i) / 8.0f, area.getY() + 2.0f,
                       1.0f, area.getHeight() - 4.0f);

        for (int i = 1; i < 4; ++i)
            g.fillRect(area.getX() + 2.0f, area.getY() + area.getHeight() * static_cast<float>(i) / 4.0f,
                       area.getWidth() - 4.0f, 1.0f);

        g.setColour(colour.withAlpha(0.28f));
        g.drawRoundedRectangle(area.reduced(0.5f), 4.0f, 1.0f);
    }

    /** A lit trace: a wide faint stroke under a thin bright one. */
    void drawTrace(juce::Graphics& g, const juce::Path& path, juce::Colour colour)
    {
        g.setColour(colour.withAlpha(0.18f));
        g.strokePath(path, juce::PathStrokeType(4.5f, juce::PathStrokeType::curved));
        g.setColour(colour);
        g.strokePath(path, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved));
    }

    void fillUnder(juce::Graphics& g, juce::Path path, juce::Rectangle<float> area, float baseline, juce::Colour colour)
    {
        const auto end = path.getCurrentPosition();
        path.lineTo(end.x, baseline);
        path.lineTo(path.getBounds().getX(), baseline);
        path.closeSubPath();
        g.setGradientFill(juce::ColourGradient(colour.withAlpha(0.28f), 0.0f, area.getY(),
                                               colour.withAlpha(0.02f), 0.0f, area.getBottom(), false));
        g.fillPath(path);
    }

    /** One cycle's worth of a waveform's shape, -1 to 1. */
    float shapeOfWave(Wave wave, float phase, float width)
    {
        phase -= std::floor(phase);

        switch (wave)
        {
            case Wave::sine:     return std::sin(phase * juce::MathConstants<float>::twoPi);
            case Wave::triangle: return 1.0f - 4.0f * std::abs(phase - std::floor(phase + 0.25f) - 0.25f);
            case Wave::saw:      return 2.0f * phase - 1.0f;
            case Wave::pulse:    return phase < width ? 1.0f : -1.0f;
        }

        return 0.0f;
    }

    float shapeOfLfo(LfoShape shape, float phase)
    {
        switch (shape)
        {
            case LfoShape::sine:     return shapeOfWave(Wave::sine, phase, 0.5f);
            case LfoShape::triangle: return shapeOfWave(Wave::triangle, phase, 0.5f);
            case LfoShape::saw:      return shapeOfWave(Wave::saw, phase, 0.5f);
            case LfoShape::square:   return shapeOfWave(Wave::pulse, phase, 0.5f);
            case LfoShape::random:
            {
                // Not the real sequence, only what one looks like.
                constexpr float steps[] = { 0.3f, -0.7f, 0.85f, -0.2f, 0.55f, -0.95f, 0.1f, 0.7f };
                return steps[static_cast<int>(phase * 4.0f) & 7];
            }
        }

        return 0.0f;
    }

    template <typename Shape>
    juce::Path traceOf(juce::Rectangle<float> area, Shape&& shape)
    {
        juce::Path path;
        const auto steps = juce::jmax(2, juce::roundToInt(area.getWidth() * 2.0f));

        for (int i = 0; i <= steps; ++i)
        {
            const auto x = static_cast<float>(i) / static_cast<float>(steps);
            const juce::Point<float> point { area.getX() + x * area.getWidth(),
                                             area.getCentreY() - shape(x) * area.getHeight() * 0.5f };

            if (i == 0)
                path.startNewSubPath(point);
            else
                path.lineTo(point);
        }

        return path;
    }

    //==========================================================================
    /** A knob with its name under it, which turns into the value while the
        pointer is on it.
    */
    class KnobControl final : public SynthEditor::Control
    {
    public:
        KnobControl(Parameter& parameterToControl, int index, const juce::String& captionText, juce::Colour (*colourToUse)())
            : parameter(parameterToControl), paramIndex(index), caption(captionText), colour(colourToUse),
              dial(parameterToControl.getNumSteps(), getParamInfo(index).minimum < 0.0f
                                                         && getParamInfo(index).unit != ParamInfo::Unit::decibels)
        {
            dial.setDoubleClickReturnValue(true, parameter.getDefaultValue());
            dial.onDragStart = [this] { dragging = true; parameter.beginChangeGesture(); repaint(); };
            dial.onDragEnd = [this] { dragging = false; parameter.endChangeGesture(); repaint(); };
            dial.onValueChange = [this] { moved(); };
            dial.setTooltip(TRANS(getParamInfo(index).name));
            dial.addMouseListener(this, false);
            addAndMakeVisible(dial);
            refresh();
        }

        ~KnobControl() override { dial.removeMouseListener(this); }

        void refresh() override
        {
            const auto value = parameter.getValue();

            if (juce::exactlyEqual(value, shown))
                return;

            shown = value;

            if (! dragging)
                dial.setValue(value, juce::dontSendNotification);

            if (showsValue())
                repaint();
        }

        void mouseEnter(const juce::MouseEvent&) override { repaint(); }
        void mouseExit(const juce::MouseEvent&) override { repaint(); }

        void paint(juce::Graphics& g) override
        {
            // Here rather than once, so a theme change reaches the dial too.
            dial.setAccent(colour());

            const auto area = getLocalBounds().removeFromBottom(captionHeight);

            if (showsValue())
            {
                g.setColour(colour());
                g.setFont(Theme::mono(11.0f));
                g.drawText(describeValue(paramIndex, parameter.get()), area.expanded(4, 0), juce::Justification::centred, false);
                return;
            }

            g.setColour(Theme::mutedText());
            g.setFont(Theme::caps(9.5f));
            g.drawText(caption, area.expanded(4, 0), juce::Justification::centred, false);
        }

        void resized() override
        {
            auto area = getLocalBounds();
            area.removeFromBottom(captionHeight);
            const auto side = juce::jmin(area.getWidth(), area.getHeight());
            dial.setBounds(area.withSizeKeepingCentre(side, side));
        }

    private:
        bool showsValue() const { return dragging || dial.isMouseOver(); }

        void moved()
        {
            const auto value = static_cast<float>(dial.getValue());

            if (juce::approximatelyEqual(parameter.getValue(), value))
                return;

            if (! dragging)
                parameter.beginChangeGesture();

            parameter.setValueNotifyingHost(value);

            if (! dragging)
                parameter.endChangeGesture();

            shown = parameter.getValue();
            repaint();
        }

        Parameter& parameter;
        const int paramIndex;
        const juce::String caption;
        juce::Colour (*colour)();
        ParameterKnob dial;
        float shown = -1.0f;
        bool dragging = false;
    };

    //==========================================================================
    /** A row of keys, one per choice, the chosen one lit. Waveforms are drawn
        rather than named.
    */
    class ChoiceStrip final : public SynthEditor::Control,
                              public juce::SettableTooltipClient
    {
    public:
        enum class Look { text, oscillator, lfo };

        ChoiceStrip(Parameter& parameterToControl, int index, Look lookToUse, juce::Colour (*colourToUse)())
            : parameter(parameterToControl), look(lookToUse), colour(colourToUse),
              names(juce::StringArray::fromTokens(getParamInfo(index).choices, "|", ""))
        {
            setTooltip(TRANS(getParamInfo(index).name));
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
            refresh();
        }

        void refresh() override
        {
            const auto current = juce::roundToInt(parameter.get());

            if (current == shown)
                return;

            shown = current;
            repaint();
        }

        void paint(juce::Graphics& g) override
        {
            const auto area = getLocalBounds().toFloat();
            g.setColour(Theme::meterTrack());
            g.fillRoundedRectangle(area, 4.0f);

            for (int i = 0; i < names.size(); ++i)
            {
                const auto key = keyBounds(i).reduced(1.0f);
                const auto chosen = i == shown;

                if (chosen || i == hovered)
                {
                    g.setColour(chosen ? colour().withAlpha(0.28f) : Theme::controlHover().withAlpha(0.6f));
                    g.fillRoundedRectangle(key, 3.0f);
                }

                if (chosen)
                {
                    g.setColour(colour().withAlpha(0.8f));
                    g.drawRoundedRectangle(key.reduced(0.5f), 3.0f, 1.0f);
                }

                g.setColour(chosen ? colour().brighter(0.3f) : Theme::mutedText());

                if (look == Look::text)
                {
                    g.setFont(Theme::caps(9.0f));
                    g.drawText(names[i], key, juce::Justification::centred, false);
                    continue;
                }

                const auto icon = key.withSizeKeepingCentre(16.0f, key.getHeight() - 8.0f);
                g.strokePath(traceOf(icon, [this, i] (float x)
                             {
                                 return look == Look::oscillator ? shapeOfWave(static_cast<Wave>(i), x * 0.999f, 0.5f)
                                                                 : shapeOfLfo(static_cast<LfoShape>(i), x * 0.999f);
                             }), juce::PathStrokeType(1.3f));
            }
        }

        void mouseMove(const juce::MouseEvent& event) override { setHovered(keyAt(event.position)); }
        void mouseExit(const juce::MouseEvent&) override { setHovered(-1); }

        void mouseDown(const juce::MouseEvent& event) override
        {
            const auto index = keyAt(event.position);

            if (index < 0 || index == shown)
                return;

            parameter.beginChangeGesture();
            parameter.setValueNotifyingHost(static_cast<float>(index) / static_cast<float>(names.size() - 1));
            parameter.endChangeGesture();
            refresh();
        }

    private:
        juce::Rectangle<float> keyBounds(int index) const
        {
            const auto width = static_cast<float>(getWidth()) / static_cast<float>(names.size());
            return { static_cast<float>(index) * width, 0.0f, width, static_cast<float>(getHeight()) };
        }

        int keyAt(juce::Point<float> position) const
        {
            for (int i = 0; i < names.size(); ++i)
                if (keyBounds(i).contains(position))
                    return i;

            return -1;
        }

        void setHovered(int index)
        {
            if (hovered == index)
                return;

            hovered = index;
            repaint();
        }

        Parameter& parameter;
        const Look look;
        juce::Colour (*colour)();
        const juce::StringArray names;
        int shown = -1, hovered = -1;
    };

    //==========================================================================
    /** A choice with too many names for a strip: shows the one, lists the rest. */
    class ChoiceMenu final : public SynthEditor::Control,
                             public juce::SettableTooltipClient
    {
    public:
        ChoiceMenu(Parameter& parameterToControl, int index, juce::Colour (*colourToUse)())
            : parameter(parameterToControl), colour(colourToUse),
              names(juce::StringArray::fromTokens(getParamInfo(index).choices, "|", ""))
        {
            setTooltip(TRANS(getParamInfo(index).name));
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
            setRepaintsOnMouseActivity(true);
            refresh();
        }

        void refresh() override
        {
            const auto current = juce::roundToInt(parameter.get());

            if (current == shown)
                return;

            shown = current;
            repaint();
        }

        void paint(juce::Graphics& g) override
        {
            auto area = getLocalBounds();
            g.setColour(isMouseOver() ? Theme::controlHover() : Theme::meterTrack());
            g.fillRoundedRectangle(area.toFloat(), 4.0f);
            g.setColour(colour().withAlpha(0.35f));
            g.drawRoundedRectangle(area.toFloat().reduced(0.5f), 4.0f, 1.0f);

            g.setColour(Theme::mutedText());
            Icons::draw(g, Icon::caretDown, area.removeFromRight(16).withSizeKeepingCentre(7, 7).toFloat());
            g.setColour(colour().brighter(0.2f));
            g.setFont(Theme::caps(9.5f));
            g.drawText(juce::String::fromUTF8("\xe2\x86\x92 ") + names[shown], area.withTrimmedLeft(7),
                       juce::Justification::centredLeft, false);
        }

        void mouseDown(const juce::MouseEvent&) override
        {
            juce::PopupMenu menu;

            for (int i = 0; i < names.size(); ++i)
                menu.addItem(i + 1, TRANS(names[i]), true, i == shown);

            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
                [safe = juce::Component::SafePointer<ChoiceMenu>(this)] (int result)
                {
                    if (safe == nullptr || result <= 0)
                        return;

                    safe->parameter.beginChangeGesture();
                    safe->parameter.setValueNotifyingHost(static_cast<float>(result - 1)
                                                          / static_cast<float>(safe->names.size() - 1));
                    safe->parameter.endChangeGesture();
                    safe->refresh();
                });
        }

    private:
        Parameter& parameter;
        juce::Colour (*colour)();
        const juce::StringArray names;
        int shown = -1;
    };

    //==========================================================================
    /** A display drawn from some of the parameters, redrawn when one moves. */
    class Screen : public SynthEditor::Control
    {
    public:
        Screen(SynthProcessor& processor, int firstParameter, int lastParameter, juce::Colour (*colourToUse)())
            : synthProcessor(processor), first(firstParameter), last(lastParameter), colour(colourToUse)
        {
            shown.fill(-1.0e9f);
        }

        void refresh() override
        {
            auto changed = false;

            for (int i = first; i <= last; ++i)
            {
                const auto value = valueOf(i);
                auto& before = shown[static_cast<size_t>(i)];
                changed = changed || ! juce::exactlyEqual(before, value);
                before = value;
            }

            if (changed)
                repaint();
        }

        void paint(juce::Graphics& g) override
        {
            const auto area = getLocalBounds().toFloat();
            drawScreen(g, area, colour());
            g.reduceClipRegion(getLocalBounds().reduced(1));
            drawContent(g, area.reduced(6.0f, 7.0f));
        }

    protected:
        virtual void drawContent(juce::Graphics& g, juce::Rectangle<float> area) = 0;
        float valueOf(int index) const { return synthProcessor.getParam(index).get(); }

        SynthProcessor& synthProcessor;
        const int first, last;
        juce::Colour (*colour)();

    private:
        std::array<float, numParams> shown {};
    };

    class WaveScreen final : public Screen
    {
    public:
        using Screen::Screen;

    private:
        void drawContent(juce::Graphics& g, juce::Rectangle<float> area) override
        {
            const auto wave = static_cast<Wave>(juce::roundToInt(valueOf(first)));
            const auto width = valueOf(first + 4);
            // As tall as it is loud, but never so quiet the shape cannot be read.
            const auto level = 0.25f + 0.7f * valueOf(first + 5);
            const auto path = traceOf(area, [=] (float x) { return level * shapeOfWave(wave, x * 1.999f, width); });
            const auto lit = valueOf(first + 5) > 0.0f ? colour() : Theme::mutedText().withAlpha(0.5f);
            fillUnder(g, path, area, area.getCentreY(), lit);
            drawTrace(g, path, lit);
        }
    };

    class EnvelopeScreen final : public Screen
    {
    public:
        using Screen::Screen;

    private:
        void drawContent(juce::Graphics& g, juce::Rectangle<float> area) override
        {
            // Each stage as long as its knob is turned, not as its seconds: a
            // 2 ms attack beside an 8 s release would be all release.
            const auto travel = [this] (int offset) { return synthProcessor.getParam(first + offset).getValue(); };
            const auto sustain = valueOf(first + 2);
            const auto quarter = area.getWidth() / 3.6f;
            const auto curveTo = [] (juce::Path& path, juce::Point<float> to)
            {
                const auto from = path.getCurrentPosition();
                path.quadraticTo(from.x + (to.x - from.x) * 0.28f, from.y + (to.y - from.y) * 0.8f, to.x, to.y);
            };

            juce::Path path;
            auto x = area.getX();
            path.startNewSubPath(x, area.getBottom());
            x += juce::jmax(2.0f, travel(0) * quarter);
            curveTo(path, { x, area.getY() });
            const juce::Point<float> peak { x, area.getY() };
            x += juce::jmax(2.0f, travel(1) * quarter);
            const juce::Point<float> knee { x, area.getBottom() - sustain * area.getHeight() };
            curveTo(path, knee);
            x += quarter * 0.6f;
            const juce::Point<float> holdEnd { x, knee.y };
            path.lineTo(holdEnd);
            x += juce::jmax(2.0f, travel(3) * quarter);
            curveTo(path, { x, area.getBottom() });

            fillUnder(g, path, area, area.getBottom(), colour());
            drawTrace(g, path, colour());

            for (const auto& point : { peak, knee, holdEnd })
            {
                g.setColour(Theme::text());
                g.fillEllipse(juce::Rectangle<float>(4.0f, 4.0f).withCentre(point));
            }
        }
    };

    /** The filter's response. Dragging on it moves cutoff and resonance. */
    class FilterScreen final : public Screen
    {
    public:
        FilterScreen(SynthProcessor& processor, juce::Colour (*colourToUse)())
            : Screen(processor, synth::filterType, synth::filterResonance, colourToUse)
        {
            setMouseCursor(juce::MouseCursor::UpDownLeftRightResizeCursor);
        }

        void mouseDown(const juce::MouseEvent& event) override
        {
            for (const auto index : { filterCutoff, filterResonance })
                synthProcessor.getParam(index).beginChangeGesture();

            mouseDrag(event);
        }

        void mouseDrag(const juce::MouseEvent& event) override
        {
            const auto area = plotArea();
            const auto x = juce::jlimit(0.0f, 1.0f, (event.position.x - area.getX()) / area.getWidth());
            const auto y = juce::jlimit(0.0f, 1.0f, (area.getBottom() - event.position.y) / area.getHeight());

            synthProcessor.getParam(filterCutoff).setValueNotifyingHost(toNormalised(filterCutoff, frequencyAt(x)));
            synthProcessor.getParam(filterResonance).setValueNotifyingHost(y);
            refresh();
        }

        void mouseUp(const juce::MouseEvent&) override
        {
            for (const auto index : { filterCutoff, filterResonance })
                synthProcessor.getParam(index).endChangeGesture();
        }

    private:
        juce::Rectangle<float> plotArea() const { return getLocalBounds().toFloat().reduced(6.0f, 7.0f); }
        static float frequencyAt(float x) { return 20.0f * std::pow(1000.0f, x); }
        static float positionOf(float frequency) { return std::log10(frequency / 20.0f) / 3.0f; }

        void drawContent(juce::Graphics& g, juce::Rectangle<float> area) override
        {
            const auto kind = static_cast<FilterKind>(juce::roundToInt(valueOf(synth::filterType)));
            const auto cutoff = valueOf(filterCutoff);
            const auto peakK = std::pow(0.04f, valueOf(filterResonance));

            const auto response = [=] (float x)
            {
                const auto w = frequencyAt(x) / cutoff;
                const auto k1 = kind == FilterKind::low24 ? 1.848f : 1.414f * peakK;
                const auto magnitude = [w] (float k) { return std::abs(std::complex<float>(1.0f - w * w, k * w)); };
                auto gain = 1.0f / magnitude(k1);

                switch (kind)
                {
                    case FilterKind::low24: gain /= magnitude(0.765f * peakK); break;
                    case FilterKind::low12: break;
                    case FilterKind::band:  gain *= k1 * w; break;
                    case FilterKind::high:  gain *= w * w; break;
                }

                // -42 dB to +30 dB, with the pass band a little above the middle.
                const auto db = juce::jlimit(-60.0f, 30.0f, juce::Decibels::gainToDecibels(gain, -60.0f));
                return (db + 6.0f) / 36.0f;
            };

            const auto path = traceOf(area, response);
            fillUnder(g, path, area, area.getBottom() + 8.0f, colour());
            drawTrace(g, path, colour());

            const auto handleX = juce::jlimit(0.0f, 1.0f, positionOf(cutoff));
            const juce::Point<float> handle { area.getX() + handleX * area.getWidth(),
                                              area.getBottom() - valueOf(filterResonance) * area.getHeight() };
            g.setColour(Theme::text().withAlpha(0.15f));
            g.fillRect(handle.x - 0.5f, area.getY(), 1.0f, area.getHeight());
            g.setColour(Theme::text());
            g.drawEllipse(juce::Rectangle<float>(8.0f, 8.0f).withCentre(handle), 1.4f);
        }
    };

    /** An LFO's shape, with a light riding it at where it really is. */
    class LfoScreen final : public Screen
    {
    public:
        LfoScreen(SynthProcessor& processor, int firstParameter, int lfoIndex, juce::Colour (*colourToUse)())
            : Screen(processor, firstParameter, firstParameter + 2, colourToUse), index(lfoIndex) {}

        void refresh() override
        {
            Screen::refresh();

            // Only while it does something: a still panel should cost nothing.
            const auto now = std::abs(valueOf(first + 2)) > 0.0f ? synthProcessor.getLfoValue(index) : 0.0f;

            if (juce::exactlyEqual(now, light))
                return;

            light = now;
            repaint();
        }

    private:
        void drawContent(juce::Graphics& g, juce::Rectangle<float> area) override
        {
            const auto shape = static_cast<LfoShape>(juce::roundToInt(valueOf(first)));
            const auto amount = valueOf(first + 2);
            const auto active = std::abs(amount) > 0.0f;
            const auto depth = 0.25f + 0.7f * std::abs(amount);
            const auto lit = active ? colour() : Theme::mutedText().withAlpha(0.5f);
            auto plot = area;
            const auto lamp = plot.removeFromRight(10.0f);

            drawTrace(g, traceOf(plot, [=] (float x) { return depth * shapeOfLfo(shape, x * 1.999f); }), lit);

            g.setColour(lit.withAlpha(0.2f));
            g.fillRect(lamp.getCentreX() - 0.5f, area.getY(), 1.0f, area.getHeight());

            if (! active)
                return;

            const juce::Point<float> dot { lamp.getCentreX(), area.getCentreY() - light * depth * area.getHeight() * 0.5f };
            g.setColour(lit.withAlpha(0.3f));
            g.fillEllipse(juce::Rectangle<float>(9.0f, 9.0f).withCentre(dot));
            g.setColour(Theme::text());
            g.fillEllipse(juce::Rectangle<float>(4.5f, 4.5f).withCentre(dot));
        }

        const int index;
        float light = 0.0f;
    };
}

//==============================================================================
/** Previous, the name with its category, next, and save. */
class SynthEditor::PresetBar final : public juce::Component
{
public:
    explicit PresetBar(SynthProcessor& processor) : synthProcessor(processor)
    {
        previous.onClick = [this] { synthProcessor.stepPreset(-1); refresh(); };
        next.onClick = [this] { synthProcessor.stepPreset(1); refresh(); };
        name.onClick = [this] { showMenu(); };
        save.onClick = [this] { beginNaming(); };

        for (auto* child : std::initializer_list<juce::Component*> { &previous, &next, &name, &save })
            addAndMakeVisible(child);

        nameEditor.setFont(Theme::ui(16.0f, true));
        nameEditor.setJustification(juce::Justification::centred);
        nameEditor.setColour(juce::TextEditor::backgroundColourId, Theme::meterTrack());
        nameEditor.setColour(juce::TextEditor::textColourId, Theme::text());
        nameEditor.setColour(juce::TextEditor::outlineColourId, Theme::accent());
        nameEditor.setColour(juce::TextEditor::focusedOutlineColourId, Theme::accent());
        nameEditor.onReturnKey = [this] { finishNaming(true); };
        nameEditor.onEscapeKey = [this] { finishNaming(false); };
        addChildComponent(nameEditor);
        refresh();
    }

    void refresh()
    {
        const auto index = synthProcessor.getCurrentPreset();
        const auto& presets = synthProcessor.getPresets();
        auto title = synthProcessor.getPresetName();
        const auto category = juce::isPositiveAndBelow(index, static_cast<int>(presets.size()))
            ? presets[static_cast<size_t>(index)].category : juce::String();

        if (title.isEmpty())
            title = TRANS("Untitled");

        if (synthProcessor.isPresetModified())
            title << " *";

        if (title == shownTitle && category == shownCategory)
            return;

        shownTitle = title;
        shownCategory = category;
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        const auto box = name.getBounds();
        g.setColour(Theme::meterTrack().darker(0.25f));
        g.fillRoundedRectangle(box.toFloat(), 5.0f);
        g.setColour(Theme::accent().withAlpha(name.isMouseOver() ? 0.7f : 0.35f));
        g.drawRoundedRectangle(box.toFloat().reduced(0.5f), 5.0f, 1.0f);

        auto inside = box.reduced(10, 3);
        g.setColour(Theme::mutedText());
        g.setFont(Theme::caps(8.5f));
        g.drawText(shownCategory.toUpperCase(), inside.removeFromTop(11), juce::Justification::centred, false);
        g.setColour(Theme::text());
        g.setFont(Theme::ui(16.0f, true));
        g.drawText(shownTitle, inside, juce::Justification::centred, true);
        g.setColour(Theme::mutedText());
        Icons::draw(g, Icon::caretDown, box.withTrimmedLeft(box.getWidth() - 20).withSizeKeepingCentre(8, 8).toFloat());
    }

    void resized() override
    {
        auto area = getLocalBounds();
        save.setBounds(area.removeFromRight(58).withSizeKeepingCentre(58, 24));
        area.removeFromRight(6);
        previous.setBounds(area.removeFromLeft(26).withSizeKeepingCentre(26, 26));
        next.setBounds(area.removeFromRight(26).withSizeKeepingCentre(26, 26));
        name.setBounds(area.reduced(4, 0));
        nameEditor.setBounds(name.getBounds());
    }

private:
    static constexpr int presetBase = 1000;
    static constexpr int deleteItem = 1;

    void showMenu()
    {
        const auto& presets = synthProcessor.getPresets();
        const auto current = synthProcessor.getCurrentPreset();
        juce::PopupMenu menu, group;
        juce::String category;
        auto holdsCurrent = false;

        const auto flush = [&]
        {
            if (group.getNumItems() > 0)
                menu.addSubMenu(TRANS(category), group, true, nullptr, holdsCurrent);

            group = {};
            holdsCurrent = false;
        };

        for (size_t i = 0; i < presets.size(); ++i)
        {
            if (presets[i].category != category)
            {
                flush();
                category = presets[i].category;
            }

            const auto isCurrent = static_cast<int>(i) == current;
            holdsCurrent = holdsCurrent || isCurrent;
            group.addItem(presetBase + static_cast<int>(i), presets[i].name, true, isCurrent);
        }

        flush();

        const auto canDelete = juce::isPositiveAndBelow(current, static_cast<int>(presets.size()))
                            && ! presets[static_cast<size_t>(current)].isFactory();

        if (canDelete)
        {
            menu.addSeparator();
            menu.addItem(deleteItem, TRANS("Move this preset to the trash"));
        }

        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&name)
                                                     .withMinimumWidth(name.getWidth()),
            [safe = juce::Component::SafePointer<PresetBar>(this), current] (int result)
            {
                if (safe == nullptr || result == 0)
                    return;

                if (result == deleteItem)
                    safe->synthProcessor.deletePreset(current);
                else
                    safe->synthProcessor.loadPreset(result - presetBase);

                safe->refresh();
            });
    }

    void beginNaming()
    {
        if (nameEditor.isVisible())
        {
            finishNaming(true);
            return;
        }

        nameEditor.setText(synthProcessor.getPresetName(), false);
        nameEditor.setVisible(true);
        nameEditor.toFront(false);
        nameEditor.grabKeyboardFocus();
        nameEditor.selectAll();
    }

    void finishNaming(bool keep)
    {
        if (keep && nameEditor.getText().trim().isNotEmpty()
            && ! synthProcessor.savePreset(nameEditor.getText()))
        {
            // Stays open, in red: what was typed cannot be a file name, belongs
            // to another preset, or the folder cannot be written to.
            nameEditor.setColour(juce::TextEditor::focusedOutlineColourId, Theme::pink());
            nameEditor.repaint();
            return;
        }

        nameEditor.setColour(juce::TextEditor::focusedOutlineColourId, Theme::accent());
        nameEditor.setVisible(false);
        refresh();
    }

    SynthProcessor& synthProcessor;
    IconChipButton previous { "Previous preset", Icon::chevronLeft };
    IconChipButton next { "Next preset", Icon::chevronRight };
    HitAreaButton name { "Presets" };
    PillButton save { TRANS("Save") };
    juce::TextEditor nameEditor;
    juce::String shownTitle, shownCategory;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PresetBar)
};

//==============================================================================
/** The output as it is heard, held still by starting at a rising edge. */
class SynthEditor::Scope final : public juce::Component
{
public:
    explicit Scope(SynthProcessor& processor) : synthProcessor(processor)
    {
        setInterceptsMouseClicks(false, false);
    }

    void refresh()
    {
        synthProcessor.readScope(samples);
        const auto wasQuiet = quiet;
        quiet = true;

        for (const auto value : samples)
            if (std::abs(value) > 0.0005f)
            {
                quiet = false;
                break;
            }

        if (! quiet || ! wasQuiet)
            repaint();
    }

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        drawScreen(g, area, Theme::accent());

        const auto plot = area.reduced(5.0f, 5.0f);
        constexpr auto window = SynthProcessor::scopeSize / 2;
        auto start = 0;

        for (int i = 1; i < SynthProcessor::scopeSize - window; ++i)
        {
            if (samples[static_cast<size_t>(i - 1)] < 0.0f && samples[static_cast<size_t>(i)] >= 0.0f)
            {
                start = i;
                break;
            }
        }

        // Scaled to fit what is playing, within reason: a soft pad should be as
        // readable as a lead, but silence should look like silence.
        auto peak = 0.12f;

        for (const auto value : samples)
            peak = juce::jmax(peak, std::abs(value));

        const auto path = traceOf(plot, [&] (float x)
        {
            const auto index = start + static_cast<int>(x * static_cast<float>(window - 1));
            return samples[static_cast<size_t>(index)] / peak;
        });

        drawTrace(g, path, quiet ? Theme::accent().withAlpha(0.35f) : Theme::accent());
    }

private:
    SynthProcessor& synthProcessor;
    std::array<float, SynthProcessor::scopeSize> samples {};
    bool quiet = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Scope)
};

//==============================================================================
/** Five octaves to try a sound on. Lower down the key is louder; whatever is
    playing from anywhere else lights up too.
*/
class SynthEditor::Keys final : public juce::Component
{
public:
    static constexpr int firstNote = 36;
    static constexpr int lastNote = 96;

    explicit Keys(SynthProcessor& processor) : synthProcessor(processor) {}

    ~Keys() override { playNote(-1, 0.0f); }

    void refresh()
    {
        for (int note = firstNote; note <= lastNote; ++note)
        {
            const auto held = synthProcessor.isNoteHeld(note);
            auto& before = shown[static_cast<size_t>(note)];

            if (held == before)
                continue;

            before = held;
            repaint(keyBounds(note).getSmallestIntegerContainer().expanded(1));
        }
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(Theme::meterTrack());

        for (const auto black : { false, true })
        {
            for (int note = firstNote; note <= lastNote; ++note)
            {
                if (juce::MidiMessage::isMidiNoteBlack(note) != black)
                    continue;

                const auto held = shown[static_cast<size_t>(note)];
                const auto key = keyBounds(note).reduced(black ? 0.0f : 0.5f, 0.0f);
                auto top = black ? Theme::control() : juce::Colour::fromString("ffd5dce6");
                auto bottom = black ? Theme::meterTrack().darker(0.3f) : juce::Colour::fromString("ff9aa5b8");

                if (held)
                {
                    top = black ? Theme::accent().darker(0.35f) : Theme::accent().brighter(0.3f);
                    bottom = Theme::accent().darker(black ? 0.6f : 0.1f);
                }

                g.setGradientFill(juce::ColourGradient(top, 0.0f, key.getY(), bottom, 0.0f, key.getBottom(), false));
                g.fillRoundedRectangle(key.withTrimmedTop(-4.0f), 3.0f);

                if (! black && note % 12 == 0)
                {
                    g.setColour(juce::Colour::fromString("ff4a5568"));
                    g.setFont(Theme::ui(9.5f, true));
                    g.drawText(juce::MidiMessage::getMidiNoteName(note, true, true, 3),
                               key.withTrimmedTop(key.getHeight() - 14.0f), juce::Justification::centred, false);
                }
            }
        }

        g.setColour(Theme::accent().withAlpha(0.6f));
        g.fillRect(0, 0, getWidth(), 2);
    }

    void mouseDown(const juce::MouseEvent& event) override { playAt(event.position); }
    void mouseDrag(const juce::MouseEvent& event) override { playAt(event.position); }
    void mouseUp(const juce::MouseEvent&) override { playNote(-1, 0.0f); }

private:
    static int whiteKeysBefore(int note)
    {
        constexpr int before[] = { 0, 1, 1, 2, 2, 3, 4, 4, 5, 5, 6, 6 };
        return (note - firstNote) / 12 * 7 + before[(note - firstNote) % 12];
    }

    juce::Rectangle<float> keyBounds(int note) const
    {
        const auto white = static_cast<float>(getWidth()) / static_cast<float>(whiteKeysBefore(lastNote) + 1);
        const auto x = static_cast<float>(whiteKeysBefore(note)) * white;
        const auto height = static_cast<float>(getHeight());

        if (juce::MidiMessage::isMidiNoteBlack(note))
            return { x - white * 0.3f, 0.0f, white * 0.6f, height * 0.62f };

        return { x, 0.0f, white, height };
    }

    void playAt(juce::Point<float> position)
    {
        auto note = -1;

        for (const auto black : { true, false })
            for (int i = firstNote; i <= lastNote && note < 0; ++i)
                if (juce::MidiMessage::isMidiNoteBlack(i) == black && keyBounds(i).contains(position))
                    note = i;

        const auto depth = note >= 0 ? position.y / keyBounds(note).getHeight() : 0.0f;
        playNote(note, juce::jlimit(0.2f, 1.0f, 0.3f + 0.7f * depth));
    }

    void playNote(int note, float velocity)
    {
        if (note == playing)
            return;

        if (playing >= 0)
            synthProcessor.releaseKey(playing);

        if (note >= 0)
            synthProcessor.pressKey(note, velocity);

        playing = note;
    }

    SynthProcessor& synthProcessor;
    std::array<bool, 128> shown {};
    int playing = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Keys)
};

//==============================================================================
SynthEditor::SynthEditor(SynthProcessor& processorToEdit)
    : juce::AudioProcessorEditor(processorToEdit), synthProcessor(processorToEdit)
{
    setOpaque(true);

    modules = {
        { "Oscillator 1", &Theme::cyan, {} }, { "Oscillator 2", &Theme::purple, {} },
        { "Unison", &Theme::pink, {} }, { "Sub / Noise", &Theme::pink, {} }, { "Filter", &Theme::amber, {} },
        { "Amp envelope", &Theme::green, {} }, { "Filter envelope", &Theme::amber, {} },
        { "LFO 1", &Theme::pink, {} }, { "LFO 2", &Theme::purple, {} },
        { "Voice", &voiceColour, {} }, { "Chorus", &Theme::cyan, {} }, { "Delay", &Theme::cyan, {} },
        { "Reverb", &Theme::cyan, {} }, { "Master", &masterColour, {} },
    };
    jassert(modules.size() == numModules);

    const auto param = [this] (int index) -> Parameter& { return synthProcessor.getParam(index); };
    const auto colourOf = [this] (ModuleIndex module) { return modules[static_cast<size_t>(module)].colour; };

    for (int i = 0; i < 2; ++i)
    {
        const auto module = i == 0 ? moduleOsc1 : moduleOsc2;
        const int base = i == 0 ? osc1Wave : osc2Wave;
        osc[i].wave = &add(std::make_unique<ChoiceStrip>(param(base), base, ChoiceStrip::Look::oscillator, colourOf(module)));
        osc[i].screen = &add(std::make_unique<WaveScreen>(synthProcessor, base, base + 5, colourOf(module)));
        osc[i].knobs = { &knob(base + 1, "OCT", module), &knob(base + 2, "SEMI", module), &knob(base + 3, "FINE", module),
                         &knob(base + 4, "WIDTH", module), &knob(base + 5, "LEVEL", module) };

        const auto envelope = i == 0 ? moduleAmp : moduleMod;
        const int stage = i == 0 ? ampAttack : modAttack;
        envelopeScreen[i] = &add(std::make_unique<EnvelopeScreen>(synthProcessor, stage, stage + 3, colourOf(envelope)));
        envelopeKnobs[i] = { &knob(stage, "ATTACK", envelope), &knob(stage + 1, "DECAY", envelope),
                             &knob(stage + 2, "SUSTAIN", envelope), &knob(stage + 3, "RELEASE", envelope) };

        const auto lfoModule = i == 0 ? moduleLfo1 : moduleLfo2;
        const int lfoBase = i == 0 ? lfo1Shape : lfo2Shape;
        lfo[i].shape = &add(std::make_unique<ChoiceStrip>(param(lfoBase), lfoBase, ChoiceStrip::Look::lfo, colourOf(lfoModule)));
        lfo[i].screen = &add(std::make_unique<LfoScreen>(synthProcessor, lfoBase, i, colourOf(lfoModule)));
        lfo[i].target = &add(std::make_unique<ChoiceMenu>(param(lfoBase + 3), lfoBase + 3, colourOf(lfoModule)));
        lfo[i].knobs = { &knob(lfoBase + 1, "RATE", lfoModule), &knob(lfoBase + 2, "AMOUNT", lfoModule) };
    }

    unisonKnobs = { &knob(unisonVoices, "VOICES", moduleUnison), &knob(unisonDetune, "DETUNE", moduleUnison),
                    &knob(unisonSpread, "SPREAD", moduleUnison) };
    mixKnobs = { &knob(subLevel, "SUB", moduleMix), &knob(noiseLevel, "NOISE", moduleMix) };

    filterType = &add(std::make_unique<ChoiceStrip>(param(synth::filterType), synth::filterType,
                                                    ChoiceStrip::Look::text, colourOf(moduleFilter)));
    filterScreen = &add(std::make_unique<FilterScreen>(synthProcessor, colourOf(moduleFilter)));
    filterKnobs = { &knob(filterCutoff, "CUTOFF", moduleFilter), &knob(filterResonance, "RESO", moduleFilter),
                    &knob(filterDrive, "DRIVE", moduleFilter), &knob(filterEnvAmount, "ENV", moduleFilter),
                    &knob(filterKeyTrack, "KEY", moduleFilter) };

    voiceMode = &add(std::make_unique<ChoiceStrip>(param(synth::voiceMode), synth::voiceMode,
                                                   ChoiceStrip::Look::text, colourOf(moduleVoice)));
    voiceKnobs = { &knob(glideTime, "GLIDE", moduleVoice), &knob(bendRange, "BEND", moduleVoice),
                   &knob(velocityAmount, "VELO", moduleVoice), &knob(drift, "DRIFT", moduleVoice) };
    chorusKnobs = { &knob(chorusRate, "RATE", moduleChorus), &knob(chorusMix, "MIX", moduleChorus) };
    delayKnobs = { &knob(delayTime, "TIME", moduleDelay), &knob(delayFeedback, "FEED", moduleDelay),
                   &knob(delayMix, "MIX", moduleDelay) };
    reverbKnobs = { &knob(reverbSize, "SIZE", moduleReverb), &knob(reverbMix, "MIX", moduleReverb) };
    masterKnobs = { &knob(masterVolume, "VOLUME", moduleMaster) };

    presetBar = std::make_unique<PresetBar>(synthProcessor);
    scope = std::make_unique<Scope>(synthProcessor);
    keys = std::make_unique<Keys>(synthProcessor);
    addAndMakeVisible(*presetBar);
    addAndMakeVisible(*scope);
    addAndMakeVisible(*keys);

    // Last: sizing is what lays the panel out.
    setSize(panelWidth, panelHeight);
    refreshControls();
    startTimerHz(30);
}

SynthEditor::~SynthEditor()
{
    stopTimer();
}

SynthEditor::Control& SynthEditor::add(std::unique_ptr<Control> control)
{
    addAndMakeVisible(*control);
    controls.push_back(std::move(control));
    return *controls.back();
}

SynthEditor::Control& SynthEditor::knob(int parameter, const char* caption, ModuleIndex module)
{
    return add(std::make_unique<KnobControl>(synthProcessor.getParam(parameter), parameter, caption,
                                             modules[static_cast<size_t>(module)].colour));
}

void SynthEditor::timerCallback()
{
    if (isShowing())
        refreshControls();
}

void SynthEditor::refreshControls()
{
    for (auto& control : controls)
        control->refresh();

    // A knob that has nothing to act on right now is dimmed, not disabled: it
    // can still be set ahead of switching its part on.
    const auto dim = [] (Control* control, bool isLive) { control->setAlpha(isLive ? 1.0f : 0.4f); };
    const auto valueOf = [this] (int index) { return juce::roundToInt(synthProcessor.getParam(index).get()); };

    dim(osc[0].knobs[3], valueOf(osc1Wave) == static_cast<int>(Wave::pulse));
    dim(osc[1].knobs[3], valueOf(osc2Wave) == static_cast<int>(Wave::pulse));
    dim(unisonKnobs[1], valueOf(unisonVoices) > 1);
    dim(unisonKnobs[2], valueOf(unisonVoices) > 1);

    presetBar->refresh();
    scope->refresh();
    keys->refresh();
}

void SynthEditor::paint(juce::Graphics& g)
{
    g.fillAll(Theme::windowBackground());

    // Header -----------------------------------------------------------------
    auto header = getLocalBounds().removeFromTop(headerHeight);
    g.setGradientFill(juce::ColourGradient(Theme::menuBarTop(), 0.0f, 0.0f, Theme::menuBarBottom(), 0.0f,
                                           static_cast<float>(headerHeight), false));
    g.fillRect(header);
    g.setGradientFill(juce::ColourGradient(Theme::cyan(), 0.0f, 0.0f, Theme::pink(), static_cast<float>(getWidth()), 0.0f, false));
    g.fillRect(header.removeFromBottom(2));

    auto brand = header.reduced(margin + 6, 8).removeFromLeft(200);
    Icons::drawLogoMark(g, brand.removeFromLeft(40).withSizeKeepingCentre(36, 36).toFloat(), Theme::cyan(), Theme::purple());
    brand.removeFromLeft(8);
    g.setFont(Theme::display(27.0f));
    g.setColour(Theme::text());
    const auto djrWidth = Theme::textWidth(Theme::display(27.0f), "DJR ");
    auto words = brand.removeFromTop(27);
    g.drawText("DJR", words, juce::Justification::centredLeft, false);
    g.setColour(Theme::accent());
    g.drawText("SYNTH", words.withTrimmedLeft(djrWidth), juce::Justification::centredLeft, false);
    g.setColour(Theme::mutedText());
    g.setFont(Theme::caps(8.5f));
    g.drawText("DUAL OSCILLATOR", brand, juce::Justification::topLeft, false);

    // Modules: the mixer's tinted strips, lit from their own colour ----------
    for (const auto& module : modules)
    {
        const auto area = module.bounds.toFloat();
        const auto colour = module.colour();

        g.setColour(Theme::panel());
        g.fillRoundedRectangle(area, 6.0f);
        g.setGradientFill(juce::ColourGradient(colour.withAlpha(0.17f), 0.0f, area.getY(),
                                               colour.withAlpha(0.03f), 0.0f, area.getBottom(), false));
        g.fillRoundedRectangle(area, 6.0f);
        g.setColour(colour.withAlpha(0.24f));
        g.drawRoundedRectangle(area.reduced(0.5f), 6.0f, 1.0f);

        g.setColour(colour.withAlpha(0.9f));
        g.fillRoundedRectangle(area.withHeight(2.5f).reduced(5.0f, 0.0f), 1.2f);

        g.setColour(colour.interpolatedWith(Theme::text(), 0.45f));
        g.setFont(Theme::caps(9.5f));
        g.drawText(TRANS(module.title).toUpperCase(), module.bounds.reduced(9, 0).withHeight(titleHeight).translated(0, 2),
                   juce::Justification::centredLeft, false);
    }
}

void SynthEditor::resized()
{
    auto area = getLocalBounds();
    auto header = area.removeFromTop(headerHeight).withTrimmedBottom(2).reduced(margin, 8);
    scope->setBounds(header.removeFromRight(224));
    header.removeFromRight(12);
    presetBar->setBounds(header.withTrimmedLeft(212));

    area.removeFromTop(gap);
    keys->setBounds(area.removeFromBottom(area.getHeight() - topRowHeight - middleRowHeight - bottomRowHeight - 3 * gap));
    area.reduce(margin, 0);

    const auto place = [this] (ModuleIndex module, juce::Rectangle<int> bounds)
    {
        modules[static_cast<size_t>(module)].bounds = bounds;
        return bounds.reduced(8, 0).withTrimmedTop(titleHeight + 2).withTrimmedBottom(5);
    };

    // Side by side in equal columns, each knob centred in its own.
    const auto spread = [] (juce::Rectangle<int> row, const std::vector<Control*>& knobs)
    {
        const auto count = static_cast<int>(knobs.size());

        for (int i = 0; i < count; ++i)
        {
            const auto left = row.getX() + row.getWidth() * i / count;
            const auto right = row.getX() + row.getWidth() * (i + 1) / count;
            knobs[static_cast<size_t>(i)]->setBounds(juce::Rectangle<int>(left, row.getY(), right - left, row.getHeight())
                                                         .withSizeKeepingCentre(juce::jmin(right - left, 64), row.getHeight()));
        }
    };

    // Oscillators, mix, filter ------------------------------------------------
    auto row = area.removeFromTop(topRowHeight);
    area.removeFromTop(gap);

    for (int i = 0; i < 2; ++i)
    {
        auto body = place(i == 0 ? moduleOsc1 : moduleOsc2, row.removeFromLeft(228));
        row.removeFromLeft(gap);
        spread(body.removeFromBottom(knobHeight), osc[i].knobs);
        body.removeFromBottom(6);
        osc[i].wave->setBounds(body.removeFromTop(stripHeight));
        body.removeFromTop(5);
        osc[i].screen->setBounds(body);
    }

    auto mixColumn = row.removeFromLeft(164);
    row.removeFromLeft(gap);
    spread(place(moduleUnison, mixColumn.removeFromTop((topRowHeight - gap) / 2)).removeFromBottom(knobHeight + 4), unisonKnobs);
    mixColumn.removeFromTop(gap);
    spread(place(moduleMix, mixColumn).removeFromBottom(knobHeight + 4), mixKnobs);

    {
        auto body = place(moduleFilter, row);
        spread(body.removeFromBottom(knobHeight), filterKnobs);
        body.removeFromBottom(6);
        filterType->setBounds(body.removeFromTop(stripHeight));
        body.removeFromTop(5);
        filterScreen->setBounds(body);
    }

    // Envelopes and LFOs ------------------------------------------------------
    row = area.removeFromTop(middleRowHeight);
    area.removeFromTop(gap);
    const auto quarter = (row.getWidth() - 3 * gap) / 4;

    for (int i = 0; i < 2; ++i)
    {
        auto body = place(i == 0 ? moduleAmp : moduleMod, row.removeFromLeft(quarter));
        row.removeFromLeft(gap);
        spread(body.removeFromBottom(knobHeight), envelopeKnobs[i]);
        body.removeFromBottom(6);
        envelopeScreen[i]->setBounds(body);
    }

    for (int i = 0; i < 2; ++i)
    {
        auto body = place(i == 0 ? moduleLfo1 : moduleLfo2, i == 0 ? row.removeFromLeft(quarter) : row);
        row.removeFromLeft(gap);
        auto bottom = body.removeFromBottom(knobHeight);
        body.removeFromBottom(6);
        lfo[i].target->setBounds(bottom.removeFromLeft(86).withSizeKeepingCentre(86, 22));
        spread(bottom, lfo[i].knobs);
        lfo[i].shape->setBounds(body.removeFromTop(stripHeight));
        body.removeFromTop(5);
        lfo[i].screen->setBounds(body);
    }

    // Voice, effects, master ---------------------------------------------------
    row = area.removeFromTop(bottomRowHeight);

    const auto voiceBounds = row.removeFromLeft(282);
    row.removeFromLeft(gap);
    spread(place(moduleVoice, voiceBounds), voiceKnobs);
    voiceMode->setBounds(voiceBounds.withTrimmedLeft(voiceBounds.getWidth() - 178).withHeight(16)
                             .translated(-8, 5));

    const auto effect = [&] (ModuleIndex module, int width, const std::vector<Control*>& knobs)
    {
        spread(place(module, row.removeFromLeft(width)), knobs);
        row.removeFromLeft(gap);
    };

    effect(moduleChorus, 140, chorusKnobs);
    effect(moduleDelay, 206, delayKnobs);
    effect(moduleReverb, 140, reverbKnobs);
    effect(moduleMaster, row.getWidth(), masterKnobs);
}

} // namespace djr
