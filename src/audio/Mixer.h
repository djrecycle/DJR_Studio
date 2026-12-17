#pragma once

#include "MasterBus.h"
#include "AlignmentDelay.h"
#include "Track.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <atomic>
#include <memory>
#include <vector>

namespace djr
{

class Mixer
{
public:
    static constexpr int maxTracks = 64;
    /** Stands for the master wherever an index says which track's inserts are
        meant: one past every slot a real track can have, and not -1, which
        already means "no track" everywhere else.
    */
    static constexpr int masterTrackIndex = maxTracks;

    Mixer();

    /** `numChannels` is how many the output device actually has - the summing
        buffers, bus buffers and alignment delays are all sized to it, not
        pinned to stereo, so a device with more outputs does not silently lose
        latency compensation on the channels past the second.
    */
    void prepare(double sampleRate, int blockSize, int numChannels = 2);

    /** Works out how much each track must be held back so everything lands on
        the master together, and hands the amounts to the delay lines.

        Message thread only: it reads plugin latencies, which means taking the
        locks that guard each track's plugins. Call it after anything that could
        change a chain, and periodically - a plugin may change its own latency
        while it runs.
    */
    void refreshLatencyCompensation();

    /** How long each track must be held back, worked out from the graph alone.

        Pulled out of refreshLatencyCompensation so the arithmetic can be tested
        without a plugin that reports latency: give it the latencies, which track
        is a bus, and where each one sends its main output, and it answers with
        the hold for each. `longestPathOut` receives the latency the whole mix
        ends up carrying.

        `destinations` holds the main output of each track: an index into the
        same arrays, or anything outside them for the master.
    */
    static std::vector<int> computeLatencyHolds(const std::vector<int>& ownLatency,
                                                const std::vector<bool>& isBus,
                                                const std::vector<int>& destinations,
                                                int& longestPathOut);

    /** The same arithmetic, written into a vector the caller already owns.

        refreshLatencyCompensation runs at UI rate against the lock the audio
        thread only try-locks, so it reuses a buffer rather than allocating one
        every time; the overload above is the one that reads nicely in a test.
    */
    static void computeLatencyHolds(const std::vector<int>& ownLatency,
                                    const std::vector<bool>& isBus,
                                    const std::vector<int>& destinations,
                                    std::vector<int>& holdsOut,
                                    int& longestPathOut);
    /** Delay applied to `index` right now, for the UI to report. */
    int getLatencyCompensationSamples(int index) const;
    /** The latest path through the graph, which is the latency the whole mix
        now carries.
    */
    int getReportedLatencySamples() const noexcept;
    /** How many channels the summing buffers and alignment delays were last
        sized for - what prepare()'s numChannels was clamped to.
    */
    int getPreparedChannelCount() const noexcept;
    void process(juce::AudioBuffer<float>& output, const TrackPlaybackContext& context);

    /** Adds a track at any time; it is prepared before the audio thread can see it. */
    Track* addTrack(std::unique_ptr<Track> track);

    /** FL's Ctrl+H: every track lets go of every note on its next block -
        stuck ones included - and its instrument drops what is still ringing.
        Message thread; the audio thread does the letting go. */
    void panic();
    /** Swaps the track at `index` for another one, keeping every other index
        where it was. Loading a project uses this to turn a slot into the kind of
        track the file asks for without shuffling the ones around it.
    */
    Track* replaceTrack(int index, std::unique_ptr<Track> track);
    /** Adds a copy of the track at `index` to the end of the list and returns
        its index, or -1 when there is no such track or the mixer is full.

        The copy gets everything the track itself holds: its clips or its
        patterns and where they sit, volume, pan, trim, polarity and mute,
        the channel settings, EQ and compressor, the preview synth, automation, and the
        output and sends. Not copied: plugins, which only the app can create
        (it restores them from their saved state), solo, so two tracks do not
        suddenly both solo, and freeze, so unfreezing one never touches the
        other's render - the copy simply plays live.

        At the end rather than next to the original: every destination is a
        track index, and shifting the tracks after it would mean rewriting
        every route that points past it.
    */
    int duplicateTrack(int index, const juce::String& newName);
    bool removeTrack(int index);
    int getNumTracks() const noexcept;
    Track* getTrack(int index) noexcept;
    const Track* getTrack(int index) const noexcept;
    int indexOf(const Track* track) const noexcept;

    /** Track that receives live MIDI when nothing is record-armed. */
    void setLiveMidiTarget(int trackIndex) noexcept;
    int getLiveMidiTarget() const noexcept;
    /** The track `plugin` sits on - as its instrument or one of its inserts -
        when live playing goes to that track: it is armed, or with nothing
        armed it is the live target. -1 otherwise. Message thread.
    */
    int liveTrackFor(const juce::AudioProcessor& plugin) noexcept;

    // Routing ----------------------------------------------------------------
    /** Whether `trackIndex` may feed `destination`.

        False for anything that is not a bus, for a track feeding itself, and
        for any route that would come back round to `trackIndex` - the mixer is
        the only place that can see the whole graph, which is why routing is set
        through here rather than straight on the track.
    */
    bool canRoute(int trackIndex, int destination) const;
    /** Points a track's main output at a bus, or at master with -1. Returns
        false and changes nothing when the route would feed back.
    */
    bool setTrackOutput(int trackIndex, int destination);
    /** Sets one send slot. A destination of -1 switches the slot off. */
    bool setTrackSend(int trackIndex, int slot, const TrackSend& send);

    /** The order tracks are processed in, sources before the buses they feed.
        Exposed so the tests can check the ordering itself rather than only its
        audible result.
    */
    std::vector<int> getProcessOrder() const;

    /** The track that holds the master's insert effects. It is in no track
        list, plays no clips and has no fader of its own - MasterBus keeps that -
        it is a Track so the inserts get the same locking, windows and saving
        every other track's have. The inserts run on the finished sum, before
        the master fader.
    */
    Track& getMasterTrack() noexcept;
    /** getTrack, but masterTrackIndex answers with the master's. */
    Track* getTrackOrMaster(int index) noexcept;
    const Track* getTrackOrMaster(int index) const noexcept;

    MasterBus& getMasterBus() noexcept;
    const MasterBus& getMasterBus() const noexcept;

    /** Plays only the track at `index` - and the buses it feeds, so its sound
        still goes through them - as though it were the one soloed track. The
        user's own solo buttons are ignored while this is set; -1 switches it off.

        This is what stem export renders each stem with: the mixer itself does
        the routing, so a stem carries its fader, pan, inserts and bus effects
        exactly as the mix does, and the stems add back up to the mixdown.

        The master's inserts are skipped meanwhile: a compressor fed one track
        at a time does something else than it does to the mix, so running it
        would be what stops the stems adding up. They sum to the mix as it
        reaches those inserts; the master fader still applies. The master EQ
        and limiter, after the inserts, are skipped with them.
    */
    void setIsolatedTrack(int index) noexcept;
    int getIsolatedTrack() const noexcept;

private:
    /** Recomputes the process order. The caller must hold `trackLock`.

        A topological sort over "track feeds bus" edges, so a bus is never asked
        for its sound before everything routed into it has produced any. Routing
        validation keeps the graph acyclic; if a cycle ever did get in, the
        tracks left over are appended in index order rather than dropped, so the
        audio thread is never handed a partial list.
    */
    void rebuildProcessOrder();
    /** canRoute without taking the lock, so a check and the write that follows
        it can share one.
    */
    bool canRouteUnlocked(int trackIndex, int destination) const;
    /** Every destination `trackIndex` feeds, main output first. Returns how many
        were written. Caller must hold `trackLock`.
    */
    int collectDestinations(int trackIndex, int* destinationsOut) const;
    /** Whether `from` reaches `to` by following the routing. Caller holds the lock. */
    bool reaches(int from, int to) const;

    std::vector<std::unique_ptr<Track>> tracks;
    MasterBus masterBus;
    std::unique_ptr<Track> masterTrack;
    juce::AudioBuffer<float> scratchBuffer;
    /** The pre-fader copy, filled only for tracks that have a pre-fader send. */
    juce::AudioBuffer<float> preFaderBuffer;
    /** The MIDI handed to each track in turn. One buffer for the whole pass is
        enough - processAudio clears it before it writes - and it is a member so
        that adding an event does not have to reach for the heap: a buffer
        constructed inside the loop starts with no storage at all, so the first
        note of every block on every track paid for an allocation.
    */
    juce::MidiBuffer scratchMidi;
    /** One summing buffer per track index; only the bus ones are ever used.
        Allocated once in prepare, because the audio thread cannot allocate.
    */
    std::vector<juce::AudioBuffer<float>> busBuffers;
    /** Source-before-destination order, rebuilt whenever the graph changes. */
    std::vector<int> processOrder;
    /** One per track: the main output, and the pre-fader tap that feeds sends.
        Both need the same hold-back or a send would arrive before the signal it
        was split from.
    */
    std::vector<std::unique_ptr<AlignmentDelay>> outputDelays;
    std::vector<std::unique_ptr<AlignmentDelay>> preFaderDelays;
    std::atomic<int> reportedLatency { 0 };
    /** Audio-thread scratch for the solo pass; a member so it never allocates. */
    std::vector<bool> audible;
    /** Message-thread scratch for the latency pass. Members for the same reason
        as `audible`: the refresh runs at UI rate and holds a lock the audio
        thread cannot wait for, so it must not touch the heap while it does.
    */
    std::vector<int> latencyOwn;
    std::vector<bool> latencyIsBus;
    std::vector<int> latencyDestinations;
    std::vector<int> latencyHolds;
    /** What was last written to the delay lines. An unchanged graph - which is
        nearly every tick, since the timer is only there to catch a plugin that
        changes its own latency mid-run - then costs no second lock at all.
    */
    std::vector<int> latencyApplied;
    /** Guards the track vector, the process order and the routing. The audio
        thread only ever try-locks it.
    */
    mutable juce::SpinLock trackLock;
    std::atomic<int> liveMidiTarget { 0 };
    std::atomic<int> isolatedTrack { -1 };
    double preparedSampleRate = 44100.0;
    int preparedBlockSize = 512;
    int preparedNumChannels = 2;
};

} // namespace djr
