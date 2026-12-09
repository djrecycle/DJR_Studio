#include "Sessions.h"

#include "app/Settings.h"
#include "utils/FileUtils.h"

#include <algorithm>

namespace djr
{
namespace Sessions
{

namespace
{
    constexpr auto extension = ".djrs";
    constexpr auto recentKey = "recentSessions";
    constexpr int maxRecent = 20;
    constexpr int maxListed = 40;
    /** Leaves room for the extension within the usual 255 bytes of a name. */
    constexpr int maxNameBytes = 200;
}

juce::String cleanName(const juce::String& typed)
{
    auto name = juce::File::createLegalFileName(typed.trim()).trim();

    // A leading dot would hide the folder, and "." and ".." are not names.
    name = name.trimCharactersAtStart(". ").trimEnd();

    if (name.endsWithIgnoreCase(extension))
        name = name.dropLastCharacters(juce::String(extension).length()).trimEnd();

    while (name.getNumBytesAsUTF8() > static_cast<size_t>(maxNameBytes))
        name = name.dropLastCharacters(1);

    return name.trim();
}

juce::File fileFor(const juce::File& location, const juce::String& name)
{
    const auto cleaned = cleanName(name);
    return location.getChildFile(cleaned).getChildFile(cleaned + extension);
}

juce::String suggestName(const juce::File& location)
{
    const juce::String base("New Session");

    for (int number = 1;; ++number)
    {
        const auto name = number == 1 ? base : base + " " + juce::String(number);

        if (! location.getChildFile(name).exists())
            return name;
    }
}

juce::String findProblem(const juce::File& location, const juce::String& name)
{
    const auto cleaned = cleanName(name);

    if (cleaned.isEmpty())
        return TRANS("Type a name for the session.");

    // A folder that is already there may hold somebody's files, a session or
    // not; a new session never moves in with them.
    if (location.getChildFile(cleaned).exists())
        return TRANS("There is already something with that name in this folder.");

    if (location.existsAsFile())
        return TRANS("That location is a file, not a folder.");

    // The location itself may still have to be made: then it is the first
    // folder above it that does exist which has to allow that.
    auto existing = location;

    while (! existing.exists() && existing != existing.getParentDirectory())
        existing = existing.getParentDirectory();

    if (! existing.isDirectory() || ! existing.hasWriteAccess())
        return TRANS("You cannot write to that folder.");

    return {};
}

juce::Result createFolders(const juce::File& sessionFile)
{
    const auto folder = sessionFile.getParentDirectory();

    for (const auto* kind : { "Samples", "Recordings", "Renders" })
        if (const auto result = folder.getChildFile(kind).createDirectory(); result.failed())
            return result;

    return juce::Result::ok();
}

bool hasOwnFolder(const juce::File& sessionFile)
{
    return sessionFile != juce::File()
        && sessionFile.getParentDirectory().getFileName() == sessionFile.getFileNameWithoutExtension();
}

juce::File getMediaFolder(const juce::File& sessionFile, const juce::String& kind)
{
    return (hasOwnFolder(sessionFile) ? sessionFile.getParentDirectory()
                                      : FileUtils::getDefaultProjectRoot()).getChildFile(kind);
}

Summary readSummary(const juce::File& file)
{
    Summary summary;
    summary.file = file;
    summary.name = file.getFileNameWithoutExtension();
    summary.modified = file.getLastModificationTime();

    const auto parsed = juce::JSON::parse(file.loadFileAsString());

    if (const auto* object = parsed.getDynamicObject())
    {
        const auto tracks = object->getProperty("tracks");

        summary.readable = tracks.isArray();
        summary.numTracks = tracks.isArray() ? tracks.getArray()->size() : 0;
        summary.tempo = static_cast<double>(object->getProperty("tempo"));
    }

    return summary;
}

juce::StringArray withRecent(juce::StringArray paths, const juce::String& newest)
{
    paths.removeString(newest);
    paths.insert(0, newest);
    paths.removeEmptyStrings();

    if (paths.size() > maxRecent)
        paths.removeRange(maxRecent, paths.size() - maxRecent);

    return paths;
}

juce::StringArray loadRecent()
{
    juce::StringArray paths;
    const auto stored = juce::JSON::parse(Settings::get(recentKey));

    if (const auto* list = stored.getArray())
        for (const auto& path : *list)
            paths.add(path.toString());

    return paths;
}

void noteOpened(const juce::File& file)
{
    juce::Array<juce::var> list;

    for (const auto& path : withRecent(loadRecent(), file.getFullPathName()))
        list.add(path);

    Settings::set(recentKey, juce::JSON::toString(juce::var(list), true));
}

std::vector<Summary> findSessions(const juce::StringArray& recent, const juce::File& projectsFolder)
{
    juce::Array<juce::File> files;

    for (const auto& path : recent)
        if (juce::File::isAbsolutePath(path) && juce::File(path).existsAsFile())
            files.addIfNotAlreadyThere(juce::File(path));

    auto others = projectsFolder.findChildFiles(juce::File::findFiles, true, juce::String("*") + extension);

    std::stable_sort(others.begin(), others.end(), [] (const juce::File& a, const juce::File& b)
    {
        return a.getLastModificationTime() > b.getLastModificationTime();
    });

    for (const auto& file : others)
        files.addIfNotAlreadyThere(file);

    std::vector<Summary> found;

    for (const auto& file : files)
    {
        if (static_cast<int>(found.size()) >= maxListed)
            break;

        found.push_back(readSummary(file));
    }

    return found;
}

juce::var settingsToVar(const juce::StringPairArray& settings)
{
    auto* object = new juce::DynamicObject();
    const auto& keys = settings.getAllKeys();

    for (int i = 0; i < keys.size(); ++i)
        object->setProperty(keys[i], settings.getAllValues()[i]);

    return juce::var(object);
}

juce::StringPairArray settingsFromVar(const juce::var& settings)
{
    juce::StringPairArray values;

    if (const auto* object = settings.getDynamicObject())
        for (const auto& property : object->getProperties())
            values.set(property.name.toString(), property.value.toString());

    return values;
}

juce::StringPairArray readSettings(const juce::File& file)
{
    return settingsFromVar(juce::JSON::parse(file.loadFileAsString()).getProperty("settings", {}));
}

juce::Result updateSettings(const juce::File& file, const juce::var& settings, const juce::var& panelLayout)
{
    juce::var parsed;

    if (const auto result = juce::JSON::parse(file.loadFileAsString(), parsed); result.failed())
        return result;

    auto* object = parsed.getDynamicObject();

    if (object == nullptr)
        return juce::Result::fail("Not a session file");

    const auto same = [object] (const char* key, const juce::var& value)
    {
        return juce::JSON::toString(object->getProperty(key), true) == juce::JSON::toString(value, true);
    };

    if (same("settings", settings) && same("panelLayout", panelLayout))
        return juce::Result::ok();

    object->setProperty("settings", settings);
    object->setProperty("panelLayout", panelLayout);

    return file.replaceWithText(juce::JSON::toString(parsed, true))
               ? juce::Result::ok()
               : juce::Result::fail("Cannot write project file");
}

juce::File nextVersionFile(const juce::File& projectFile)
{
    // song_2 is version 2 of "song": the number after the last underscore,
    // when that is all digits, is the version - anything else is the name.
    auto base = projectFile.getFileNameWithoutExtension();
    auto version = 1;
    const auto underscore = base.lastIndexOfChar('_');

    if (underscore > 0)
    {
        const auto tail = base.substring(underscore + 1);

        if (tail.isNotEmpty() && tail.containsOnly("0123456789"))
        {
            version = tail.getIntValue();
            base = base.substring(0, underscore);
        }
    }

    const auto extension = projectFile.getFileExtension().isNotEmpty() ? projectFile.getFileExtension()
                                                                       : juce::String(".djrs");

    for (auto next = juce::jmax(2, version + 1);; ++next)
    {
        const auto candidate = projectFile.getSiblingFile(base + "_" + juce::String(next) + extension);

        if (! candidate.exists())
            return candidate;
    }
}

} // namespace Sessions
} // namespace djr
