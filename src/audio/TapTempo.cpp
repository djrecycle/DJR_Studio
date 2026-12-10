#include "TapTempo.h"

namespace djr
{

double TapTempo::tap(double timeMs) noexcept
{
    // A clock that went backwards, or a long pause: start again from here.
    if (count > 0 && (timeMs <= times[static_cast<size_t>(count - 1)]
                      || timeMs - times[static_cast<size_t>(count - 1)] > maxGapMs))
        count = 0;

    if (count == maxTaps)
    {
        for (int i = 1; i < maxTaps; ++i)
            times[static_cast<size_t>(i - 1)] = times[static_cast<size_t>(i)];

        --count;
    }

    times[static_cast<size_t>(count++)] = timeMs;

    if (count < 2)
        return 0.0;

    const auto span = times[static_cast<size_t>(count - 1)] - times[0];
    return 60000.0 * (count - 1) / span;
}

void TapTempo::reset() noexcept
{
    count = 0;
}

} // namespace djr
