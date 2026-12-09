#include "ShortcutListView.h"

#include "Theme.h"
#include "app/Shortcuts.h"

namespace djr
{

ShortcutListView::ShortcutListView()
{
    using Shortcuts::Area;

    // Keys that are not table entries, but are keys all the same.
    const auto fixed = [this] (const juce::String& keys, const juce::String& text)
    {
        rows.add({ false, keys, TRANS(text) });
    };

    for (const auto area : { Area::anywhere, Area::playlist, Area::pianoRoll, Area::mixer })
    {
        rows.add({ true, {}, TRANS(Shortcuts::getAreaName(area)) });

        if (area == Area::anywhere)
            fixed("Esc", "Close a window");

        // One row per action: Redo has two keys, written on one line.
        juce::Array<int> shown;

        for (const auto& binding : Shortcuts::getBindings())
        {
            if (binding.area != area || shown.contains(static_cast<int>(binding.action)))
                continue;

            shown.add(static_cast<int>(binding.action));
            juce::StringArray keys;

            for (const auto& other : Shortcuts::getBindings())
                if (other.area == area && other.action == binding.action)
                    keys.add(Shortcuts::describe(other.key));

            rows.add({ false, keys.joinIntoString("  /  "), TRANS(binding.description) });
        }

        if (area == Area::anywhere)
            fixed("Shift + " + TRANS("letter"), "With the typing keyboard on: what the letter alone does");
    }
}

void ShortcutListView::layoutForWidth(int width)
{
    auto height = 0;

    for (const auto& row : rows)
        height += row.isHeader ? headerHeight : rowHeight;

    setSize(width, height + 8);
}

void ShortcutListView::paint(juce::Graphics& g)
{
    auto area = getLocalBounds().withTrimmedRight(10);

    for (const auto& row : rows)
    {
        if (row.isHeader)
        {
            auto header = area.removeFromTop(headerHeight);
            Theme::drawCaption(g, header.removeFromBottom(20), row.text);
            continue;
        }

        auto line = area.removeFromTop(rowHeight);
        g.setColour(juce::Colour::fromString("ff1e2532"));
        g.fillRect(line.withHeight(1).withY(line.getBottom() - 1));

        auto keyArea = line.removeFromLeft(190);
        g.setColour(Theme::accent());
        g.setFont(Theme::mono(11.5f));
        g.drawText(row.keys, keyArea, juce::Justification::centredLeft, true);

        g.setColour(Theme::textSoft());
        g.setFont(Theme::ui(12.5f));
        g.drawText(row.text, line, juce::Justification::centredLeft, true);
    }
}

} // namespace djr
