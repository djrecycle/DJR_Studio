#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace djr
{

/** `description` with a file the plugin can be loaded from again.

    A running VST3 describes itself by the library inside its bundle
    (Name.vst3/Contents/x86_64-linux/Name.so), but the VST3 format only
    takes the bundle itself: saved as it is, the plugin could not be found
    when the project was opened again. Everything else is left alone.
*/
inline juce::PluginDescription withLoadablePluginFile(juce::PluginDescription description)
{
    if (description.pluginFormatName != "VST3" || ! juce::File::isAbsolutePath(description.fileOrIdentifier))
        return description;

    const juce::File file(description.fileOrIdentifier);

    if (file.hasFileExtension(".vst3"))
        return description;

    for (auto folder = file.getParentDirectory(); folder != folder.getParentDirectory(); folder = folder.getParentDirectory())
    {
        if (folder.hasFileExtension(".vst3"))
        {
            description.fileOrIdentifier = folder.getFullPathName();
            break;
        }
    }

    return description;
}

/** `description` as a project file keeps it: loadable again (above), and
    the same every time the same plugin is described.

    JUCE stamps lastInfoUpdateTime with the current time whenever a running
    plugin is asked for its description. Kept, it made the project look
    changed every time it was looked at: the close prompt asked to save a
    project that had just been saved, and auto-save rewrote it every minute.
*/
inline juce::PluginDescription describedForProject(const juce::PluginDescription& description)
{
    auto result = withLoadablePluginFile(description);
    result.lastInfoUpdateTime = juce::Time();
    return result;
}

} // namespace djr
