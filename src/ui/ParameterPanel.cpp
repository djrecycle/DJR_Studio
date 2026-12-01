#include "ParameterPanel.h"

#include "Theme.h"
#include "UiControls.h"

#include <cmath>

namespace djr
{

namespace
{
    constexpr int minCellWidth = 92;
    constexpr int maxCellWidth = 132;
    constexpr int dialSize = 62;
    constexpr int valueHeight = 18;
    constexpr int nameHeight = 26;
    constexpr int cellPadding = 6;
    constexpr int cellHeight = dialSize + valueHeight + nameHeight + 2 * cellPadding;

    constexpr int panelMargin = 12;
    constexpr int sectionPadding = 6;
    constexpr int sectionHeader = 20;
    constexpr int sectionGap = 10;
    constexpr int maxPreferredHeight = 560;

    constexpr float startAngle = juce::MathConstants<float>::pi * 1.25f;
    constexpr float endAngle   = juce::MathConstants<float>::pi * 2.75f;

    /** Past this many positions the marks round the dial would run together,
        and an evenly divided scale says as much.
    */
    constexpr int maxStepMarks = 13;
    constexpr int plainMarks = 11;

    /** A parameter's knob: a machined cap inside a ring of marks, with the
        value as a lit arc between the two. Larger than the channel's own Knob
        because here it is the instrument's front panel, not a strip's corner.
    */
    class ParameterKnob final : public juce::Slider
    {
    public:
        ParameterKnob(int steps, bool fillsFromCentre)
            : bipolar(fillsFromCentre),
              numMarks(steps >= 2 && steps <= maxStepMarks ? steps : plainMarks)
        {
            setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
            setRotaryParameters(startAngle, endAngle, true);
            setMouseDragSensitivity(180);
            // The wheel scrolls the panel: a knob that happened to pass under
            // the pointer must not change the sound.
            setScrollWheelEnabled(false);
            setRepaintsOnMouseActivity(true);
            setRange(0.0, 1.0, steps >= 2 && steps != juce::AudioProcessor::getDefaultNumParameterSteps()
                                   ? 1.0 / (steps - 1.0) : 0.0);
        }

        void paint(juce::Graphics& g) override
        {
            const auto side = juce::jmin(getWidth(), getHeight());
            const auto outer = getLocalBounds().withSizeKeepingCentre(side, side).toFloat().reduced(1.0f);
            const auto centre = outer.getCentre();
            const auto radius = outer.getWidth() * 0.5f;
            const auto proportion = static_cast<float>(valueToProportionOfLength(getValue()));
            const auto angle = startAngle + proportion * (endAngle - startAngle);
            const auto lit = isMouseOverOrDragging();
            const auto accent = lit ? Theme::accent().brighter(0.25f) : Theme::accent();
            const auto fillFrom = bipolar ? (startAngle + endAngle) * 0.5f : startAngle;

            // Marks: the ones the value has passed light up with the arc.
            for (int i = 0; i < numMarks; ++i)
            {
                const auto markAngle = startAngle + (endAngle - startAngle) * static_cast<float>(i)
                                                        / static_cast<float>(numMarks - 1);
                const auto passed = markAngle >= juce::jmin(fillFrom, angle) - 0.01f
                                 && markAngle <= juce::jmax(fillFrom, angle) + 0.01f;
                g.setColour(passed ? accent.withAlpha(0.85f) : Theme::text().withAlpha(0.22f));
                g.drawLine({ centre.getPointOnCircumference(radius - 3.0f, markAngle),
                             centre.getPointOnCircumference(radius, markAngle) }, 1.2f);
            }

            const auto strokeArc = [&] (float from, float to, float thickness, juce::Colour colour)
            {
                juce::Path arc;
                arc.addCentredArc(centre.x, centre.y, radius - 7.0f, radius - 7.0f, 0.0f, from, to, true);
                g.setColour(colour);
                g.strokePath(arc, juce::PathStrokeType(thickness, juce::PathStrokeType::curved,
                                                       juce::PathStrokeType::rounded));
            };

            strokeArc(startAngle, endAngle, 3.0f, Theme::meterTrack());

            if (std::abs(angle - fillFrom) > 0.001f)
            {
                const auto from = juce::jmin(fillFrom, angle);
                const auto to = juce::jmax(fillFrom, angle);
                strokeArc(from, to, 6.0f, accent.withAlpha(0.18f));
                strokeArc(from, to, 3.0f, accent);
            }

            const auto disc = [&] (float discRadius, juce::Colour top, juce::Colour bottom)
            {
                g.setGradientFill(juce::ColourGradient(top, centre.x, centre.y - discRadius,
                                                       bottom, centre.x, centre.y + discRadius, false));
                g.fillEllipse(juce::Rectangle<float>(discRadius * 2.0f, discRadius * 2.0f).withCentre(centre));
            };

            // A soft drop shadow, the skirt, then the cap lit from above.
            const auto skirt = radius - 11.0f;
            g.setColour(juce::Colours::black.withAlpha(0.35f));
            g.fillEllipse(juce::Rectangle<float>(skirt * 2.0f, skirt * 2.0f)
                              .withCentre(centre.translated(0.0f, 1.5f)).expanded(1.0f));

            const auto body = lit ? Theme::controlHover() : Theme::control();
            disc(skirt, body.brighter(0.75f), body.darker(0.7f));
            disc(skirt - 1.2f, body.brighter(0.08f), body.darker(0.45f));
            disc(skirt - 4.5f, body.brighter(0.4f), body.darker(0.1f));

            juce::Path pointer;
            pointer.addRoundedRectangle(-1.3f, -skirt + 1.5f, 2.6f, skirt * 0.52f, 1.3f);
            g.setColour(Theme::text());
            g.fillPath(pointer, juce::AffineTransform::rotation(angle).translated(centre));
        }

    private:
        const bool bipolar;
        const int numMarks;
    };
}

//==============================================================================
/** One parameter: its control, what it reads, and its name underneath. */
class ParameterPanel::Cell final : public juce::Component
{
public:
    explicit Cell(juce::AudioProcessorParameter& parameterToControl)
        : parameter(parameterToControl), kind(controlKindFor(parameterToControl))
    {
        if (kind == ControlKind::choice)
        {
            choices = parameter.getAllValueStrings();
            choiceBox.addItemList(choices, 1);
            choiceBox.onChange = [this] { choiceChanged(); };
            choiceBox.setScrollWheelEnabled(false);
            addAndMakeVisible(choiceBox);
        }
        else if (kind == ControlKind::toggle)
        {
            toggle.onClick = [this] { toggleClicked(); };
            addAndMakeVisible(toggle);
        }
        else
        {
            knob = std::make_unique<ParameterKnob>(parameter.getNumSteps(), isBipolar(parameter));
            knob->setDoubleClickReturnValue(true, parameter.getDefaultValue());
            knob->onDragStart = [this] { dragging = true; parameter.beginChangeGesture(); };
            knob->onDragEnd = [this] { dragging = false; parameter.endChangeGesture(); };
            knob->onValueChange = [this] { knobMoved(); };
            addAndMakeVisible(*knob);
        }

        refresh(true);
    }

    /** Catches up with the plugin. Cheap when nothing moved: the value is one
        read, and the text is only asked for when the value is new.
    */
    void refresh(bool infoMayHaveChanged)
    {
        if (infoMayHaveChanged)
        {
            auto newName = parameter.getName(128).trim();

            if (newName.isEmpty())
                newName = TRANS("Parameter") + " " + juce::String(parameter.getParameterIndex() + 1);

            if (newName != name)
            {
                name = newName;
                repaint();

                for (auto* child : getChildren())
                    if (auto* client = dynamic_cast<juce::SettableTooltipClient*>(child))
                        client->setTooltip(name);
            }
        }

        const auto value = parameter.getValue();

        if (! infoMayHaveChanged && juce::exactlyEqual(value, shownValue))
            return;

        shownValue = value;
        auto text = parameter.getCurrentValueAsText().trim();

        if (kind == ControlKind::choice)
        {
            auto index = choices.indexOf(text);

            // Text that is none of the choices: the nearest by position.
            if (index < 0)
                index = juce::roundToInt(value * static_cast<float>(choices.size() - 1));

            choiceBox.setSelectedItemIndex(index, juce::dontSendNotification);
            return;
        }

        if (kind == ControlKind::toggle)
            toggle.setToggleState(isOn(text), juce::dontSendNotification);
        else if (! dragging)
            knob->setValue(value, juce::dontSendNotification);

        if (const auto unit = parameter.getLabel().trim(); unit.isNotEmpty() && ! text.endsWithIgnoreCase(unit))
            text << " " << unit;

        if (text != valueText)
        {
            valueText = text;
            repaint(valueArea());
        }
    }

    void paint(juce::Graphics& g) override
    {
        if (kind != ControlKind::choice)
        {
            g.setColour(Theme::accent());
            g.setFont(Theme::mono(13.5f));
            g.drawText(valueText, valueArea(), juce::Justification::centred, true);
        }

        g.setColour(Theme::textSoft());
        g.setFont(Theme::ui(13.5f));
        g.drawFittedText(name, nameArea(), juce::Justification::centredTop, 2, 0.85f);
    }

    void resized() override
    {
        const auto control = getLocalBounds().withTrimmedTop(cellPadding).withHeight(dialSize);

        if (knob != nullptr)
            knob->setBounds(control.withSizeKeepingCentre(dialSize, dialSize));

        toggle.setBounds(control.withSizeKeepingCentre(38, 22));
        choiceBox.setBounds(control.reduced(4, 0).withSizeKeepingCentre(control.getWidth() - 8, 24));
    }

private:
    juce::Rectangle<int> valueArea() const
    {
        return getLocalBounds().withTrimmedTop(cellPadding + dialSize).withHeight(valueHeight).reduced(2, 0);
    }

    juce::Rectangle<int> nameArea() const
    {
        return getLocalBounds().withTrimmedTop(cellPadding + dialSize + valueHeight)
                               .withHeight(nameHeight).reduced(3, 0);
    }

    bool isOn(const juce::String& text) const
    {
        const auto names = parameter.getAllValueStrings();

        if (const auto index = names.indexOf(text); names.size() == 2 && index >= 0)
            return index == 1;

        return parameter.getValue() >= 0.5f;
    }

    void write(float newValue)
    {
        parameter.beginChangeGesture();
        parameter.setValueNotifyingHost(newValue);
        parameter.endChangeGesture();
        refresh(false);
    }

    void knobMoved()
    {
        const auto newValue = static_cast<float>(knob->getValue());

        if (juce::approximatelyEqual(parameter.getValue(), newValue))
            return;

        if (! dragging)
        {
            write(newValue);
            return;
        }

        parameter.setValueNotifyingHost(newValue);
        refresh(false);
    }

    /** By name where there are names: a plugin may space its named values
        unevenly, and only it knows where each one sits.
    */
    void toggleClicked()
    {
        const auto names = parameter.getAllValueStrings();
        const auto on = toggle.getToggleState();
        write(names.size() == 2 ? parameter.getValueForText(names[on ? 1 : 0]) : (on ? 1.0f : 0.0f));
    }

    void choiceChanged()
    {
        if (parameter.getCurrentValueAsText() != choiceBox.getText())
            write(parameter.getValueForText(choiceBox.getText()));
    }

    juce::AudioProcessorParameter& parameter;
    const ControlKind kind;

    std::unique_ptr<ParameterKnob> knob;
    SwitchButton toggle { "parameter switch" };
    juce::ComboBox choiceBox;
    juce::StringArray choices;

    juce::String name, valueText;
    float shownValue = -1.0f;
    bool dragging = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Cell)
};

//==============================================================================
/** Everything inside the viewport: the sections and the cells in them. */
class ParameterPanel::Content final : public juce::Component
{
public:
    explicit Content(juce::AudioProcessor& processor)
    {
        addGroup(processor.getParameterTree(), {});
    }

    /** Places every cell for this width, and returns the height that takes. */
    int layOut(int width)
    {
        auto widest = 0;

        for (const auto& section : sections)
            widest = juce::jmax(widest, static_cast<int>(section->cells.size()));

        const auto inside = width - 2 * (panelMargin + sectionPadding);
        const auto columns = columnsFor(widest, inside);
        const auto cellWidth = juce::jlimit(1, maxCellWidth, inside / columns);
        const auto gridX = panelMargin + sectionPadding + (inside - cellWidth * columns) / 2;

        auto y = panelMargin;

        for (auto& section : sections)
        {
            const auto top = y;
            y += sectionPadding + (section->title.isNotEmpty() ? sectionHeader : 0);

            for (size_t i = 0; i < section->cells.size(); ++i)
            {
                const auto index = static_cast<int>(i);
                section->cells[i]->setBounds(gridX + (index % columns) * cellWidth,
                                             y + (index / columns) * cellHeight, cellWidth, cellHeight);
            }

            const auto rows = (static_cast<int>(section->cells.size()) + columns - 1) / columns;
            y += rows * cellHeight + sectionPadding;
            section->bounds = { panelMargin, top, width - 2 * panelMargin, y - top };
            y += sectionGap;
        }

        return y - (sections.empty() ? 0 : sectionGap) + panelMargin;
    }

    void paint(juce::Graphics& g) override
    {
        for (const auto& section : sections)
        {
            Theme::drawCard(g, section->bounds, 6.0f);

            if (section->title.isEmpty())
                continue;

            auto header = section->bounds.withHeight(sectionHeader + sectionPadding).reduced(12, 0);
            g.setColour(Theme::mutedText());
            g.setFont(Theme::caps(10.5f));
            g.drawText(section->title, header, juce::Justification::centredLeft, true);
            g.setColour(Theme::divider());
            g.fillRect(header.removeFromBottom(1));
        }
    }

    template <typename Callback>
    void forEachCell(Callback&& callback)
    {
        for (auto& section : sections)
            for (auto& cell : section->cells)
                callback(*cell);
    }

    int getNumCells() const noexcept
    {
        auto total = 0;

        for (const auto& section : sections)
            total += static_cast<int>(section->cells.size());

        return total;
    }

private:
    struct Section
    {
        juce::String title;
        juce::Rectangle<int> bounds;
        std::vector<std::unique_ptr<Cell>> cells;
    };

    /** Plugins do leave a group unnamed (the MDA set does). Its symbol then
        says more than a bare box: "filt_env" becomes "Filt env".
    */
    static juce::String titleOf(const juce::AudioProcessorParameterGroup& group)
    {
        if (const auto name = group.getName().trim(); name.isNotEmpty())
            return name;

        const auto symbol = group.getID().replaceCharacter('_', ' ').trim();
        return symbol.substring(0, 1).toUpperCase() + symbol.substring(1);
    }

    /** A group's own parameters first, then the groups inside it, so nothing
        of one group ends up under another's heading.
    */
    void addGroup(const juce::AudioProcessorParameterGroup& group, const juce::String& title)
    {
        auto section = std::make_unique<Section>();
        section->title = title;

        for (auto* parameter : group.getParameters(false))
        {
            if (parameter == nullptr || ! parameter->isAutomatable())
                continue;

            section->cells.push_back(std::make_unique<Cell>(*parameter));
            addAndMakeVisible(*section->cells.back());
        }

        if (! section->cells.empty())
            sections.push_back(std::move(section));

        for (auto* child : group.getSubgroups(false))
            addGroup(*child, title.isEmpty() ? titleOf(*child) : title + " / " + titleOf(*child));
    }

    std::vector<std::unique_ptr<Section>> sections;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Content)
};

//==============================================================================
ParameterPanel::ParameterPanel(juce::AudioProcessor& processor)
    : audioProcessor(processor), content(std::make_unique<Content>(processor))
{
    setOpaque(true);
    viewport.setViewedComponent(content.get(), false);
    viewport.setScrollBarsShown(true, false);
    addAndMakeVisible(viewport);

    // A little wider than tall, so a dozen knobs come up as a panel rather
    // than a column, and a hundred still fit beside the rest of the studio.
    const auto count = juce::jmax(1, getNumControls());
    const auto columns = juce::jlimit(4, 8, static_cast<int>(std::ceil(std::sqrt(count * 1.4))));
    const auto width = columns * (minCellWidth + 4) + 2 * (panelMargin + sectionPadding);
    const auto height = content->layOut(width);
    const auto scrolls = height > maxPreferredHeight;

    preferredSize = { width + (scrolls ? viewport.getScrollBarThickness() : 0),
                      juce::jlimit(180, maxPreferredHeight, height) };
    setSize(preferredSize.x, preferredSize.y);

    audioProcessor.addListener(this);
    startTimerHz(30);
}

ParameterPanel::~ParameterPanel()
{
    stopTimer();
    audioProcessor.removeListener(this);
    viewport.setViewedComponent(nullptr, false);
}

ParameterPanel::ControlKind ParameterPanel::controlKindFor(const juce::AudioProcessorParameter& parameter)
{
    const auto steps = parameter.getNumSteps();

    if (parameter.isBoolean() || steps == 2)
        return ControlKind::toggle;

    // Asked for only when there can be a list: the base class builds it by
    // printing every step, and a continuous parameter has two billion of them.
    if (parameter.isDiscrete() && steps > 2)
        if (const auto names = parameter.getAllValueStrings();
            ! names.isEmpty() && std::abs(steps - names.size()) <= 1)
            return ControlKind::choice;

    return ControlKind::knob;
}

bool ParameterPanel::isBipolar(const juce::AudioProcessorParameter& parameter)
{
    const auto low = parameter.getText(0.0f, 32).getFloatValue();
    const auto high = parameter.getText(1.0f, 32).getFloatValue();
    return low < 0.0f && high > 0.0f && std::abs(low + high) <= 0.02f * (high - low);
}

int ParameterPanel::columnsFor(int numControls, int availableWidth) noexcept
{
    return juce::jlimit(1, juce::jmax(1, numControls), availableWidth / minCellWidth);
}

int ParameterPanel::getNumControls() const noexcept
{
    return content->getNumCells();
}

void ParameterPanel::refreshAll()
{
    content->forEachCell([] (Cell& cell) { cell.refresh(true); });
}

void ParameterPanel::paint(juce::Graphics& g)
{
    g.fillAll(Theme::windowBackground());
}

void ParameterPanel::resized()
{
    viewport.setBounds(getLocalBounds());

    // Whether the bar shows depends on the height, which depends on the width
    // the bar leaves over - so the bar's room is only given up when needed.
    auto width = getWidth();
    auto height = content->layOut(width);

    if (height > getHeight())
    {
        width = juce::jmax(1, width - viewport.getScrollBarThickness());
        height = content->layOut(width);
    }

    content->setSize(width, height);
    content->repaint();
}

void ParameterPanel::audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails& details)
{
    if (details.parameterInfoChanged || details.programChanged)
        infoChanged = true;
}

void ParameterPanel::timerCallback()
{
    if (! isShowing())
        return;

    if (infoChanged.exchange(false))
    {
        refreshAll();
        return;
    }

    // Only what can be seen: a plugin may have hundreds of parameters, and the
    // ones scrolled away catch up when they are scrolled back.
    const auto visible = viewport.getViewArea();

    content->forEachCell([&visible] (Cell& cell)
    {
        if (cell.getBounds().intersects(visible))
            cell.refresh(false);
    });
}

} // namespace djr
