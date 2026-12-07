#include "Transport.h"

#include <algorithm>
#include <cmath>

namespace djr
{

void Transport::play() noexcept
{
    // Started outside the song's loop region, playback begins at its start -
    // the region is what the user asked to hear.
    if (isSongLoopPlaying())
    {
        const auto position = getPositionBeats();

        if (position < getSongLoopStartBeats() || position >= getSongLoopEndBeats())
            positionBeats.store(getSongLoopStartBeats(), std::memory_order_release);
    }

    playing.store(true, std::memory_order_release);
}

void Transport::stop() noexcept
{
    playing.store(false, std::memory_order_release);
    recording.store(false, std::memory_order_release);
    // Back to the top - of the loop region, when the song has one.
    positionBeats.store(isSongLoopPlaying() ? getSongLoopStartBeats() : 0.0, std::memory_order_release);
}

void Transport::pause() noexcept
{
    playing.store(false, std::memory_order_release);
}

void Transport::togglePlayStop() noexcept
{
    isPlaying() ? pause() : play();
}

bool Transport::isPlaying() const noexcept
{
    return playing.load(std::memory_order_acquire);
}

bool Transport::isRecording() const noexcept
{
    return recording.load(std::memory_order_acquire);
}

void Transport::setRecording(bool shouldRecord) noexcept
{
    recording.store(shouldRecord, std::memory_order_release);
    if (shouldRecord)
        playing.store(true, std::memory_order_release);
}

double Transport::getTempoBpm() const noexcept
{
    return tempoBpm.load(std::memory_order_acquire);
}

void Transport::setTempoBpm(double newTempo) noexcept
{
    tempoBpm.store(std::clamp(newTempo, 20.0, 300.0), std::memory_order_release);
}

void Transport::setTimeSignature(int numerator, int denominator) noexcept
{
    timeSigNumerator.store(std::clamp(numerator, 1, 32), std::memory_order_release);

    // Only note values that divide a whole note are meaningful; anything else
    // falls back to quarters rather than producing a nonsense bar length.
    const auto valid = denominator == 1 || denominator == 2 || denominator == 4
                    || denominator == 8 || denominator == 16;

    timeSigDenominator.store(valid ? denominator : 4, std::memory_order_release);
}

int Transport::getTimeSignatureNumerator() const noexcept
{
    return timeSigNumerator.load(std::memory_order_acquire);
}

int Transport::getTimeSignatureDenominator() const noexcept
{
    return timeSigDenominator.load(std::memory_order_acquire);
}

double Transport::getBeatsPerBar() const noexcept
{
    // A beat is a quarter note here, so 6/8 gives 6 * 4/8 = 3 beats to the bar.
    return timeSigNumerator.load(std::memory_order_acquire)
         * (4.0 / timeSigDenominator.load(std::memory_order_acquire));
}

double Transport::getPositionBeats() const noexcept
{
    return positionBeats.load(std::memory_order_acquire);
}

void Transport::setPositionBeats(double beats) noexcept
{
    positionBeats.store(std::max(0.0, beats), std::memory_order_release);
}

void Transport::advanceSamples(int numSamples, double sampleRate) noexcept
{
    if (! isPlaying() || sampleRate <= 0.0 || numSamples <= 0)
        return;

    const auto seconds = static_cast<double>(numSamples) / sampleRate;
    const auto beats = seconds * (getTempoBpm() / 60.0);
    const auto position = getPositionBeats();
    auto next = position + beats;
    double start = 0.0, end = 0.0;

    if (getActiveLoop(start, end))
    {
        const auto length = end - start;

        if (length > 0.0 && next >= end)
        {
            // Sent past the end by a click on the ruler, the song's loop
            // takes playback back to its start rather than somewhere inside.
            if (isSongLoopPlaying() && position >= end)
                next = start;
            else
                next = start + std::fmod(next - start, length);
        }
    }

    positionBeats.store(next, std::memory_order_release);
}

void Transport::setSongLoopRange(double startBeat, double endBeat) noexcept
{
    startBeat = std::max(0.0, startBeat);

    if (! (endBeat > startBeat))
    {
        clearSongLoop();
        return;
    }

    // End first, then start: the audio thread reading between the two stores
    // sees, at worst, the new end with the old start - still a real range.
    songLoopEndBeats.store(endBeat, std::memory_order_release);
    songLoopStartBeats.store(startBeat, std::memory_order_release);
}

void Transport::clearSongLoop() noexcept
{
    songLoopEndBeats.store(0.0, std::memory_order_release);
    songLoopStartBeats.store(0.0, std::memory_order_release);
}

bool Transport::hasSongLoop() const noexcept
{
    return getSongLoopEndBeats() > getSongLoopStartBeats();
}

double Transport::getSongLoopStartBeats() const noexcept
{
    return songLoopStartBeats.load(std::memory_order_acquire);
}

double Transport::getSongLoopEndBeats() const noexcept
{
    return songLoopEndBeats.load(std::memory_order_acquire);
}

void Transport::setSongLoopEnabled(bool shouldLoop) noexcept
{
    songLoopEnabled.store(shouldLoop, std::memory_order_release);
}

bool Transport::isSongLoopEnabled() const noexcept
{
    return songLoopEnabled.load(std::memory_order_acquire);
}

bool Transport::isSongLoopPlaying() const noexcept
{
    return isSongMode() && isSongLoopEnabled() && hasSongLoop();
}

bool Transport::getActiveLoop(double& start, double& end) const noexcept
{
    if (isSongLoopPlaying())
    {
        start = getSongLoopStartBeats();
        end = getSongLoopEndBeats();
        return end > start;
    }

    if (isLoopEnabled())
    {
        start = getLoopStartBeats();
        end = getLoopEndBeats();
        return end > start;
    }

    return false;
}

int Transport::samplesBeforeLoopWraps(int numSamples, double sampleRate) const noexcept
{
    double start = 0.0, end = 0.0;

    if (numSamples <= 0 || sampleRate <= 0.0 || ! isPlaying() || ! getActiveLoop(start, end))
        return numSamples;

    const auto position = getPositionBeats();
    const auto beatsPerSample = getTempoBpm() / 60.0 / sampleRate;

    if (position >= end || beatsPerSample <= 0.0)
        return numSamples;

    const auto untilEnd = static_cast<int>(std::ceil((end - position) / beatsPerSample - 1.0e-9));
    return std::clamp(untilEnd, 1, numSamples);
}

void Transport::setSongMode(bool shouldPlaySong) noexcept
{
    songMode.store(shouldPlaySong, std::memory_order_release);
}

bool Transport::isSongMode() const noexcept
{
    return songMode.load(std::memory_order_acquire);
}

void Transport::setLoopEnabled(bool shouldLoop) noexcept
{
    looping.store(shouldLoop, std::memory_order_release);
}

bool Transport::isLoopEnabled() const noexcept
{
    return looping.load(std::memory_order_acquire);
}

void Transport::setLoopRangeBeats(double startBeat, double endBeat) noexcept
{
    const auto safeStart = std::max(0.0, startBeat);
    loopStartBeats.store(safeStart, std::memory_order_release);
    loopEndBeats.store(std::max(safeStart + 0.25, endBeat), std::memory_order_release);
}

double Transport::getLoopStartBeats() const noexcept
{
    return loopStartBeats.load(std::memory_order_acquire);
}

double Transport::getLoopEndBeats() const noexcept
{
    return loopEndBeats.load(std::memory_order_acquire);
}

} // namespace djr
