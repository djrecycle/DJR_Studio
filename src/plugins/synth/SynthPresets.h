#pragma once

#include "SynthParameters.h"

#include <juce_core/juce_core.h>

#include <vector>

namespace djr::synth
{

/** A named sound. Factory ones are in the program; the user's are files. */
struct Preset
{
    juce::String name;
    juce::String category;
    Values values {};
    /** Where a user preset lives. No file for a factory one. */
    juce::File file;

    bool isFactory() const noexcept { return file == juce::File(); }
};

/** The factory sounds, category by category, in the order they are listed. */
const std::vector<Preset>& getFactoryPresets();

/** What the user saved, read from `folder` and sorted by name. A file that does
    not read as a preset is left out.
*/
std::vector<Preset> loadUserPresets(const juce::File& folder);
/** Writes a preset, replacing the user's own of the same name. Returns the
    file, or none when the name is unusable or the disk refused.
*/
juce::File saveUserPreset(const juce::File& folder, const juce::String& name, const Values& values);

std::unique_ptr<juce::XmlElement> valuesToXml(const Values& values);
/** Whatever the XML does not mention keeps its default, so a sound saved before
    a parameter existed still comes back as it was.
*/
Values valuesFromXml(const juce::XmlElement& xml);

} // namespace djr::synth
