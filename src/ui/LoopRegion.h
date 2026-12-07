#pragma once

#include <juce_core/juce_core.h>
#include <cmath>

namespace djr
{

/** The loop region a drag on the playlist ruler lays down, from where it
    began to where the pointer is, either way round.

    With a snap, it covers every grid cell the drag touches - the edges go out
    to the cells' own edges, as FL's time selection does - and is never less
    than one cell. With the snap off (0) it is exactly what was dragged.
*/
inline juce::Range<double> loopRegionFor(double anchorBeat, double pointerBeat, double snapBeats) noexcept
{
    auto start = juce::jmax(0.0, juce::jmin(anchorBeat, pointerBeat));
    auto end = juce::jmax(0.0, juce::jmax(anchorBeat, pointerBeat));

    if (snapBeats > 0.0)
    {
        start = std::floor(start / snapBeats + 1.0e-9) * snapBeats;
        end = std::ceil(end / snapBeats - 1.0e-9) * snapBeats;

        if (end <= start)
            end = start + snapBeats;
    }

    return { start, end };
}

/** "m:ss" for a time in seconds, as the ruler prints it beside a bar number. */
inline juce::String rulerTimeLabel(double seconds)
{
    const auto whole = juce::jmax(0, static_cast<int>(std::floor(seconds + 1.0e-6)));
    return juce::String(whole / 60) + ":" + juce::String(whole % 60).paddedLeft('0', 2);
}

} // namespace djr
