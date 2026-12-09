#include "PluginManager.h"
#include "LoadablePluginFile.h"

#include "Lv2UiLibraryPinning.h"
#include "utils/Logger.h"

namespace djr
{

PluginManager::PluginManager()
{
    formatManager.addDefaultFormats();
    loadCache();
}

juce::File PluginManager::getCacheFile()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("DJR_Studio")
        .getChildFile("plugin-cache.xml");
}

void PluginManager::loadCache()
{
    const auto file = getCacheFile();

    if (! file.existsAsFile())
        return;

    auto xml = juce::parseXML(file);

    if (xml == nullptr)
        return;

    juce::Array<juce::PluginDescription> restored;

    for (auto* child : xml->getChildIterator())
    {
        juce::PluginDescription description;

        // A description that no longer parses is skipped rather than failing
        // the whole cache: one bad entry should not cost the other 648.
        if (child != nullptr && description.loadFromXml(*child))
            restored.add(description);
    }

    const juce::ScopedLock scoped(lock);
    knownPlugins = std::move(restored);
}

void PluginManager::saveCache() const
{
    juce::XmlElement root("PluginCache");

    {
        const juce::ScopedLock scoped(lock);

        for (const auto& description : knownPlugins)
            root.addChildElement(description.createXml().release());
    }

    const auto file = getCacheFile();
    file.getParentDirectory().createDirectory();
    root.writeTo(file);
}

void PluginManager::scanPluginsAsync()
{
    scanner.startScan([this] (juce::Array<juce::PluginDescription> results)
    {
        {
            const juce::ScopedLock scoped(lock);
            knownPlugins = std::move(results);
        }

        // Written here rather than on shutdown: a scan is the only thing that
        // changes the list, and a crash later should not cost the user a rescan.
        saveCache();
        sendChangeMessage();
    });
}

bool PluginManager::isScanning() const noexcept
{
    return scanner.isScanning();
}

juce::Array<juce::PluginDescription> PluginManager::getBuiltInPlugins()
{
    juce::Array<juce::PluginDescription> builtIns;
    builtIns.add(AudioEditorProcessor::getDescription());
    builtIns.add(MidiSamplerProcessor::getDescription());
    builtIns.add(SynthProcessor::getDescription());
    builtIns.add(DrumsProcessor::getDescription());
    return builtIns;
}

bool PluginManager::isBuiltIn(const juce::PluginDescription& description)
{
    return AudioEditorProcessor::matches(description) || MidiSamplerProcessor::matches(description)
        || SynthProcessor::matches(description) || DrumsProcessor::matches(description);
}

std::unique_ptr<juce::AudioPluginInstance> PluginManager::createBuiltIn(const juce::PluginDescription& description)
{
    if (AudioEditorProcessor::matches(description))
        return std::make_unique<AudioEditorProcessor>();

    if (MidiSamplerProcessor::matches(description))
        return std::make_unique<MidiSamplerProcessor>();

    if (SynthProcessor::matches(description))
        return std::make_unique<SynthProcessor>();

    if (DrumsProcessor::matches(description))
        return std::make_unique<DrumsProcessor>();

    return nullptr;
}

juce::Array<juce::PluginDescription> PluginManager::getKnownPlugins() const
{
    auto all = getBuiltInPlugins();

    const juce::ScopedLock scoped(lock);
    all.addArray(knownPlugins);
    return all;
}

void PluginManager::createPluginAsync(const juce::PluginDescription& requested,
                                      double sampleRate,
                                      int blockSize,
                                      std::function<void(std::unique_ptr<juce::AudioPluginInstance>, juce::String)> completion)
{
    // Projects saved before this was fixed name a VST3 by the library inside
    // its bundle, which the format refuses; they open again by the bundle.
    const auto description = withLoadablePluginFile(requested);

    // A built-in has no format behind it, so it never reaches the format
    // manager - which would only report that it cannot find the file. The
    // callback is still deferred: callers expect the async shape either way,
    // and one that completes inline re-enters whatever asked for it. The
    // instance is built inside the message, because a callAsync lambda has to
    // be copyable and a unique_ptr captured in one is not.
    if (isBuiltIn(description))
    {
        juce::MessageManager::callAsync(
            [description, sampleRate, blockSize, completion = std::move(completion)]
            {
                auto instance = createBuiltIn(description);

                // An instrument built-in (MidiSamplerProcessor) declares no
                // input bus at all - asking it for 2 input channels anyway
                // would try to configure a bus that does not exist.
                if (instance != nullptr)
                    instance->setPlayConfigDetails(description.isInstrument ? 0 : 2, 2, sampleRate, blockSize);

                if (completion)
                    completion(std::move(instance),
                               instance != nullptr ? juce::String() : juce::String("The built-in editor could not be created."));
            });

        return;
    }

    formatManager.createPluginInstanceAsync(description, sampleRate, blockSize,
        [description, completion = std::move(completion)] (std::unique_ptr<juce::AudioPluginInstance> instance,
                                                            const juce::String& error)
        {
            if (error.isNotEmpty())
                Logger::write("Plugin load failed: " + error);

            // Before the instance reaches anything that might open an editor
            // for it - see Lv2UiLibraryPinning.h for why a GTK-based LV2 UI
            // needs this done ahead of time, not reactively once a problem
            // already showed up.
            if (instance != nullptr)
                Lv2UiLibraryPinning::pinLibrariesFor(description, PluginScanner::getExtraPathsFor(description.pluginFormatName));

            if (completion)
                completion(std::move(instance), error);
        });
}

} // namespace djr
