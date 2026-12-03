#include "DrumInputMap.h"

namespace djr::drums
{

namespace
{
const std::array<int, numVoices>& defaultKeys()
{
    static const auto keys = []
    {
        std::array<int, numVoices> k {};
        k[crash] = 'Q';
        k[crash2] = 'W';
        k[ride] = 'E';
        k[tomHigh] = 'A';
        k[tomMid] = 'S';
        k[tomLow] = 'D';
        k[kick] = 'Z';
        k[snare] = 'X';
        k[closedHat] = 'C';
        return k;
    }();

    return keys;
}

juce::File& sharedFileOverride()
{
    static juce::File file;
    return file;
}

const char* const noteNames[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
} // namespace

InputMap::InputMap()
{
    keys = defaultKeys();
    pads.fill(noPad);
}

InputMap& InputMap::shared()
{
    static InputMap map;
    static const bool loaded = [&]
    {
        const auto& over = sharedFileOverride();
        map.load(over != juce::File() ? over : defaultFile());
        map.file = over != juce::File() ? over : defaultFile();
        return true;
    }();

    juce::ignoreUnused(loaded);
    return map;
}

juce::File InputMap::defaultFile()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("DJR_Studio").getChildFile("drums-input.json");
}

void InputMap::useFileForShared(const juce::File& fileToUse)
{
    sharedFileOverride() = fileToUse;
}

int InputMap::getKey(int voice) const noexcept
{
    return juce::isPositiveAndBelow(voice, static_cast<int>(numVoices)) ? keys[static_cast<size_t>(voice)] : noKey;
}

int InputMap::normaliseKey(int keyCode) noexcept
{
    return static_cast<int>(juce::CharacterFunctions::toUpperCase(static_cast<juce::juce_wchar>(keyCode)));
}

bool InputMap::isUsableKey(int keyCode) noexcept
{
    if (keyCode <= 0)
        return false;

    for (const auto reserved : { juce::KeyPress::escapeKey, juce::KeyPress::returnKey, juce::KeyPress::tabKey,
                                 juce::KeyPress::backspaceKey, juce::KeyPress::deleteKey })
        if (keyCode == reserved)
            return false;

    return true;
}

bool InputMap::setKey(int voice, int keyCode)
{
    if (! juce::isPositiveAndBelow(voice, static_cast<int>(numVoices)))
        return false;

    if (keyCode != noKey && ! isUsableKey(keyCode))
        return false;

    const auto key = keyCode == noKey ? noKey : normaliseKey(keyCode);

    if (key != noKey)
        for (auto& other : keys)
            if (other == key)
                other = noKey;

    keys[static_cast<size_t>(voice)] = key;
    changed();
    return true;
}

int InputMap::voiceForKey(int keyCode) const noexcept
{
    if (keyCode == noKey)
        return -1;

    const auto key = normaliseKey(keyCode);

    for (int voice = 0; voice < numVoices; ++voice)
        if (keys[static_cast<size_t>(voice)] == key)
            return voice;

    return -1;
}

juce::String InputMap::keyName(int keyCode)
{
    if (keyCode == noKey)
        return juce::String::fromUTF8("\xe2\x80\x94");

    if (keyCode == juce::KeyPress::spaceKey)
        return "Space";

    if (keyCode > 32 && keyCode < 127)
        return juce::String::charToString(static_cast<juce::juce_wchar>(keyCode));

    return juce::KeyPress(keyCode).getTextDescription();
}

int InputMap::padSource(int channel, int note) noexcept
{
    if (channel < 1 || channel > 16 || ! juce::isPositiveAndBelow(note, 128))
        return noPad;

    return (channel - 1) * 128 + note;
}

int InputMap::getPad(int voice) const noexcept
{
    return juce::isPositiveAndBelow(voice, static_cast<int>(numVoices)) ? pads[static_cast<size_t>(voice)] : noPad;
}

void InputMap::setPad(int voice, int source)
{
    if (! juce::isPositiveAndBelow(voice, static_cast<int>(numVoices)))
        return;

    if (! juce::isPositiveAndBelow(source, numPadSources))
        source = noPad;

    if (source != noPad)
        for (auto& other : pads)
            if (other == source)
                other = noPad;

    pads[static_cast<size_t>(voice)] = source;
    changed();
}

int InputMap::voiceForPad(int source) const noexcept
{
    if (source == noPad)
        return -1;

    for (int voice = 0; voice < numVoices; ++voice)
        if (pads[static_cast<size_t>(voice)] == source)
            return voice;

    return -1;
}

juce::String InputMap::padName(int source)
{
    if (! juce::isPositiveAndBelow(source, numPadSources))
        return juce::String::fromUTF8("\xe2\x80\x94");

    const auto note = padNote(source);
    return "Ch " + juce::String(padChannel(source)) + juce::String::fromUTF8(" \xc2\xb7 ")
         + noteNames[note % 12] + juce::String(note / 12 - 2);
}

void InputMap::startLearning(int voice)
{
    learning = juce::isPositiveAndBelow(voice, static_cast<int>(numVoices)) ? voice : -1;
    sendChangeMessage();
}

void InputMap::stopLearning()
{
    if (learning >= 0)
    {
        learning = -1;
        sendChangeMessage();
    }
}

bool InputMap::learnFrom(int source)
{
    if (learning < 0 || ! juce::isPositiveAndBelow(source, numPadSources))
        return false;

    const auto voice = learning;
    learning = -1;
    setPad(voice, source);
    return true;
}

void InputMap::resetToDefaults()
{
    keys = defaultKeys();
    pads.fill(noPad);
    changed();
}

bool InputMap::isDefault() const noexcept
{
    return keys == defaultKeys() && std::all_of(pads.begin(), pads.end(), [] (int p) { return p == noPad; });
}

juce::var InputMap::toVar() const
{
    auto* object = new juce::DynamicObject();

    for (int voice = 0; voice < numVoices; ++voice)
    {
        auto* entry = new juce::DynamicObject();
        entry->setProperty("key", keys[static_cast<size_t>(voice)]);

        if (pads[static_cast<size_t>(voice)] != noPad)
        {
            entry->setProperty("channel", padChannel(pads[static_cast<size_t>(voice)]));
            entry->setProperty("note", padNote(pads[static_cast<size_t>(voice)]));
        }

        object->setProperty(voiceId(voice), juce::var(entry));
    }

    return juce::var(object);
}

void InputMap::fromVar(const juce::var& state)
{
    keys = defaultKeys();
    pads.fill(noPad);

    if (auto* object = state.getDynamicObject())
    {
        // Keys first, then pads, each taken from whoever had it before: a file
        // edited by hand with one key twice still ends with it once.
        for (int voice = 0; voice < numVoices; ++voice)
        {
            const auto entry = object->getProperty(voiceId(voice));

            if (! entry.isObject())
                continue;

            if (entry.hasProperty("key"))
            {
                const auto key = static_cast<int>(entry["key"]);

                if (key == noKey || isUsableKey(key))
                {
                    const auto normal = key == noKey ? noKey : normaliseKey(key);

                    if (normal != noKey)
                        for (auto& other : keys)
                            if (other == normal)
                                other = noKey;

                    keys[static_cast<size_t>(voice)] = normal;
                }
            }

            if (entry.hasProperty("channel") && entry.hasProperty("note"))
            {
                const auto source = padSource(static_cast<int>(entry["channel"]), static_cast<int>(entry["note"]));

                if (source != noPad)
                    for (auto& other : pads)
                        if (other == source)
                            other = noPad;

                pads[static_cast<size_t>(voice)] = source;
            }
        }
    }

    changed();
}

bool InputMap::save(const juce::File& target) const
{
    if (target == juce::File())
        return false;

    target.getParentDirectory().createDirectory();
    return target.replaceWithText(juce::JSON::toString(toVar()));
}

bool InputMap::load(const juce::File& source)
{
    if (! source.existsAsFile())
        return false;

    const auto parsed = juce::JSON::parse(source.loadFileAsString());

    if (! parsed.isObject())
        return false;

    // Read without writing it straight back.
    const auto saved = file;
    file = juce::File();
    fromVar(parsed);
    file = saved;
    return true;
}

void InputMap::changed()
{
    ++version;

    if (file != juce::File())
        save(file);

    sendChangeMessage();
}

} // namespace djr::drums
