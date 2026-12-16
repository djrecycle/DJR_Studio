#include "PlaylistClipboard.h"

#include "AudioTrack.h"
#include "Mixer.h"
#include "MidiTrack.h"

#include <limits>

namespace djr
{

void PlaylistClipboard::copy(const Mixer& mixer, const std::vector<ClipRef>& clips, double tempoBpm)
{
    std::vector<Item> held;
    auto earliest = std::numeric_limits<double>::max();
    auto latestEnd = 0.0;
    auto topTrack = std::numeric_limits<int>::max();

    for (const auto& ref : clips)
    {
        Item item;
        double start = 0.0, end = 0.0;
        const auto* track = mixer.getTrack(ref.trackIndex);

        if (const auto* midiTrack = dynamic_cast<const MidiTrack*>(track))
        {
            const auto placements = midiTrack->getPlacements();

            if (! juce::isPositiveAndBelow(ref.clipIndex, static_cast<int>(placements.size())))
                continue;

            item.placement = placements[static_cast<size_t>(ref.clipIndex)];
            start = item.placement.startBeat;
            end = item.placement.getEndBeat();
        }
        else if (const auto* audioTrack = dynamic_cast<const AudioTrack*>(track))
        {
            const auto snapshot = audioTrack->getClipsSnapshot();

            if (! juce::isPositiveAndBelow(ref.clipIndex, static_cast<int>(snapshot.size()))
                || snapshot[static_cast<size_t>(ref.clipIndex)] == nullptr)
                continue;

            // A copy of the clip - its samples shared, not copied - so a cut
            // or a later edit of the one in the playlist leaves this alone.
            const auto* clip = snapshot[static_cast<size_t>(ref.clipIndex)];
            item.isPattern = false;
            item.audio = clip->duplicate();
            start = clip->getStartBeat();
            end = start + clip->getLengthBeats(tempoBpm);
        }
        else
        {
            continue;
        }

        item.trackOffset = ref.trackIndex;
        item.beatOffset = start;
        earliest = juce::jmin(earliest, start);
        latestEnd = juce::jmax(latestEnd, end);
        topTrack = juce::jmin(topTrack, ref.trackIndex);
        held.push_back(std::move(item));
    }

    if (held.empty())
        return;

    for (auto& item : held)
    {
        item.trackOffset -= topTrack;
        item.beatOffset -= earliest;
    }

    items = std::move(held);
    startBeat = earliest;
    spanBeats = latestEnd - earliest;
    firstTrack = topTrack;
}

std::vector<PlaylistClipboard::ClipRef> PlaylistClipboard::paste(Mixer& mixer, int firstTrackIndex, double atBeat) const
{
    std::vector<ClipRef> added;

    for (const auto& item : items)
    {
        const auto trackIndex = firstTrackIndex + item.trackOffset;
        auto* track = mixer.getTrack(trackIndex);
        const auto start = juce::jmax(0.0, atBeat + item.beatOffset);

        if (item.isPattern)
        {
            auto* midiTrack = dynamic_cast<MidiTrack*>(track);

            if (midiTrack == nullptr)
                continue;

            const auto before = midiTrack->getPlacements().size();
            auto placement = item.placement;
            placement.startBeat = start;
            midiTrack->addPlacement(placement);

            if (midiTrack->getPlacements().size() > before)
                added.push_back({ trackIndex, static_cast<int>(before) });
        }
        else
        {
            auto* audioTrack = dynamic_cast<AudioTrack*>(track);

            if (audioTrack == nullptr || item.audio == nullptr)
                continue;

            auto clip = item.audio->duplicate();

            if (clip == nullptr)
                continue;

            clip->setStartBeat(start);
            const auto before = audioTrack->getNumClips();
            audioTrack->addClip(std::move(clip));

            if (audioTrack->getNumClips() > before)
                added.push_back({ trackIndex, before });
        }
    }

    return added;
}

std::vector<PlaylistClipboard::ClipRef> PlaylistClipboard::pasteOnto(Mixer& mixer, int preferredTrack, double atBeat) const
{
    if (juce::isPositiveAndBelow(preferredTrack, mixer.getNumTracks()) && preferredTrack != firstTrack)
        if (auto added = paste(mixer, preferredTrack, atBeat); ! added.empty())
            return added;

    return paste(mixer, firstTrack, atBeat);
}

std::vector<PlaylistClipboard::ClipRef> getAllPlaylistClips(const Mixer& mixer)
{
    std::vector<PlaylistClipboard::ClipRef> all;

    for (int trackIndex = 0; trackIndex < mixer.getNumTracks(); ++trackIndex)
    {
        const auto* track = mixer.getTrack(trackIndex);

        if (const auto* midiTrack = dynamic_cast<const MidiTrack*>(track))
            for (int i = 0; i < static_cast<int>(midiTrack->getPlacements().size()); ++i)
                all.push_back({ trackIndex, i });
        else if (const auto* audioTrack = dynamic_cast<const AudioTrack*>(track))
            for (int i = 0; i < audioTrack->getNumClips(); ++i)
                all.push_back({ trackIndex, i });
    }

    return all;
}

} // namespace djr
