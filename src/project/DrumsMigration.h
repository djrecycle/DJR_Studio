#pragma once

#include "Project.h"

#include <juce_core/juce_core.h>

namespace djr::DrumsMigration
{

/** What moving a project's Drums tracks over to DJR Drums did, for telling
    the user afterwards.
*/
struct Report
{
    int tracksMoved = 0;
    /** The user's own samples, now layered on the DJR Drums pad of the same note. */
    int samplesCarried = 0;
    /** The sampler's built-in starter sounds, left behind for DJR Drums' own. */
    int startersDropped = 0;
    /** Pads DJR Drums has no drum for, moved to a "Drums (extra)" track. */
    int padsToExtra = 0;
    int notesToExtra = 0;
    /** Sample files that were no longer there; their pads play DJR Drums' sound. */
    juce::StringArray missingFiles;
    /** The tracks made to hold the extra pads. */
    juce::StringArray extraTracks;
};

/** The tracks to move: MIDI tracks called Drums whose instrument is still DJR
    MIDI Sampler - the drums a project got before DJR Drums existed.
*/
juce::Array<int> findCandidates(const Project& project);

/** Moves every candidate track to DJR Drums, in the project's data:

    - each pad the sampler had a sample of the user's own on goes onto the
      DJR Drums drum on the same note, at the same level, layered over its
      synthesis (the Mix knob at its default plays the sample alone);
    - the sampler's starter sounds (midi-sampler-pad-*.wav, made by the app,
      not by the user) are left behind - DJR Drums has its own;
    - pads on notes DJR Drums has no drum for (40, 43, 44, 47, 50...) and
      keyboard-mode pads go, with the notes they played, to a new track
      "Drums (extra)" holding a DJR MIDI Sampler with just those pads - so
      nothing that made a sound stops making it. It is added after the last
      track, which leaves every saved track index (buses, sends) pointing
      where it did.

    The caller loads the project again from the data afterwards.
*/
Report migrate(Project& project);

/** True for a sample the sampler wrote itself from a built-in starter sound. */
bool isStarterSample(const juce::File& file);

/** Name given to a track holding the pads DJR Drums has no drum for. */
juce::String extraTrackName(const juce::String& drumsTrackName);

} // namespace djr::DrumsMigration
