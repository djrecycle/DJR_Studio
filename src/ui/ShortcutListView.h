#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace djr
{

/** Every keyboard shortcut, as Preferences > Shortcuts shows them: written
    out from the one table the keys are read from (app/Shortcuts.h), so the
    list can never say something the keys do not do. Grouped by where the key
    applies, the way FL's manual groups them; sized for a viewport to scroll.
*/
class ShortcutListView final : public juce::Component
{
public:
    ShortcutListView();

    /** Fits the list to `width`, its height to everything in it. */
    void layoutForWidth(int width);
    void paint(juce::Graphics& g) override;

private:
    struct Row
    {
        bool isHeader = false;
        juce::String keys;
        juce::String text;
    };

    juce::Array<Row> rows;

    static constexpr int rowHeight = 28;
    static constexpr int headerHeight = 38;
};

} // namespace djr
