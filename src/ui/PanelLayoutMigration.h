#pragma once

#include <juce_core/juce_core.h>
#include <juce_graphics/juce_graphics.h>
#include <cstdlib>

namespace djr
{

/** Reading panel layouts saved by versions whose panels were different ones. */
namespace PanelLayoutMigration
{
    inline juce::DynamicObject* findEntry(const juce::var& layout, const juce::String& panelId)
    {
        if (auto* entries = layout.getArray())
            for (const auto& entry : *entries)
                if (auto* object = entry.getDynamicObject(); object != nullptr && object->getProperty("id").toString() == panelId)
                    return object;

        return nullptr;
    }

    /** `layout` with the room of a panel that no longer exists given to the
        one directly above it, where the two were stacked in one column. Without
        this an older project opens with a hole where the panel used to be.

        Anywhere else - floating over another panel, closed, or not above it at
        all - there is no hole to fill and the layout comes back as it was.
    */
    inline juce::var giveRoomTo(const juce::var& layout, const juce::String& goneId, const juce::String& aboveId)
    {
        constexpr int tolerance = 8;

        const auto* gone = findEntry(layout, goneId);
        const auto* above = findEntry(layout, aboveId);

        // Saved since it moved into the mixer: the entry only says whether it
        // is shown, and describes no place on screen.
        if (gone == nullptr || above == nullptr || static_cast<bool>(gone->getProperty("inMixer"))
            || ! static_cast<bool>(gone->getProperty("open")) || ! static_cast<bool>(above->getProperty("open")))
            return layout;

        const auto boundsOf = [] (const juce::DynamicObject& object)
        {
            return juce::Rectangle<int>(static_cast<int>(object.getProperty("x")), static_cast<int>(object.getProperty("y")),
                                        static_cast<int>(object.getProperty("width")), static_cast<int>(object.getProperty("height")));
        };

        const auto goneBounds = boundsOf(*gone);
        const auto aboveBounds = boundsOf(*above);

        if (std::abs(goneBounds.getX() - aboveBounds.getX()) > tolerance
            || std::abs(goneBounds.getRight() - aboveBounds.getRight()) > tolerance
            || std::abs(goneBounds.getY() - aboveBounds.getBottom()) > tolerance)
            return layout;

        auto result = layout.clone();
        findEntry(result, aboveId)->setProperty("height", goneBounds.getBottom() - aboveBounds.getY());
        return result;
    }
}

} // namespace djr
