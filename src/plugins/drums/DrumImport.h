#pragma once

#include "DrumKits.h"

#include <juce_core/juce_core.h>

#include <array>
#include <vector>

namespace djr::drums
{

/** A whole kit read from somewhere else: which file each drum gets.

    Three kinds of source:
    - a Hydrogen kit, each drum found by its instrument's name in drumkit.xml;
    - a folder of audio files, each matched to a drum by its name (and the
      names of the folders it is in) - "Kick 01.wav", "SD.wav", "Hats/Open.wav";
    - an SFZ file, each drum given the region playing its General MIDI note;
    - an SF2 SoundFont, the same by note from its drum preset, its samples
      written out as WAV files first, since a pad plays a file.

    A drum nothing matched keeps its synthesis. One file per drum: where a
    source has several for one - velocity layers, round robins - the loudest
    layer, or the first by name, is taken.
*/
struct ImportResult
{
    /** The kit's name, from the folder's or the file's. */
    juce::String name;
    SampleFiles samples {};
    /** Semitones, for a sample recorded at another note than its drum's. */
    std::array<float, numVoices> tune {};
    /** Decibels, at most 0: how much quieter the source plays each drum than
        its loudest one - an SF2 zone's attenuation, an SFZ region's volume. */
    std::array<float, numVoices> level {};
    /** Files or regions that fit no drum, for the user to hear about. */
    juce::StringArray unused;
    /** Drums a file was found for that turned out not to be audio this can
        read, as "Snare: file.wav" - those keep their own sound. Filled in by
        whoever loads the files (DrumsProcessor::importKit).
    */
    juce::StringArray unreadable;

    /** One sound of the source with a file to play. */
    struct Sound
    {
        juce::String name;
        juce::File file;
        /** The drum its name or note points at, or -1. */
        int voice = -1;
        float tune = 0.0f;
    };

    /** Every sound the source has, taken or not - one per sound, its loudest
        layer - for the user to pick another from. An SF2 gives only those
        taken, the rest never written out.
    */
    std::vector<Sound> sounds;
    /** Why nothing could be read at all; empty otherwise. */
    juce::String error;

    int countMatched() const noexcept;
};

/** The drum a file or folder name points at, or -1. Case and separators do
    not matter: "Hi-Hat_Open", "hihat open" and "OH" are the same.
*/
int voiceForName(const juce::String& name);

/** Every audio file under `folder`, at most three folders down. */
ImportResult importFolder(const juce::File& folder);
ImportResult importSfz(const juce::File& file);
/** `extractTo` is a folder the samples are written into - made if need be,
    one file per drum used.
*/
ImportResult importSf2(const juce::File& file, const juce::File& extractTo);
/** Whichever of the three `source` is, by what it is. */
ImportResult importKit(const juce::File& source, const juce::File& extractTo);
/** What could go on the drums an import left without a sample: for each,
    a sound of the kit no drum plays that is the same drum or close to it -
    a second snare on the rim, another hat - else, for a tom or a crash,
    another one's sample retuned. An empty file where the kit has nothing
    near it. `samples` and `tune` are each drum's now; `sounds` the kit's.
*/
std::array<ImportResult::Sound, numVoices> fillGaps(const SampleFiles& samples, const std::array<float, numVoices>& tune,
                                                    const std::vector<ImportResult::Sound>& sounds);

/** Whether `source` is something importKit takes. */
bool canImport(const juce::File& source);

/** How many drums importing `source` would give samples to, worked out
    from names and headers alone - no audio read, no file written.
*/
int countDrums(const juce::File& source);

/** A kit already on the computer, for the panel to offer by name. */
struct FoundKit
{
    juce::String name;
    juce::File source;
    int drums = 0;
};

/** Where Linux keeps drum kits other programs installed: Hydrogen's kits
    (the hydrogen-drumkits package), SoundFonts (fluid-soundfont-gm,
    avldrums.lv2-soundfont...), and the same in the user's home.
*/
juce::Array<juce::File> standardKitPlaces();

/** The kits in `places`: each folder of samples, SFZ and SF2 file one level
    in (an SFZ in its own folder too), each listed once however many links
    point at it, and only those that would give at least three drums a
    sample - a guitar kit or a piano SoundFont is left out. By name.
*/
std::vector<FoundKit> findKits(const juce::Array<juce::File>& places);

} // namespace djr::drums
