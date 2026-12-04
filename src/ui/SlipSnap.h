#pragma once

#include <algorithm>
#include <cmath>

namespace djr
{

/** Where the Slip tool puts a clip's source offset, in beats.

    `originalOffset` is the offset when the drag began and `draggedBeats` how
    far the pointer has gone since (right is positive: it pulls earlier
    material into view, so the offset shrinks). The result lands on the grid,
    a whole number of `snapBeats` - or anywhere when the snap is off (0) -
    and never before the start of the source.

    Measured from where the drag began rather than added up event by event:
    each mouse move adding its own rounded step would creep off the grid.
*/
inline double slipOffsetBeats(double originalOffset, double draggedBeats, double snapBeats) noexcept
{
    auto offset = originalOffset - draggedBeats;

    if (snapBeats > 0.0)
        offset = std::round(offset / snapBeats) * snapBeats;

    return std::max(0.0, offset);
}

} // namespace djr
