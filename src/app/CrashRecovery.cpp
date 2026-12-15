#include "CrashRecovery.h"

#include <algorithm>

namespace djr::CrashRecovery
{

namespace
{
    juce::String keyFor(const juce::File& original)
    {
        if (original == juce::File())
            return "untitled";

        return juce::String::toHexString(original.getFullPathName().hashCode64());
    }

    juce::File noteFor(const juce::File& snapshot)
    {
        return snapshot.withFileExtension(".json");
    }

    void remove(const juce::File& folder, const juce::File& snapshot)
    {
        snapshot.deleteFile();
        noteFor(snapshot).deleteFile();
        // Where the serializer puts the plugin states of a project file.
        folder.getChildFile("PluginStates").getChildFile(snapshot.getFileNameWithoutExtension()).deleteRecursively();
    }
}

juce::File defaultFolder()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("DJR_Studio").getChildFile("Recovery");
}

juce::File snapshotFor(const juce::File& folder, const juce::File& original)
{
    return folder.getChildFile(keyFor(original) + ".djrs");
}

bool writeNote(const juce::File& folder, const juce::File& original)
{
    auto* object = new juce::DynamicObject();
    object->setProperty("original", original.getFullPathName());
    return noteFor(snapshotFor(folder, original)).replaceWithText(juce::JSON::toString(juce::var(object)));
}

std::vector<Entry> find(const juce::File& folder)
{
    std::vector<Entry> found;

    for (const auto& item : juce::RangedDirectoryIterator(folder, false, "*.djrs", juce::File::findFiles))
    {
        Entry entry;
        entry.snapshot = item.getFile();
        entry.time = entry.snapshot.getLastModificationTime();
        const auto note = juce::JSON::parse(noteFor(entry.snapshot));

        if (const auto path = note.getProperty("original", {}).toString(); path.isNotEmpty())
            entry.original = juce::File(path);

        // Without its note it is only known to be of an unsaved project when
        // it is that one's own name - anything else is not to be guessed at.
        if (entry.original == juce::File() && entry.snapshot.getFileNameWithoutExtension() != "untitled")
            continue;

        found.push_back(entry);
    }

    std::sort(found.begin(), found.end(), [] (const Entry& a, const Entry& b) { return a.time > b.time; });
    return found;
}

void discard(const juce::File& folder, const juce::File& original)
{
    remove(folder, snapshotFor(folder, original));
}

void discard(const juce::File& folder, const Entry& entry)
{
    remove(folder, entry.snapshot);
}

} // namespace djr::CrashRecovery
