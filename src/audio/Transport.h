#pragma once

#include <atomic>

namespace djr
{

class Transport
{
public:
    void play() noexcept;
    void stop() noexcept;
    void pause() noexcept;
    void togglePlayStop() noexcept;

    bool isPlaying() const noexcept;
    bool isRecording() const noexcept;
    void setRecording(bool shouldRecord) noexcept;

    double getTempoBpm() const noexcept;
    void setTempoBpm(double newTempo) noexcept;

    /** Time signature. Everything else in the app counts in quarter notes, so
        this only decides how long a bar is: 6/8 is six eighths, which is three
        quarter note beats.
    */
    void setTimeSignature(int numerator, int denominator) noexcept;
    int getTimeSignatureNumerator() const noexcept;
    int getTimeSignatureDenominator() const noexcept;
    /** Quarter note beats in one bar, derived from the signature. */
    double getBeatsPerBar() const noexcept;

    double getPositionBeats() const noexcept;
    void setPositionBeats(double beats) noexcept;
    void advanceSamples(int numSamples, double sampleRate) noexcept;

    /** Song mode plays the timeline; pattern mode loops the active pattern. */
    void setSongMode(bool shouldPlaySong) noexcept;
    bool isSongMode() const noexcept;

    /** Pattern mode wraps playback inside [loopStart, loopEnd). */
    void setLoopEnabled(bool shouldLoop) noexcept;
    bool isLoopEnabled() const noexcept;
    void setLoopRangeBeats(double startBeat, double endBeat) noexcept;
    double getLoopStartBeats() const noexcept;
    double getLoopEndBeats() const noexcept;

    /** The playlist's loop region: a stretch of the song dragged out on its
        ruler, as in FL. While one is set, song mode plays it over and over;
        pattern mode keeps its own loop above. An empty range clears it.
    */
    void setSongLoopRange(double startBeat, double endBeat) noexcept;
    void clearSongLoop() noexcept;
    bool hasSongLoop() const noexcept;
    /** The playlist's loop button. Off - the default - a region is kept but
        not played, and dragging on the ruler scrubs instead of marking one.
    */
    void setSongLoopEnabled(bool shouldLoop) noexcept;
    bool isSongLoopEnabled() const noexcept;
    /** Song mode, the button on and a region to play: playback loops it. */
    bool isSongLoopPlaying() const noexcept;
    double getSongLoopStartBeats() const noexcept;
    double getSongLoopEndBeats() const noexcept;

    /** The piano roll's loop region - the pattern mode twin of the song's,
        dragged out on the roll's ruler, with its own button. It stays inside
        the pattern: cut at the pattern's end, and ignored (the whole pattern
        loops, as before) when it starts past it.
    */
    void setPatternLoopRange(double startBeat, double endBeat) noexcept;
    void clearPatternLoop() noexcept;
    bool hasPatternLoop() const noexcept;
    void setPatternLoopEnabled(bool shouldLoop) noexcept;
    bool isPatternLoopEnabled() const noexcept;
    /** Pattern mode looping, the button on and a region inside the pattern. */
    bool isPatternLoopPlaying() const noexcept;
    double getPatternLoopStartBeats() const noexcept;
    double getPatternLoopEndBeats() const noexcept;

    /** How many of the next `numSamples` play before the loop comes round:
        all of them when it does not come round inside the block. The engine
        renders the block in two parts there, so the first beat of the loop
        is struck on time instead of late by whatever the block overshot.
    */
    int samplesBeforeLoopWraps(int numSamples, double sampleRate) const noexcept;

private:
    /** The loop playback follows now - the song's region in song mode when
        there is one, otherwise the pattern loop when it is on. */
    bool getActiveLoop(double& start, double& end) const noexcept;
    /** The loop region being played now, song's or pattern's, if any. */
    bool getPlayingRegion(double& start, double& end) const noexcept;

    /** A loop region: its range in beats and its button. */
    struct Region
    {
        std::atomic<double> start { 0.0 };
        std::atomic<double> end { 0.0 };
        std::atomic<bool> enabled { false };

        void setRange(double startBeat, double endBeat) noexcept;
        void clear() noexcept;
        bool hasRange() const noexcept;
    };

    std::atomic<bool> playing { false };
    std::atomic<bool> recording { false };
    std::atomic<double> tempoBpm { 120.0 };
    std::atomic<int> timeSigNumerator { 4 };
    std::atomic<int> timeSigDenominator { 4 };
    std::atomic<double> positionBeats { 0.0 };
    std::atomic<bool> songMode { false };
    std::atomic<bool> looping { false };
    std::atomic<double> loopStartBeats { 0.0 };
    std::atomic<double> loopEndBeats { 16.0 };
    Region songLoop, patternLoop;
};

} // namespace djr
