#pragma once

#include "AudioClip.h"
#include "PatternPlacement.h"

#include <memory>
#include <vector>

namespace djr
{

class Mixer;

/** Clips copied out of the playlist - pattern placements and audio clips -
    to be put back somewhere else: FL's Ctrl+C, Ctrl+V and Ctrl+B there.

    Kept as the clips were, relative to one another: the first track and the
    earliest start are the origin, so a paste lands with its shape intact.
*/
class PlaylistClipboard
{
public:
    /** A clip in the playlist: on `trackIndex`, the `clipIndex`th placement
        of a MIDI track or audio clip of an audio track. */
    struct ClipRef
    {
        int trackIndex = -1;
        int clipIndex = -1;
        bool operator==(const ClipRef& other) const noexcept
        {
            return trackIndex == other.trackIndex && clipIndex == other.clipIndex;
        }
    };

    /** Replaces what is held with `clips`. Ones that are not there are left out. */
    void copy(const Mixer& mixer, const std::vector<ClipRef>& clips, double tempoBpm);

    bool isEmpty() const noexcept { return items.empty(); }

    /** From the earliest start held to the latest end. */
    double getSpanBeats() const noexcept { return spanBeats; }
    /** The earliest start held, and the first track. */
    double getStartBeat() const noexcept { return startBeat; }
    int getFirstTrack() const noexcept { return firstTrack; }

    /** Puts a copy of everything held into the playlist, its earliest start at
        `atBeat` and its first track at `firstTrackIndex`. A clip only goes to
        a track of its own kind - a pattern to a MIDI track, audio to an audio
        track; one that has no such track is left out. Returns what was added.
    */
    std::vector<ClipRef> paste(Mixer& mixer, int firstTrackIndex, double atBeat) const;

    /** Ctrl+V: onto `preferredTrack` - the track picked last - so a clip
        copied from one track can be put on another. When nothing held can go
        there (audio with a MIDI track picked, or the other way round), back
        onto the tracks it was copied from, rather than nowhere.
    */
    std::vector<ClipRef> pasteOnto(Mixer& mixer, int preferredTrack, double atBeat) const;

private:
    struct Item
    {
        int trackOffset = 0;
        double beatOffset = 0.0;
        bool isPattern = true;
        PatternPlacement placement;
        std::shared_ptr<const AudioClip> audio;
    };

    std::vector<Item> items;
    double spanBeats = 0.0;
    double startBeat = 0.0;
    int firstTrack = 0;
};

/** Every clip in the playlist. */
std::vector<PlaylistClipboard::ClipRef> getAllPlaylistClips(const Mixer& mixer);

} // namespace djr
