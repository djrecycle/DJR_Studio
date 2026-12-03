#pragma once

#include "DrumEngine.h"

#include <juce_core/juce_core.h>

#include <memory>
#include <vector>

namespace djr::drums
{

/** A named kit: how every pad is set. Factory kits are in the program; the
    user's are files.
*/
struct Kit
{
    juce::String name;
    Settings settings {};
    /** Where a user kit lives. No file for a factory one. */
    juce::File file;

    bool isFactory() const noexcept { return file == juce::File(); }
};

/** The kits that come with DJR Drums, in the order they are listed. The first
    is what a fresh instance starts with.
*/
const std::vector<Kit>& getFactoryKits();

/** What the user saved in `folder`, sorted by name. A file that does not read
    as a kit is left out.
*/
std::vector<Kit> loadUserKits(const juce::File& folder);
/** Writes a kit, replacing the user's own of the same name. Returns the file,
    or none when the name is unusable or the disk refused.
*/
juce::File saveUserKit(const juce::File& folder, const juce::String& name, const Settings& settings);

/** Pad by pad, under the same ids a project uses. */
std::unique_ptr<juce::XmlElement> settingsToXml(const Settings& settings);
/** Whatever the XML does not mention keeps its default. */
Settings settingsFromXml(const juce::XmlElement& xml);

/** The file extension of a user kit. */
inline constexpr const char* kitFileExtension = ".djrkit";

} // namespace djr::drums
