#include "Project.h"

namespace djr
{

void Project::reset()
{
    name = "Untitled DJR Project";
    tempo = 120.0;
    timeSigNumerator = 4;
    timeSigDenominator = 4;
    sampleRate = 44100.0;
    projectFile = juce::File();
    samplesFolder = juce::File();
    recordingsFolder = juce::File();
    tracks.clear();
    // Cleared with the rest: left over, the previous session's arrangement
    // would be applied to the next project opened, as if it were that one's.
    panelLayout = juce::var();
    settings = juce::var();
    patternNames.clear();
    patternLengths.clear();
    scaleRoot = 0;
    scaleType = 0;
    masterGain = 1.0f;
    masterPlugins.clear();
    masterEq = juce::var();
    masterCompressor = juce::var();
    masterLimiter = true;
    songLoopStart = 0.0;
    songLoopEnd = 0.0;
    songLoopOn = false;
    patternLoopStart = 0.0;
    patternLoopEnd = 0.0;
    patternLoopOn = false;
}

juce::var Project::toVar() const
{
    auto* root = new juce::DynamicObject();
    root->setProperty("name", name);
    root->setProperty("tempo", tempo);
    root->setProperty("timeSigNumerator", timeSigNumerator);
    root->setProperty("timeSigDenominator", timeSigDenominator);
    root->setProperty("sampleRate", sampleRate);
    root->setProperty("samplesFolder", samplesFolder.getFullPathName());
    root->setProperty("recordingsFolder", recordingsFolder.getFullPathName());

    juce::Array<juce::var> trackArray;
    for (const auto& track : tracks)
    {
        auto* trackObject = new juce::DynamicObject();
        trackObject->setProperty("name", track.name);
        trackObject->setProperty("type", track.type);
        trackObject->setProperty("volume", track.volume);
        trackObject->setProperty("pan", track.pan);

        // Only when set, so an untouched track writes exactly what it did.
        if (track.trimDb != 0.0f)
            trackObject->setProperty("trimDb", track.trimDb);

        if (track.phaseInverted)
            trackObject->setProperty("phaseInverted", true);

        trackObject->setProperty("mute", track.mute);
        trackObject->setProperty("solo", track.solo);

        juce::Array<juce::var> pluginArray;
        for (const auto& plugin : track.plugins)
            pluginArray.add(plugin);

        trackObject->setProperty("plugins", pluginArray);
        trackObject->setProperty("midiNotes", track.midiNotes);

        juce::Array<juce::var> patternArray;
        for (const auto& pattern : track.patterns)
            patternArray.add(pattern);

        trackObject->setProperty("patterns", patternArray);
        trackObject->setProperty("placements", track.placements);
        trackObject->setProperty("pluginStates", track.pluginStates);
        trackObject->setProperty("audioClips", track.audioClips);
        trackObject->setProperty("automation", track.automation);
        trackObject->setProperty("outputDestination", track.outputDestination);
        trackObject->setProperty("inputChannel", track.inputChannel);
        trackObject->setProperty("inputStereo", track.inputStereo);
        trackObject->setProperty("sends", track.sends);
        trackObject->setProperty("channelSettings", track.channelSettings);
        trackObject->setProperty("channelEq", track.channelEq);

        if (! track.channelCompressor.isVoid())
            trackObject->setProperty("channelCompressor", track.channelCompressor);
        trackObject->setProperty("previewSynth", track.previewSynth);
        trackObject->setProperty("frozenFile", track.frozenFile);
        trackObject->setProperty("laneHeight", track.laneHeight);

        if (! track.stepRows.isVoid())
            trackObject->setProperty("stepRows", track.stepRows);
        trackArray.add(trackObject);
    }

    juce::Array<juce::var> patternNameArray;
    for (const auto& patternName : patternNames)
        patternNameArray.add(patternName);

    juce::Array<juce::var> patternLengthArray;
    for (const auto& length : patternLengths)
        patternLengthArray.add(length);

    root->setProperty("tracks", trackArray);
    root->setProperty("panelLayout", panelLayout);
    root->setProperty("settings", settings);
    root->setProperty("patternNames", patternNameArray);
    root->setProperty("patternLengths", patternLengthArray);
    root->setProperty("scaleRoot", scaleRoot);
    root->setProperty("scaleType", scaleType);
    root->setProperty("masterGain", masterGain);
    root->setProperty("songLoopStart", songLoopStart);
    root->setProperty("songLoopEnd", songLoopEnd);
    root->setProperty("songLoopOn", songLoopOn);
    root->setProperty("patternLoopStart", patternLoopStart);
    root->setProperty("patternLoopEnd", patternLoopEnd);
    root->setProperty("patternLoopOn", patternLoopOn);
    root->setProperty("masterPlugins", masterPlugins);
    root->setProperty("masterEq", masterEq);

    if (! masterCompressor.isVoid())
        root->setProperty("masterCompressor", masterCompressor);
    root->setProperty("masterLimiter", masterLimiter);
    return root;
}

namespace
{
    /** A plugin state this long is not written out in full to be hashed:
        its length and its own hash say the same thing. The hash is taken on
        every open, save and close, and a plugin whose state holds audio
        (Tesla's is tens of megabytes) made that the slowest thing the app
        did, in a debug build by minutes. */
    constexpr int largeStateLength = 256 * 1024;

    void summariseLargeStates(juce::var& value)
    {
        if (auto* array = value.getArray())
        {
            for (auto& item : *array)
                summariseLargeStates(item);

            return;
        }

        auto* object = value.getDynamicObject();

        if (object == nullptr)
            return;

        const auto state = object->getProperty("state");

        if (state.isString() && state.toString().length() >= largeStateLength)
        {
            const auto text = state.toString();
            object->setProperty("state", "state:" + juce::String(text.length()) + ":" + juce::String(text.hashCode64()));
            return;
        }

        for (const auto& property : object->getProperties())
        {
            auto child = property.value;
            summariseLargeStates(child);
        }
    }
}

juce::int64 Project::getContentHash() const
{
    // A copy all the way down: the plugin entries are shared with the project
    // itself and are not to be changed for the sake of a hash.
    auto content = toVar().clone();
    summariseLargeStates(content);

    if (auto* root = content.getDynamicObject())
    {
        root->removeProperty("panelLayout");
        root->removeProperty("settings");
        root->removeProperty("sampleRate");
    }

    return juce::JSON::toString(content, true).hashCode64();
}

void Project::fromVar(const juce::var& value)
{
    reset();

    auto* root = value.getDynamicObject();
    if (root == nullptr)
        return;

    const auto getOr = [] (const juce::DynamicObject& object,
                           const juce::Identifier& property,
                           juce::var fallback)
    {
        auto propertyValue = object.getProperty(property);
        return propertyValue.isVoid() ? fallback : propertyValue;
    };

    name = getOr(*root, "name", name).toString();
    tempo = static_cast<double>(getOr(*root, "tempo", tempo));
    timeSigNumerator = static_cast<int>(getOr(*root, "timeSigNumerator", timeSigNumerator));
    timeSigDenominator = static_cast<int>(getOr(*root, "timeSigDenominator", timeSigDenominator));
    sampleRate = static_cast<double>(getOr(*root, "sampleRate", sampleRate));
    samplesFolder = juce::File(root->getProperty("samplesFolder").toString());
    recordingsFolder = juce::File(root->getProperty("recordingsFolder").toString());

    if (auto* patternNameArray = root->getProperty("patternNames").getArray())
        for (const auto& patternName : *patternNameArray)
            patternNames.add(patternName.toString());

    if (auto* patternLengthArray = root->getProperty("patternLengths").getArray())
        for (const auto& length : *patternLengthArray)
            patternLengths.add(static_cast<double>(length));

    // Written since panels became floating, but never read back - so opening a
    // project applied whatever the current session last captured instead.
    panelLayout = root->getProperty("panelLayout");
    settings = root->getProperty("settings");

    scaleRoot = static_cast<int>(getOr(*root, "scaleRoot", 0));
    scaleType = static_cast<int>(getOr(*root, "scaleType", 0));
    masterGain = static_cast<float>(static_cast<double>(getOr(*root, "masterGain", 1.0)));
    masterEq = root->getProperty("masterEq");
    masterCompressor = root->getProperty("masterCompressor");
    masterLimiter = static_cast<bool>(getOr(*root, "masterLimiter", false));
    songLoopStart = static_cast<double>(getOr(*root, "songLoopStart", 0.0));
    songLoopEnd = static_cast<double>(getOr(*root, "songLoopEnd", 0.0));
    songLoopOn = static_cast<bool>(getOr(*root, "songLoopOn", false));
    patternLoopStart = static_cast<double>(getOr(*root, "patternLoopStart", 0.0));
    patternLoopEnd = static_cast<double>(getOr(*root, "patternLoopEnd", 0.0));
    patternLoopOn = static_cast<bool>(getOr(*root, "patternLoopOn", false));

    if (auto* masterPluginArray = root->getProperty("masterPlugins").getArray())
        for (const auto& plugin : *masterPluginArray)
            masterPlugins.add(plugin);

    if (auto* trackArray = root->getProperty("tracks").getArray())
    {
        for (const auto& entry : *trackArray)
        {
            auto* trackObject = entry.getDynamicObject();
            if (trackObject == nullptr)
                continue;

            ProjectTrackState track;
            track.name = trackObject->getProperty("name").toString();
            track.type = trackObject->getProperty("type").toString();
            track.volume = static_cast<float>(static_cast<double>(getOr(*trackObject, "volume", 0.8)));
            track.pan = static_cast<float>(static_cast<double>(getOr(*trackObject, "pan", 0.0)));
            track.trimDb = static_cast<float>(static_cast<double>(getOr(*trackObject, "trimDb", 0.0)));
            track.phaseInverted = static_cast<bool>(getOr(*trackObject, "phaseInverted", false));
            track.mute = static_cast<bool>(getOr(*trackObject, "mute", false));
            track.solo = static_cast<bool>(getOr(*trackObject, "solo", false));

            if (auto* pluginArray = trackObject->getProperty("plugins").getArray())
                for (const auto& plugin : *pluginArray)
                    track.plugins.add(plugin.toString());

            if (auto* notesArray = trackObject->getProperty("midiNotes").getArray())
                for (const auto& note : *notesArray)
                    track.midiNotes.add(note);

            if (auto* patternArray = trackObject->getProperty("patterns").getArray())
            {
                for (const auto& pattern : *patternArray)
                {
                    juce::Array<juce::var> notes;

                    if (auto* noteArray = pattern.getArray())
                        for (const auto& note : *noteArray)
                            notes.add(note);

                    track.patterns.add(notes);
                }
            }

            if (auto* placementArray = trackObject->getProperty("placements").getArray())
                for (const auto& placement : *placementArray)
                    track.placements.add(placement);

            if (auto* pluginStateArray = trackObject->getProperty("pluginStates").getArray())
                for (const auto& plugin : *pluginStateArray)
                    track.pluginStates.add(plugin);

            if (auto* clipArray = trackObject->getProperty("audioClips").getArray())
                for (const auto& clip : *clipArray)
                    track.audioClips.add(clip);

            if (auto* automationArray = trackObject->getProperty("automation").getArray())
                for (const auto& lane : *automationArray)
                    track.automation.add(lane);

            // Absent in older files, which is what "-1" already means: master.
            track.outputDestination = static_cast<int>(getOr(*trackObject, "outputDestination", -1));
            track.inputChannel = static_cast<int>(getOr(*trackObject, "inputChannel", 0));
            track.inputStereo = static_cast<bool>(getOr(*trackObject, "inputStereo", true));
            track.channelSettings = trackObject->getProperty("channelSettings");
            track.channelEq = trackObject->getProperty("channelEq");
            track.channelCompressor = trackObject->getProperty("channelCompressor");
            track.previewSynth = trackObject->getProperty("previewSynth");

            if (auto* sendArray = trackObject->getProperty("sends").getArray())
                for (const auto& send : *sendArray)
                    track.sends.add(send);

            track.frozenFile = trackObject->getProperty("frozenFile").toString();

            track.laneHeight = static_cast<int>(getOr(*trackObject, "laneHeight", 0));
            track.stepRows = trackObject->getProperty("stepRows");

            tracks.add(track);
        }
    }
}

} // namespace djr
