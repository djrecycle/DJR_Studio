#include "DrumsMigration.h"

#include "midi/MidiNote.h"
#include "plugins/DrumsProcessor.h"
#include "plugins/MidiSamplerProcessor.h"
#include "plugins/drums/DrumEngine.h"

#include <cmath>
#include <set>

namespace djr::DrumsMigration
{

namespace
{
    struct SamplerPad
    {
        int index = -1;
        int midiNote = 0;
        double gain = 1.0;
        bool keyboardMode = false;
        juce::File file;
    };

    bool isSamplerEntry(const juce::var& entry)
    {
        auto* object = entry.getDynamicObject();

        if (object == nullptr || ! static_cast<bool>(object->getProperty("isInstrument")))
            return false;

        juce::PluginDescription description;
        auto xml = juce::parseXML(object->getProperty("description").toString());
        return xml != nullptr && description.loadFromXml(*xml) && MidiSamplerProcessor::matches(description);
    }

    int samplerEntryIndex(const ProjectTrackState& track)
    {
        for (int i = 0; i < track.pluginStates.size(); ++i)
            if (isSamplerEntry(track.pluginStates[i]))
                return i;

        return -1;
    }

    std::unique_ptr<juce::XmlElement> samplerXml(const juce::var& entry)
    {
        juce::MemoryBlock block;

        if (auto* object = entry.getDynamicObject())
            if (block.fromBase64Encoding(object->getProperty("state").toString()) && block.getSize() > 0)
                return juce::AudioProcessor::getXmlFromBinary(block.getData(), static_cast<int>(block.getSize()));

        return {};
    }

    std::vector<SamplerPad> readPads(const juce::XmlElement& state)
    {
        std::vector<SamplerPad> pads;

        for (auto* padXml : state.getChildWithTagNameIterator("Pad"))
        {
            SamplerPad pad;
            pad.index = padXml->getIntAttribute("index", -1);
            pad.midiNote = padXml->getIntAttribute("midiNote", MidiSamplerProcessor::firstPadNote + pad.index);
            pad.gain = padXml->getDoubleAttribute("gain", 1.0);
            pad.keyboardMode = padXml->getBoolAttribute("keyboardMode", false);

            if (const auto path = padXml->getStringAttribute("file"); path.isNotEmpty())
                pad.file = juce::File(path);

            pads.push_back(pad);
        }

        return pads;
    }

    juce::var pluginEntry(juce::AudioProcessor& processor, const juce::PluginDescription& description,
                          const juce::String& name)
    {
        juce::MemoryBlock state;
        processor.getStateInformation(state);

        auto* object = new juce::DynamicObject();
        object->setProperty("name", name);
        object->setProperty("isInstrument", true);
        object->setProperty("bypassed", false);
        object->setProperty("state", state.toBase64Encoding());

        if (auto xml = description.createXml())
            object->setProperty("description", xml->toString());

        return object;
    }

    juce::var samplerEntryWith(const juce::var& original, const juce::XmlElement& state)
    {
        juce::MemoryBlock block;
        juce::AudioProcessor::copyXmlToBinary(state, block);

        auto* object = new juce::DynamicObject();

        if (auto* source = original.getDynamicObject())
            for (const auto& property : source->getProperties())
                object->setProperty(property.name, property.value);

        object->setProperty("state", block.toBase64Encoding());
        return object;
    }

    float levelDbForGain(double gain)
    {
        if (gain <= 0.0)
            return -40.0f;

        return static_cast<float>(juce::jlimit(-40.0, 6.0, 20.0 * std::log10(gain)));
    }

    /** The pattern notes, read the way MainComponent restores them: the
        per-pattern lists, or the single legacy clip as pattern 1. */
    juce::Array<juce::Array<juce::var>> patternsOf(const ProjectTrackState& track)
    {
        if (! track.patterns.isEmpty())
            return track.patterns;

        juce::Array<juce::Array<juce::var>> patterns;
        patterns.add(track.midiNotes);
        return patterns;
    }

    void migrateTrack(Project& project, int trackIndex, Report& report)
    {
        auto& track = project.tracks.getReference(trackIndex);
        const auto entryIndex = samplerEntryIndex(track);

        if (entryIndex < 0)
            return;

        const auto samplerEntry = track.pluginStates[entryIndex];
        const auto state = samplerXml(samplerEntry);
        const auto pads = state != nullptr ? readPads(*state) : std::vector<SamplerPad>();

        DrumsProcessor drums;
        std::set<int> filledVoices;
        std::vector<SamplerPad> extraPads;

        for (const auto& pad : pads)
        {
            if (pad.file == juce::File())
                continue;

            const auto voice = pad.keyboardMode ? -1 : drums::voiceForNote(pad.midiNote);

            if (isStarterSample(pad.file))
            {
                // The app's own starter sound: DJR Drums has its own for this drum.
                ++report.startersDropped;
                continue;
            }

            if (voice < 0)
            {
                // No drum on this note in DJR Drums: it goes, playing as before,
                // to the extra track - a sound that went missing would be worse.
                if (pad.file.existsAsFile())
                    extraPads.push_back(pad);
                else
                    report.missingFiles.add(pad.file.getFullPathName());

                continue;
            }

            if (filledVoices.count(voice) > 0)
                continue;

            if (! pad.file.existsAsFile() || drums.loadSample(voice, pad.file).isNotEmpty())
            {
                report.missingFiles.add(pad.file.getFullPathName());
                continue;
            }

            filledVoices.insert(voice);
            ++report.samplesCarried;

            auto& level = drums.getParam(DrumsProcessor::paramIndex(voice, DrumsProcessor::level));
            level.setValueNotifyingHost(level.convertTo0to1(levelDbForGain(pad.gain)));
        }

        track.pluginStates.set(entryIndex, pluginEntry(drums, DrumsProcessor::getDescription(), "DJR Drums"));
        ++report.tracksMoved;

        if (extraPads.empty() || state == nullptr)
            return;

        // The extra track: a sampler with only the pads that moved, and the
        // notes that played them - those on a note with no drum in DJR Drums.
        auto extraState = std::make_unique<juce::XmlElement>(*state);
        std::set<int> keptIndices, exactNotes;
        auto keyboardPad = false;

        for (const auto& pad : extraPads)
        {
            keptIndices.insert(pad.index);

            if (pad.keyboardMode)
                keyboardPad = true;
            else
                exactNotes.insert(pad.midiNote);
        }

        for (auto* padXml = extraState->getFirstChildElement(); padXml != nullptr;)
        {
            auto* next = padXml->getNextElement();

            if (padXml->hasTagName("Pad") && keptIndices.count(padXml->getIntAttribute("index", -1)) == 0)
                extraState->removeChildElement(padXml, true);

            padXml = next;
        }

        const auto movesToExtra = [&] (int pitch)
        {
            return drums::voiceForNote(pitch) < 0 && (exactNotes.count(pitch) > 0 || keyboardPad);
        };

        ProjectTrackState extra;
        extra.name = extraTrackName(track.name);
        extra.type = "midi";
        extra.volume = track.volume;
        extra.pan = track.pan;
        extra.trimDb = track.trimDb;
        extra.phaseInverted = track.phaseInverted;
        extra.outputDestination = track.outputDestination;
        extra.placements = track.placements;
        extra.pluginStates.add(samplerEntryWith(samplerEntry, *extraState));

        auto drumsPatterns = patternsOf(track);
        juce::Array<juce::Array<juce::var>> extraPatterns;

        for (auto& pattern : drumsPatterns)
        {
            juce::Array<juce::var> stays, moves;

            for (const auto& noteValue : pattern)
            {
                if (movesToExtra(MidiNote::fromVar(noteValue).pitch))
                    moves.add(noteValue);
                else
                    stays.add(noteValue);
            }

            report.notesToExtra += moves.size();
            pattern = stays;
            extraPatterns.add(moves);
        }

        track.patterns = drumsPatterns;
        track.midiNotes = drumsPatterns.isEmpty() ? juce::Array<juce::var>() : drumsPatterns.getFirst();
        extra.patterns = extraPatterns;
        extra.midiNotes = extraPatterns.isEmpty() ? juce::Array<juce::var>() : extraPatterns.getFirst();

        report.padsToExtra += static_cast<int>(extraPads.size());
        report.extraTracks.add(extra.name);

        // Last, so no saved track index - a bus, a send - moves.
        project.tracks.add(extra);
    }
}

juce::Array<int> findCandidates(const Project& project)
{
    juce::Array<int> candidates;

    for (int i = 0; i < project.tracks.size(); ++i)
    {
        const auto& track = project.tracks.getReference(i);

        if (track.type == "midi" && DrumsProcessor::isStarterFor(track.name) && samplerEntryIndex(track) >= 0)
            candidates.add(i);
    }

    return candidates;
}

Report migrate(Project& project)
{
    Report report;

    // Read before any track is added: the extra tracks go on the end.
    for (const auto trackIndex : findCandidates(project))
        migrateTrack(project, trackIndex, report);

    return report;
}

bool isStarterSample(const juce::File& file)
{
    return file.getFileName().startsWith("midi-sampler-pad-");
}

juce::String extraTrackName(const juce::String& drumsTrackName)
{
    return drumsTrackName.trim() + " (extra)";
}

} // namespace djr::DrumsMigration
