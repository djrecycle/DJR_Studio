#pragma once

#include <juce_graphics/juce_graphics.h>

namespace djr::ClipPreview
{
    /** Where a MIDI clip's miniature notes go inside `content` - the clip
        below its label: set in from the label and the bottom edge so the
        highest and lowest notes never touch the frame. About a seventh of
        the height either side, never less than 2 px or more than 8, and
        never so much that no room is left for the notes. */
    inline juce::Rectangle<float> midiNotesArea(juce::Rectangle<int> content)
    {
        const auto gap = juce::jlimit(2, 8, juce::roundToInt(static_cast<float>(content.getHeight()) * 0.14f));
        const auto vertical = juce::jmin(gap, juce::jmax(0, (content.getHeight() - 4) / 2));
        return content.reduced(3, vertical).toFloat();
    }
}
