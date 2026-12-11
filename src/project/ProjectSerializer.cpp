#include "ProjectSerializer.h"

namespace djr
{

namespace
{
    /** A plugin's saved state, as text in the project file, past this size is
        written beside it instead. Parsing a hundred megabytes of JSON takes
        minutes in a debug build and seconds in a release one, and a plugin
        that keeps audio in its state (Tesla does) reaches that. */
    constexpr int externalStateThreshold = 256 * 1024;

    const char* const stateFolderName = "PluginStates";

    juce::File getStateFolder(const juce::File& projectFile)
    {
        return projectFile.getParentDirectory()
                          .getChildFile(stateFolderName)
                          .getChildFile(projectFile.getFileNameWithoutExtension());
    }

    /** A name for some bytes: two unrelated 64-bit hashes and the length, so
        that two different states are not going to share a file. (The crypto
        hashes live in a JUCE module the app does not use.) */
    juce::String hashOf(const juce::MemoryBlock& block)
    {
        const auto* bytes = static_cast<const juce::uint8*>(block.getData());
        juce::uint64 fnv = 14695981039346656037ull;
        juce::uint64 other = 5381ull;

        for (size_t i = 0; i < block.getSize(); ++i)
        {
            fnv = (fnv ^ bytes[i]) * 1099511628211ull;
            other = (other * 0x9E3779B97F4A7C15ull) + bytes[i] + (other >> 29);
        }

        return juce::String::toHexString(static_cast<juce::int64>(fnv)) + juce::String::toHexString(static_cast<juce::int64>(other))
             + "-" + juce::String(static_cast<juce::int64>(block.getSize()));
    }

    struct StateFile
    {
        juce::String name;
        juce::MemoryBlock data;
    };

    /** Replaces every large "state" in the tree with the name of a file to
        keep it in. The tree is the caller's own copy: the project's plugin
        entries are shared with it and must not change. */
    void externalise(juce::var& value, std::vector<StateFile>& files)
    {
        if (auto* array = value.getArray())
        {
            for (auto& item : *array)
                externalise(item, files);

            return;
        }

        auto* object = value.getDynamicObject();

        if (object == nullptr)
            return;

        const auto state = object->getProperty("state");

        if (state.isString() && state.toString().length() >= externalStateThreshold)
        {
            const auto text = state.toString();
            juce::MemoryBlock block;

            // Only what comes back byte for byte is moved out; anything else
            // stays where it was rather than be changed in passing.
            if (block.fromBase64Encoding(text) && block.getSize() > 0 && block.toBase64Encoding() == text)
            {
                const auto name = hashOf(block) + ".bin";
                object->setProperty("state", juce::String());
                object->setProperty("stateFile", name);
                files.push_back({ name, block });
            }

            return;
        }

        for (const auto& property : object->getProperties())
        {
            auto child = property.value;
            externalise(child, files);
        }
    }

    /** The reverse: every "stateFile" is read back into its "state". */
    void internalise(juce::var& value, const juce::File& folder)
    {
        if (auto* array = value.getArray())
        {
            for (auto& item : *array)
                internalise(item, folder);

            return;
        }

        auto* object = value.getDynamicObject();

        if (object == nullptr)
            return;

        const auto name = object->getProperty("stateFile").toString();

        if (name.isNotEmpty())
        {
            juce::MemoryBlock block;

            // A file that is gone leaves the plugin with its defaults; the
            // project itself still opens.
            if (! name.containsAnyOf("/\\") && folder.getChildFile(name).loadFileAsData(block))
                object->setProperty("state", block.toBase64Encoding());

            object->removeProperty("stateFile");
            return;
        }

        for (const auto& property : object->getProperties())
        {
            auto child = property.value;
            internalise(child, folder);
        }
    }
}

bool ProjectSerializer::save(const Project& project, const juce::File& file, juce::String& error) const
{
    if (! file.getParentDirectory().createDirectory())
    {
        error = "Cannot create project directory";
        return false;
    }

    auto tree = project.toVar().clone();
    std::vector<StateFile> stateFiles;
    externalise(tree, stateFiles);

    const auto folder = getStateFolder(file);
    juce::StringArray kept;

    if (! stateFiles.empty())
    {
        if (! folder.createDirectory())
        {
            error = "Cannot create plugin state directory";
            return false;
        }

        // The state first, then the project that points at it: a failure in
        // between leaves the old project file with all its files.
        for (const auto& stateFile : stateFiles)
        {
            kept.add(stateFile.name);
            const auto target = folder.getChildFile(stateFile.name);

            // Named by what is in it, so the same name is the same state.
            if (target.getSize() == static_cast<juce::int64>(stateFile.data.getSize()))
                continue;

            if (! target.replaceWithData(stateFile.data.getData(), stateFile.data.getSize()))
            {
                error = "Cannot write plugin state file";
                return false;
            }
        }
    }

    const auto json = juce::JSON::toString(tree, true);
    if (! file.replaceWithText(json))
    {
        error = "Cannot write project file";
        return false;
    }

    // States this project no longer has. Only its own folder is touched: other
    // projects can share the directory.
    if (folder.isDirectory())
    {
        for (const auto& entry : juce::RangedDirectoryIterator(folder, false, "*.bin", juce::File::findFiles))
            if (! kept.contains(entry.getFile().getFileName()))
                entry.getFile().deleteFile();

        if (kept.isEmpty() && folder.getNumberOfChildFiles(juce::File::findFilesAndDirectories) == 0)
            folder.deleteFile();
    }

    error.clear();
    return true;
}

bool ProjectSerializer::load(Project& project, const juce::File& file, juce::String& error) const
{
    if (! file.existsAsFile())
    {
        error = "Project file does not exist";
        return false;
    }

    juce::var parsed;
    const auto result = juce::JSON::parse(file.loadFileAsString(), parsed);
    if (result.failed())
    {
        error = result.getErrorMessage();
        return false;
    }

    internalise(parsed, getStateFolder(file));

    project.fromVar(parsed);
    project.projectFile = file;
    error.clear();
    return true;
}

} // namespace djr
