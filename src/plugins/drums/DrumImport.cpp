#include "DrumImport.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <map>

namespace djr::drums
{

namespace
{
    const juce::StringArray& audioExtensions()
    {
        static const juce::StringArray extensions { ".wav", ".aif", ".aiff", ".flac", ".ogg", ".mp3" };
        return extensions;
    }

    bool isAudioFile(const juce::File& file)
    {
        return audioExtensions().contains(file.getFileExtension().toLowerCase());
    }

    /** "Hi-Hat_Open02", "OpenHat" -> hi hat open 02, open hat: words apart,
        lower case, digits their own word.
    */
    juce::StringArray wordsOf(const juce::String& name)
    {
        juce::String spaced;
        juce::juce_wchar previous = 0;

        for (auto c : name)
        {
            const auto boundary = previous != 0
                && ((juce::CharacterFunctions::isLowerCase(previous) && juce::CharacterFunctions::isUpperCase(c))
                    || (juce::CharacterFunctions::isLetter(previous) && juce::CharacterFunctions::isDigit(c))
                    || (juce::CharacterFunctions::isDigit(previous) && juce::CharacterFunctions::isLetter(c)));

            if (boundary)
                spaced << ' ';

            spaced << (juce::CharacterFunctions::isLetterOrDigit(c) ? juce::CharacterFunctions::toLowerCase(c) : juce::juce_wchar(' '));
            previous = c;
        }

        juce::StringArray words;
        words.addTokens(spaced, " ", {});
        words.removeEmptyStrings();
        return words;
    }

    /** A velocity layer's or round robin's number, which is not part of
        what sound it is: v3, vel 3, rr2, layer 4.
    */
    bool isLayerWord(const juce::StringArray& words, int index)
    {
        const auto& word = words[index];
        const auto next = words[index + 1];

        if (word == "v" || word == "vel" || word == "velocity" || word == "rr" || word == "layer" || word == "l")
            return next.containsOnly("0123456789") && next.isNotEmpty();

        return false;
    }

    /** How hard a take was played, said in words as Hydrogen's kits do -
        "Kick-Softest" to "Kick-Hardest" - or 0 for none of them.
    */
    int dynamicOf(const juce::String& word)
    {
        static const juce::StringArray dynamics { "softest", "soft", "med", "medium", "hard", "hardest" };
        static const int ranks[] { 1, 2, 3, 3, 4, 5 };
        const auto at = dynamics.indexOf(word);
        return at >= 0 ? ranks[at] : 0;
    }

    /** What a file is, without its layer: two files with the same stem are
        takes of one sound, two with different stems are two sounds.
    */
    juce::String stemOf(const juce::String& name)
    {
        const auto words = wordsOf(name);
        juce::StringArray kept;

        for (int i = 0; i < words.size(); ++i)
        {
            if (isLayerWord(words, i))
            {
                ++i;
                continue;
            }

            if (dynamicOf(words[i]) > 0)
                continue;

            kept.add(words[i]);
        }

        return kept.joinIntoString(" ");
    }

    /** The layer's number - the loudest is usually the highest - or -1. */
    int layerOf(const juce::String& name)
    {
        const auto words = wordsOf(name);

        for (int i = 0; i < words.size(); ++i)
            if (isLayerWord(words, i) && words[i] != "rr")
                return words[i + 1].getIntValue();

        for (const auto& word : words)
            if (const auto dynamic = dynamicOf(word); dynamic > 0)
                return dynamic;

        return -1;
    }

    // SFZ ---------------------------------------------------------------------
    /** A key as SFZ writes it: 36, or c1 / f#2 / eb3, with middle C (60) c4. */
    int parseKey(const juce::String& text, int offset)
    {
        const auto value = text.trim().toLowerCase();

        if (value.isEmpty())
            return -1;

        if (value.containsOnly("-0123456789"))
            return value.getIntValue() + offset;

        static const std::map<juce::juce_wchar, int> steps { { 'c', 0 }, { 'd', 2 }, { 'e', 4 }, { 'f', 5 }, { 'g', 7 }, { 'a', 9 }, { 'b', 11 } };
        const auto found = steps.find(value[0]);

        if (found == steps.end())
            return -1;

        auto note = found->second;
        auto rest = value.substring(1);

        if (rest.startsWithChar('#')) { ++note; rest = rest.substring(1); }
        else if (rest.startsWithChar('b')) { --note; rest = rest.substring(1); }

        if (rest.isEmpty() || ! rest.containsOnly("-0123456789"))
            return -1;

        return (rest.getIntValue() + 1) * 12 + note + offset;
    }

    using Opcodes = std::map<juce::String, juce::String>;

    /** Opcodes between two headers: key=value, where a value may hold spaces
        (a sample's path) up to where the next key= starts.
    */
    void readOpcodes(const juce::String& text, Opcodes& into)
    {
        auto i = 0;
        const auto length = text.length();

        while (i < length)
        {
            while (i < length && juce::CharacterFunctions::isWhitespace(text[i]))
                ++i;

            const auto keyStart = i;

            while (i < length && text[i] != '=' && ! juce::CharacterFunctions::isWhitespace(text[i]))
                ++i;

            if (i >= length || text[i] != '=')
            {
                // Not an opcode: skip the word.
                while (i < length && ! juce::CharacterFunctions::isWhitespace(text[i]))
                    ++i;

                continue;
            }

            const auto key = text.substring(keyStart, i).toLowerCase();
            const auto valueStart = ++i;
            auto valueEnd = valueStart;

            // Up to the next whitespace that is followed by a word and '='.
            while (i < length)
            {
                if (text[i] == '\n' || text[i] == '\r')
                    break;

                if (juce::CharacterFunctions::isWhitespace(text[i]))
                {
                    auto j = i;

                    while (j < length && juce::CharacterFunctions::isWhitespace(text[j]) && text[j] != '\n')
                        ++j;

                    auto k = j;

                    while (k < length && (juce::CharacterFunctions::isLetterOrDigit(text[k]) || text[k] == '_'))
                        ++k;

                    if (k > j && k < length && text[k] == '=')
                        break;
                }

                ++i;
                valueEnd = i;
            }

            into[key] = text.substring(valueStart, valueEnd).trim();
        }
    }

    juce::String stripComments(const juce::String& text)
    {
        juce::String out;
        juce::StringArray lines;
        lines.addLines(text);

        for (auto line : lines)
        {
            const auto comment = line.indexOf("//");
            out << (comment >= 0 ? line.substring(0, comment) : line) << '\n';
        }

        // Block comments, which some editors write.
        for (auto start = out.indexOf("/*"); start >= 0; start = out.indexOf("/*"))
        {
            const auto end = out.indexOf(start + 2, "*/");
            out = out.substring(0, start) + (end >= 0 ? out.substring(end + 2) : juce::String());
        }

        return out;
    }

    // SF2 ---------------------------------------------------------------------
    struct Reader
    {
        const juce::uint8* data;
        size_t size;

        juce::uint16 u16(size_t at) const noexcept { return at + 2 <= size ? static_cast<juce::uint16>(data[at] | (data[at + 1] << 8)) : 0; }
        juce::uint32 u32(size_t at) const noexcept
        {
            return at + 4 <= size ? static_cast<juce::uint32>(data[at] | (data[at + 1] << 8) | (data[at + 2] << 16) | (static_cast<juce::uint32>(data[at + 3]) << 24)) : 0;
        }
        juce::String id(size_t at) const { return at + 4 <= size ? juce::String(reinterpret_cast<const char*>(data + at), 4) : juce::String(); }
        juce::String name(size_t at) const
        {
            if (at + 20 > size)
                return {};

            size_t n = 0;

            while (n < 20 && data[at + n] != 0)
                ++n;

            return juce::String::fromUTF8(reinterpret_cast<const char*>(data + at), static_cast<int>(n)).trim();
        }
    };

    struct Span { size_t at = 0, size = 0; };

    enum Generator : juce::uint16
    {
        coarseTuneGen = 51, fineTuneGen = 52, instrumentGen = 41, keyRangeGen = 43, velRangeGen = 44,
        sampleIdGen = 53, rootKeyGen = 58, attenuationGen = 48, scaleTuningGen = 56
    };

    struct Zone
    {
        int keyLow = 0, keyHigh = 127, velHigh = 127;
        int target = -1;
        int rootKey = -1, coarse = 0, fine = 0;
        int attenuation = 0;      ///< centibels; a preset zone's adds to its instrument's
        int scaleTuning = 100;    ///< cents a key: 0 plays every key at the root's pitch
    };

    /** The zones of one preset or instrument, its global zone's values
        carried into the rest.
    */
    std::vector<Zone> readZones(const Reader& r, Span bags, Span gens, int firstBag, int endBag, Generator targetGen)
    {
        std::vector<Zone> zones;
        Zone global;
        const auto bagCount = static_cast<int>(bags.size / 4), genCount = static_cast<int>(gens.size / 4);

        for (int bag = firstBag; bag < endBag && bag + 1 < bagCount; ++bag)
        {
            const auto firstGen = r.u16(bags.at + static_cast<size_t>(bag) * 4);
            const auto endGen = r.u16(bags.at + static_cast<size_t>(bag + 1) * 4);
            auto zone = global;
            zone.target = -1;

            for (int gen = firstGen; gen < endGen && gen < genCount; ++gen)
            {
                const auto at = gens.at + static_cast<size_t>(gen) * 4;
                const auto oper = r.u16(at);
                const auto amount = r.u16(at + 2);
                const auto low = static_cast<int>(r.data[at + 2]), high = static_cast<int>(r.data[at + 3]);

                switch (oper)
                {
                    case keyRangeGen: zone.keyLow = low; zone.keyHigh = high; break;
                    case velRangeGen: zone.velHigh = high; break;
                    case rootKeyGen:  zone.rootKey = static_cast<juce::int16>(amount); break;
                    case coarseTuneGen: zone.coarse = static_cast<juce::int16>(amount); break;
                    case fineTuneGen: zone.fine = static_cast<juce::int16>(amount); break;
                    case attenuationGen: zone.attenuation = static_cast<juce::int16>(amount); break;
                    case scaleTuningGen: zone.scaleTuning = static_cast<juce::int16>(amount); break;
                    default:
                        if (oper == targetGen)
                            zone.target = amount;
                        break;
                }
            }

            if (zone.target >= 0)
                zones.push_back(zone);
            else if (bag == firstBag)
                global = zone;
        }

        return zones;
    }

    bool writeWav(const juce::File& file, const juce::AudioBuffer<float>& audio, double sampleRate)
    {
        file.getParentDirectory().createDirectory();
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream(file.createOutputStream().release());

        if (stream == nullptr)
            return false;

        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.get(), sampleRate,
                                                                           static_cast<unsigned int>(audio.getNumChannels()), 16, {}, 0));

        if (writer == nullptr)
            return false;

        stream.release();
        return writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
    }
} // namespace

int ImportResult::countMatched() const noexcept
{
    return static_cast<int>(std::count_if(samples.begin(), samples.end(), [] (const juce::File& f) { return f != juce::File(); }));
}

int voiceForName(const juce::String& name)
{
    const auto words = wordsOf(name);
    const auto joined = words.joinIntoString("");
    const auto has = [&] (const char* word) { return words.contains(word); };
    const auto contains = [&] (const char* text) { return joined.contains(text); };

    const auto isHat = contains("hihat") || contains("hat") || has("hh") || has("hhat");

    if (has("oh") || has("ho") || has("ohh") || has("ohat") || (isHat && (contains("open") || has("op"))))
        return openHat;

    if (isHat || has("ch") || has("chh") || has("chat") || contains("pedal"))
        return closedHat;

    if (contains("ride") || has("rd") || has("rc"))
        return ride;

    if (contains("crash") || has("cr") || has("cc") || contains("splash") || contains("china") || contains("cymbal"))
        return has("2") || has("b") ? crash2 : crash;

    if (contains("rim") || contains("sidestick") || contains("xstick") || has("rs") || has("sr") || has("stick"))
        return rim;

    if (contains("clap") || has("cp"))
        return clap;

    if (contains("snare") || has("sd") || has("snr") || has("sn"))
        return snare;

    if (contains("kick") || has("bd") || contains("bassdrum") || has("kik") || has("kck"))
        return kick;

    // "t1" to "t4": toms numbered from the highest.
    for (int i = 0; i + 1 < words.size(); ++i)
        if (words[i] == "t" && words[i + 1].containsOnly("0123456789"))
        {
            const auto number = words[i + 1].getIntValue();

            if (number >= 1 && number <= 4)
                return number == 1 ? tomHigh : number == 2 ? tomMid : tomLow;
        }

    if (contains("tom") || contains("floor") || has("ft"))
    {
        if (contains("floor") || has("ft") || has("low") || has("lo") || has("3"))
            return tomLow;

        if (has("mid") || has("2") || has("m"))
            return tomMid;

        return tomHigh;
    }

    if (contains("cowbell") || has("cb") || contains("perc") || contains("shaker") || contains("tamb") || contains("conga")
        || contains("bongo") || contains("block") || contains("clave") || contains("guiro"))
        return percussion;

    return -1;
}

namespace
{
    /** Drums close enough that a sample named for one does on the other. */
    int familyOf(int voice)
    {
        switch (voice)
        {
            case closedHat: case openHat:        return closedHat;
            case tomLow: case tomMid: case tomHigh: return tomHigh;
            case crash: case crash2:             return crash;
            case rim: case snare:                return snare;
            default:                             return voice;
        }
    }

    /** Whether a sample on a drum's note is that drum. A kit that is not
        General MIDI throughout puts other sounds there - a hi-hat swish where
        the high tom would be - and its name gives it away. A name that says
        nothing is taken on trust.
    */
    bool nameFits(const juce::String& sampleName, int voice)
    {
        const auto named = voiceForName(sampleName);
        return named < 0 || familyOf(named) == familyOf(voice);
    }

    /** Adds a sound to what the source has, once per file. */
    /** The levels made relative to the loudest drum the kit gave a sample:
        that one at 0 dB, the rest under it by as much as the source has them,
        never below the Level knob's floor. */
    void normaliseLevels(ImportResult& result)
    {
        auto loudest = -1000.0f;

        for (int voice = 0; voice < numVoices; ++voice)
            if (result.samples[static_cast<size_t>(voice)] != juce::File())
                loudest = juce::jmax(loudest, result.level[static_cast<size_t>(voice)]);

        for (int voice = 0; voice < numVoices; ++voice)
            result.level[static_cast<size_t>(voice)] = result.samples[static_cast<size_t>(voice)] != juce::File()
                ? juce::jlimit(-40.0f, 0.0f, result.level[static_cast<size_t>(voice)] - loudest)
                : 0.0f;
    }

    void addSound(ImportResult& result, const juce::String& name, const juce::File& file, int voice, float tune)
    {
        for (const auto& sound : result.sounds)
            if (sound.file == file)
                return;

        result.sounds.push_back({ name, file, voice, tune });
    }

    const juce::XmlElement* childNamed(const juce::XmlElement& parent, const char* tag)
    {
        for (auto* child : parent.getChildIterator())
            if (child->getTagNameWithoutNamespace() == tag)
                return child;

        return nullptr;
    }

    juce::String textOf(const juce::XmlElement& parent, const char* tag)
    {
        const auto* child = childNamed(parent, tag);
        return child != nullptr ? child->getAllSubText().trim() : juce::String();
    }

    /** Every <layer> under an instrument, through its components. */
    void collectLayers(const juce::XmlElement& element, std::vector<const juce::XmlElement*>& layers)
    {
        for (auto* child : element.getChildIterator())
        {
            if (child->getTagNameWithoutNamespace() == "layer")
                layers.push_back(child);
            else
                collectLayers(*child, layers);
        }
    }

    /** How far an instrument is from the plain drum: a pedal hat, a ride's
        bell, a snare's roll are that drum, but not the first to take for it.
    */
    int oddnessOf(const juce::String& name, int voice)
    {
        const auto words = wordsOf(name);
        const auto joined = words.joinIntoString("");
        int odd = 0;

        for (const auto* word : { "pedal", "swish", "choke", "bell", "roll", "flink", "side", "free", "bow", "cup",
                                  "half", "ghost", "flam", "brush", "mute", "stop", "dirty", "phaser", "lite" })
            if (words.contains(word))
                ++odd;

        for (const auto* part : { "semi", "rimshot" })
            if (joined.contains(part))
                ++odd;

        // A cowbell is what the Perc pad is drawn as.
        if (voice == percussion && ! joined.contains("cowbell"))
            ++odd;

        return odd;
    }

    /** A Hydrogen kit, by its drumkit.xml: each instrument's name says which
        drum it is, whatever its files are called - Freesound names like
        "86335__zgump__tom-0105.wav" for a kick say nothing. The loudest layer
        of each is taken. False when there is no such file or it names no
        drum, for the folder to be read by its file names instead.
    */
    bool importHydrogen(const juce::File& folder, ImportResult& result)
    {
        const auto file = folder.getChildFile("drumkit.xml");

        if (! file.existsAsFile())
            return false;

        const auto xml = juce::XmlDocument::parse(file);

        if (xml == nullptr || xml->getTagNameWithoutNamespace() != "drumkit_info")
            return false;

        const auto* instruments = childNamed(*xml, "instrumentList");

        if (instruments == nullptr)
            return false;

        struct Candidate
        {
            juce::File file;
            int odd = 0;
            float tune = 0.0f;
        };

        std::array<std::vector<Candidate>, numVoices> candidates;
        juce::StringArray unused;
        ImportResult found;

        for (auto* instrument : instruments->getChildIterator())
        {
            if (instrument->getTagNameWithoutNamespace() != "instrument")
                continue;

            const auto name = textOf(*instrument, "name");
            std::vector<const juce::XmlElement*> layers;
            collectLayers(*instrument, layers);

            // The layer struck hardest; an old kit has its file on the instrument.
            juce::String fileName = textOf(*instrument, "filename");
            float pitch = 0.0f, loudest = -1.0f;

            for (const auto* layer : layers)
            {
                const auto max = textOf(*layer, "max");
                const auto reach = max.isEmpty() ? 1.0f : max.getFloatValue();

                if (textOf(*layer, "filename").isNotEmpty() && reach > loudest)
                {
                    loudest = reach;
                    fileName = textOf(*layer, "filename");
                    pitch = textOf(*layer, "pitch").getFloatValue();
                }
            }

            if (fileName.isEmpty())
                continue;

            auto sample = folder.getChildFile(fileName);

            if (! sample.existsAsFile())
                sample = folder.getChildFile(juce::File::createFileWithoutCheckingPath(fileName).getFileName());

            if (! sample.existsAsFile())
                continue;

            const auto voice = voiceForName(name);
            const auto tune = juce::jlimit(-12.0f, 12.0f, textOf(*instrument, "pitchOffset").getFloatValue() + pitch);
            addSound(found, name.isNotEmpty() ? name : sample.getFileNameWithoutExtension(), sample, voice, tune);

            if (voice < 0)
            {
                unused.add(name.isNotEmpty() ? name : sample.getFileNameWithoutExtension());
                continue;
            }

            candidates[static_cast<size_t>(voice)].push_back({ sample, oddnessOf(name, voice), tune });
        }

        const auto plainest = [] (std::vector<Candidate>& list)
        {
            std::stable_sort(list.begin(), list.end(), [] (const Candidate& a, const Candidate& b) { return a.odd < b.odd; });
        };

        for (auto& list : candidates)
            plainest(list);

        // A kit with two crashes and neither called the second: the next one is.
        if (candidates[crash2].empty() && candidates[crash].size() > 1)
            candidates[crash2].push_back(candidates[crash][1]);

        found.name = textOf(*xml, "name").isNotEmpty() ? textOf(*xml, "name") : folder.getFileName();
        found.unused = unused;

        for (int voice = 0; voice < numVoices; ++voice)
        {
            const auto& list = candidates[static_cast<size_t>(voice)];

            if (! list.empty())
            {
                found.samples[static_cast<size_t>(voice)] = list.front().file;
                found.tune[static_cast<size_t>(voice)] = juce::jlimit(-12.0f, 12.0f, list.front().tune);
            }
        }

        if (found.countMatched() == 0)
            return false;

        result = found;
        return true;
    }
} // namespace

ImportResult importFolder(const juce::File& folder)
{
    ImportResult result;
    result.name = folder.getFileName();

    if (! folder.isDirectory())
    {
        result.error = TRANS("Not a folder: ") + folder.getFullPathName();
        return result;
    }

    if (importHydrogen(folder, result))
        return result;

    // Every audio file, by the names of where it sits as well as its own:
    // "Snare/Rim 1.wav" is a rim.
    std::vector<std::pair<juce::File, juce::String>> files;

    for (const auto& entry : juce::RangedDirectoryIterator(folder, true, "*", juce::File::findFiles))
    {
        const auto file = entry.getFile();
        const auto relative = file.getRelativePathFrom(folder);

        if (isAudioFile(file) && relative.retainCharacters("/\\").length() <= 3)
            files.emplace_back(file, relative.upToLastOccurrenceOf(".", false, false));
    }

    std::sort(files.begin(), files.end(), [] (const auto& a, const auto& b) { return a.second.compareNatural(b.second) < 0; });

    if (files.empty())
    {
        result.error = TRANS("No audio files in ") + folder.getFileName();
        return result;
    }

    // Each drum's candidates, then the one taken: the loudest layer, else the first.
    std::array<std::vector<std::pair<juce::File, juce::String>>, numVoices> candidates;
    // And every sound for the user to pick from: one per stem, its loudest layer.
    std::map<juce::String, std::pair<ImportResult::Sound, int>> byStem;
    std::vector<juce::String> stems;

    for (const auto& [file, path] : files)
    {
        // The file's own name first: "Toms/Floor.wav" is the floor tom even
        // though the folder alone says only "tom".
        auto voice = voiceForName(file.getFileNameWithoutExtension());

        if (voice < 0 || voice == tomHigh)
            if (const auto byPath = voiceForName(path); byPath >= 0)
                voice = byPath;

        if (voice < 0)
            result.unused.add(path);
        else
            candidates[static_cast<size_t>(voice)].emplace_back(file, path);

        const auto stem = stemOf(path);
        const auto layer = layerOf(path);
        auto at = byStem.find(stem);

        if (at == byStem.end())
        {
            stems.push_back(stem);
            byStem[stem] = { { path, file, voice, 0.0f }, layer };
        }
        else if (layer > at->second.second)
        {
            at->second = { { path, file, voice, 0.0f }, layer };
        }
    }

    // A second crash with a name of its own is the second crash.
    if (candidates[crash2].empty() && ! candidates[crash].empty())
    {
        const auto first = stemOf(candidates[crash].front().second);
        auto& crashes = candidates[crash];

        for (auto it = crashes.begin(); it != crashes.end(); ++it)
        {
            if (stemOf(it->second) != first)
            {
                const auto other = stemOf(it->second);

                for (auto take = crashes.begin(); take != crashes.end();)
                {
                    if (stemOf(take->second) == other)
                    {
                        candidates[crash2].push_back(*take);
                        take = crashes.erase(take);
                    }
                    else
                    {
                        ++take;
                    }
                }

                break;
            }
        }
    }

    for (int voice = 0; voice < numVoices; ++voice)
    {
        auto& list = candidates[static_cast<size_t>(voice)];

        if (list.empty())
            continue;

        auto chosen = list.begin();

        for (auto it = list.begin(); it != list.end(); ++it)
            if (layerOf(it->second) > layerOf(chosen->second))
                chosen = it;

        result.samples[static_cast<size_t>(voice)] = chosen->first;
    }

    for (int voice = 0; voice < numVoices; ++voice)
        if (const auto& taken = result.samples[static_cast<size_t>(voice)]; taken != juce::File())
            addSound(result, taken.getRelativePathFrom(folder).upToLastOccurrenceOf(".", false, false), taken, voice, 0.0f);

    for (const auto& stem : stems)
    {
        if (result.sounds.size() >= 256)
            break;

        const auto& sound = byStem[stem].first;
        addSound(result, sound.name, sound.file, sound.voice, 0.0f);
    }

    return result;
}

ImportResult importSfz(const juce::File& file)
{
    ImportResult result;
    result.name = file.getFileNameWithoutExtension();

    if (! file.existsAsFile())
    {
        result.error = TRANS("The file is not there: ") + file.getFullPathName();
        return result;
    }

    const auto text = stripComments(file.loadFileAsString());

    struct Region
    {
        juce::File sample;
        juce::String sampleName;
        int keyLow = 0, keyHigh = 127, keyCenter = 60, velHigh = 127;
        float tune = 0.0f, keytrack = 100.0f, volume = 0.0f;
    };

    std::vector<Region> regions;
    Opcodes control, global, master, group;
    Opcodes* current = nullptr;
    Opcodes region;
    bool inRegion = false;

    const auto finishRegion = [&]
    {
        if (! inRegion)
            return;

        inRegion = false;
        Opcodes all = global;

        for (const auto* layer : { &master, &group, &region })
            for (const auto& [key, value] : *layer)
                all[key] = value;

        if (all.count("sample") == 0)
            return;

        const auto offset = (control.count("octave_offset") ? control["octave_offset"].getIntValue() * 12 : 0)
                          + (control.count("note_offset") ? control["note_offset"].getIntValue() : 0);
        Region r;
        auto path = (control.count("default_path") ? control["default_path"] : juce::String()) + all["sample"];
        path = path.replaceCharacter('\\', '/');
        r.sampleName = path.fromLastOccurrenceOf("/", false, false);
        r.sample = file.getParentDirectory().getChildFile(path);

        if (all.count("key"))
            r.keyLow = r.keyHigh = r.keyCenter = parseKey(all["key"], offset);

        if (all.count("lokey")) r.keyLow = parseKey(all["lokey"], offset);
        if (all.count("hikey")) r.keyHigh = parseKey(all["hikey"], offset);
        if (all.count("pitch_keycenter")) r.keyCenter = parseKey(all["pitch_keycenter"], offset);
        if (all.count("hivel")) r.velHigh = all["hivel"].getIntValue();
        if (all.count("pitch_keytrack")) r.keytrack = all["pitch_keytrack"].getFloatValue();

        r.tune = (all.count("transpose") ? all["transpose"].getFloatValue() : 0.0f)
               + (all.count("tune") ? all["tune"].getFloatValue() / 100.0f : 0.0f);
        r.volume = all.count("volume") ? all["volume"].getFloatValue() : 0.0f;

        if (r.keyLow >= 0 && r.keyHigh >= r.keyLow)
            regions.push_back(r);
    };

    for (auto i = 0; i < text.length();)
    {
        const auto open = text.indexOf(i, "<");

        if (open < 0)
        {
            if (current != nullptr)
                readOpcodes(text.substring(i), *current);

            break;
        }

        if (current != nullptr)
            readOpcodes(text.substring(i, open), *current);

        const auto close = text.indexOf(open, ">");

        if (close < 0)
            break;

        const auto header = text.substring(open + 1, close).trim().toLowerCase();
        finishRegion();

        if (header == "control")       { current = &control; }
        else if (header == "global")   { current = &global; }
        else if (header == "master")   { master.clear(); group.clear(); current = &master; }
        else if (header == "group")    { group.clear(); current = &group; }
        else if (header == "region")   { region.clear(); inRegion = true; current = &region; }
        else                           { current = nullptr; }

        i = close + 1;
    }

    finishRegion();

    if (regions.empty())
    {
        result.error = TRANS("No regions with samples in ") + file.getFileName();
        return result;
    }

    juce::StringArray used;

    for (int voice = 0; voice < numVoices; ++voice)
    {
        const auto note = noteForVoice(voice);
        const Region* best = nullptr;

        for (const auto& r : regions)
            if (note >= r.keyLow && note <= r.keyHigh && nameFits(r.sampleName, voice) && (best == nullptr || r.velHigh > best->velHigh))
                best = &r;

        if (best == nullptr)
            continue;

        if (! best->sample.existsAsFile())
        {
            result.unused.addIfNotAlreadyThere(best->sampleName + TRANS(" (missing)"));
            continue;
        }

        result.samples[static_cast<size_t>(voice)] = best->sample;
        result.tune[static_cast<size_t>(voice)] = juce::jlimit(-12.0f, 12.0f,
            static_cast<float>(note - best->keyCenter) * best->keytrack / 100.0f + best->tune);
        result.level[static_cast<size_t>(voice)] = best->volume;
        used.addIfNotAlreadyThere(best->sample.getFullPathName());
    }

    normaliseLevels(result);

    for (const auto& r : regions)
        if (! used.contains(r.sample.getFullPathName()) && r.sample.existsAsFile())
            result.unused.addIfNotAlreadyThere(r.sampleName);

    for (int voice = 0; voice < numVoices; ++voice)
        if (const auto& taken = result.samples[static_cast<size_t>(voice)]; taken != juce::File())
            addSound(result, taken.getFileNameWithoutExtension(), taken, voice, result.tune[static_cast<size_t>(voice)]);

    for (const auto& r : regions)
    {
        if (! r.sample.existsAsFile() || result.sounds.size() >= 256)
            continue;

        // The drum its name says, else the one on its notes.
        auto voice = voiceForName(r.sampleName);

        for (int v = 0; voice < 0 && v < numVoices; ++v)
            if (noteForVoice(v) >= r.keyLow && noteForVoice(v) <= r.keyHigh)
                voice = v;

        addSound(result, r.sample.getFileNameWithoutExtension(), r.sample, voice, 0.0f);
    }

    if (result.countMatched() == 0 && result.error.isEmpty())
        result.error = TRANS("None of its regions plays a General MIDI drum note (35 to 81).");

    return result;
}

namespace
{
    struct Sf2Chunks { Span smpl, phdr, pbag, pgen, inst, ibag, igen, shdr; };

    /** Where each part of a SoundFont is, by walking its RIFF lists. */
    Sf2Chunks findChunks(const Reader& r)
    {
        Sf2Chunks c;

        const auto walk = [&] (size_t from, size_t to, auto&& onChunk)
        {
            for (auto at = from; at + 8 <= to;)
            {
                const auto size = static_cast<size_t>(r.u32(at + 4));

                if (at + 8 + size > to)
                    break;

                onChunk(r.id(at), Span { at + 8, size });
                at += 8 + size + (size & 1);
            }
        };

        walk(12, juce::jmin(r.size, static_cast<size_t>(r.u32(4)) + 8), [&] (const juce::String& id, Span chunk)
        {
            if (id != "LIST" || chunk.size < 4)
                return;

            const auto type = r.id(chunk.at);
            walk(chunk.at + 4, chunk.at + chunk.size, [&] (const juce::String& inner, Span span)
            {
                if (type == "sdta" && inner == "smpl") c.smpl = span;
                if (type != "pdta") return;
                if (inner == "phdr") c.phdr = span;
                else if (inner == "pbag") c.pbag = span;
                else if (inner == "pgen") c.pgen = span;
                else if (inner == "inst") c.inst = span;
                else if (inner == "ibag") c.ibag = span;
                else if (inner == "igen") c.igen = span;
                else if (inner == "shdr") c.shdr = span;
            });
        });

        return c;
    }

    /** Which zone plays each drum, before a sample is read. */
    struct Sf2Plan
    {
        juce::String presetName;
        std::array<Zone, numVoices> zones;
        juce::StringArray unused;
        juce::String error;
    };

    /** The drum kit preset and a zone for each drum on it.

        The preset: bank 128, the General MIDI drum bank, its lowest program
        (Standard) first; else one named as a kit; else the first. Only the
        Standard kit is taken on its notes alone. Any other preset - a kit
        that is not General MIDI, sound effects, a piano - has to say what
        each sample is: a drum's note plays only a sample named for that
        drum, and fewer than two such drums is no kit at all.
    */
    Sf2Plan planSf2(const Reader& r, const Sf2Chunks& c)
    {
        Sf2Plan plan;
        const auto presets = static_cast<int>(c.phdr.size / 38), instruments = static_cast<int>(c.inst.size / 22),
                   samples = static_cast<int>(c.shdr.size / 46);

        if (presets < 2 || instruments < 2 || samples < 2)
        {
            plan.error = TRANS("This SoundFont has no presets or samples to read.");
            return plan;
        }

        const auto presetAt = [&] (int p) { return c.phdr.at + static_cast<size_t>(p) * 38; };
        const auto rank = [&] (int p)
        {
            const auto bank = r.u16(presetAt(p) + 22);
            const auto name = r.name(presetAt(p)).toLowerCase();

            if (bank == 128)
                return 0;

            if (name.contains("drum") || name.contains("kit") || name.contains("perc"))
                return 1;

            return 2;
        };

        int chosen = 0;

        for (int p = 1; p + 1 < presets; ++p)
            if (rank(p) < rank(chosen) || (rank(p) == rank(chosen) && rank(p) == 0 && r.u16(presetAt(p) + 20) < r.u16(presetAt(chosen) + 20)))
                chosen = p;

        const auto at = presetAt(chosen);
        const auto standard = r.u16(at + 22) == 128 && r.u16(at + 20) == 0;
        plan.presetName = r.name(at);

        const auto presetZones = readZones(r, c.pbag, c.pgen, r.u16(at + 24), r.u16(at + 38 + 24), instrumentGen);
        int named = 0;

        for (int voice = 0; voice < numVoices; ++voice)
        {
            const auto note = noteForVoice(voice);
            auto& best = plan.zones[static_cast<size_t>(voice)];
            best.target = -1;
            auto bestVel = -1;
            auto bestNamed = false;

            for (const auto& pz : presetZones)
            {
                if (note < pz.keyLow || note > pz.keyHigh || pz.target + 1 >= instruments)
                    continue;

                const auto instAt = c.inst.at + static_cast<size_t>(pz.target) * 22;
                const auto zones = readZones(r, c.ibag, c.igen, r.u16(instAt + 20), r.u16(instAt + 22 + 20), sampleIdGen);

                for (const auto& iz : zones)
                {
                    if (note < iz.keyLow || note > iz.keyHigh || iz.target + 1 >= samples || iz.velHigh <= bestVel)
                        continue;

                    const auto name = r.name(c.shdr.at + static_cast<size_t>(iz.target) * 46);
                    const auto said = voiceForName(name);
                    const auto fits = said < 0 ? standard : familyOf(said) == familyOf(voice);

                    if (! fits)
                    {
                        if (said >= 0)
                            plan.unused.addIfNotAlreadyThere(name);

                        continue;
                    }

                    best = iz;
                    best.coarse += pz.coarse;
                    best.fine += pz.fine;
                    best.attenuation += pz.attenuation;
                    bestVel = iz.velHigh;
                    bestNamed = said >= 0;
                }
            }

            named += bestNamed ? 1 : 0;
        }

        if (! standard && named < 2)
        {
            plan.zones.fill(Zone { 0, 127, 127, -1, -1, 0, 0 });
            plan.error = TRANS("No drum kit in it: its first preset is ") + plan.presetName
                       + TRANS(", and its samples are not named as drums.");
        }

        return plan;
    }

    /** A SoundFont's headers without its audio, which can be most of a
        hundred megabytes: enough to plan an import, or to list it as a kit.
    */
    bool readSf2Headers(const juce::File& file, juce::MemoryBlock& into)
    {
        juce::FileInputStream in(file);
        char riff[12] {};

        if (! in.openedOk() || in.read(riff, 12) != 12 || juce::String(riff, 4) != "RIFF" || juce::String(riff + 8, 4) != "sfbk")
            return false;

        while (! in.isExhausted())
        {
            char header[8] {};

            if (in.read(header, 8) != 8)
                break;

            const auto size = static_cast<juce::int64>(juce::ByteOrder::littleEndianInt(header + 4));
            char type[4] {};

            if (juce::String(header, 4) == "LIST" && size >= 4 && in.read(type, 4) == 4 && juce::String(type, 4) == "pdta")
            {
                if (size > (1 << 26))
                    return false;

                // A RIFF holding just that one list, for findChunks to walk.
                juce::MemoryOutputStream out(into, false);
                out.write("RIFF", 4);
                out.writeInt(static_cast<int>(size + 12));
                out.write("sfbk", 4);
                out.write("LIST", 4);
                out.writeInt(static_cast<int>(size));
                out.write("pdta", 4);
                return out.writeFromInputStream(in, size - 4) == size - 4;
            }

            in.setPosition(in.getPosition() + size + (size & 1) - (juce::String(header, 4) == "LIST" ? 4 : 0));
        }

        return false;
    }
} // namespace

ImportResult importSf2(const juce::File& file, const juce::File& extractTo)
{
    ImportResult result;
    result.name = file.getFileNameWithoutExtension();

    juce::MemoryBlock bytes;

    if (file.getSize() > (juce::int64) 1 << 30 || ! file.loadFileAsData(bytes))
    {
        result.error = TRANS("The file could not be read: ") + file.getFileName();
        return result;
    }

    const Reader r { static_cast<const juce::uint8*>(bytes.getData()), bytes.getSize() };

    if (r.id(0) != "RIFF" || r.id(8) != "sfbk")
    {
        result.error = TRANS("Not a SoundFont (SF2) file: ") + file.getFileName();
        return result;
    }

    const auto c = findChunks(r);
    const auto plan = planSf2(r, c);
    result.unused = plan.unused;

    if (plan.error.isNotEmpty() || c.smpl.size == 0)
    {
        result.error = plan.error.isNotEmpty() ? plan.error : TRANS("This SoundFont has no presets or samples to read: ") + file.getFileName();
        return result;
    }

    if (plan.presetName.isNotEmpty())
        result.name = file.getFileNameWithoutExtension() + " - " + plan.presetName;

    const auto samples = static_cast<int>(c.shdr.size / 46);
    const auto sampleCount = static_cast<juce::uint32>(c.smpl.size / 2);

    const auto readSampleData = [&] (int id, juce::AudioBuffer<float>& audio, int channel, int length)
    {
        const auto at = c.shdr.at + static_cast<size_t>(id) * 46;
        const auto start = r.u32(at + 20);

        for (int i = 0; i < length; ++i)
            audio.setSample(channel, i, static_cast<float>(static_cast<juce::int16>(r.u16(c.smpl.at + (static_cast<size_t>(start) + static_cast<size_t>(i)) * 2))) / 32768.0f);
    };

    for (int voice = 0; voice < numVoices; ++voice)
    {
        const auto note = noteForVoice(voice);
        const auto& zone = plan.zones[static_cast<size_t>(voice)];

        if (zone.target < 0)
            continue;

        const auto at = c.shdr.at + static_cast<size_t>(zone.target) * 46;
        const auto start = r.u32(at + 20), end = r.u32(at + 24), rate = r.u32(at + 36);
        const auto originalPitch = static_cast<int>(r.data[at + 40]);
        const auto correction = static_cast<juce::int8>(r.data[at + 41]);
        const auto link = r.u16(at + 42), type = r.u16(at + 44);

        if (end <= start + 1 || end > sampleCount || rate == 0)
            continue;

        auto length = static_cast<int>(end - start);
        // The other half of a stereo pair, when it is a sound one.
        auto partner = -1;

        if ((type == 2 || type == 4) && link + 1 < samples)
        {
            const auto linkAt = c.shdr.at + static_cast<size_t>(link) * 46;
            const auto ls = r.u32(linkAt + 20), le = r.u32(linkAt + 24);

            if (le > ls + 1 && le <= sampleCount)
            {
                partner = link;
                length = juce::jmin(length, static_cast<int>(le - ls));
            }
        }

        juce::AudioBuffer<float> audio(partner >= 0 ? 2 : 1, length);
        const auto isRight = type == 2;
        readSampleData(zone.target, audio, partner >= 0 && isRight ? 1 : 0, length);

        if (partner >= 0)
            readSampleData(partner, audio, isRight ? 0 : 1, length);

        const auto target = extractTo.getChildFile(juce::File::createLegalFileName(juce::String(voiceId(voice)) + " - " + r.name(at) + ".wav"));

        if (! writeWav(target, audio, static_cast<double>(rate)))
        {
            result.error = TRANS("Could not write the samples into ") + extractTo.getFullPathName();
            return result;
        }

        const auto root = zone.rootKey >= 0 && zone.rootKey <= 127 ? zone.rootKey : (originalPitch <= 127 ? originalPitch : 60);
        result.samples[static_cast<size_t>(voice)] = target;
        result.tune[static_cast<size_t>(voice)] = juce::jlimit(-12.0f, 12.0f,
            static_cast<float>(note - root) * static_cast<float>(zone.scaleTuning) / 100.0f
                + static_cast<float>(zone.coarse) + static_cast<float>(zone.fine + correction) / 100.0f);
        // Centibels, at the 0.4 FluidSynth (and the E-mu hardware SF2 came
        // from) plays them at; 10 would make most kits' hats far too quiet.
        result.level[static_cast<size_t>(voice)] = -0.04f * static_cast<float>(juce::jmax(0, zone.attenuation));
    }

    normaliseLevels(result);

    if (result.countMatched() == 0)
        result.error = TRANS("Its drum preset plays nothing on the General MIDI drum notes.");

    for (int voice = 0; voice < numVoices; ++voice)
        if (const auto& taken = result.samples[static_cast<size_t>(voice)]; taken != juce::File())
            addSound(result, taken.getFileNameWithoutExtension().fromFirstOccurrenceOf(" - ", false, false), taken, voice,
                     result.tune[static_cast<size_t>(voice)]);

    return result;
}

int countDrums(const juce::File& source)
{
    const auto extension = source.getFileExtension().toLowerCase();

    if (source.isDirectory())
        return importFolder(source).countMatched();

    if (extension == ".sfz")
        return importSfz(source).countMatched();

    if (extension != ".sf2")
        return 0;

    juce::MemoryBlock headers;

    if (! readSf2Headers(source, headers))
        return 0;

    const Reader r { static_cast<const juce::uint8*>(headers.getData()), headers.getSize() };
    const auto plan = planSf2(r, findChunks(r));

    if (plan.error.isNotEmpty())
        return 0;

    return static_cast<int>(std::count_if(plan.zones.begin(), plan.zones.end(), [] (const Zone& z) { return z.target >= 0; }));
}

juce::Array<juce::File> standardKitPlaces()
{
    const auto home = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
    return { juce::File("/usr/share/hydrogen/data/drumkits"), juce::File("/usr/local/share/hydrogen/data/drumkits"),
             home.getChildFile(".hydrogen/data/drumkits"),
             juce::File("/usr/share/sounds/sf2"), juce::File("/usr/share/soundfonts"), juce::File("/usr/share/sounds/sfz"),
             home.getChildFile(".local/share/soundfonts"), home.getChildFile(".local/share/sounds/sf2"),
             home.getChildFile(".local/share/sounds/sfz") };
}

std::vector<FoundKit> findKits(const juce::Array<juce::File>& places)
{
    std::vector<FoundKit> found;
    juce::StringArray seen;

    const auto offer = [&] (const juce::File& source)
    {
        // Through every link - default-GM.sf2 is a link to a link - so a kit
        // is listed once, under its own name.
        auto real = source;

        for (int hops = 0; hops < 8 && real.isSymbolicLink(); ++hops)
            real = real.getLinkedTarget();

        if (seen.contains(real.getFullPathName()))
            return;

        seen.add(real.getFullPathName());

        if (const auto drums = countDrums(real); drums >= 3)
        {
            auto name = real.isDirectory() ? real.getFileName() : real.getFileNameWithoutExtension();
            found.push_back({ name.replaceCharacter('_', ' ').trim(), real, drums });
        }
    };

    for (const auto& place : places)
    {
        if (! place.isDirectory())
            continue;

        for (const auto& entry : juce::RangedDirectoryIterator(place, false, "*", juce::File::findFilesAndDirectories))
        {
            const auto item = entry.getFile();
            const auto extension = item.getFileExtension().toLowerCase();

            if (item.isDirectory())
            {
                // A folder with an SFZ is that SFZ's kit; else its files are.
                const auto sfzs = item.findChildFiles(juce::File::findFiles, false, "*.sfz");

                if (sfzs.isEmpty())
                    offer(item);
                else
                    for (const auto& sfz : sfzs)
                        offer(sfz);
            }
            else if (extension == ".sf2" || extension == ".sfz")
            {
                offer(item);
            }
        }
    }

    std::sort(found.begin(), found.end(), [] (const FoundKit& a, const FoundKit& b) { return a.name.compareNatural(b.name) < 0; });
    return found;
}

std::array<ImportResult::Sound, numVoices> fillGaps(const SampleFiles& samples, const std::array<float, numVoices>& tune,
                                                    const std::vector<ImportResult::Sound>& sounds)
{
    std::array<ImportResult::Sound, numVoices> fills {};
    std::vector<juce::File> taken;

    for (const auto& file : samples)
        if (file != juce::File())
            taken.push_back(file);

    const auto isTaken = [&] (const juce::File& file) { return std::find(taken.begin(), taken.end(), file) != taken.end(); };

    // Sounds no drum plays, closest first: the same drum, then its kin. A roll,
    // a swish or a choke is that drum but stands in for no other.
    const auto kin = [] (int voice) -> std::vector<int>
    {
        switch (voice)
        {
            case kick:       return { kick };
            case snare:      return { snare, rim };
            case rim:        return { rim, snare };
            case clap:       return { clap, snare };
            case closedHat:  return { closedHat, openHat };
            case openHat:    return { openHat, closedHat };
            case tomHigh:    return { tomHigh, tomMid, tomLow };
            case tomMid:     return { tomMid, tomHigh, tomLow };
            case tomLow:     return { tomLow, tomMid, tomHigh };
            case crash:      return { crash, crash2 };
            case crash2:     return { crash2, crash };
            case ride:       return { ride };
            case percussion: return { percussion };
            default:         return { voice };
        }
    };

    const auto oddFor = [] (const juce::String& name)
    {
        const auto lower = name.toLowerCase();
        return lower.contains("roll") || lower.contains("swish") || lower.contains("choke") || lower.contains("flam");
    };

    // Drums whose own kind makes a stand-in: in rhythm order, so the rim
    // takes the second snare before the clap would.
    for (const auto voice : { kick, snare, rim, closedHat, openHat, tomHigh, tomMid, tomLow, crash, crash2, ride, percussion, clap })
    {
        if (samples[static_cast<size_t>(voice)] != juce::File())
            continue;

        const auto kinds = kin(voice);

        for (size_t k = 0; k < kinds.size() && fills[static_cast<size_t>(voice)].file == juce::File(); ++k)
            for (const auto& sound : sounds)
                if (sound.voice == kinds[k] && ! isTaken(sound.file) && sound.file.existsAsFile() && (k == 0 || ! oddFor(sound.name)))
                {
                    fills[static_cast<size_t>(voice)] = sound;
                    fills[static_cast<size_t>(voice)].voice = voice;
                    taken.push_back(sound.file);
                    break;
                }

        // The Perc pad takes a bell of any kind.
        if (voice == percussion && fills[static_cast<size_t>(voice)].file == juce::File())
            for (const auto& sound : sounds)
                if (sound.name.containsIgnoreCase("bell") && ! isTaken(sound.file) && sound.file.existsAsFile())
                {
                    fills[static_cast<size_t>(voice)] = { sound.name, sound.file, voice, sound.tune };
                    taken.push_back(sound.file);
                    break;
                }
    }

    // Still none: a tom or a crash from another, retuned to sit apart from it.
    struct Retune { int voice, from; float semitones; };
    static constexpr Retune retunes[] {
        { tomMid, tomHigh, -3.0f }, { tomMid, tomLow, 3.0f },
        { tomHigh, tomMid, 3.0f }, { tomHigh, tomLow, 5.0f },
        { tomLow, tomMid, -3.0f }, { tomLow, tomHigh, -5.0f },
        { crash2, crash, -2.0f }, { crash, crash2, 2.0f },
    };

    // From a drum's own sample before from another stand-in.
    for (const auto fromFills : { false, true })
        for (const auto& r : retunes)
        {
            auto& fill = fills[static_cast<size_t>(r.voice)];

            if (samples[static_cast<size_t>(r.voice)] != juce::File() || fill.file != juce::File())
                continue;

            const auto own = samples[static_cast<size_t>(r.from)] != juce::File();

            if (! own && ! fromFills)
                continue;

            const auto& from = own ? samples[static_cast<size_t>(r.from)] : fills[static_cast<size_t>(r.from)].file;
            const auto fromTune = own ? tune[static_cast<size_t>(r.from)] : fills[static_cast<size_t>(r.from)].tune;

            if (from != juce::File())
                fill = { juce::String(voiceName(r.from)) + " " + (r.semitones > 0 ? "+" : "") + juce::String(r.semitones, 0) + " st",
                         from, r.voice, juce::jlimit(-12.0f, 12.0f, fromTune + r.semitones) };
        }

    return fills;
}

bool canImport(const juce::File& source)
{
    const auto extension = source.getFileExtension().toLowerCase();
    return source.isDirectory() || extension == ".sfz" || extension == ".sf2";
}

ImportResult importKit(const juce::File& source, const juce::File& extractTo)
{
    const auto extension = source.getFileExtension().toLowerCase();

    if (source.isDirectory())
        return importFolder(source);

    if (extension == ".sfz")
        return importSfz(source);

    if (extension == ".sf2")
        return importSf2(source, extractTo.getChildFile(juce::File::createLegalFileName(source.getFileNameWithoutExtension())));

    ImportResult result;
    result.error = TRANS("DJR Drums imports a folder of samples, an SFZ or an SF2 file.");
    return result;
}

} // namespace djr::drums
