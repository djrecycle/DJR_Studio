#pragma once

#include <juce_core/juce_core.h>

#include <array>

namespace djr
{

/** Works the tempo out from taps on a button.

    The tempo is the span between the first and the last of the recent taps
    divided by the gaps in between, so one early or late tap shifts it by a
    fraction of itself instead of swinging it. Pausing for longer than
    `maxGapMs` starts a new count: a tempo is never guessed across a break.

    Times are milliseconds on any steady clock; nothing here reads one, so the
    tests can tap at exact moments.
*/
class TapTempo
{
public:
    /** Taps that count: the last this many. */
    static constexpr int maxTaps = 8;
    /** A longer pause than this - 24 BPM, below any tempo worth tapping - means
        the next tap is the first of a new count.
    */
    static constexpr double maxGapMs = 2500.0;

    /** Registers a tap. Returns the tempo in BPM, or 0 for the first tap of a
        count, which has nothing to measure against yet.
    */
    double tap(double timeMs) noexcept;

    /** Forgets the taps so far. */
    void reset() noexcept;

    int getNumTaps() const noexcept { return count; }

private:
    std::array<double, maxTaps> times {};
    int count = 0;
};

} // namespace djr
