#pragma once

#include "midi/MidiNote.h"

#include <juce_core/juce_core.h>
#include <vector>

namespace djr::drums
{

/** One drum hit of a groove: which drum, when (in beats from its start), how hard. */
struct GrooveHit
{
    int voice = 0;
    double beat = 0.0;
    float velocity = 0.8f;
};

/** A ready-made two bar drum pattern - DJR Drums' Demo tab. Written for
    DJR Drums' voices on the General MIDI notes, so it plays the same on any
    GM kit once it is in a pattern.
*/
struct Groove
{
    juce::String id;      ///< stable, for drag and drop
    juce::String name;
    juce::String style;   ///< the heading it is listed under
    double bpm = 90.0;    ///< the tempo it was made at - a suggestion only
    double lengthBeats = 8.0;
    std::vector<GrooveHit> hits;   ///< sorted by beat
};

/** Every groove, grouped by style in the order they are listed. */
const std::vector<Groove>& grooves();
/** The styles, in order. */
juce::StringArray grooveStyles();
/** The groove with this id, or nullptr. */
const Groove* findGroove(const juce::String& id);

/** The groove as pattern notes, starting `startBeat` beats in: one step long
    each, on the drum's General MIDI note. */
juce::Array<MidiNote> grooveNotes(const Groove& groove, double startBeat = 0.0);

/** What a groove is dragged as: "djr:groove:<id>". */
inline const juce::String grooveDragPrefix { "djr:groove:" };

} // namespace djr::drums
