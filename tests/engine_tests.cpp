// Offline checks for the audio graph. No audio device is involved: the mixer is
// driven by hand so the assertions are deterministic.

#include "app/AutoSave.h"
#include "mp3_fixture.h"
#include "app/CrashRecovery.h"
#include "project/ProjectManager.h"
#include "project/Sessions.h"
#include "utils/FileUtils.h"
#include "app/Settings.h"
#include "app/UserPreferences.h"
#include "audio/AlignmentDelay.h"
#include "audio/ExternalAppBridge.h"
#include "audio/TimeStretch.h"
#include "audio/AudioAnalysis.h"
#include "audio/NoteMap.h"
#include "audio/NoteRender.h"
#include "ui/NoteEditorView.h"
#include "audio/AudioClip.h"
#include "audio/AutomationLane.h"
#include "audio/ChannelSettings.h"
#include "audio/BusTrack.h"
#include "audio/Transport.h"
#include "audio/AudioTrack.h"
#include "audio/MidiTrack.h"
#include "audio/PlaylistClipboard.h"
#include "audio/Mixer.h"
#include "audio/SimpleSynth.h"
#include "app/SessionState.h"
#include "midi/Chord.h"
#include "midi/MidiEngine.h"
#include "midi/PianoRollModel.h"
#include "midi/Scale.h"
#include "midi/MidiFileIO.h"
#include "export/ExportManager.h"
#include "export/TrackRenderer.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"
#include "project/DrumsMigration.h"
#include "project/ProjectTrackLayout.h"
#include "app/EditHistory.h"
#include "ui/Theme.h"
#include "audio/Metronome.h"
#include "audio/TapTempo.h"
#include "recording/Recorder.h"
#include "recording/SampleCapture.h"
#include "plugins/DrumsProcessor.h"
#include "plugins/drums/DrumGrooves.h"
#include "plugins/drums/DrumInputMap.h"
#include "plugins/PluginKeyboard.h"
#include "ui/DrumsEditor.h"
#include "app/TypingKeyboard.h"
#include "app/Shortcuts.h"
#include "ui/StepSequencerView.h"
#include "ui/PianoRollView.h"
#include "plugins/AudioEditorProcessor.h"
#include "ui/SampleEditorView.h"
#include "audio/PeakSummary.h"
#include "audio/SampleTools.h"
#include "plugins/Lv2TtlInspector.h"
#include "plugins/Lv2UiLibraryPinning.h"
#include "plugins/PluginDialogGuard.h"
#include "audio/BlockSizeGuard.h"
#include "audio/JackDevices.h"
#include "plugins/MidiSamplerProcessor.h"
#include "plugins/PluginScanner.h"
#include "plugins/StarterKitSamples.h"
#include "plugins/PluginWindow.h"
#include "plugins/LoadablePluginFile.h"
#include "plugins/SynthProcessor.h"
#include "ui/ParameterPanel.h"
#include "ui/SynthEditor.h"
#include "app/UiScale.h"
#include "ui/PanelHost.h"
#include "ui/SlipSnap.h"
#include "ui/LoopRegion.h"
#include "ui/TrackNameEditor.h"
#include "ui/PanelLayoutMigration.h"
#include "ui/DJRLookAndFeel.h"
#include "audio/BlockSplitter.h"
#include "ui/MixerChannelStrip.h"
#include "audio/ChannelEq.h"
#include "audio/ChannelCompressor.h"
#include "ui/ChannelCompressorEditor.h"

#include <dlfcn.h>
#include <algorithm>
#include <cstdlib>
#include <string>
#include <iostream>
#include <set>

namespace
{
    int failures = 0;

    void check(bool condition, const juce::String& what)
    {
        if (condition)
        {
            std::cout << "ok   : " << what << "\n";
            return;
        }

        std::cout << "FAIL : " << what << "\n";
        ++failures;
    }

    bool isSilent(float peak) noexcept
    {
        return peak <= 1.0e-6f;
    }

    constexpr double sampleRate = 44100.0;
    constexpr int blockSize = 512;
    constexpr double tempoBpm = 120.0;

    /** Runs the mixer for a few blocks and returns the loudest sample seen. */
    float renderPeak(djr::Mixer& mixer,
                     bool playing,
                     int numBlocks,
                     const juce::AudioBuffer<float>* input = nullptr,
                     double startBeat = 0.0,
                     const juce::MidiBuffer* liveMidi = nullptr,
                     // Clips on the timeline only play in Song mode, the same
                     // way patterns only play in Pattern mode. The default is
                     // Pattern because that is what most of these tests drive.
                     bool songMode = false)
    {
        juce::AudioBuffer<float> output(2, blockSize);
        const auto beatsPerBlock = (static_cast<double>(blockSize) / sampleRate) * (tempoBpm / 60.0);

        auto beat = startBeat;
        auto peak = 0.0f;

        for (int block = 0; block < numBlocks; ++block)
        {
            djr::TrackPlaybackContext context;
            context.sampleRate = sampleRate;
            context.tempoBpm = tempoBpm;
            context.startBeat = beat;
            context.endBeat = beat + beatsPerBlock;
            context.isPlaying = playing;
            context.songMode = songMode;
            context.inputBuffer = input;
            // Live notes belong to the first block only, like a real key press.
            context.liveMidi = block == 0 ? liveMidi : nullptr;

            output.clear();
            mixer.process(output, context);

            for (int channel = 0; channel < output.getNumChannels(); ++channel)
                peak = std::max(peak, output.getMagnitude(channel, 0, output.getNumSamples()));

            if (playing)
                beat = context.endBeat;
        }

        return peak;
    }

    /** Runs stopped blocks so the preview synth's release tail can decay before
        an assertion about silence.
    */
    void settle(djr::Mixer& mixer)
    {
        renderPeak(mixer, false, 90);
    }

    juce::Array<djr::MidiNote> makeFourBarChord()
    {
        juce::Array<djr::MidiNote> notes;

        for (int i = 0; i < 4; ++i)
        {
            djr::MidiNote note;
            note.pitch = 60 + i * 2;
            note.velocity = 0.9f;
            note.startBeat = static_cast<double>(i);
            note.lengthBeats = 1.0;
            notes.add(note);
        }

        return notes;
    }

    /** First melodic MIDI track. The drum track answers with hits that ignore
        note-off, so the tonal assertions need a track that does not.
    */
    djr::MidiTrack* findFirstMidiTrack(djr::Mixer& mixer)
    {
        for (int i = 0; i < mixer.getNumTracks(); ++i)
            if (auto* midiTrack = dynamic_cast<djr::MidiTrack*>(mixer.getTrack(i)))
                if (! midiTrack->isPreviewDrumKit())
                    return midiTrack;

        return nullptr;
    }

    djr::AudioTrack* findFirstAudioTrack(djr::Mixer& mixer)
    {
        for (int i = 0; i < mixer.getNumTracks(); ++i)
            if (auto* audioTrack = dynamic_cast<djr::AudioTrack*>(mixer.getTrack(i)))
                return audioTrack;

        return nullptr;
    }

    /** Loads the first installed VST3 effect, or nullptr when none can be used.
        Opportunistic: a machine with no plugins simply skips the check.
    */
    std::unique_ptr<juce::AudioPluginInstance> loadFirstVst3Effect(juce::AudioPluginFormatManager& manager,
                                                                   juce::String& nameOut)
    {
        juce::VST3PluginFormat format;

        juce::FileSearchPath searchPath;
        searchPath.add(juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile(".vst3"));
        searchPath.add(juce::File("/usr/lib/vst3"));
        searchPath.add(juce::File("/usr/local/lib/vst3"));

        juce::KnownPluginList list;
        juce::PluginDirectoryScanner scanner(list, format, searchPath, true, juce::File());

        juce::String scanning;
        while (scanner.scanNextFile(true, scanning))
        {
            for (const auto& description : list.getTypes())
            {
                if (description.isInstrument)
                    continue;

                juce::String error;
                if (auto instance = manager.createPluginInstance(description, sampleRate, blockSize, error))
                {
                    nameOut = description.name;
                    return instance;
                }
            }
        }

        return nullptr;
    }

    /** The plainest possible plugin instance - just enough overrides to
        satisfy AudioPluginInstance, nothing that does anything. Standing in
        for a real plugin wherever a test only cares about instance identity
        (which pointer got added, which one a callback was told about),
        without depending on a VST3 actually being installed on the machine.
    */
    class FakeAudioPluginInstance final : public juce::AudioPluginInstance
    {
    public:
        const juce::String getName() const override { return "Fake Plugin"; }
        void prepareToPlay(double, int) override {}
        void releaseResources() override {}
        void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override { wasProcessed = true; }
        /** Set when processBlock runs - lets a test check whether the chain
            actually called this instance, e.g. that a bypassed one was
            skipped rather than merely marked.
        */
        bool wasProcessed = false;
        using juce::AudioProcessor::processBlock;
        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }
        juce::AudioProcessorEditor* createEditor() override { return nullptr; }
        bool hasEditor() const override { return false; }
        int getNumPrograms() override { return 0; }
        int getCurrentProgram() override { return 0; }
        void setCurrentProgram(int) override {}
        const juce::String getProgramName(int) override { return {}; }
        void changeProgramName(int, const juce::String&) override {}
        void getStateInformation(juce::MemoryBlock&) override {}
        void setStateInformation(const void*, int) override {}
        void fillInPluginDescription(juce::PluginDescription&) const override {}
    };

    /** Doubles every sample of every channel it is actually given -
        deliberately not bus-aware the way a real plugin's processBlock is
        (a real one would restrict itself to its own bus width via
        getBusBuffer even if handed a wider buffer). That is the point: it
        lets a test see exactly how many channels, and which ones,
        processWithChannelAdaptation decided to hand over, by checking the
        result against a value only that channel count could produce.
    */
    class FakeDoublingPluginInstance final : public juce::AudioPluginInstance
    {
    public:
        const juce::String getName() const override { return "Fake Doubling Plugin"; }
        void prepareToPlay(double, int) override {}
        void releaseResources() override {}

        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            channelsSeen = buffer.getNumChannels();

            for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
                buffer.applyGain(channel, 0, buffer.getNumSamples(), 2.0f);
        }

        int channelsSeen = -1;
        using juce::AudioProcessor::processBlock;
        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }
        juce::AudioProcessorEditor* createEditor() override { return nullptr; }
        bool hasEditor() const override { return false; }
        int getNumPrograms() override { return 0; }
        int getCurrentProgram() override { return 0; }
        void setCurrentProgram(int) override {}
        const juce::String getProgramName(int) override { return {}; }
        void changeProgramName(int, const juce::String&) override {}
        void getStateInformation(juce::MemoryBlock&) override {}
        void setStateInformation(const void*, int) override {}
        void fillInPluginDescription(juce::PluginDescription&) const override {}
    };

    /** Laid out like Lemon Vocoder and Lemon Limiter (nih-plug VST3s): a
        stereo input, a stereo sidechain, a stereo output - plus, optionally,
        an extra output pair the way a multi-out drum plugin has one. Those
        two crash in their own process() when the sidechain they declared is
        switched off, reading channels that are not there; this one records
        what it was given instead.
    */
    class FakeSidechainPluginInstance final : public juce::AudioPluginInstance
    {
    public:
        explicit FakeSidechainPluginInstance(bool withExtraOutputs = false)
            : juce::AudioPluginInstance(makeBuses(withExtraOutputs)) {}

        static BusesProperties makeBuses(bool withExtraOutputs)
        {
            auto buses = BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                          .withInput("Sidechain", juce::AudioChannelSet::stereo(), true)
                                          .withOutput("Output", juce::AudioChannelSet::stereo(), true);
            return withExtraOutputs ? buses.withOutput("Aux", juce::AudioChannelSet::stereo(), true) : buses;
        }

        bool isBusesLayoutSupported(const BusesLayout&) const override { return true; }
        const juce::String getName() const override { return "Fake Sidechain Plugin"; }
        void prepareToPlay(double, int) override {}
        void releaseResources() override {}

        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            channelsSeen = buffer.getNumChannels();
            sidechainOnWhenProcessed = getBus(true, 1) != nullptr && getBus(true, 1)->isEnabled();
        }

        int channelsSeen = -1;
        bool sidechainOnWhenProcessed = false;
        using juce::AudioProcessor::processBlock;
        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }
        juce::AudioProcessorEditor* createEditor() override { return nullptr; }
        bool hasEditor() const override { return false; }
        int getNumPrograms() override { return 0; }
        int getCurrentProgram() override { return 0; }
        void setCurrentProgram(int) override {}
        const juce::String getProgramName(int) override { return {}; }
        void changeProgramName(int, const juce::String&) override {}
        void getStateInformation(juce::MemoryBlock&) override {}
        void setStateInformation(const void*, int) override {}
        void fillInPluginDescription(juce::PluginDescription&) const override {}
    };

    /** An instrument that sounds for exactly as long as it holds a note, the
        way a synth with an endless sustain does. It obeys nothing but note-offs
        and the pedal, so a catch-all message alone does not let it off.
    */
    class FakeInstrument final : public juce::AudioPluginInstance
    {
    public:
        FakeInstrument() { setPlayConfigDetails(0, 2, ::sampleRate, ::blockSize); }

        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
        {
            ++blocks;

            for (const auto metadata : midi)
            {
                const auto message = metadata.getMessage();

                if (message.isNoteOn())
                    held.insert(message.getNoteNumber());
                else if (message.isNoteOff())
                    held.erase(message.getNoteNumber());
                else if (message.isSustainPedalOn())
                    pedal = true;
                else if (message.isSustainPedalOff())
                    pedal = false;
                else if (message.isAllSoundOff())
                    ++soundsOff;
            }

            buffer.clear();

            if (! held.empty() || pedal)
                for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
                    juce::FloatVectorOperations::fill(buffer.getWritePointer(channel), 0.5f, buffer.getNumSamples());
        }

        std::set<int> held;
        bool pedal = false;
        int blocks = 0, soundsOff = 0;

        const juce::String getName() const override { return "Fake Instrument"; }
        void prepareToPlay(double, int) override {}
        void releaseResources() override {}
        using juce::AudioProcessor::processBlock;
        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return true; }
        bool producesMidi() const override { return false; }
        juce::AudioProcessorEditor* createEditor() override { return nullptr; }
        bool hasEditor() const override { return false; }
        int getNumPrograms() override { return 0; }
        int getCurrentProgram() override { return 0; }
        void setCurrentProgram(int) override {}
        const juce::String getProgramName(int) override { return {}; }
        void changeProgramName(int, const juce::String&) override {}
        void getStateInformation(juce::MemoryBlock&) override {}
        void setStateInformation(const void*, int) override {}
        void fillInPluginDescription(juce::PluginDescription&) const override {}
    };

    /** A feedback echo one block long, decaying slowly enough to still ring
        well past an export's 1.5 s tail. Like many real delays and reverbs it
        keeps its memory through prepareToPlay at an unchanged rate and block
        size, and only reset() clears it - so a render that does not reset its
        plugins starts with whatever the previous one left behind.
    */
    class FakeEchoPluginInstance final : public juce::AudioPluginInstance
    {
    public:
        const juce::String getName() const override { return "Fake Echo"; }

        void prepareToPlay(double, int maximumBlockSize) override
        {
            if (memory.getNumSamples() != maximumBlockSize)
                memory.setSize(2, maximumBlockSize);
        }

        void reset() override { memory.clear(); }
        void releaseResources() override {}

        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const auto channels = juce::jmin(buffer.getNumChannels(), memory.getNumChannels());
            const auto samples = juce::jmin(buffer.getNumSamples(), memory.getNumSamples());

            for (int channel = 0; channel < channels; ++channel)
            {
                auto* io = buffer.getWritePointer(channel);
                auto* echo = memory.getWritePointer(channel);

                for (int i = 0; i < samples; ++i)
                {
                    io[i] += 0.98f * echo[i];
                    echo[i] = io[i];
                }
            }
        }

        juce::AudioBuffer<float> memory;
        using juce::AudioProcessor::processBlock;
        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }
        juce::AudioProcessorEditor* createEditor() override { return nullptr; }
        bool hasEditor() const override { return false; }
        int getNumPrograms() override { return 0; }
        int getCurrentProgram() override { return 0; }
        void setCurrentProgram(int) override {}
        const juce::String getProgramName(int) override { return {}; }
        void changeProgramName(int, const juce::String&) override {}
        void getStateInformation(juce::MemoryBlock&) override {}
        void setStateInformation(const void*, int) override {}
        void fillInPluginDescription(juce::PluginDescription&) const override {}
    };
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    // The drums' keys and pads are the user's own, in their settings: the
    // tests keep theirs in a file of their own.
    const auto drumsInputFile = juce::File::createTempFile("drums-input.json");
    djr::drums::InputMap::useFileForShared(drumsInputFile);

    djr::Mixer mixer;
    mixer.prepare(sampleRate, blockSize);

    auto* midiTrack = findFirstMidiTrack(mixer);
    check(midiTrack != nullptr, "mixer ships with a MIDI track");

    if (midiTrack == nullptr)
        return 1;

    // --- A fresh mixer's default tracks each sound like what they are -------
    // named, not all the same plain sine tone (the previous default) - see
    // Mixer's constructor.
    {
        auto* drums = dynamic_cast<djr::MidiTrack*>(mixer.getTrack(0));
        auto* bass = dynamic_cast<djr::MidiTrack*>(mixer.getTrack(1));
        auto* pad = dynamic_cast<djr::MidiTrack*>(mixer.getTrack(2));

        check(drums != nullptr && drums->isPreviewDrumKit(),
              "the default Drums track answers with the drum kit, not the tonal preview voice");
        check(bass != nullptr && bass->getPreviewSynth().getWaveform() == djr::SimpleSynth::Waveform::saw,
              "the default Bass track's preview voice is a saw, not the generic sine");
        check(pad != nullptr && pad->getPreviewSynth().getWaveform() == djr::SimpleSynth::Waveform::triangle,
              "the default Pad track's preview voice is a triangle, not the generic sine");
        check(pad != nullptr && pad->getPreviewSynth().getEnvelope().attack > bass->getPreviewSynth().getEnvelope().attack,
              "Pad's envelope swells in slower than Bass's, the way an actual pad and an actual bass would differ");
    }

    midiTrack->setClipNotes(makeFourBarChord());

    // --- The graph runs whether or not the transport does -------------------
    check(! isSilent(renderPeak(mixer, true, 12)),
          "MIDI track is audible while the transport plays");

    settle(mixer);
    check(isSilent(renderPeak(mixer, false, 4)),
          "sequenced notes stay silent while the transport is stopped");

    // Playing and then stopping must not leave a note droning once the release
    // envelope has run its course.
    renderPeak(mixer, true, 8);
    settle(mixer);
    check(isSilent(renderPeak(mixer, false, 4)),
          "stopping after playback releases hanging notes");

    // --- No instrument loaded means the preview synth still speaks ----------
    check(! midiTrack->hasInstrument(), "a fresh track has no instrument");

    // --- Live input reaches the track even when stopped ---------------------
    juce::AudioBuffer<float> input(2, blockSize);
    for (int channel = 0; channel < input.getNumChannels(); ++channel)
        juce::FloatVectorOperations::fill(input.getWritePointer(channel), 0.5f, blockSize);

    auto* audioTrack = findFirstAudioTrack(mixer);
    check(audioTrack != nullptr && audioTrack->getKind() == djr::TrackKind::audio,
          "the session has an audio track");

    settle(mixer);
    check(isSilent(renderPeak(mixer, false, 2, &input)),
          "input is ignored until monitoring is armed");

    if (audioTrack != nullptr)
    {
        audioTrack->setInputMonitoring(true);
        check(! isSilent(renderPeak(mixer, false, 2, &input)),
              "input monitoring is audible with the transport stopped");
        audioTrack->setInputMonitoring(false);
    }

    // --- Live MIDI plays without the transport running -----------------------
    juce::MidiBuffer liveNote;
    liveNote.addEvent(juce::MidiMessage::noteOn(1, 64, 0.9f), 0);

    settle(mixer);
    mixer.setLiveMidiTarget(mixer.indexOf(midiTrack));
    check(! isSilent(renderPeak(mixer, false, 6, nullptr, 0.0, &liveNote)),
          "a live note sounds on the target track with the transport stopped");

    juce::MidiBuffer releaseNote;
    releaseNote.addEvent(juce::MidiMessage::noteOff(1, 64), 0);
    renderPeak(mixer, false, 2, nullptr, 0.0, &releaseNote);
    settle(mixer);
    check(isSilent(renderPeak(mixer, false, 2)), "a released live note stops sounding");

    // Routing away from the track means it must stay quiet.
    mixer.setLiveMidiTarget(mixer.indexOf(audioTrack));
    check(isSilent(renderPeak(mixer, false, 6, nullptr, 0.0, &liveNote)),
          "live MIDI does not leak into untargeted tracks");
    renderPeak(mixer, false, 2, nullptr, 0.0, &releaseNote);
    settle(mixer);

    // --- Mute and solo ------------------------------------------------------
    midiTrack->setMuted(true);
    check(isSilent(renderPeak(mixer, true, 12)), "muting a track silences it");
    midiTrack->setMuted(false);

    if (audioTrack != nullptr)
    {
        audioTrack->setSoloed(true);
        check(isSilent(renderPeak(mixer, true, 12)),
              "soloing a silent track excludes the others");
        audioTrack->setSoloed(false);
    }

    check(! isSilent(renderPeak(mixer, true, 12)), "clearing solo restores playback");

    // --- Tracks can be added and removed at runtime -------------------------
    const auto before = mixer.getNumTracks();
    auto* added = mixer.addTrack(std::make_unique<djr::MidiTrack>("Test"));
    check(added != nullptr, "addTrack returns the new track");
    check(mixer.getNumTracks() == before + 1, "addTrack grows the mixer");
    check(mixer.indexOf(added) == before, "the new track lands at the end");

    if (added != nullptr)
    {
        static_cast<djr::MidiTrack*>(added)->setClipNotes(makeFourBarChord());
        check(! isSilent(renderPeak(mixer, true, 12)), "a runtime track plays");
    }

    check(mixer.removeTrack(before), "removeTrack succeeds");
    check(mixer.getNumTracks() == before, "removeTrack shrinks the mixer");
    check(! mixer.removeTrack(999), "removing an out-of-range track is refused");

    // --- An insert effect must never silence the track ----------------------
    // The format manager has to outlive any instance it created.
    juce::AudioPluginFormatManager pluginFormats;
    pluginFormats.addDefaultFormats();

    juce::String effectName;
    if (auto effect = loadFirstVst3Effect(pluginFormats, effectName))
    {
        midiTrack->addPlugin(std::move(effect));
        check(midiTrack->getPluginCount() == 1, "insert effect is added to the chain");
        check(! midiTrack->hasInstrument(), "an effect does not claim the instrument slot");
        check(! isSilent(renderPeak(mixer, true, 12)),
              "track stays audible with insert effect " + effectName);

        midiTrack->clearPlugins();
        check(midiTrack->getPluginCount() == 0, "clearPlugins empties the chain");
    }
    else
    {
        std::cout << "skip : no usable VST3 effect installed, insert check skipped\n";
    }

    // --- Audio clips play from the timeline ---------------------------------
    {
        const auto wav = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("djr_engine_test_clip.wav");
        wav.deleteFile();

        // Write two seconds of tone to load back as a clip.
        {
            juce::WavAudioFormat wavFormat;
            std::unique_ptr<juce::FileOutputStream> stream(wav.createOutputStream());

            std::unique_ptr<juce::AudioFormatWriter> writer(
                wavFormat.createWriterFor(stream.get(), sampleRate, 2, 16, {}, 0));

            check(writer != nullptr, "test tone writer opens");

            if (writer != nullptr)
            {
                stream.release();

                const auto totalSamples = static_cast<int>(sampleRate * 2.0);
                juce::AudioBuffer<float> tone(2, totalSamples);
                double phase = 0.0;

                for (int sample = 0; sample < totalSamples; ++sample)
                {
                    const auto value = static_cast<float>(std::sin(phase)) * 0.6f;
                    phase += juce::MathConstants<double>::twoPi * 220.0 / sampleRate;

                    for (int channel = 0; channel < 2; ++channel)
                        tone.setSample(channel, sample, value);
                }

                writer->writeFromAudioSampleBuffer(tone, 0, totalSamples);
                writer.reset();
            }
        }

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        juce::String clipError;
        auto clip = djr::AudioClip::createFromFile(wav, sampleRate, formats, clipError);
        check(clip != nullptr, "an audio clip loads from a wav file");

        if (clip != nullptr)
        {
            check(std::abs(clip->getPlayLengthSeconds() - 2.0) < 0.05, "the clip knows its own duration");
            check(std::abs(clip->getLengthBeats(120.0) - 4.0) < 0.1,
                  "clip length in beats follows the tempo");
            check(! clip->getPeaks().empty(), "the clip builds a waveform envelope");

            // Fades -----------------------------------------------------------
            {
                // A tone starting at full amplitude is exactly the click a fade
                // exists to remove, so the first block is where it shows.
                const auto blockSeconds = static_cast<double>(blockSize) / sampleRate;

                juce::AudioBuffer<float> plain(2, blockSize);
                plain.clear();
                clip->setStartBeat(0.0);
                clip->addToBuffer(plain, 0.0, 120.0, sampleRate);
                const auto openingWithoutFade = plain.getMagnitude(0, 0, blockSize);

                auto faded = clip->duplicate();
                check(faded != nullptr, "a clip can be duplicated to fade separately");

                if (faded != nullptr)
                {
                    // Long enough that the whole first block sits inside it.
                    faded->setFadeInSeconds(blockSeconds * 4.0);
                    check(std::abs(faded->getFadeInSeconds() - blockSeconds * 4.0) < 1.0e-9,
                          "a fade in is remembered");

                    juce::AudioBuffer<float> ramped(2, blockSize);
                    ramped.clear();
                    faded->addToBuffer(ramped, 0.0, 120.0, sampleRate);

                    check(ramped.getMagnitude(0, 0, blockSize) < openingWithoutFade * 0.5f,
                          "a fade in makes the clip's opening quieter");
                    check(std::abs(ramped.getSample(0, 0)) < 1.0e-4f,
                          "and starts it from silence");

                    // Asking for more than the clip holds is clamped, not obeyed.
                    faded->setFadeOutSeconds(9999.0);
                    check(faded->getFadeOutSeconds() <= faded->getPlayLengthSeconds() + 1.0e-9,
                          "a fade never outruns the clip it is on");

                    // The other edge. The last block of a two second clip at
                    // 120 BPM sits just under four beats in.
                    const auto endBeat = (2.0 - blockSeconds) * 2.0;

                    juce::AudioBuffer<float> tail(2, blockSize);
                    tail.clear();
                    clip->addToBuffer(tail, endBeat, 120.0, sampleRate);
                    const auto endingWithoutFade = tail.getMagnitude(0, 0, blockSize);

                    auto fadedOut = clip->duplicate();

                    if (fadedOut != nullptr)
                    {
                        fadedOut->setFadeOutSeconds(blockSeconds * 4.0);

                        juce::AudioBuffer<float> quietTail(2, blockSize);
                        quietTail.clear();
                        fadedOut->addToBuffer(quietTail, endBeat, 120.0, sampleRate);

                        check(endingWithoutFade > 0.0f
                                  && quietTail.getMagnitude(0, 0, blockSize) < endingWithoutFade * 0.5f,
                              "a fade out makes the clip's ending quieter");
                    }
                }

                // A fade that vanishes when the project is reopened is worse
                // than no fade: the click comes back and nothing says why.
                {
                    clip->setFadeInSeconds(0.05);
                    clip->setFadeOutSeconds(0.2);

                    juce::String reloadError;
                    auto reopened = djr::AudioClip::createFromFile(wav, sampleRate, formats, reloadError);
                    check(reopened != nullptr, "the clip's file loads a second time");

                    if (reopened != nullptr)
                    {
                        reopened->applyStateFromVar(clip->toVar());
                        check(std::abs(reopened->getFadeInSeconds() - 0.05) < 1.0e-6,
                              "a fade in survives saving and reopening");
                        check(std::abs(reopened->getFadeOutSeconds() - 0.2) < 1.0e-6,
                              "a fade out survives saving and reopening");
                    }

                    // The rest of this block expects the clip as it was.
                    clip->setFadeInSeconds(0.0);
                    clip->setFadeOutSeconds(0.0);
                }

                // A project saved before gain existed has no "gain" key at
                // all. getProperty on a missing key returns a void var,
                // which casts to 0.0 - silencing every clip from an older
                // project unless the fallback is unity instead.
                {
                    auto stateVar = clip->toVar();

                    if (auto* stateObject = stateVar.getDynamicObject())
                        stateObject->removeProperty("gain");

                    juce::String reloadError;
                    auto reopened = djr::AudioClip::createFromFile(wav, sampleRate, formats, reloadError);
                    check(reopened != nullptr, "the clip's file loads a third time");

                    if (reopened != nullptr)
                    {
                        reopened->setGain(0.4f);
                        reopened->applyStateFromVar(stateVar);
                        check(std::abs(reopened->getGain() - 1.0f) < 1.0e-6f,
                              "state missing gain falls back to unity, not silence");
                    }
                }

                // Warp modes, on the clip rather than on the stretcher alone.
                // The source is a 220 Hz tone recorded at 120 BPM; played at
                // 240 the two modes must disagree about the pitch.
                {
                    const auto readPitch = [&] (double tempo)
                    {
                        // Enough blocks to cover a good stretch of the clip.
                        const auto blocks = 60;
                        juce::AudioBuffer<float> rendered(2, blockSize * blocks);
                        rendered.clear();

                        const auto beatsPerBlock = static_cast<double>(blockSize) / sampleRate
                                                 * (tempo / 60.0);

                        for (int block = 0; block < blocks; ++block)
                        {
                            juce::AudioBuffer<float> one(2, blockSize);
                            one.clear();
                            clip->addToBuffer(one, block * beatsPerBlock, tempo, sampleRate);

                            for (int channel = 0; channel < 2; ++channel)
                                rendered.copyFrom(channel, block * blockSize, one, channel, 0, blockSize);
                        }

                        auto crossings = 0;

                        for (int i = 1; i < rendered.getNumSamples(); ++i)
                            if (rendered.getSample(0, i - 1) <= 0.0f && rendered.getSample(0, i) > 0.0f)
                                ++crossings;

                        return crossings / (rendered.getNumSamples() / sampleRate);
                    };

                    clip->setStartBeat(0.0);
                    clip->setOriginalTempo(120.0);
                    clip->setWarpEnabled(true);

                    clip->setWarpMode(djr::AudioClip::WarpMode::resample);
                    const auto resampledPitch = readPitch(240.0);
                    check(resampledPitch > 300.0,
                          "resampling warp drags the pitch up with the tempo");

                    clip->setWarpMode(djr::AudioClip::WarpMode::stretch);
                    clip->prepareWarp(240.0);
                    check(clip->isWarpPrepared(240.0),
                          "the stretched copy is built for the tempo asked for");

                    const auto stretchedPitch = readPitch(240.0);
                    check(std::abs(stretchedPitch - 220.0) < 25.0,
                          "stretch warp plays the same clip at the same pitch");

                    // Back to how the rest of this block expects to find it.
                    clip->setWarpMode(djr::AudioClip::WarpMode::resample);
                    clip->setWarpEnabled(true);
                }
            }

            djr::Mixer audioMixer;
            audioMixer.prepare(sampleRate, blockSize);

            auto* onlyAudio = findFirstAudioTrack(audioMixer);
            check(onlyAudio != nullptr, "the session has an audio track to drop a clip on");

            if (onlyAudio != nullptr)
            {
                check(isSilent(renderPeak(audioMixer, true, 8, nullptr, 0.0, nullptr, true)), "an empty audio track is silent");

                clip->setStartBeat(4.0);
                onlyAudio->addClip(std::move(clip));
                check(onlyAudio->getNumClips() == 1, "the clip is on the track");

                // Before the clip starts there must be nothing.
                check(isSilent(renderPeak(audioMixer, true, 6, nullptr, 0.0, nullptr, true)),
                      "nothing plays before the clip's start beat");

                check(! isSilent(renderPeak(audioMixer, true, 6, nullptr, 4.0, nullptr, true)),
                      "the clip plays once the playhead reaches it");

                // The transport has two meanings and the timeline belongs to
                // one of them. Audio used to ignore that and play under both,
                // which made Pattern mode play half a song.
                check(isSilent(renderPeak(audioMixer, true, 6, nullptr, 4.0, nullptr, false)),
                      "and stays quiet in Pattern mode, where the timeline is not what plays");

                check(isSilent(renderPeak(audioMixer, true, 6, nullptr, 40.0, nullptr, true)),
                      "nothing plays past the end of the clip");

                auto* placed = onlyAudio->getClip(0);
                check(placed != nullptr, "the placed clip can be edited");

                if (placed != nullptr)
                {
                    // --- Moving -------------------------------------------
                    placed->setStartBeat(12.0);
                    check(isSilent(renderPeak(audioMixer, true, 6, nullptr, 4.0, nullptr, true)),
                          "moving a clip takes the audio with it");
                    check(! isSilent(renderPeak(audioMixer, true, 6, nullptr, 12.0, nullptr, true)),
                          "the clip now plays at its new position");
                    placed->setStartBeat(4.0);

                    // --- Trimming the end ---------------------------------
                    const auto fullLength = placed->getPlayLengthSeconds();
                    placed->trimEnd(5.0, 120.0);
                    check(placed->getPlayLengthSeconds() < fullLength,
                          "trimming the end shortens the clip");
                    check(std::abs(placed->getLengthBeats(120.0) - 1.0) < 0.05,
                          "the trimmed clip covers the beats it was dragged to");
                    check(isSilent(renderPeak(audioMixer, true, 6, nullptr, 6.0, nullptr, true)),
                          "the trimmed-off tail no longer sounds");

                    // --- Trimming the start -------------------------------
                    placed->trimEnd(8.0, 120.0);
                    placed->trimStart(5.0, 120.0);
                    check(placed->getSourceOffsetSeconds() > 0.0,
                          "trimming the start skips into the source");
                    check(std::abs(placed->getStartBeat() - 5.0) < 0.05,
                          "the clip now begins where the edge was dragged");
                    check(isSilent(renderPeak(audioMixer, true, 4, nullptr, 4.0, nullptr, true)),
                          "nothing plays in the trimmed-off head");

                    // Trimming can never invert or erase the clip.
                    placed->trimStart(999.0, 120.0);
                    check(placed->getPlayLengthSeconds() >= djr::AudioClip::minimumLengthSeconds,
                          "over-trimming stops at the minimum length");

                    // --- Warp follows the tempo ---------------------------
                    onlyAudio->clearClips();

                    juce::String warpError;
                    auto warpClip = djr::AudioClip::createFromFile(wav, sampleRate, formats, warpError);
                    check(warpClip != nullptr, "a second clip loads for the warp check");

                    if (warpClip != nullptr)
                    {
                        warpClip->setOriginalTempo(120.0);
                        warpClip->setStartBeat(0.0);

                        warpClip->setWarpEnabled(true);
                        const auto warpedAt120 = warpClip->getLengthBeats(120.0);
                        const auto warpedAt240 = warpClip->getLengthBeats(240.0);
                        check(std::abs(warpedAt120 - warpedAt240) < 1.0e-6,
                              "a warped clip keeps the same length in beats at any tempo");

                        warpClip->setWarpEnabled(false);
                        const auto rawAt120 = warpClip->getLengthBeats(120.0);
                        const auto rawAt240 = warpClip->getLengthBeats(240.0);
                        check(std::abs(rawAt240 - rawAt120 * 2.0) < 1.0e-6,
                              "an unwarped clip covers more beats as the tempo rises");

                        warpClip->setWarpEnabled(true);
                        onlyAudio->addClip(std::move(warpClip));

                        // At double tempo the warped clip still fills its four beats.
                        check(! isSilent(renderPeak(audioMixer, true, 4, nullptr, 3.5, nullptr, true)),
                              "a warped clip is still sounding at the end of its span");
                    }
                }

                onlyAudio->clearClips();
                check(onlyAudio->getNumClips() == 0, "clips can be cleared");
                check(isSilent(renderPeak(audioMixer, true, 6, nullptr, 4.0, nullptr, true)),
                      "a cleared track goes quiet again");
            }
        }

        wav.deleteFile();
    }

    // --- Editors, track and engine share one clip ---------------------------
    {
        djr::Mixer shared;
        shared.prepare(sampleRate, blockSize);

        auto* target = findFirstMidiTrack(shared);
        auto* otherTrack = shared.getTrack(0);
        check(target != nullptr && otherTrack != nullptr, "shared mixer has both track kinds");

        djr::PianoRollModel model;
        check(! model.hasTargetClip(), "the editor starts with nothing to edit");
        check(model.getNotes().isEmpty(), "an unpointed editor reports no notes");

        model.addNote(60, 0.0, 1.0, 0.9f);
        check(model.getNotes().isEmpty(), "editing without a target is a no-op");

        // Selecting a MIDI track points every editor at that track's clip.
        model.setTargetClip(&target->getClip());
        model.addNote(60, 0.0, 1.0, 0.9f);

        check(target->getClip().getNumNotes() == 1,
              "a note added in the editor lands in the selected track's clip");
        check(! isSilent(renderPeak(shared, true, 12)),
              "the engine plays what the editor just wrote");

        // A second MIDI track must keep its own notes.
        auto* second = dynamic_cast<djr::MidiTrack*>(shared.addTrack(std::make_unique<djr::MidiTrack>("Second")));
        check(second != nullptr, "a second MIDI track can be added");

        if (second != nullptr)
        {
            model.setTargetClip(&second->getClip());
            check(model.getNotes().isEmpty(), "switching track shows that track's own clip");

            model.addNote(72, 0.0, 1.0, 0.9f);
            check(second->getClip().getNumNotes() == 1, "the new note goes to the newly selected track");
            check(target->getClip().getNumNotes() == 1, "the first track keeps its own note");
        }

        // Selecting an audio track blanks the editors rather than editing the wrong clip.
        model.setTargetClip(nullptr);
        model.addNote(64, 0.0, 1.0, 0.9f);
        check(model.getNotes().isEmpty(), "an audio track leaves the editors empty");
        check(target->getClip().getNumNotes() == 1, "no stray note leaks into another track");
    }

    // --- Patterns and the song timeline -------------------------------------
    {
        djr::Mixer patternMixer;
        patternMixer.prepare(sampleRate, blockSize);

        auto* track = findFirstMidiTrack(patternMixer);
        check(track != nullptr, "there is a MIDI track to hold patterns");

        if (track != nullptr)
        {
            // Each pattern keeps its own notes.
            track->setActivePattern(0);
            track->setClipNotes(makeFourBarChord());
            track->setActivePattern(1);
            check(track->getClip().getNumNotes() == 0, "a fresh pattern starts empty");

            juce::Array<djr::MidiNote> second;
            second.add({ 72, 0.9f, 0.0, 1.0 });
            track->setClipNotes(second);

            check(track->getClip(0).getNumNotes() == 4, "pattern 1 keeps its own notes");
            check(track->getClip(1).getNumNotes() == 1, "pattern 2 keeps its own notes");
            check(track->patternHasContent(0) && track->patternHasContent(1),
                  "both patterns report content");
            check(! track->patternHasContent(2), "an untouched pattern reports empty");

            // Pattern mode plays whichever pattern is active.
            track->setActivePattern(1);
            check(! isSilent(renderPeak(patternMixer, true, 8)), "pattern mode plays the active pattern");

            track->setActivePattern(2);
            settle(patternMixer);
            check(isSilent(renderPeak(patternMixer, true, 8)), "an empty active pattern is silent");

            // --- Song mode plays placements, not the active pattern ---------
            patternMixer.setLiveMidiTarget(-1);

            const auto renderSong = [&] (double startBeat, int blocks)
            {
                juce::AudioBuffer<float> output(2, blockSize);
                const auto beatsPerBlock = (static_cast<double>(blockSize) / sampleRate) * (tempoBpm / 60.0);
                auto beat = startBeat;
                auto peak = 0.0f;

                for (int block = 0; block < blocks; ++block)
                {
                    djr::TrackPlaybackContext context;
                    context.sampleRate = sampleRate;
                    context.tempoBpm = tempoBpm;
                    context.startBeat = beat;
                    context.endBeat = beat + beatsPerBlock;
                    context.isPlaying = true;
                    context.songMode = true;

                    output.clear();
                    patternMixer.process(output, context);

                    for (int channel = 0; channel < output.getNumChannels(); ++channel)
                        peak = std::max(peak, output.getMagnitude(channel, 0, output.getNumSamples()));

                    beat = context.endBeat;
                }

                return peak;
            };

            check(isSilent(renderSong(0.0, 6)), "song mode is silent with no placements");

            djr::PatternPlacement placement;
            placement.patternIndex = 0;   // the four bar chord
            placement.startBeat = 8.0;
            placement.lengthBeats = 4.0;
            track->addPlacement(placement);

            check(track->getPlacements().size() == 1u, "the placement is on the track");
            check(isSilent(renderSong(0.0, 6)), "nothing plays before the placement starts");
            check(! isSilent(renderSong(8.0, 8)), "the placement plays where it was put");

            check(track->findPlacementAt(9.0) == 0, "a beat inside the placement finds it");
            check(track->findPlacementAt(20.0) == -1, "a beat outside finds nothing");

            // A placement must not leak past its own length.
            settle(patternMixer);
            check(isSilent(renderSong(13.0, 6)), "the placement stops at its end");

            // --- Trimming a placement ---------------------------------------
            // Pattern 0 is the four bar chord: one note per beat, beats 0..3.
            {
                auto trimmed = track->getPlacement(0);
                check(std::abs(trimmed.startBeat - 8.0) < 1.0e-6, "the placement starts where it was put");

                // Right edge back to one beat: only the first note survives.
                trimmed.trimEnd(9.0);
                check(std::abs(trimmed.lengthBeats - 1.0) < 1.0e-6, "trimming the end shortens the placement");
                track->updatePlacement(0, trimmed);

                check(! isSilent(renderSong(8.0, 3)), "the surviving note still plays");
                settle(patternMixer);
                check(isSilent(renderSong(9.5, 6)), "the trimmed-off tail is gone");

                // Left edge in by one beat: the placement starts on the second note.
                trimmed = track->getPlacement(0);
                trimmed.trimEnd(12.0);
                trimmed.trimStart(9.0);
                track->updatePlacement(0, trimmed);

                const auto shifted = track->getPlacement(0);
                check(std::abs(shifted.startBeat - 9.0) < 1.0e-6, "the left edge moved");
                check(std::abs(shifted.sourceOffsetBeats - 1.0) < 1.0e-6,
                      "trimming the start skips into the pattern instead of dropping notes");
                check(std::abs(shifted.lengthBeats - 3.0) < 1.0e-6, "and the placement got shorter");

                settle(patternMixer);
                check(isSilent(renderSong(8.0, 2)), "nothing plays in the trimmed-off head");
                check(! isSilent(renderSong(9.0, 3)), "the placement plays from its new start");

                // Trimming can never invert or erase the placement.
                auto over = track->getPlacement(0);
                over.trimStart(999.0);
                check(over.lengthBeats >= djr::PatternPlacement::minimumLengthBeats,
                      "over-trimming the start stops at the minimum length");

                over = track->getPlacement(0);
                over.trimEnd(-50.0);
                check(over.lengthBeats >= djr::PatternPlacement::minimumLengthBeats,
                      "over-trimming the end stops at the minimum length");

                // The pattern itself must be untouched by any of this.
                check(track->getClip(0).getNumNotes() == 4,
                      "trimming a placement never edits the pattern's notes");
            }

            check(track->removePlacementAt(0), "a placement can be removed");
            check(track->getPlacements().empty(), "removing it empties the timeline");

            // --- What the paint tool asks before dropping a clip -------------
            {
                track->addPlacement({ 0, 4.0, 4.0, 0.0, false });

                check(track->getFreeSpanFrom(4.0) <= 0.0, "painting onto a clip is refused");
                check(track->getFreeSpanFrom(6.0) <= 0.0, "so is painting into its middle");
                check(std::abs(track->getFreeSpanFrom(2.0) - 2.0) < 1.0e-9,
                      "a two beat gap in front reports two beats");
                check(track->getFreeSpanFrom(8.0) > 1.0e6, "past the last clip the lane is wide open");
                check(std::abs(track->getFreeSpanFrom(0.0) - 4.0) < 1.0e-9,
                      "and the gap at the front is four beats");

                // The nearest placement wins, not the first one found.
                track->addPlacement({ 0, 12.0, 4.0, 0.0, false });
                check(std::abs(track->getFreeSpanFrom(8.0) - 4.0) < 1.0e-9,
                      "the gap between two clips measures to the nearer one");

                track->clearPlacements();
                check(track->getPlacements().empty(), "the paint check leaves nothing behind");
            }
        }
    }

    // --- Drum pads: the step sequencer's data path --------------------------
    {
        djr::Mixer drumMixer;
        drumMixer.prepare(sampleRate, blockSize);

        auto* drums = dynamic_cast<djr::MidiTrack*>(drumMixer.getTrack(0));
        check(drums != nullptr, "the default Drums track is a MIDI track");
        check(drums != nullptr && drums->getName() == "Drums", "and it is still called Drums");
        check(drums != nullptr && drums->isPreviewDrumKit(),
              "the Drums track answers with the drum kit, not the tonal voice");

        if (drums != nullptr)
        {
            djr::PianoRollModel pads;
            pads.setTargetClip(&drums->getClip());

            // A pad writes a 1/16 note at the step it sits on.
            juce::Array<djr::MidiNote> pattern;
            pattern.add({ 36, 0.9f, 0.0,  0.25 });   // kick, step 1
            pattern.add({ 42, 0.9f, 0.25, 0.25 });   // hat,  step 2
            pattern.add({ 38, 0.9f, 1.0,  0.25 });   // snare, step 5
            pads.setNotes(pattern);

            check(drums->getClip().getNumNotes() == 3, "pads land in the track's clip");
            check(! isSilent(renderPeak(drumMixer, true, 10)), "the drum pattern is audible");

            // Each kit piece must actually make a different sound.
            const auto renderOne = [&] (int pitch)
            {
                juce::Array<djr::MidiNote> single;
                single.add({ pitch, 1.0f, 0.0, 0.25 });
                pads.setNotes(single);
                settle(drumMixer);
                return renderPeak(drumMixer, true, 6);
            };

            const auto kick = renderOne(36);
            const auto hat = renderOne(42);
            check(! isSilent(kick), "the kick pad sounds");
            check(! isSilent(hat), "the hat pad sounds");
            check(std::abs(kick - hat) > 1.0e-4f, "kick and hat are not the same sound");

            // A tonal track must be unaffected by the drum mapping.
            auto* bass = dynamic_cast<djr::MidiTrack*>(drumMixer.getTrack(1));
            check(bass != nullptr && ! bass->isPreviewDrumKit(),
                  "other MIDI tracks stay tonal");
        }
    }

    // --- Mute and slice, the model behind the playlist tools -----------------
    {
        djr::Mixer toolMixer;
        toolMixer.prepare(sampleRate, blockSize);

        auto* track = findFirstMidiTrack(toolMixer);
        check(track != nullptr, "there is a MIDI track for the tool checks");

        if (track != nullptr)
        {
            track->setActivePattern(0);
            track->setClipNotes(makeFourBarChord());

            const auto renderSong = [&] (double startBeat, int blocks)
            {
                juce::AudioBuffer<float> output(2, blockSize);
                const auto beatsPerBlock = (static_cast<double>(blockSize) / sampleRate) * (tempoBpm / 60.0);
                auto beat = startBeat;
                auto peak = 0.0f;

                for (int block = 0; block < blocks; ++block)
                {
                    djr::TrackPlaybackContext context;
                    context.sampleRate = sampleRate;
                    context.tempoBpm = tempoBpm;
                    context.startBeat = beat;
                    context.endBeat = beat + beatsPerBlock;
                    context.isPlaying = true;
                    context.songMode = true;

                    output.clear();
                    toolMixer.process(output, context);

                    for (int channel = 0; channel < output.getNumChannels(); ++channel)
                        peak = std::max(peak, output.getMagnitude(channel, 0, output.getNumSamples()));

                    beat = context.endBeat;
                }

                return peak;
            };

            track->addPlacement({ 0, 0.0, 4.0, 0.0, false });
            check(! isSilent(renderSong(0.0, 8)), "the placement plays before muting");

            // --- Mute tool ------------------------------------------------
            auto placement = track->getPlacement(0);
            placement.muted = true;
            track->updatePlacement(0, placement);

            settle(toolMixer);
            check(isSilent(renderSong(0.0, 8)), "a muted placement makes no sound");
            check(track->getPlacements().size() == 1u, "but it is still on the timeline");

            placement.muted = false;
            track->updatePlacement(0, placement);
            check(! isSilent(renderSong(0.0, 8)), "unmuting brings it back");

            // --- Slice tool -----------------------------------------------
            auto left = track->getPlacement(0);
            djr::PatternPlacement right;

            check(left.splitAt(2.0, right), "a placement can be sliced in the middle");
            check(std::abs(left.lengthBeats - 2.0) < 1.0e-6, "the left piece ends at the cut");
            check(std::abs(right.startBeat - 2.0) < 1.0e-6, "the right piece starts at the cut");
            check(std::abs(right.sourceOffsetBeats - 2.0) < 1.0e-6,
                  "the right piece continues the pattern where the left one stopped");
            check(std::abs(right.lengthBeats - 2.0) < 1.0e-6, "and covers the rest");

            // A cut outside the clip must be refused, not silently accepted.
            auto untouched = track->getPlacement(0);
            djr::PatternPlacement ignored;
            check(! untouched.splitAt(0.0, ignored), "a cut at the very start is refused");
            check(! untouched.splitAt(99.0, ignored), "a cut past the end is refused");
            check(std::abs(untouched.lengthBeats - 4.0) < 1.0e-6, "a refused cut changes nothing");
        }
    }

    // --- Pattern length: manual, or following the notes ----------------------
    {
        djr::SessionState session;

        check(std::abs(session.getPatternLengthBeats(0)) < 1.0e-9,
              "a pattern starts on auto length");

        session.setPatternLengthBeats(0, 8.0);
        session.dispatchPendingMessages();
        check(std::abs(session.getPatternLengthBeats(0) - 8.0) < 1.0e-9,
              "a pattern length can be pinned");

        session.setPatternLengthBeats(0, 0.0);
        check(std::abs(session.getPatternLengthBeats(0)) < 1.0e-9,
              "zero puts it back on auto");

        // Lengths are per pattern, not shared.
        session.setPatternLengthBeats(3, 16.0);
        check(std::abs(session.getPatternLengthBeats(3) - 16.0) < 1.0e-9,
              "another pattern keeps its own length");
        check(std::abs(session.getPatternLengthBeats(0)) < 1.0e-9,
              "and does not disturb the first");

        // Out of range must be ignored rather than corrupting anything.
        session.setPatternLengthBeats(-1, 8.0);
        session.setPatternLengthBeats(999, 8.0);
        check(std::abs(session.getPatternLengthBeats(3) - 16.0) < 1.0e-9,
              "an out-of-range pattern index is ignored");
    }

    // --- The loop wraps at the pattern's length, not a fixed 16 beats --------
    {
        djr::Transport loopTransport;
        loopTransport.setTempoBpm(120.0);
        loopTransport.setLoopEnabled(true);

        // This is the bug that was fixed: a one bar pattern used to be followed
        // by three bars of silence because the loop was pinned at 16 beats.
        loopTransport.setLoopRangeBeats(0.0, 4.0);
        loopTransport.setPositionBeats(3.9);
        loopTransport.play();

        // Advance a little over a tenth of a beat at 120 bpm.
        loopTransport.advanceSamples(4410, sampleRate);

        check(loopTransport.getPositionBeats() < 4.0,
              "a one bar loop wraps at bar 1, not bar 4");
        check(loopTransport.getPositionBeats() >= 0.0,
              "and it wraps forwards, not into negative time");

        loopTransport.setLoopRangeBeats(0.0, 16.0);
        loopTransport.setPositionBeats(3.9);
        loopTransport.advanceSamples(4410, sampleRate);
        check(loopTransport.getPositionBeats() > 4.0,
              "a four bar loop keeps playing past bar 1");

        loopTransport.stop();
    }

    // --- The playlist's loop region, dragged out on its ruler ----------------
    {
        djr::Transport song;
        song.setTempoBpm(120.0);
        song.setSongMode(true);
        song.setSongLoopRange(8.0, 12.0);
        check(song.hasSongLoop(), "song loop: a dragged out region is a loop");

        // The loop button: off by default, the region is kept but not played.
        check(! song.isSongLoopEnabled() && ! song.isSongLoopPlaying(), "song loop: the button starts off");
        song.setPositionBeats(11.95);
        song.play();
        song.advanceSamples(4410, 44100.0);
        check(song.getPositionBeats() > 12.0, "song loop: with the button off, playback runs past the region");
        song.stop();
        check(song.getPositionBeats() == 0.0 && song.hasSongLoop(), "song loop: off, stop goes to the top and the region stays");
        song.setSongLoopEnabled(true);
        check(song.isSongLoopPlaying(), "song loop: on, the region plays");

        // Play from outside it: playback starts at its top.
        song.setPositionBeats(1.0);
        song.play();
        check(song.getPositionBeats() == 8.0, "song loop: play from outside the region starts at its start");

        song.setPositionBeats(11.95);
        song.advanceSamples(4410, 44100.0);   // 0.2 beat at 120 bpm
        check(std::abs(song.getPositionBeats() - 8.15) < 1.0e-6, "song loop: at its end it comes round to its start");

        // The block is split where the loop comes round: 0.05 beat = 1102.5 samples.
        song.setPositionBeats(11.95);
        check(song.samplesBeforeLoopWraps(4410, 44100.0) == 1103, "song loop: the engine is told where in the block it wraps");
        check(song.samplesBeforeLoopWraps(512, 44100.0) == 512, "song loop: a block that ends before it is left whole");

        // Clicked past the end while playing: back to the start, not into the middle.
        song.setPositionBeats(30.0);
        song.advanceSamples(441, 44100.0);
        check(song.getPositionBeats() == 8.0, "song loop: sent past its end, playback returns to its start");

        song.stop();
        check(song.getPositionBeats() == 8.0, "song loop: stop goes back to the top of the region");

        // Pattern mode keeps its own loop; the song's region waits.
        song.setSongMode(false);
        song.setLoopEnabled(true);
        song.setLoopRangeBeats(0.0, 4.0);
        song.setPositionBeats(3.95);
        song.play();
        song.advanceSamples(4410, 44100.0);
        check(song.getPositionBeats() < 4.0 && song.getPositionBeats() >= 0.0,
              "song loop: pattern mode still loops its pattern");

        song.setSongMode(true);
        song.clearSongLoop();
        song.setLoopEnabled(false);
        song.setPositionBeats(11.95);
        song.advanceSamples(4410, 44100.0);
        check(! song.hasSongLoop() && song.getPositionBeats() > 12.0, "song loop: removed, the song plays on");

        song.setSongLoopRange(5.0, 5.0);
        check(! song.hasSongLoop(), "song loop: an empty range is no loop");

        // The drag on the ruler, a 1/4 beat grid: the cells it touches.
        check(djr::loopRegionFor(8.1, 11.6, 1.0) == juce::Range<double>(8.0, 12.0),
              "loop region: a drag covers every grid cell it touches");
        check(djr::loopRegionFor(11.6, 8.1, 1.0) == juce::Range<double>(8.0, 12.0),
              "loop region: dragged leftwards just the same");
        check(djr::loopRegionFor(8.2, 8.3, 4.0) == juce::Range<double>(8.0, 12.0),
              "loop region: never less than one cell");
        check(djr::loopRegionFor(8.1, 11.6, 0.0) == juce::Range<double>(8.1, 11.6),
              "loop region: with the snap off, exactly what was dragged");

        check(djr::rulerTimeLabel(0.0) == "0:00" && djr::rulerTimeLabel(6.0) == "0:06"
                  && djr::rulerTimeLabel(75.5) == "1:15",
              "ruler: the time beside a bar number reads m:ss");
    }

    // --- An old project's sampler drums move to DJR Drums --------------------
    {
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr_drums_migration_test");
        folder.deleteRecursively();
        folder.createDirectory();

        const auto writeHit = [&] (const juce::String& name)
        {
            const auto file = folder.getChildFile(name);
            juce::WavAudioFormat wavFormat;
            std::unique_ptr<juce::FileOutputStream> stream(file.createOutputStream());
            std::unique_ptr<juce::AudioFormatWriter> writer(wavFormat.createWriterFor(stream.get(), 44100.0, 1, 16, {}, 0));

            if (writer != nullptr)
            {
                stream.release();
                juce::AudioBuffer<float> hit(1, 2205);
                for (int i = 0; i < hit.getNumSamples(); ++i)
                    hit.setSample(0, i, 0.5f * std::sin(0.07f * static_cast<float>(i)) * (1.0f - static_cast<float>(i) / 2205.0f));
                writer->writeFromAudioSampleBuffer(hit, 0, hit.getNumSamples());
            }

            return file;
        };

        const auto myKick = writeHit("my kick.wav");
        const auto starterSnare = writeHit("midi-sampler-pad-1a2b3c4d.wav");
        const auto myTomPad = writeHit("my low tom 2.wav");   // pad on 43: no drum in DJR Drums
        const auto gone = folder.getChildFile("deleted hat.wav");

        juce::XmlElement samplerState("DJRMidiSampler");
        const auto addPad = [&] (int index, int note, double gain, const juce::File& file)
        {
            auto* pad = samplerState.createNewChildElement("Pad");
            pad->setAttribute("index", index);
            pad->setAttribute("midiNote", note);
            pad->setAttribute("gain", gain);
            pad->setAttribute("keyboardMode", false);
            if (file != juce::File())
                pad->setAttribute("file", file.getFullPathName());
        };
        addPad(0, 36, 0.5, myKick);
        addPad(2, 38, 1.0, starterSnare);
        addPad(6, 42, 1.0, gone);
        addPad(7, 43, 1.0, myTomPad);
        addPad(8, 44, 1.0, {});

        const auto entryFor = [] (const juce::PluginDescription& description, const juce::String& name, const juce::XmlElement* state)
        {
            auto* object = new juce::DynamicObject();
            juce::MemoryBlock block;
            if (state != nullptr)
                juce::AudioProcessor::copyXmlToBinary(*state, block);
            object->setProperty("name", name);
            object->setProperty("isInstrument", true);
            object->setProperty("bypassed", false);
            object->setProperty("state", block.toBase64Encoding());
            object->setProperty("description", description.createXml()->toString());
            return juce::var(object);
        };
        const auto note = [] (int pitch, double beat) { djr::MidiNote n; n.pitch = pitch; n.startBeat = beat; n.lengthBeats = 0.25; return n.toVar(); };

        djr::Project project;
        djr::ProjectTrackState drumsTrack;
        drumsTrack.name = "Drums";
        drumsTrack.type = "midi";
        drumsTrack.volume = 0.7f;
        drumsTrack.pluginStates.add(entryFor(djr::MidiSamplerProcessor::getDescription(), "DJR MIDI Sampler", &samplerState));
        drumsTrack.patterns.add({ note(36, 0.0), note(38, 1.0), note(42, 0.5), note(43, 2.0), note(44, 3.0) });
        drumsTrack.patterns.add({ note(43, 0.0) });
        drumsTrack.placements.add(djr::PatternPlacement{}.toVar());

        djr::ProjectTrackState bass;
        bass.name = "Bass";
        bass.type = "midi";
        bass.pluginStates.add(entryFor(djr::MidiSamplerProcessor::getDescription(), "DJR MIDI Sampler", nullptr));

        djr::ProjectTrackState bus;
        bus.name = "Bus 1";
        bus.type = "bus";

        project.tracks.add(drumsTrack);
        project.tracks.add(bass);
        project.tracks.add(bus);

        const auto candidates = djr::DrumsMigration::findCandidates(project);
        check(candidates.size() == 1 && candidates[0] == 0, "drums migration: only the Drums track on the sampler is a candidate");

        const auto report = djr::DrumsMigration::migrate(project);
        check(report.tracksMoved == 1 && report.samplesCarried == 1 && report.startersDropped == 1
                  && report.padsToExtra == 1 && report.missingFiles.size() == 1,
              "drums migration: own sample carried, starter left, unmatched pad moved, missing file reported");

        // The Drums track now plays DJR Drums, with the kick sample at the pad's level.
        const auto* drumsEntry = project.tracks[0].pluginStates[0].getDynamicObject();
        juce::PluginDescription drumsDescription;
        drumsDescription.loadFromXml(*juce::parseXML(drumsEntry->getProperty("description").toString()));
        check(djr::DrumsProcessor::matches(drumsDescription), "drums migration: the Drums track's instrument is DJR Drums");

        djr::DrumsProcessor reloaded;
        juce::MemoryBlock drumsState;
        drumsState.fromBase64Encoding(drumsEntry->getProperty("state").toString());
        reloaded.setStateInformation(drumsState.getData(), static_cast<int>(drumsState.getSize()));
        namespace dr = djr::drums;
        check(reloaded.getSampleFile(dr::kick) == myKick && reloaded.hasSample(dr::kick),
              "drums migration: the user's kick sample is on DJR Drums' kick");
        check(! reloaded.hasSample(dr::snare) && reloaded.getSampleFile(dr::snare) == juce::File(),
              "drums migration: the starter snare is not carried - DJR Drums plays its own");
        check(std::abs(reloaded.getParam(djr::DrumsProcessor::paramIndex(dr::kick, djr::DrumsProcessor::level)).get() + 6.0f) < 0.2f,
              "drums migration: a pad at half gain comes in at -6 dB");

        // Nothing goes quiet: the pad on 43 and its notes are on a new track, at the end.
        check(project.tracks.size() == 4 && project.tracks[3].name == "Drums (extra)" && project.tracks[2].name == "Bus 1",
              "drums migration: the extra track is added last, so saved track indices stay put");
        const auto pitchesOf = [] (const juce::Array<juce::var>& notes)
        {
            juce::Array<int> pitches;
            for (const auto& n : notes) pitches.add(djr::MidiNote::fromVar(n).pitch);
            return pitches;
        };
        check(pitchesOf(project.tracks[0].patterns[0]) == juce::Array<int>({ 36, 38, 42, 44 }),
              "drums migration: notes on DJR Drums' drums stay on the Drums track");
        check(pitchesOf(project.tracks[3].patterns[0]) == juce::Array<int>({ 43 })
                  && pitchesOf(project.tracks[3].patterns[1]) == juce::Array<int>({ 43 })
                  && project.tracks[0].patterns[1].isEmpty(),
              "drums migration: notes for the moved pad go with it, in every pattern");
        check(project.tracks[3].placements.size() == 1 && project.tracks[3].volume == 0.7f,
              "drums migration: the extra track plays where the Drums track did, at its level");

        const auto extraState = juce::AudioProcessor::getXmlFromBinary(
            [&] { juce::MemoryBlock b; b.fromBase64Encoding(project.tracks[3].pluginStates[0].getDynamicObject()->getProperty("state").toString()); return b; }().getData(),
            static_cast<int>([&] { juce::MemoryBlock b; b.fromBase64Encoding(project.tracks[3].pluginStates[0].getDynamicObject()->getProperty("state").toString()); return b; }().getSize()));
        auto extraPads = 0;
        if (extraState != nullptr)
            for (auto* pad : extraState->getChildWithTagNameIterator("Pad"))
                extraPads += pad->getIntAttribute("midiNote") == 43 ? 1 : 100;
        check(extraPads == 1, "drums migration: the extra track's sampler holds only the moved pad");

        check(djr::DrumsMigration::findCandidates(project).isEmpty(), "drums migration: done once, nothing is left to move");
        check(project.tracks[1].pluginStates.size() == 1 && project.tracks[1].name == "Bass",
              "drums migration: other tracks on the sampler are left alone");

        folder.deleteRecursively();
    }

    // --- The pattern's loop region, dragged out on the piano roll's ruler ----
    {
        djr::Transport pattern;
        pattern.setTempoBpm(120.0);
        pattern.setSongMode(false);
        pattern.setLoopEnabled(true);
        pattern.setLoopRangeBeats(0.0, 16.0);   // a four bar pattern
        pattern.setPatternLoopRange(4.0, 8.0);  // bar 2

        check(! pattern.isPatternLoopPlaying(), "pattern loop: the button starts off");
        pattern.setPositionBeats(7.95);
        pattern.play();
        pattern.advanceSamples(4410, 44100.0);
        check(pattern.getPositionBeats() > 8.0, "pattern loop: off, the whole pattern plays");

        pattern.setPatternLoopEnabled(true);
        check(pattern.isPatternLoopPlaying(), "pattern loop: on, the region plays");
        pattern.setPositionBeats(7.95);
        pattern.advanceSamples(4410, 44100.0);
        check(std::abs(pattern.getPositionBeats() - 4.15) < 1.0e-6, "pattern loop: at its end it comes round to its start");

        pattern.stop();
        check(pattern.getPositionBeats() == 4.0, "pattern loop: stop goes back to the top of the region");
        pattern.setPositionBeats(0.0);
        pattern.play();
        check(pattern.getPositionBeats() == 4.0, "pattern loop: play from outside the region starts at its start");

        // Cut at the pattern's end; ignored when it starts past it.
        pattern.setPatternLoopRange(12.0, 24.0);
        pattern.setPositionBeats(15.95);
        pattern.advanceSamples(4410, 44100.0);
        check(std::abs(pattern.getPositionBeats() - 12.15) < 1.0e-6, "pattern loop: a region past the pattern's end stops at it");
        pattern.setLoopRangeBeats(0.0, 8.0);
        check(! pattern.isPatternLoopPlaying(), "pattern loop: a region starting past a shortened pattern is left alone");

        // The song's region and the pattern's are separate.
        pattern.setLoopRangeBeats(0.0, 16.0);
        pattern.setPatternLoopRange(4.0, 8.0);
        pattern.setSongMode(true);
        check(! pattern.isPatternLoopPlaying(), "pattern loop: song mode does not play it");
        pattern.stop();
    }

    // --- The piano roll's ruler: the loop button, the drag, ghost notes ------
    {
        djr::MidiClip clip;
        djr::PianoRollModel model;
        model.setTargetClip(&clip);
        model.setSnapBeats(1.0);
        djr::Transport rollTransport;
        rollTransport.setLoopEnabled(true);
        rollTransport.setLoopRangeBeats(0.0, 16.0);
        djr::PianoRollView roll(model, rollTransport);
        roll.setSize(900, 500);

        const auto press = [&] (int fromX, int toX)
        {
            const auto at = [&] (int x, bool dragged)
            {
                return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), juce::Point<float>((float) x, 8.0f),
                                        juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1.0f, 0, 0, 0, 0,
                                        &roll, &roll, juce::Time::getCurrentTime(), juce::Point<float>((float) fromX, 8.0f),
                                        juce::Time::getCurrentTime(), 1, dragged);
            };
            roll.mouseDown(at(fromX, false));
            roll.mouseDrag(at(toX, true));
            roll.mouseUp(at(toX, true));
        };

        press(120, 300);
        check(! rollTransport.hasPatternLoop(), "roll ruler: with the loop button off, a drag only scrubs");

        roll.setPatternLoopEnabled(true);
        check(rollTransport.isPatternLoopEnabled(), "roll ruler: the button switches the pattern loop on");
        press(120, 126);
        check(! rollTransport.hasPatternLoop(), "roll ruler: a short pull is still a click");
        press(120, 300);
        const auto start = rollTransport.getPatternLoopStartBeats(), end = rollTransport.getPatternLoopEndBeats();
        check(rollTransport.hasPatternLoop() && start == std::floor(start) && end == std::floor(end) && end - start >= 2.0
                  && rollTransport.getPositionBeats() == start,
              "roll ruler: a pull marks a loop region on the grid, the playhead at its start");

        // Ghost notes: whatever the provider says the other instruments play.
        std::vector<djr::PianoRollView::GhostNote> others { { 36, 0.0, 1.0, juce::Colours::orange },
                                                            { 64, 2.0, 0.5, juce::Colours::cyan } };
        roll.setGhostNotesProvider([&] { return others; });
        check(roll.getGhostNotes().size() == 2 && roll.getGhostNotes()[1].pitch == 64,
              "ghost notes: the other instruments' notes are taken in");
        others.pop_back();
        roll.refreshGhostNotes();
        check(roll.getGhostNotes().size() == 1, "ghost notes: and follow them when they change");
        check(roll.areGhostNotesVisible(), "ghost notes: shown by default");
        roll.setGhostNotesVisible(false);
        check(! roll.areGhostNotesVisible(), "ghost notes: can be hidden");
        check(clip.getNotesSnapshot().isEmpty(), "ghost notes: never become notes of this pattern");
    }

    // --- Sample editor tools: amplify, fades, DC, declick, channels, noise ---
    {
        namespace tools = djr::SampleTools;
        constexpr double rate = 44100.0;
        juce::AudioBuffer<float> audio(2, 4410);
        const auto refill = [&]
        {
            for (int i = 0; i < audio.getNumSamples(); ++i)
            {
                audio.setSample(0, i, 0.25f);
                audio.setSample(1, i, -0.5f);
            }
        };

        refill();
        tools::amplify(audio, 100, 100, 6.0206f);
        check(std::abs(audio.getSample(0, 150) - 0.5f) < 1.0e-4f && std::abs(audio.getSample(1, 150) + 1.0f) < 1.0e-4f
                  && audio.getSample(0, 99) == 0.25f && audio.getSample(0, 200) == 0.25f,
              "sample tools amplify: +6 dB doubles the stretch, and nothing outside it");

        refill();
        tools::fade(audio, 1000, 1001, true, tools::FadeShape::linear);
        check(audio.getSample(0, 1000) == 0.0f && std::abs(audio.getSample(0, 1500) - 0.125f) < 1.0e-3f
                  && std::abs(audio.getSample(0, 2000) - 0.25f) < 1.0e-6f && audio.getSample(0, 999) == 0.25f,
              "sample tools fade in: from silence at its start to full level at its end, a straight ramp");
        refill();
        tools::fade(audio, 1000, 1001, false, tools::FadeShape::smooth);
        check(std::abs(audio.getSample(0, 1000) - 0.25f) < 1.0e-6f && audio.getSample(0, 2000) == 0.0f
                  && std::abs(audio.getSample(0, 1500) - 0.125f) < 1.0e-3f && audio.getSample(0, 1100) > 0.24f,
              "sample tools fade out: smooth eases off full level before it falls");

        refill();
        check(tools::hasDcOffset(audio, 0, 4410), "sample tools DC: an offset is seen");
        tools::removeDcOffset(audio, 0, 4410);
        check(! tools::hasDcOffset(audio, 0, 4410) && std::abs(audio.getSample(0, 7)) < 1.0e-6f,
              "sample tools DC: and taken away, each channel to average zero");

        juce::AudioBuffer<float> sine(1, 44100), clean(1, 44100);
        for (int i = 0; i < 44100; ++i)
            clean.setSample(0, i, 0.5f * std::sin(juce::MathConstants<float>::twoPi * 440.0f * static_cast<float>(i) / 44100.0f));
        sine.makeCopyOf(clean);
        check(tools::findClicks(sine, 0, 44100, rate) == 0, "sample tools declick: a clean sine has no clicks");
        sine.setSample(0, 5000, sine.getSample(0, 5000) + 0.6f);
        sine.setSample(0, 20000, sine.getSample(0, 20000) - 0.7f);
        for (int i = 30000; i < 30003; ++i)
            sine.setSample(0, i, sine.getSample(0, i) + 0.5f);
        check(tools::findClicks(sine, 0, 44100, rate) == 3, "sample tools declick: three clicks found in it");
        auto worst = 0.0f;
        const auto repaired = tools::removeClicks(sine, 0, 44100, rate);
        for (int i = 0; i < 44100; ++i)
            worst = juce::jmax(worst, std::abs(sine.getSample(0, i) - clean.getSample(0, i)));
        check(repaired == 3 && worst < 0.02f, "sample tools declick: drawn over, back to within 0.02 of the sine");
        // A hit out of silence - a snare's burst, a kick's thump - is a sound, not a click.
        juce::AudioBuffer<float> hits(1, 44100);
        hits.clear();
        juce::Random burst(7);
        for (int i = 1000; i < 5000; ++i)
            hits.setSample(0, i, (burst.nextFloat() * 2.0f - 1.0f) * 0.5f * std::exp(-(i - 1000) / 900.0f));
        for (int i = 20000; i < 44100; ++i)
            hits.setSample(0, i, 0.9f * std::sin(juce::MathConstants<float>::twoPi * 55.0f * (i - 20000) / 44100.0f)
                                     * std::exp(-(i - 20000) / 4000.0f));
        check(tools::findClicks(hits, 0, 44100, rate) == 0, "sample tools declick: drum hits out of silence are left alone");

        refill();
        check(tools::channelsDiffer(audio, 0, 10), "sample tools channels: left and right differ");
        tools::swapChannels(audio, 0, 10);
        check(audio.getSample(0, 5) == -0.5f && audio.getSample(1, 5) == 0.25f && audio.getSample(0, 10) == 0.25f,
              "sample tools swap: left and right change places in the stretch");
        tools::mixToMono(audio, 0, 10);
        check(audio.getSample(0, 5) == -0.125f && audio.getSample(1, 5) == -0.125f && ! tools::channelsDiffer(audio, 0, 10),
              "sample tools mono: both channels their average");

        juce::AudioBuffer<float> white(2, 8000), again(2, 8000), pink(2, 8000);
        white.clear(); again.clear(); pink.clear();
        tools::fillNoise(white, 1000, 6000, -6.0f, tools::NoiseColour::white, 42);
        tools::fillNoise(again, 1000, 6000, -6.0f, tools::NoiseColour::white, 42);
        tools::fillNoise(pink, 1000, 6000, -6.0f, tools::NoiseColour::pink, 42);
        auto same = true;
        for (int i = 0; i < 8000; ++i)
            same = same && white.getSample(0, i) == again.getSample(0, i) && white.getSample(1, i) == again.getSample(1, i);
        const auto peakOf = [] (const juce::AudioBuffer<float>& b) { return juce::jmax(b.getMagnitude(0, 0, 8000), b.getMagnitude(1, 0, 8000)); };
        check(same && std::abs(peakOf(white) - 0.501f) < 0.01f && white.getMagnitude(0, 0, 1000) == 0.0f
                  && white.getMagnitude(0, 7000, 1000) == 0.0f && white.getRMSLevel(0, 1000, 6000) > 0.1f,
              "sample tools noise: fills only the stretch, peaking at the level, the same for the same seed");
        // Pink leans low: the sample-to-sample change is far smaller than white's.
        const auto roughness = [] (const juce::AudioBuffer<float>& b)
        {
            double sum = 0.0;
            for (int i = 1001; i < 7000; ++i)
                sum += std::abs(b.getSample(0, i) - b.getSample(0, i - 1));
            return sum;
        };
        check(std::abs(peakOf(pink) - 0.501f) < 0.01f && roughness(pink) < 0.5 * roughness(white),
              "sample tools noise: pink is smoother than white at the same peak");

        // Through a clip: kept as edits, replayed the same over the original.
        juce::AudioBuffer<float> source(2, 44100);
        source.makeCopyOf(audio.getNumSamples() > 0 ? juce::AudioBuffer<float>(2, 44100) : audio);
        for (int i = 0; i < 44100; ++i)
        {
            source.setSample(0, i, 0.3f * std::sin(static_cast<float>(i) * 0.05f) + 0.1f);
            source.setSample(1, i, 0.2f * std::sin(static_cast<float>(i) * 0.03f));
        }
        auto clip = djr::AudioClip::createFromBuffer("tools", source, 44100, rate);
        using Edit = djr::AudioClip::SampleEdit;
        check(! clip->canApplySampleEdit(Edit::amplify, 0, 44100, { 0.0f, 0, 0 })
                  && clip->canApplySampleEdit(Edit::amplify, 0, 44100, { -3.0f, 0, 0 }),
              "audio clip tools: amplify by nothing is not offered");
        check(clip->applySampleEdit(Edit::amplify, 0, 22050, { -6.0f, 0, 0 }) && clip->applySampleEdit(Edit::removeDc, 0, 44100)
                  && clip->applySampleEdit(Edit::fadeIn, 0, 4410, { 0.0f, 1, 0 }) && clip->applySampleEdit(Edit::swapChannels, 100, 1000)
                  && clip->applySampleEdit(Edit::mono, 30000, 1000) && clip->applySampleEdit(Edit::noise, 40000, 2000, { -12.0f, 1, 0 }),
              "audio clip tools: each edit applies to its part");
        const auto edits = clip->getSampleEdits();
        check(edits.size() == 6 && edits[5].params.seed != 0 && edits[0].params.amount == -6.0f && edits[2].params.option == 1,
              "audio clip tools: the records keep the amounts, the shape and the noise's seed");

        auto reopened = djr::AudioClip::createFromBuffer("tools", source, 44100, rate);
        reopened->applyStateFromVar(clip->toVar());
        auto identical = reopened->getSampleEdits().size() == 6;
        for (int i = 0; i < 44100 && identical; i += 7)
        {
            float a0 = 0, a1 = 0, b0 = 0, b1 = 0;
            clip->getSampleRange(0, i, 1, a0, a1);
            reopened->getSampleRange(0, i, 1, b0, b1);
            identical = a0 == b0;
            clip->getSampleRange(1, i, 1, a0, a1);
            reopened->getSampleRange(1, i, 1, b0, b1);
            identical = identical && a0 == b0;
        }
        check(identical, "audio clip tools: a saved project replays them to the same samples, noise included");
    }

    // --- Sample editor tools through the editor: buttons, undo steps ---------
    {
        juce::AudioBuffer<float> stereo(2, 1000);
        for (int i = 0; i < 1000; ++i)
        {
            stereo.setSample(0, i, 0.25f);
            stereo.setSample(1, i, -0.25f);
        }
        auto clip = djr::AudioClip::createFromBuffer("tools", stereo, 1000, 1000.0);
        djr::SampleEditorView view;
        view.setSize(980, 400);
        juce::StringArray steps;
        view.setBeforeEditCallback([&] (const juce::String& name) { steps.add(name); });
        view.setClipSource([&] { return clip.get(); }, "tools");
        view.setSnapToZeroCrossings(false);
        const auto at = [&] (int channel, int index)
        {
            float lo = 0, hi = 0;
            clip->getSampleRange(channel, index, 1, lo, hi);
            return lo;
        };

        view.setSelection(100, 200);
        check(view.amplifyBy(6.0206f) && std::abs(at(0, 150) - 0.5f) < 1.0e-4f && at(0, 250) == 0.25f && steps.size() == 1
                  && steps[0] == "Amplify",
              "sample editor amplify: the selection, by the dB asked, one undo step");
        view.setSelection(0, 0);
        check(view.perform(djr::SampleEditorView::Command::fadeOut) && at(0, 999) == 0.0f && at(0, 0) > 0.24f,
              "sample editor fade out: with nothing selected, all of it");
        view.setSelection(300, 400);
        check(view.perform(djr::SampleEditorView::Command::swapChannels) && at(0, 350) < 0.0f && at(1, 350) > 0.0f,
              "sample editor swap: left and right change places in the selection");
        check(view.perform(djr::SampleEditorView::Command::mono) && std::abs(at(0, 350) - at(1, 350)) < 1.0e-7f
                  && ! view.perform(djr::SampleEditorView::Command::mono),
              "sample editor mono: the channels become one, and Mono again has nothing to do");
        const auto before = steps.size();
        check(! view.perform(djr::SampleEditorView::Command::declick) && steps.size() == before,
              "sample editor declick: nothing to find, no undo step");
        view.setSelection(500, 600);
        check(view.generateNoise(-12.0f, true) && clip->getNumSourceSamples() == 1000
                  && std::abs(juce::jmax(std::abs(at(0, 550)), 0.0f)) <= 0.252f,
              "sample editor noise: fills the selection, keeping the length");
        view.setSelection(700, 700);
        check(view.generateNoise(-12.0f, false) && clip->getNumSourceSamples() == 2000 && view.getSelectionStart() == 700
                  && view.getSelectionEnd() == 1700,
              "sample editor noise: with only a cursor, a second of it goes in there and is selected");

        auto monoClip = djr::AudioClip::createFromBuffer("mono", stereo, 1000, 1000.0);
        juce::AudioBuffer<float> one(1, 1000);
        one.clear();
        auto single = djr::AudioClip::createFromBuffer("one", one, 1000, 1000.0);
        view.setClipSource([&] { return single.get(); }, "one");
        check(! view.canPerform(djr::SampleEditorView::Command::swapChannels) && ! view.canPerform(djr::SampleEditorView::Command::mono),
              "sample editor: swap and mono are not offered for mono audio");
        view.setClipSource([&] { return monoClip.get(); }, "mono");
    }

    // --- Sample editor shortcuts, as JUCE delivers them on Linux --------------
    {
        // Ctrl+letter arrives as the lower-case key with a control character
        // for text (Ctrl+C: 'c', 0x03); Delete and Insert as extended keys.
        const auto ctrl = [] (char letter)
        {
            return juce::KeyPress(letter, juce::ModifierKeys::ctrlModifier, static_cast<juce::juce_wchar>(letter - 'a' + 1));
        };
        juce::AudioBuffer<float> ramp(1, 1000);
        for (int i = 0; i < 1000; ++i)
            ramp.setSample(0, i, (i + 1) / 1000.0f);
        auto clip = djr::AudioClip::createFromBuffer("keys", ramp, 1000, 1000.0);
        djr::SampleEditorView view;
        view.setSize(980, 400);
        view.setClipSource([&] { return clip.get(); }, "keys");
        view.setSnapToZeroCrossings(false);
        auto undone = 0;
        view.setUndoCallbacks([&] { ++undone; }, [] {}, [] { return true; }, [] { return true; });

        view.setSelection(100, 200);
        check(view.keyPressed(ctrl('c')) && djr::SampleEditorView::getClipboard().getNumSamples() == 100,
              "sample editor keys: Ctrl+C copies");
        check(view.keyPressed(ctrl('x')) && clip->getNumSourceSamples() == 900, "sample editor keys: Ctrl+X cuts");
        check(view.keyPressed(ctrl('v')) && clip->getNumSourceSamples() == 1000, "sample editor keys: Ctrl+V pastes");
        check(view.keyPressed(ctrl('a')) && view.getSelectionStart() == 0 && view.getSelectionEnd() == 1000,
              "sample editor keys: Ctrl+A selects all");
        view.setSelection(0, 100);
        check(view.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey)) && clip->getNumSourceSamples() == 900,
              "sample editor keys: Delete deletes the selection");
        view.setSelection(0, 0);
        check(view.keyPressed(juce::KeyPress(juce::KeyPress::insertKey)) && clip->getNumSourceSamples() == 1900,
              "sample editor keys: Insert puts in silence");
        check(view.keyPressed(ctrl('z')) && undone == 1, "sample editor keys: Ctrl+Z undoes");
    }

    // --- Sample editor: the design's single-key tools, Detect, export -------
    {
        juce::AudioBuffer<float> wave(2, 4000);
        for (int i = 0; i < 4000; ++i)
        {
            wave.setSample(0, i, 0.25f * std::sin(i * 0.05f));
            wave.setSample(1, i, 0.25f * std::sin(i * 0.05f) * (i < 2000 ? 1.0f : 0.5f));
        }
        auto clip = djr::AudioClip::createFromBuffer("tools", wave, 4000, 4000.0);
        djr::SampleEditorView view;
        view.setSize(1000, 540);
        view.setClipSource([&] { return clip.get(); }, "tools");
        view.setSnapToZeroCrossings(false);

        const auto peak = [&] (int from, int length)
        {
            auto highest = 0.0f;
            for (int channel = 0; channel < 2; ++channel)
            {
                float lo = 0.0f, hi = 0.0f;
                clip->getSampleRange(channel, from, length, lo, hi);
                highest = juce::jmax(highest, std::abs(lo), std::abs(hi));
            }
            return highest;
        };

        view.setSelection(0, 4000);
        check(view.keyPressed(juce::KeyPress('n', {}, 'n')) && std::abs(peak(0, 4000) - 1.0f) < 0.01f,
              "sample editor keys: N normalizes");
        view.setSelection(1000, 2000);
        check(view.keyPressed(juce::KeyPress('s', {}, 's')) && peak(1000, 1000) == 0.0f && peak(0, 1000) > 0.5f,
              "sample editor keys: S silences the selection");
        view.setSelection(0, 1000);
        check(view.keyPressed(juce::KeyPress('f', {}, 'f')) && peak(0, 20) < 0.01f && peak(980, 20) > 0.5f,
              "sample editor keys: F fades in");
        view.setSelection(2000, 3000);
        check(view.keyPressed(juce::KeyPress('F', juce::ModifierKeys::shiftModifier, 'F')) && peak(2980, 20) < 0.01f,
              "sample editor keys: Shift+F fades out");
        view.setSelection(3000, 3500);
        check(view.keyPressed(juce::KeyPress('t', {}, 't')) && clip->getNumSourceSamples() == 500,
              "sample editor keys: T trims to the selection");

        // R records an empty editor that can record, and stays Reverse
        // when there is audio.
        auto recorded = 0;
        djr::SampleEditorView empty;
        empty.setSize(1000, 540);
        empty.setClipSource([] { return static_cast<djr::AudioClip*>(nullptr); }, {});
        empty.setCaptureCallbacks([&] { ++recorded; }, [] {});
        check(empty.keyPressed(juce::KeyPress('r', {}, 'r')) && recorded == 1, "sample editor keys: R records when empty");
        view.setCaptureCallbacks([&] { ++recorded; }, [] {});
        view.setSelection(0, 0);
        check(view.keyPressed(juce::KeyPress('r', {}, 'r')) && recorded == 1, "sample editor keys: R reverses audio that is there");
    }

    // --- Key detection, resampling, writing an export ---------------------
    {
        constexpr double rate = 22050.0;
        // Chords as sines, two seconds each: the notes of a key, the tonic
        // chord first and last.
        const auto chords = [&] (std::initializer_list<std::initializer_list<int>> progression)
        {
            const auto length = static_cast<int>(progression.size() * 2.0 * rate);
            juce::AudioBuffer<float> audio(1, length);
            audio.clear();
            auto start = 0;
            for (const auto& chord : progression)
            {
                for (const auto note : chord)
                {
                    const auto frequency = 440.0 * std::pow(2.0, (note - 69) / 12.0);
                    for (int i = 0; i < static_cast<int>(2.0 * rate); ++i)
                        audio.addSample(0, start + i, 0.15f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * frequency * i / rate)));
                }
                start += static_cast<int>(2.0 * rate);
            }
            return audio;
        };

        const auto cMajor = chords({ { 48, 60, 64, 67 }, { 53, 65, 69, 72 }, { 55, 67, 71, 74 }, { 48, 60, 64, 67 } });
        const auto keyC = djr::AudioAnalysis::detectKey(cMajor, cMajor.getNumSamples(), rate);
        check(keyC.tonic == 0 && ! keyC.minor, "key detection: C F G C reads as C major (got " + keyC.getName() + ")");

        const auto aMinor = chords({ { 45, 57, 60, 64 }, { 50, 62, 65, 69 }, { 52, 64, 68, 71 }, { 45, 57, 60, 64 } });
        const auto keyA = djr::AudioAnalysis::detectKey(aMinor, aMinor.getNumSamples(), rate);
        check(keyA.tonic == 9 && keyA.minor, "key detection: Am Dm E Am reads as A minor (got " + keyA.getName() + ")");

        juce::AudioBuffer<float> silence(1, 44100);
        silence.clear();
        check(djr::AudioAnalysis::detectKey(silence, silence.getNumSamples(), 44100.0).tonic < 0,
              "key detection: silence has no key");

        // Chord changes: each change of chord is one segment, named, and
        // starts where the chord changed (two seconds a chord).
        {
            const auto expectChords = [&] (const juce::AudioBuffer<float>& audio, const juce::StringArray& expected,
                                           const juce::String& label)
            {
                const auto found = djr::AudioAnalysis::detectChords(audio, audio.getNumSamples(), rate);
                juce::StringArray names;
                for (const auto& s : found)
                    names.add(s.getName());
                check(names == expected, "chord detection: " + label + " reads as " + expected.joinIntoString(" ")
                                             + " (got " + names.joinIntoString(" ") + ")");

                if (names == expected)
                    for (size_t i = 0; i < found.size(); ++i)
                        check(std::abs(found[i].startSamples - static_cast<double>(i) * 2.0 * rate) < 0.35 * rate,
                              "chord detection: " + label + " chord " + juce::String(static_cast<int>(i) + 1)
                                  + " starts where it changed");
            };

            expectChords(cMajor, { "C", "F", "G", "C" }, "C F G C");
            expectChords(aMinor, { "Am", "Dm", "E", "Am" }, "Am Dm E Am");

            const auto held = chords({ { 48, 60, 64, 67 }, { 48, 60, 64, 67 }, { 48, 60, 64, 67 } });
            const auto heldChords = djr::AudioAnalysis::detectChords(held, held.getNumSamples(), rate);
            check(heldChords.size() == 1 && heldChords[0].getName() == "C",
                  "chord detection: one chord held is one segment, not one per frame");

            // The price of a change is the reader's to set: free and the chords
            // are never fewer; prohibitive and it holds to one chord.
            {
                const auto base = djr::AudioAnalysis::detectChords(cMajor, cMajor.getNumSamples(), rate).size();
                const auto loose = djr::AudioAnalysis::detectChords(cMajor, cMajor.getNumSamples(), rate, 0.0).size();
                const auto stiff = djr::AudioAnalysis::detectChords(cMajor, cMajor.getNumSamples(), rate, 100.0).size();
                check(loose >= base, "chord detection: a free change never finds fewer chords");
                // Locked to C, the F and G in the middle fit nothing and drop
                // out, leaving only the C at either end.
                check(stiff < base && stiff <= 2, "chord detection: a prohibitive change price finds fewer chords (got "
                                                      + juce::String(static_cast<int>(stiff)) + " of " + juce::String(static_cast<int>(base)) + ")");
            }

            // A full mix whose upper notes hold still: Bb and F ringing over
            // Bb Gm Eb F, the bass on each root, drum hits on every beat. Every
            // one of those chords but F holds Bb and F, so without the bass the
            // whole song read as one long Bb.
            {
                const auto tone = [&] (juce::AudioBuffer<float>& into, int start, int length, int note, float level,
                                       int harmonics, int phase)
                {
                    const auto frequency = 440.0 * std::pow(2.0, (note - 69) / 12.0);
                    for (int k = 1; k <= harmonics && k * frequency < rate / 2.0; ++k)
                        for (int i = 0; i < length; ++i)
                            into.addSample(0, start + i, level / static_cast<float>(k)
                                                             * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * k * frequency * i / rate
                                                                                           + phase * k)));
                };

                const std::pair<int, bool> progression[] = { { 10, false }, { 7, true }, { 3, false }, { 5, false },
                                                             { 10, false }, { 7, true }, { 3, false }, { 5, false } };
                const auto chordLength = static_cast<int>(2.0 * rate);
                juce::AudioBuffer<float> mix(1, chordLength * 8);
                mix.clear();

                for (int j = 0; j < 8; ++j)
                {
                    const auto [root, minor] = progression[j];
                    const auto low = 60 + root > 66 ? 48 + root : 60 + root;
                    for (const auto note : { low, low + (minor ? 3 : 4), low + 7 })
                        tone(mix, j * chordLength, chordLength, note, 0.05f, 6, j);
                    tone(mix, j * chordLength, chordLength, root < 8 ? 36 + root : 24 + root, 0.18f, 8, 0);
                }

                tone(mix, 0, mix.getNumSamples(), 70, 0.14f, 6, 0);   // Bb4, held throughout
                tone(mix, 0, mix.getNumSamples(), 77, 0.14f, 6, 0);   // F5, held throughout

                juce::Random hits(5);
                const auto beat = static_cast<int>(0.5 * rate);
                for (int start = 0; start < mix.getNumSamples(); start += beat)
                    for (int i = 0; i < beat && start + i < mix.getNumSamples(); ++i)
                        mix.addSample(0, start + i, 0.1f * (hits.nextFloat() * 2.0f - 1.0f)
                                                        * static_cast<float>(std::exp(-18.0 * i / rate)));

                expectChords(mix, { "Bb", "Gm", "Eb", "F", "Bb", "Gm", "Eb", "F" }, "Bb Gm Eb F under a held Bb and F");

                // The same song with the bass plucked, as a bass is, and the Eb
                // and F a second each: every chord should start on the pluck
                // that brought it in, not up to a frame (a third of a second
                // here) to either side of it.
                {
                    const double lengths[] = { 2.0, 2.0, 1.0, 1.0, 2.0, 2.0, 1.0, 1.0 };
                    auto total = 0;
                    for (const auto seconds : lengths)
                        total += static_cast<int>(seconds * rate);

                    juce::AudioBuffer<float> plucked(1, total);
                    plucked.clear();
                    std::vector<double> changes;
                    auto start = 0;

                    for (int j = 0; j < 8; ++j)
                    {
                        const auto [root, minor] = progression[j];
                        const auto length = static_cast<int>(lengths[j] * rate);
                        const auto low = 60 + root > 66 ? 48 + root : 60 + root;
                        for (const auto note : { low, low + (minor ? 3 : 4), low + 7 })
                            tone(plucked, start, length, note, 0.05f, 6, j);

                        // A 5 ms attack, then most of it dying away over a quarter second.
                        juce::AudioBuffer<float> bass(1, length);
                        bass.clear();
                        tone(bass, 0, length, root < 8 ? 36 + root : 24 + root, 0.18f, 8, 0);
                        for (int i = 0; i < length; ++i)
                        {
                            const auto t = i / rate;
                            plucked.addSample(0, start + i, bass.getSample(0, i)
                                                                * static_cast<float>(juce::jmin(1.0, t / 0.005) * (0.35 + 0.65 * std::exp(-t / 0.25))));
                        }

                        changes.push_back(start);
                        start += length;
                    }

                    tone(plucked, 0, total, 70, 0.14f, 6, 0);
                    tone(plucked, 0, total, 77, 0.14f, 6, 0);

                    const auto found = djr::AudioAnalysis::detectChords(plucked, total, rate);
                    juce::StringArray names;
                    auto worst = 0.0;
                    for (size_t i = 0; i < found.size(); ++i)
                    {
                        names.add(found[i].getName());
                        if (i < changes.size())
                            worst = juce::jmax(worst, std::abs(found[i].startSamples - changes[i]) / rate);
                    }

                    check(names.joinIntoString(" ") == "Bb Gm Eb F Bb Gm Eb F" && worst < 0.05,
                          "chord detection: with the bass plucked, each chord starts on its pluck (got "
                              + names.joinIntoString(" ") + ", furthest " + juce::String(juce::roundToInt(worst * 1000.0)) + " ms off)");
                }
            }

            check(djr::AudioAnalysis::detectChords(silence, silence.getNumSamples(), 44100.0).empty(),
                  "chord detection: silence has no chords");

            juce::AudioBuffer<float> noise(1, static_cast<int>(6.0 * rate));
            juce::Random random(7);
            for (int i = 0; i < noise.getNumSamples(); ++i)
                noise.setSample(0, i, 0.3f * (random.nextFloat() * 2.0f - 1.0f));
            check(djr::AudioAnalysis::detectChords(noise, noise.getNumSamples(), rate).empty(),
                  "chord detection: noise has no chords");
        }

        // A second of 1 kHz at 44.1 kHz, at 48 kHz: as long, the same pitch.
        juce::AudioBuffer<float> tone(1, 44100);
        for (int i = 0; i < 44100; ++i)
            tone.setSample(0, i, 0.5f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * 1000.0 * i / 44100.0)));
        const auto resampled = djr::SampleTools::resample(tone, 44100.0, 48000.0);
        auto crossings = 0;
        for (int i = 1000; i < 47000; ++i)
            if ((resampled.getSample(0, i - 1) < 0.0f) != (resampled.getSample(0, i) < 0.0f))
                ++crossings;
        check(std::abs(resampled.getNumSamples() - 48000) <= 1 && std::abs(crossings - 2 * 958) <= 4,
              "resample: 44.1 to 48 kHz keeps the length in seconds and the pitch");

        auto loud = tone;
        djr::SampleTools::normaliseTo(loud, -1.0f);
        check(std::abs(loud.getMagnitude(0, loud.getNumSamples()) - juce::Decibels::decibelsToGain(-1.0f)) < 1.0e-4f,
              "normalise: the peak lands at -1 dB");

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr-export-test");
        folder.deleteRecursively();
        const auto readBack = [&] (const juce::File& file, auto&& test)
        {
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
            return reader != nullptr && test(*reader);
        };

        const auto flac = folder.getChildFile("tone.flac");
        check(djr::SampleTools::writeAudioFile(tone, 44100.0, flac, formats, 32).isEmpty()
                  && readBack(flac, [] (juce::AudioFormatReader& r) { return r.bitsPerSample == 24 && r.lengthInSamples == 44100 && juce::approximatelyEqual(r.sampleRate, 44100.0); }),
              "export: FLAC asked for 32 bit is written at 24, the most it holds");

        const auto wav = folder.getChildFile("tone.wav");
        check(djr::SampleTools::writeAudioFile(resampled, 48000.0, wav, formats, 32).isEmpty()
                  && readBack(wav, [] (juce::AudioFormatReader& r) { return r.usesFloatingPointData && juce::approximatelyEqual(r.sampleRate, 48000.0); }),
              "export: WAV at 32 bit is float, at the rate asked for");

        check(djr::SampleTools::writeAudioFile(tone, 44100.0, folder.getChildFile("tone.xyz"), formats, 24).isNotEmpty(),
              "export: an extension nothing writes is refused, not guessed at");
        folder.deleteRecursively();
    }

    // --- Sample editor: selection, cut / copy / paste, trim, silence --------
    {
        // One second at 1 kHz of a ramp 1..1000 thousandths, so where every
        // sample came from can be read off its value.
        constexpr double rate = 1000.0;
        juce::AudioBuffer<float> ramp(1, 1000);
        for (int i = 0; i < 1000; ++i)
            ramp.setSample(0, i, (i + 1) / 1000.0f);

        auto clip = djr::AudioClip::createFromBuffer("ramp", ramp, 1000, rate);
        const auto valueAt = [&] (int index)
        {
            float lo = 0.0f, hi = 0.0f;
            clip->getSampleRange(0, index, 1, lo, hi);
            return juce::roundToInt(lo * 1000.0f);
        };

        check(clip->spliceSamples(100, 50, nullptr, 0) && clip->getNumSourceSamples() == 950 && valueAt(99) == 100
                  && valueAt(100) == 151 && std::abs(clip->getPlayLengthSeconds() - 0.95) < 1.0e-9 && clip->hasOwnAudio(),
              "audio clip splice: a delete closes the gap, and the clip plays that much less");

        juce::AudioBuffer<float> stereo(2, 3);
        stereo.clear();
        stereo.setSample(0, 0, 0.2f); stereo.setSample(1, 0, 0.4f);
        check(clip->spliceSamples(0, 0, &stereo, 3) && clip->getNumSourceSamples() == 953 && valueAt(0) == 300 && valueAt(3) == 1,
              "audio clip splice: an insert goes in at its place, stereo mixed down for a mono clip");
        check(! clip->spliceSamples(0, 953, nullptr, 0) && ! clip->spliceSamples(940, 50, nullptr, 0) && ! clip->spliceSamples(5, 0, nullptr, 0),
              "audio clip splice: refused when it would leave too little, reach past the end, or change nothing");

        const auto saved = clip->toVar();
        check(saved.getProperty("sampleEdits", {}).isVoid(), "audio clip splice: no edit records are left to replay over it");
        clip->setSourceFile(juce::File("/tmp/edited.wav"));
        check(! clip->hasOwnAudio() && clip->getFile() == juce::File("/tmp/edited.wav"),
              "audio clip splice: once written out, the clip is that file");

        check(clip->applySampleEdit(djr::AudioClip::SampleEdit::silence, 10, 20) && valueAt(9) == 7 && valueAt(10) == 0
                  && valueAt(29) == 0 && valueAt(30) == 28 && ! clip->canApplySampleEdit(djr::AudioClip::SampleEdit::silence, 10, 20),
              "audio clip: silence clears only the part asked for, and is not offered twice");
        const auto record = clip->toVar().getProperty("sampleEdits", {})[0];
        check(record.getProperty("edit", {}).toString() == "silence" && std::abs(static_cast<double>(record.getProperty("offset", 0)) - 0.01) < 1.0e-9,
              "audio clip: a silence is kept as an edit to replay, where it was");

        // The view on a clip: what a selection and the commands do.
        auto fresh = djr::AudioClip::createFromBuffer("ramp", ramp, 1000, rate);
        djr::SampleEditorView view;
        view.setSize(900, 400);
        juce::StringArray before, after;
        view.setBeforeEditCallback([&] (const juce::String& name) { before.add(name); });
        view.setEditCallback([&] (const juce::String& name) { after.add(name); });
        view.setClipSource([&] { return fresh.get(); }, "ramp");
        view.setSnapToZeroCrossings(false);
        const auto valueIn = [&] (int index)
        {
            float lo = 0.0f, hi = 0.0f;
            fresh->getSampleRange(0, index, 1, lo, hi);
            return juce::roundToInt(lo * 1000.0f);
        };

        check(! view.canPerform(djr::SampleEditorView::Command::cut) && ! view.perform(djr::SampleEditorView::Command::remove),
              "sample editor: with nothing selected there is nothing to cut or delete");
        view.setSelection(200, 300);
        check(view.hasSelection() && view.getSelectionStart() == 200 && view.getSelectionEnd() == 300, "sample editor: a selection is kept as asked");
        check(view.perform(djr::SampleEditorView::Command::cut) && fresh->getNumSourceSamples() == 900 && valueIn(200) == 301
                  && djr::SampleEditorView::getClipboard().getNumSamples() == 100 && ! view.hasSelection() && view.getCursor() == 200
                  && before.size() == 1 && after.size() == 1 && before[0] == after[0],
              "sample editor: cut takes the selection out, keeps it to paste, leaves the cursor there - one undo step");
        view.setSelection(0, 0);
        check(view.perform(djr::SampleEditorView::Command::paste) && fresh->getNumSourceSamples() == 1000 && valueIn(0) == 201
                  && valueIn(99) == 300 && valueIn(100) == 1 && view.getSelectionStart() == 0 && view.getSelectionEnd() == 100,
              "sample editor: paste goes in at the cursor and is left selected");
        view.setSelection(500, 600);
        check(view.perform(djr::SampleEditorView::Command::trim) && fresh->getNumSourceSamples() == 100
                  && valueIn(0) == 501 && valueIn(99) == 600,
              "sample editor: trim keeps only the selection");
        view.setSelection(10, 20);
        check(view.perform(djr::SampleEditorView::Command::insertSilence) && fresh->getNumSourceSamples() == 110 && valueIn(10) == 0
                  && valueIn(20) == 511 && view.getSelectionStart() == 10 && view.getSelectionEnd() == 20,
              "sample editor: insert silence puts in as much as was selected, before it");
        view.setSelection(0, 0);
        check(! view.perform(djr::SampleEditorView::Command::normalise) || valueIn(109) == 1000,
              "sample editor: with nothing selected an edit takes the whole sample");

        // Zero crossings: a sine's edges land where it crosses.
        juce::AudioBuffer<float> sine(1, 1000);
        for (int i = 0; i < 1000; ++i)
            sine.setSample(0, i, std::sin(juce::MathConstants<float>::twoPi * 25.0f * static_cast<float>(i) / 1000.0f));
        auto wave = djr::AudioClip::createFromBuffer("sine", sine, 1000, rate);
        view.setClipSource([&] { return wave.get(); }, "sine");
        // Playing on past the window's edge: the view turns the page.
        double playing = 50.0;
        view.setPlaybackCallbacks([] (int, int, bool) {}, [] {}, [&] { return playing; });
        view.setSnapToZeroCrossings(false);
        view.setSelection(0, 100);
        view.perform(djr::SampleEditorView::Command::zoomToSelection);
        view.setSelection(0, 0);
        const auto shown = view.getVisibleLength();
        check(shown < 500.0 && view.getVisibleStart() == 0.0, "sample editor follow: zoomed in to part of the sample");
        playing = shown * 0.5;
        view.followPlayhead();
        check(view.getVisibleStart() == 0.0, "sample editor follow: the view stays put while the playhead is on screen");
        playing = shown + 10.0;
        view.followPlayhead();
        check(view.getVisibleStart() > 0.0 && playing >= view.getVisibleStart() && playing < view.getVisibleStart() + shown * 0.5,
              "sample editor follow: at the edge, the view moves on so the playhead is near its left");
        playing = 20.0;
        view.followPlayhead();
        check(playing >= view.getVisibleStart() && playing < view.getVisibleStart() + shown,
              "sample editor follow: a loop back to the start brings the view back with it");
        view.setPlaybackCallbacks(nullptr, nullptr, nullptr);

        view.setSnapToZeroCrossings(true);
        view.setSelection(102, 157);
        check(view.getSelectionStart() == 100 && view.getSelectionEnd() == 160,
              "sample editor: with snapping on, a selection's edges move to the nearest zero crossings");
    }

    // --- DJR Audio Editor: undo, redo, playback ------------------------------
    {
        djr::AudioEditorProcessor editor;
        editor.prepareToPlay(1000.0, 64);
        juce::AudioBuffer<float> ramp(1, 1000);
        for (int i = 0; i < 1000; ++i)
            ramp.setSample(0, i, (i + 1) / 1000.0f);

        check(! editor.canUndo(), "audio editor undo: nothing to undo at first");
        editor.pushUndo("Load");
        editor.adoptAudio(ramp, 1000, 1000.0, "ramp");
        editor.pushUndo("Delete");
        editor.getEditedClip()->spliceSamples(0, 500, nullptr, 0);
        editor.commitClipEdits();
        check(editor.getEditedClip()->getNumSourceSamples() == 500 && editor.canUndo() && editor.getUndoName() == "Delete",
              "audio editor undo: each edit is a step, named");
        check(editor.undo() && editor.getEditedClip() != nullptr && editor.getEditedClip()->getNumSourceSamples() == 1000
                  && editor.canRedo() && editor.getRedoName() == "Delete",
              "audio editor undo: undo brings back the audio as it was");
        check(editor.redo() && editor.getEditedClip()->getNumSourceSamples() == 500, "audio editor undo: and redo takes it out again");
        check(editor.undo() && editor.undo() && editor.getEditedClip() == nullptr && ! editor.canUndo(),
              "audio editor undo: back past the load to the empty editor");
        editor.redo();
        check(editor.getEditedClip() != nullptr && editor.getEditedClip()->getNumSourceSamples() == 1000,
              "audio editor undo: redo loads it again");

        // Playback: the clip comes out of the insert, on top of what passes through.
        juce::AudioBuffer<float> block(2, 64);
        juce::MidiBuffer none;
        editor.startPlayback(100, 228, false);
        block.clear();
        editor.processBlock(block, none);
        check(editor.isPlayingBack() && std::abs(block.getSample(0, 0) - 0.101f) < 1.0e-4f && std::abs(block.getSample(1, 63) - 0.164f) < 1.0e-4f,
              "audio editor playback: plays the samples asked for, mono on both sides");
        block.clear();
        editor.processBlock(block, none);
        block.clear();
        editor.processBlock(block, none);
        check(! editor.isPlayingBack() && block.getMagnitude(0, 64) == 0.0f, "audio editor playback: stops at the end without a loop");
        editor.startPlayback(100, 132, true);
        for (int i = 0; i < 3; ++i)
        {
            block.clear();
            editor.processBlock(block, none);
        }
        check(editor.isPlayingBack() && std::abs(block.getSample(0, 0) - 0.101f) < 1.0e-4f, "audio editor playback: and goes round with one");
        editor.stopPlayback();
        check(! editor.isPlayingBack() && editor.getPlaybackPosition() < 0.0, "audio editor playback: stops when told");
    }

    // --- DJR Audio Editor: what it keeps in memory ---------------------------
    {
        djr::AudioEditorProcessor editor;
        editor.prepareToPlay(48000.0, 64);
        constexpr int length = 48000 * 20;
        constexpr size_t audioBytes = size_t(length) * 2u * sizeof(float);
        juce::AudioBuffer<float> song(2, length);

        for (int i = 0; i < length; ++i)
        {
            song.setSample(0, i, 0.5f * std::sin(float(i) * 0.013f));
            song.setSample(1, i, 0.4f * std::sin(float(i) * 0.021f + 1.0f));
        }

        auto sameAs = [] (const djr::AudioClip* clip, const juce::AudioBuffer<float>& expected)
        {
            juce::AudioBuffer<float> held;

            if (clip == nullptr || ! clip->copySamples(0, clip->getNumSourceSamples(), held)
                || held.getNumSamples() != expected.getNumSamples() || held.getNumChannels() != expected.getNumChannels())
                return false;

            for (int channel = 0; channel < held.getNumChannels(); ++channel)
                for (int i = 0; i < held.getNumSamples(); ++i)
                    if (held.getSample(channel, i) != expected.getSample(channel, i))
                        return false;

            return true;
        };
        auto current = [&] { juce::AudioBuffer<float> held; editor.getEditedClip()->copySamples(0, editor.getEditedClip()->getNumSourceSamples(), held); return held; };

        editor.pushUndo("Load");
        editor.adoptAudio(song, length, 48000.0, "song");
        check(editor.getHeldAudioBytes() <= audioBytes + audioBytes / 50,
              "audio editor memory: a loaded file is held once, not once for the capture and again for the clip");

        // Three small edits on a long file: each step should cost what it changed.
        const auto loaded = current();
        editor.pushUndo("Fade in");
        editor.getEditedClip()->applySampleEdit(djr::AudioClip::SampleEdit::fadeIn, 1000, 2000);
        editor.commitClipEdits();
        const auto faded = current();
        editor.pushUndo("Delete");
        editor.getEditedClip()->spliceSamples(100000, 4800, nullptr, 0);
        editor.commitClipEdits();
        const auto cut = current();
        editor.pushUndo("Reverse");
        editor.getEditedClip()->applySampleEdit(djr::AudioClip::SampleEdit::reverse, 200000, 4800);
        editor.commitClipEdits();
        const auto reversed = current();

        check(editor.getHeldAudioBytes() <= audioBytes + audioBytes / 20,
              "audio editor memory: undo keeps what each edit changed, not a copy of the whole file per step");

        check(editor.undo() && sameAs(editor.getEditedClip(), cut), "audio editor memory: undo of the reverse gives back the audio exactly");
        check(editor.undo() && sameAs(editor.getEditedClip(), faded), "audio editor memory: undo of the cut gives back the audio exactly");
        check(editor.undo() && sameAs(editor.getEditedClip(), loaded), "audio editor memory: undo of the fade gives back the audio exactly");
        check(editor.redo() && sameAs(editor.getEditedClip(), faded) && editor.redo() && sameAs(editor.getEditedClip(), cut)
                  && editor.redo() && sameAs(editor.getEditedClip(), reversed),
              "audio editor memory: and redo walks forward through the same audio");
        check(editor.undo() && editor.undo() && sameAs(editor.getEditedClip(), faded),
              "audio editor memory: back again after a redo, still exact");

        // An edit after an undo starts a new branch, and the steps under it still hold.
        editor.pushUndo("Gain");
        editor.getEditedClip()->applySampleEdit(djr::AudioClip::SampleEdit::reverse, 50, 500);
        editor.commitClipEdits();
        check(! editor.canRedo() && editor.undo() && sameAs(editor.getEditedClip(), faded)
                  && editor.undo() && sameAs(editor.getEditedClip(), loaded),
              "audio editor memory: an edit after undo, undone, leads back down the same steps");

        // A recording after a load still continues the audio on screen.
        editor.toggleCapture();
        juce::AudioBuffer<float> block(2, 64);
        block.clear();
        juce::MidiBuffer none;
        editor.processBlock(block, none);
        editor.toggleCapture();
        check(editor.getEditedClip() != nullptr && editor.getEditedClip()->getNumSourceSamples() == length + 64,
              "audio editor memory: a capture after a load still appends to what is on screen");
    }

    // --- Audio editor: Record when / Append ---------------------------------
    {
        const auto makeBlock = [] (float level)
        {
            juce::AudioBuffer<float> block(2, 64);

            for (int channel = 0; channel < 2; ++channel)
                for (int i = 0; i < 64; ++i)
                    block.setSample(channel, i, level);

            return block;
        };

        // On input: silence is not kept, the first sound is, whole.
        {
            djr::AudioEditorProcessor editor;
            editor.prepareToPlay(44100.0, 512);
            editor.setCaptureOptions(djr::SampleCapture::Trigger::onInput, true);
            editor.toggleCapture();
            juce::MidiBuffer none;
            auto quiet = makeBlock(0.0f);
            auto loud = makeBlock(0.5f);
            editor.processBlock(quiet, none);
            check(editor.isWaitingForTrigger(), "record when: armed on input it waits through silence");
            editor.processBlock(loud, none);
            check(! editor.isWaitingForTrigger(), "record when: the first sound ends the wait");
            editor.processBlock(quiet, none);
            editor.toggleCapture();
            check(editor.getEditedClip() != nullptr && editor.getEditedClip()->getNumSourceSamples() == 128,
                  "record when: on input keeps from the first sound on, not the silence before it");
        }

        // On play: waits for the transport.
        {
            djr::Transport transport;
            djr::AudioEditorProcessor editor;
            editor.prepareToPlay(44100.0, 512);
            editor.setTransport(&transport);
            editor.setCaptureOptions(djr::SampleCapture::Trigger::onPlay, true);
            editor.toggleCapture();
            juce::MidiBuffer none;
            auto loud = makeBlock(0.5f);
            editor.processBlock(loud, none);
            check(editor.isWaitingForTrigger(), "record when: on play ignores sound while the transport is stopped");
            transport.play();
            editor.processBlock(loud, none);
            editor.toggleCapture();
            check(editor.getEditedClip() != nullptr && editor.getEditedClip()->getNumSourceSamples() == 64,
                  "record when: on play starts with the transport");
        }

        // Append off: a take replaces what was there.
        {
            djr::AudioEditorProcessor editor;
            editor.prepareToPlay(44100.0, 512);
            juce::MidiBuffer none;
            auto loud = makeBlock(0.5f);
            editor.toggleCapture();
            editor.processBlock(loud, none);
            editor.processBlock(loud, none);
            editor.toggleCapture();
            editor.setCaptureOptions(djr::SampleCapture::Trigger::now, false);
            editor.toggleCapture();
            editor.processBlock(loud, none);
            editor.toggleCapture();
            check(editor.getEditedClip() != nullptr && editor.getEditedClip()->getNumSourceSamples() == 64,
                  "record when: with Append off a take replaces the audio on screen");
        }
    }

    // --- Playlist clips carry the beats and chords the editor found ----------
    {
        juce::AudioBuffer<float> source(2, 48000);
        source.clear();
        auto clip = djr::AudioClip::createFromBuffer("marked", source, 48000, 48000.0);
        djr::AudioClip::Marks marks;
        marks.beatSeconds = { 0.0, 0.5, 1.0 };
        marks.chords.push_back({ 0.0, 0.5, "Am" });
        clip->setMarks(marks);

        auto reopened = djr::AudioClip::createFromBuffer("marked", source, 48000, 48000.0);
        reopened->applyStateFromVar(clip->toVar());
        check(reopened->getMarks().beatSeconds.size() == 3 && reopened->getMarks().chords.size() == 1
                  && reopened->getMarks().chords[0].name == "Am",
              "clip marks: saved in the project and read back");
        check(clip->duplicate()->getMarks().beatSeconds.size() == 3, "clip marks: a duplicated clip keeps them");

        // And what the editor hands over is relative to the file it writes.
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr-marks-send");
        folder.deleteRecursively();
        folder.createDirectory();
        djr::AudioEditorProcessor editor;
        editor.setWorkingFolder(folder);
        editor.adoptAudio(source, 48000, 48000.0, "send");
        auto xml = std::make_unique<juce::XmlElement>("Marks");
        xml->setAttribute("beats", "0.0 24000.0 48000.0");
        auto* chord = xml->createNewChildElement("Chord");
        chord->setAttribute("start", 24000.0);
        chord->setAttribute("length", 24000.0);
        chord->setAttribute("name", "C");
        editor.storeMarks(std::move(xml));
        const auto sent = editor.getMarksForFile();
        check(sent.beatSeconds.size() == 2 && std::abs(sent.beatSeconds[1] - 0.5) < 1.0e-6
                  && sent.chords.size() == 1 && std::abs(sent.chords[0].startSeconds - 0.5) < 1.0e-6,
              "clip marks: sent in seconds from the file's start, those past its end left out");
        folder.deleteRecursively();
    }

    // --- Audio editor: the toolbar fits the plugin window ---------------------
    {
        juce::AudioBuffer<float> audio(2, 1000);
        audio.clear();
        auto clip = djr::AudioClip::createFromBuffer("fit", audio, 1000, 1000.0);
        djr::SampleEditorView view;
        view.setClipSource([&] { return clip.get(); }, "fit");
        // Everything a plugin window gives it: recording, playback, sending, a meter.
        view.setCaptureCallbacks([] {}, [] {});
        view.setPlaybackCallbacks([] (int, int, bool) {}, [] {}, [] { return -1.0; });
        view.setSendCallback([] {});
        view.setLevelCallback([] { return std::pair<float, float> { 0.0f, 0.0f }; });
        view.setSize(1000, 576);

        juce::Array<juce::Rectangle<int>> boxes;
        auto allInside = true;

        for (auto* child : view.getChildren())
        {
            if (dynamic_cast<juce::Button*>(child) == nullptr || ! child->isVisible() || child->getY() > 120)
                continue;

            allInside = allInside && view.getLocalBounds().contains(child->getBounds());
            boxes.add(child->getBounds());
        }

        auto separate = true;

        for (int a = 0; a < boxes.size(); ++a)
            for (int b = a + 1; b < boxes.size(); ++b)
                separate = separate && ! boxes[a].intersects(boxes[b]);

        check(boxes.size() > 30, "toolbar: every button of the editor is laid out");
        check(allInside, "toolbar: no button runs off the edge of a 1000 px window");
        check(separate, "toolbar: and none sits on another");
    }

    // --- Audio editor: noise gate, denoise and the spectrum -------------------
    {
        namespace Tools = djr::SampleTools;
        constexpr double rate = 44100.0;
        constexpr int length = 44100 * 2;
        juce::Random random(11);

        // A second of hiss, then a second of a 1 kHz tone over the same hiss.
        juce::AudioBuffer<float> mixed(2, length);

        for (int i = 0; i < length; ++i)
        {
            const auto tone = i >= length / 2 ? 0.5f * std::sin(juce::MathConstants<float>::twoPi * 1000.0f * static_cast<float>(i) / static_cast<float>(rate)) : 0.0f;

            for (int channel = 0; channel < 2; ++channel)
                mixed.setSample(channel, i, tone + 0.01f * (random.nextFloat() * 2.0f - 1.0f));
        }

        const auto rms = [] (const juce::AudioBuffer<float>& audio, int from, int count)
        {
            return audio.getRMSLevel(0, from, count);
        };

        const auto spectrum = Tools::averageSpectrum(mixed, length / 2, length / 2);
        const auto peakBin = static_cast<int>(std::max_element(spectrum.begin(), spectrum.end()) - spectrum.begin());
        check(spectrum.size() == Tools::spectrumFrameSize / 2 + 1
                  && std::abs(peakBin * rate / Tools::spectrumFrameSize - 1000.0) < 50.0,
              "spectrum: the loudest frequency of a 1 kHz tone is 1 kHz");

        auto gated = mixed;
        Tools::noiseGate(gated, 0, length, -30.0f, 60.0f, rate);
        check(rms(gated, 4410, 30000) < 0.1f * rms(mixed, 4410, 30000), "gate: hiss under the threshold is closed off");
        check(std::abs(rms(gated, length / 2 + 4410, 30000) - rms(mixed, length / 2 + 4410, 30000)) < 0.03f,
              "gate: the tone over the threshold passes at its level");

        auto cleaned = mixed;
        const auto profile = Tools::averageSpectrum(mixed, 0, length / 2);
        Tools::reduceNoise(cleaned, 0, length, profile, 30.0f);
        check(rms(cleaned, 8000, 30000) < 0.4f * rms(mixed, 8000, 30000), "denoise: the hiss alone is turned well down");
        check(rms(cleaned, length / 2 + 8000, 30000) > 0.9f * rms(mixed, length / 2 + 8000, 30000),
              "denoise: the tone over it is left almost as loud");
    }

    // --- Audio editor: time stretch and pitch shift ---------------------------
    {
        constexpr double rate = 44100.0;
        constexpr int length = 44100;
        juce::AudioBuffer<float> tone(2, length);

        for (int i = 0; i < length; ++i)
            for (int channel = 0; channel < 2; ++channel)
                tone.setSample(channel, i, 0.5f * std::sin(juce::MathConstants<float>::twoPi * 440.0f * static_cast<float>(i) / static_cast<float>(rate)));

        // Pitch as the rate of upward zero crossings, over the middle of the audio.
        const auto frequencyOf = [] (const juce::AudioBuffer<float>& audio)
        {
            const auto from = audio.getNumSamples() / 4;
            const auto to = audio.getNumSamples() * 3 / 4;
            auto crossings = 0;

            for (int i = from + 1; i < to; ++i)
                if (audio.getSample(0, i - 1) < 0.0f && audio.getSample(0, i) >= 0.0f)
                    ++crossings;

            return crossings / (static_cast<double>(to - from) / rate);
        };

        const auto longer = djr::SampleTools::stretchTime(tone, 2.0);
        check(std::abs(longer.getNumSamples() - 2 * length) < 4096, "stretch: twice as long comes out about twice as long");
        check(std::abs(frequencyOf(longer) - 440.0) < 15.0, "stretch: and the pitch stays where it was");

        const auto up = djr::SampleTools::shiftPitch(tone, 12.0);
        check(up.getNumSamples() == length, "pitch: shifting keeps the length to the sample");
        check(std::abs(frequencyOf(up) - 880.0) < 30.0, "pitch: twelve semitones up doubles the frequency");

        const auto down = djr::SampleTools::shiftPitch(tone, -12.0);
        check(down.getNumSamples() == length && std::abs(frequencyOf(down) - 220.0) < 15.0, "pitch: twelve down halves it");
    }

    // --- Audio editor: a melody becomes notes ---------------------------------
    {
        constexpr double rate = 44100.0;
        constexpr int length = static_cast<int>(rate * 2.4);
        juce::AudioBuffer<float> melody(2, length);
        melody.clear();

        struct Heard { double from, to, hz; };
        const Heard heard[] { { 0.0, 0.4, 440.0 }, { 0.5, 0.9, 523.25 }, { 0.9, 1.3, 659.26 },
                              { 1.4, 1.7, 392.0 }, { 1.7, 2.0, 392.0 } };

        for (const auto& note : heard)
        {
            const auto first = static_cast<int>(note.from * rate);
            const auto last = static_cast<int>(note.to * rate);

            for (int i = first; i < last; ++i)
            {
                const auto t = static_cast<double>(i - first) / rate;
                // A struck tone: it begins loud and dies away - which is what makes the same pitch twice two notes.
                const auto level = 0.6f * static_cast<float>(std::exp(-t * 2.5));
                const auto phase = juce::MathConstants<double>::twoPi * note.hz * i / rate;
                const auto value = level * static_cast<float>(std::sin(phase) + 0.3 * std::sin(2.0 * phase));

                for (int channel = 0; channel < 2; ++channel)
                    melody.setSample(channel, i, value);
            }
        }

        const auto found = djr::AudioAnalysis::detectNotes(melody, length, rate);
        const int expected[] { 69, 72, 76, 67, 67 };
        auto right = found.size() == 5;

        for (size_t i = 0; i < found.size() && i < 5 && right; ++i)
            right = found[i].midi == expected[i] && std::abs(found[i].startSamples / rate - heard[i].from) < 0.05
                    && std::abs((found[i].startSamples + found[i].lengthSamples) / rate - heard[i].to) < 0.08;

        if (! right)
            for (const auto& note : found)
                std::fprintf(stderr, "  heard: midi %d from %.3f to %.3f s, velocity %.2f\n", note.midi, note.startSamples / rate,
                             (note.startSamples + note.lengthSamples) / rate, static_cast<double>(note.velocity));

        check(right, "notes: five struck notes come out as five - pitch, start and end, including the same pitch twice");

        juce::AudioBuffer<float> hiss(1, length);
        juce::Random random(3);

        for (int i = 0; i < length; ++i)
            hiss.setSample(0, i, 0.2f * (random.nextFloat() * 2.0f - 1.0f));

        check(djr::AudioAnalysis::detectNotes(hiss, length, rate).empty(), "notes: noise has no notes");
    }

    // --- Note editor: the pitch followed frame by frame, inside one note ------
    {
        constexpr double rate = 44100.0;
        const auto length = static_cast<int>(rate * 2.0);
        juce::AudioBuffer<float> sung(1, length);
        auto phase = 0.0;

        for (int i = 0; i < length; ++i)
        {
            const auto t = i / rate;
            // A3 with a vibrato of half a semitone either way, five and a half times a second.
            const auto semitones = 0.5 * std::sin(juce::MathConstants<double>::twoPi * 5.5 * t);
            phase += juce::MathConstants<double>::twoPi * 220.0 * std::pow(2.0, semitones / 12.0) / rate;
            const auto fade = juce::jmin(1.0, t / 0.02, (2.0 - t) / 0.02);
            sung.setSample(0, i, static_cast<float>(0.5 * fade * (std::sin(phase) + 0.3 * std::sin(2.0 * phase))));
        }

        const auto track = djr::AudioAnalysis::trackPitch(sung, length, rate);
        const auto spans = djr::AudioAnalysis::segmentNotes(track);
        auto lowest = 200.0f, highest = 0.0f;

        if (spans.size() == 1)
        {
            for (int f = spans[0].firstFrame + 10; f < spans[0].firstFrame + spans[0].numFrames - 10; ++f)
            {
                const auto pitch = track.pitch[static_cast<size_t>(f)];

                if (pitch >= 0.0f)
                {
                    lowest = juce::jmin(lowest, pitch);
                    highest = juce::jmax(highest, pitch);
                }
            }
        }

        if (spans.size() != 1)
            for (const auto& span : spans)
                std::fprintf(stderr, "  span: frames %d+%d, pitch %.2f\n", span.firstFrame, span.numFrames, static_cast<double>(span.pitch));

        check(spans.size() == 1 && std::abs(spans[0].pitch - 57.0f) < 0.15f && highest - lowest > 0.7f && highest - lowest < 1.3f,
              "note editor: a sung A3 with vibrato is one note, centred on A3, and its curve keeps the vibrato (spread "
                  + juce::String(highest - lowest, 2) + " semitones)");
    }

    // --- Note editor: notes read with their pitch as sung, in source samples ---
    {
        constexpr double rate = 48000.0;
        const auto length = static_cast<int>(rate * 3.0);
        juce::AudioBuffer<float> take(2, length);
        take.clear();
        // Silence, a second of A4 ten cents sharp, silence.
        const auto hertz = 440.0 * std::pow(2.0, 10.0 / 1200.0);

        for (int i = static_cast<int>(rate); i < static_cast<int>(rate * 2.0); ++i)
        {
            const auto t = (i - rate) / rate;
            const auto fade = juce::jmin(1.0, t / 0.01, (1.0 - t) / 0.01);
            const auto value = static_cast<float>(0.4 * fade * std::sin(juce::MathConstants<double>::twoPi * hertz * i / rate));
            take.setSample(0, i, value);
            take.setSample(1, i, value);
        }

        std::vector<double> told;
        const auto map = djr::analyseNotes(take, 0, length, rate, djr::NoteDetection::melodic,
                                           [&] (double done) { told.push_back(done); return true; });
        const auto rising = ! told.empty() && std::is_sorted(told.begin(), told.end()) && told.back() >= 1.0;
        check(map != nullptr && map->notes.size() == 1 && std::abs(map->notes[0].pitch - 69.1f) < 0.05f
                  && std::abs(map->notes[0].start / rate - 1.0) < 0.05 && std::abs(map->notes[0].end() / rate - 2.0) < 0.08,
              "note editor: one note, A4 ten cents sharp - the cents kept, not rounded away - from one second to two");
        check(rising, "note editor: the progress only goes forward, and ends at 1");

        const auto part = djr::analyseNotes(take, static_cast<int>(rate * 0.5), static_cast<int>(rate * 2.0), rate,
                                            djr::NoteDetection::melodic);
        check(part != nullptr && part->notes.size() == 1 && part->firstSample == static_cast<int>(rate * 0.5)
                  && std::abs(part->notes[0].start / rate - 1.0) < 0.05,
              "note editor: reading from half a second in, the note is still placed at one second of the source");

        const auto stopped = djr::analyseNotes(take, 0, length, rate, djr::NoteDetection::melodic,
                                               [] (double done) { return done < 0.3; });
        check(stopped == nullptr, "note editor: told to stop, the reading stops and hands back nothing");

        // The same, on a thread of its own, handed back on the message thread.
        auto audio = std::make_shared<const juce::AudioBuffer<float>>(take);
        std::unique_ptr<djr::NoteMap> got;
        auto called = false;
        auto job = std::make_unique<djr::NoteAnalysisJob>(audio, 0, length, rate, djr::NoteDetection::melodic,
                                                          [&] (std::unique_ptr<djr::NoteMap> result)
                                                          {
                                                              called = true;
                                                              got = std::move(result);
                                                          });
        job->start();

        for (int i = 0; i < 500 && ! called; ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(20);

        check(called && got != nullptr && got->notes.size() == 1 && job->getProgress() >= 1.0,
              "note editor: the reading runs off the message thread and its notes come back on it");

        auto late = false;
        auto quitter = std::make_unique<djr::NoteAnalysisJob>(audio, 0, length, rate, djr::NoteDetection::melodic,
                                                              [&] (std::unique_ptr<djr::NoteMap>) { late = true; });
        quitter->start();
        quitter.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(200);
        check(! late, "note editor: a reading deleted before it is done never calls back");

        // The editor: the note drawn where it sits, picked by a click, named in the inspector.
        djr::NoteEditorView editor;
        editor.setSize(1000, 576);
        editor.setNoteMap(std::make_unique<djr::NoteMap>(*map), audio);
        const auto area = editor.getNoteArea(0);
        const auto centre = area.getCentre().roundToInt();
        const auto click = [&] (juce::Point<int> at, juce::ModifierKeys mods)
        {
            const juce::MouseEvent event(juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(),
                                         mods.withFlags(juce::ModifierKeys::leftButtonModifier), 1.0f, 0, 0, 0, 0,
                                         &editor, &editor, juce::Time::getCurrentTime(), at.toFloat(), juce::Time::getCurrentTime(), 1, false);
            editor.mouseDown(event);
            editor.mouseUp(event);
        };

        check(! area.isEmpty() && editor.getNoteAt(centre) == 0 && editor.isShowing(audio),
              "note editor view: the note is on screen and found where it is drawn");
        check(std::abs(editor.getTopPitch() - 69.0f) < 20.0f && area.getY() > 0.0f && area.getBottom() < 576.0f,
              "note editor view: opened centred on the notes' pitches, not on some other octave");
        click(centre, {});
        check(editor.getSelection() == std::vector<int> { 0 } && editor.getSelectedNoteText() == "A4 +10 c",
              "note editor view: a click selects the note, and it reads A4 ten cents sharp (got "
                  + editor.getSelectedNoteText() + ")");
        check(editor.getInfoText().contains("Note: A4 +10 c") && editor.getInfoText().contains("Detection: Melodic")
                  && editor.getStatusText().startsWith("Melodic"),
              "note editor view: the info strip and the status line say how it was read and what is picked");
        click({ juce::roundToInt(area.getRight()) + 200, centre.y - 100 }, {});
        check(editor.getSelection().empty(), "note editor view: a click on nothing lets the note go");

        auto other = std::make_shared<const juce::AudioBuffer<float>>(take);
        check(! editor.isShowing(other), "note editor view: notes read from one buffer are not another's, however alike");

        // Editing: dragged, snapped, undone - and only said once the mouse is let go.
        auto editsTold = 0;
        editor.onEditsChanged = [&] { ++editsTold; };
        const auto mouse = [&] (juce::Point<int> at, juce::ModifierKeys mods)
        {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(),
                                    mods.withFlags(juce::ModifierKeys::leftButtonModifier), 1.0f, 0, 0, 0, 0,
                                    &editor, &editor, juce::Time::getCurrentTime(), at.toFloat(), juce::Time::getCurrentTime(), 1, false);
        };
        const auto dragBy = [&] (int pixelsUp, juce::ModifierKeys mods, bool letGo)
        {
            const auto from = editor.getNoteArea(0).getCentre().roundToInt();
            editor.mouseDown(mouse(from, mods));
            editor.mouseDrag(mouse(from.translated(0, -pixelsUp / 2), mods));
            editor.mouseDrag(mouse(from.translated(0, -pixelsUp), mods));

            if (letGo)
                editor.mouseUp(mouse(from.translated(0, -pixelsUp), mods));
        };
        const auto shown = [&] { return editor.getShownPitch(0); };

        click(centre, {});
        check(editsTold == 0 && editor.getEdits().size() == 1 && editor.getEdits()[0].isNeutral(),
              "note edit: a click on a note selects it and changes nothing");

        editor.setSnap(djr::NoteEditorView::Snap::chromatic);
        dragBy(40, {}, false);
        check(editsTold == 0 && std::abs(shown() - 71.0f) < 0.001f,
              "note edit: dragged two lanes up with Chromatic snap, A4 +10 c lands on B4 exactly - and nothing is said while the mouse is held (got "
                  + juce::String(shown(), 3) + ")");
        editor.mouseUp(mouse(editor.getNoteArea(0).getCentre().roundToInt(), {}));
        check(editsTold == 1 && editor.canUndo() && editor.getSelectedNoteText() == "B4 " + djr::NoteEditorView::centsText(71.0f),
              "note edit: let go, the edit is made once, as a step that can be undone");

        editor.setSnap(djr::NoteEditorView::Snap::off);
        dragBy(10, {}, true);
        check(std::abs(shown() - 71.5f) < 0.001f, "note edit: with snap off it moves freely, half a lane is half a semitone");
        editor.setSnap(djr::NoteEditorView::Snap::chromatic);
        dragBy(-6, juce::ModifierKeys::altModifier, true);
        check(std::abs(shown() - 71.2f) < 0.001f, "note edit: Alt moves freely whatever the snap");

        editor.setSnap(djr::NoteEditorView::Snap::scale);
        editor.setKey(9, true);
        check(std::abs(editor.snappedShift(72.0f, 1.4, false) - 2.0) < 1.0e-6 && std::abs(editor.snappedShift(72.0f, 0.4, false)) < 1.0e-6
                  && std::abs(editor.snappedShift(72.0f, 1.0, true) - 1.0) < 1.0e-6,
              "note edit: Scale snap in A minor goes past C# to D, stays on C for a small drag, and free is free");

        editor.mouseDoubleClick(mouse(editor.getNoteArea(0).getCentre().roundToInt(), {}));
        check(std::abs(shown() - 71.0f) < 0.001f && editsTold == 4, "note edit: a double-click snaps the note onto its nearest semitone");

        editor.undo();
        check(std::abs(shown() - 71.2f) < 0.001f && editor.canRedo() && editsTold == 5, "note edit: undo puts the last edit back");
        editor.redo();
        check(std::abs(shown() - 71.0f) < 0.001f && editsTold == 6, "note edit: and redo makes it again");

        editor.keyPressed(juce::KeyPress(juce::KeyPress::upKey));
        check(std::abs(shown() - 72.0f) < 0.001f, "note edit: the up arrow moves the selected note a semitone");
        editor.keyPressed(juce::KeyPress('z', juce::ModifierKeys::ctrlModifier, 0));
        check(std::abs(shown() - 71.0f) < 0.001f, "note edit: Ctrl+Z undoes it");

        dragBy(40, {}, false);
        editor.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
        editor.mouseUp(mouse(editor.getNoteArea(0).getCentre().roundToInt(), {}));
        check(std::abs(shown() - 71.0f) < 0.001f && editsTold == 8, "note edit: Escape during a drag puts the note back, and makes no edit");

        editor.resetNotes({ 0 });
        check(editor.getEdits()[0].isNeutral() && editor.getSelectedNoteText() == "A4 +10 c",
              "note edit: reset puts it back as it was sung");

        std::vector<djr::NoteEdit> restored(1);
        restored[0].pitchShift = -1.0;
        const auto editsToldBefore = editsTold;
        editor.setEdits(restored);
        check(std::abs(shown() - 68.1f) < 0.001f && ! editor.canUndo() && editsTold == editsToldBefore,
              "note edit: edits put back from a session show, with nothing to undo and nothing said");

        // The question at closing: Keep editable unless told otherwise.
        djr::NoteKeepPrompt prompt({ "Vocal", "Bass" });
        check(prompt.getNumRows() == 2 && prompt.getChoice(0) == djr::NoteKeepChoice::keepEditable
                  && prompt.getChoice(1) == djr::NoteKeepChoice::keepEditable && ! prompt.shouldRemember(),
              "note keep prompt: each track starts on Keep editable, nothing remembered");
        prompt.setChoice(1, djr::NoteKeepChoice::applyEdits);
        prompt.setRemember(true);
        check(prompt.getChoice(0) == djr::NoteKeepChoice::keepEditable && prompt.getChoice(1) == djr::NoteKeepChoice::applyEdits
                  && prompt.shouldRemember(),
              "note keep prompt: an answer per track, and Remember");

        // Time: moved, stretched, split and joined.
        editor.setEdits(std::vector<djr::NoteEdit>(1));
        editor.setSelection({ 0 });
        editor.setSnap(djr::NoteEditorView::Snap::chromatic);
        const auto dragAcross = [&] (juce::Point<int> from, int dx, int dy, juce::ModifierKeys mods)
        {
            editor.mouseDown(mouse(from, mods));
            editor.mouseDrag(mouse(from.translated(dx / 2, dy / 2), mods));
            editor.mouseDrag(mouse(from.translated(dx, dy), mods));
            editor.mouseUp(mouse(from.translated(dx, dy), mods));
        };
        const auto middleOf = [&] { return editor.getNoteArea(0).getCentre().roundToInt(); };

        auto leftBefore = editor.getNoteArea(0).getX();
        auto toldBeforeTime = editsTold;
        dragAcross(middleOf(), 40, 6, {});
        check(std::abs(editor.getNoteArea(0).getX() - leftBefore - 40.0f) <= 1.0f && editor.getEdits()[0].pitchShift == 0.0
                  && editsTold == toldBeforeTime + 1,
              "note time: a mostly sideways drag with the Main tool moves the note in time and leaves its pitch");

        editor.setTool(djr::NoteEditorView::Tool::timing);
        leftBefore = editor.getNoteArea(0).getX();
        dragAcross(middleOf(), 6, 40, {});
        check(std::abs(shown() - 69.1f) < 0.001f && std::abs(editor.getNoteArea(0).getX() - leftBefore - 6.0f) <= 1.0f,
              "note time: the Timing tool only ever moves time, however the drag goes");

        editor.setTempoSource([] { return 120.0; });
        editor.setGrid(0.25);
        dragAcross(middleOf(), 30, 0, {});
        const auto onGrid = std::fmod(editor.getPlacedStart(0), 6000.0);
        check(onGrid < 1.0 || onGrid > 5999.0, "note time: with a 1/16 grid at 120 BPM the note's start lands on an eighth of a second (off by "
                                                   + juce::String(onGrid, 1) + " samples)");
        leftBefore = editor.getNoteArea(0).getX();
        dragAcross(middleOf(), 17, 0, juce::ModifierKeys::altModifier);
        check(std::abs(editor.getNoteArea(0).getX() - leftBefore - 17.0f) <= 1.0f, "note time: Alt moves it off the grid");

        editor.setGrid(0.0);

        const auto startBefore = editor.getPlacedStart(0);
        const auto endGrip = juce::Point<int>(juce::roundToInt(editor.getNoteArea(0).getRight()) - 2, middleOf().y);
        dragAcross(endGrip, 40, 0, {});
        check(editor.getEdits()[0].stretch > 1.15 && std::abs(editor.getPlacedStart(0) - startBefore) < 1.0,
              "note time: its end dragged out makes it longer, its start where it was (stretch "
                  + juce::String(editor.getEdits()[0].stretch, 2) + ")");

        editor.moveNotes({ 0 }, -10.0 * rate);
        check(std::abs(editor.getPlacedStart(0)) < 1.0, "note time: moved far back, it stops at the start of what was read");

        editor.setTool(djr::NoteEditorView::Tool::separation);
        const auto wholeStart = editor.getPlacedStart(0);
        const auto wholeEnd = editor.getPlacedEnd(0);
        click(middleOf(), {});
        const auto parts = editor.getNoteMap()->notes.size();
        check(parts == 2 && editor.getEdits().size() == 2 && std::abs(editor.getShownPitch(0) - 69.1f) < 0.05f
                  && std::abs(editor.getShownPitch(1) - 69.1f) < 0.05f && std::abs(editor.getPlacedEnd(0) - editor.getPlacedStart(1)) < 1.5
                  && std::abs(editor.getPlacedStart(0) - wholeStart) < 1.0 && std::abs(editor.getPlacedEnd(1) - wholeEnd) < 1.5,
              "note separation: a click splits the note where it was clicked, the two halves where the whole was, at its pitch");

        if (parts == 2)
        {
            const auto boundary = juce::Point<int>(juce::roundToInt(editor.getNoteArea(1).getX()), middleOf().y);
            editor.mouseDown(mouse(boundary, {}));
            editor.mouseUp(mouse(boundary, {}));
            check(editor.getNoteMap()->notes.size() == 2, "note separation: a click on the boundary itself does not split again");
            editor.mouseDoubleClick(mouse(boundary, {}));
            check(editor.getNoteMap()->notes.size() == 1 && std::abs(editor.getPlacedStart(0) - wholeStart) < 1.0
                      && std::abs(editor.getPlacedEnd(0) - wholeEnd) < 2.0,
                  "note separation: a double-click on the boundary joins the two again, where the whole was");
            editor.undo();
            check(editor.getNoteMap()->notes.size() == 2 && editor.getEdits().size() == 2, "note separation: undo brings the split back");
            editor.undo();
            check(editor.getNoteMap()->notes.size() == 1 && std::abs(editor.getPlacedEnd(0) - wholeEnd) < 1.0,
                  "note separation: and undo again takes it away");
        }

        // The pitch tool and the inspector.
        editor.setTool(djr::NoteEditorView::Tool::pitch);
        editor.setSelection({ 0 });
        const auto toldBeforePitchTool = editsTold;
        dragAcross(middleOf(), 0, -50, {});
        check(std::abs(editor.getEdits()[0].modulation - 1.5) < 1.0e-6 && editsTold == toldBeforePitchTool + 1
                  && std::abs(shown() - 69.1f) < 0.001f,
              "pitch tool: dragged up fifty pixels, the note keeps half as much wobble again, its centre where it was");
        dragAcross(middleOf(), 0, 150, juce::ModifierKeys::altModifier);
        check(std::abs(editor.getEdits()[0].drift) < 1.0e-6 && std::abs(editor.getEdits()[0].modulation - 1.5) < 1.0e-6,
              "pitch tool: Alt drags its drift instead, down to nothing and no further");
        editor.mouseDoubleClick(mouse(middleOf(), {}));
        check(std::abs(editor.getEdits()[0].modulation) < 1.0e-6 && std::abs(editor.getEdits()[0].drift) < 1.0e-6,
              "pitch tool: a double-click straightens the note");

        check(! editor.getParameterBar(0).isEmpty() && ! editor.getParameterBar(2).isEmpty(),
              "inspector: the pitch rows are there to change");
        click(editor.getParameterReset(1).getCentre(), {});
        check(std::abs(editor.getEdits()[0].modulation - 1.0) < 1.0e-6 && std::abs(editor.getEdits()[0].drift) < 1.0e-6,
              "inspector: a row's reset puts that one back as sung, and only that one");
        const auto centreBar = editor.getParameterBar(0);
        click(centreBar.getCentre(), {});
        check(std::abs(shown() - 69.0f) < 0.001f, "inspector: Pitch center set in the middle puts the note on its semitone (got "
                                                      + juce::String(shown(), 3) + ")");
        click({ centreBar.getX() + centreBar.getWidth() * 3 / 4, centreBar.getCentreY() }, {});
        check(std::abs(shown() - 69.25f) < 0.011f, "inspector: three quarters along is 25 cents sharp (got " + juce::String(shown(), 3) + ")");
        click(editor.getParameterReset(0).getCentre(), {});
        check(std::abs(shown() - 69.1f) < 0.001f, "inspector: and its reset puts the pitch back as sung");
        editor.setParameter(1, 0.4);
        check(std::abs(editor.getEdits()[0].modulation - 0.4) < 1.0e-6 && editor.canUndo(), "inspector: a value set is a step");
        editor.mouseDoubleClick(mouse(editor.getParameterBar(1).getCentre(), {}));
        check(std::abs(editor.getEdits()[0].modulation - 1.0) < 1.0e-6, "inspector: a double-click on a row resets it");

        editor.setTool(djr::NoteEditorView::Tool::main);
    }

    // --- Note editor: the Amplitude tool, and the macros ----------------------
    {
        constexpr double rate = 48000.0;
        const auto makeMap = [&]
        {
            auto map = std::make_unique<djr::NoteMap>();
            map->sampleRate = rate;
            map->numSamples = static_cast<int>(rate * 4.0);
            map->key.tonic = 9;
            map->key.minor = true;
            // A4 30 cents sharp at half level, A#4 60 cents sharp at full, a
            // drum hit at a quarter: each a little after a sixteenth at 120 BPM.
            const struct { double start; float pitch, level; } made[] { { 0.26, 69.3f, 0.5f }, { 0.52, 72.6f, 1.0f }, { 1.01, -1.0f, 0.25f } };

            for (const auto& one : made)
            {
                djr::NoteMap::Note note;
                note.start = one.start * rate;
                note.length = 0.2 * rate;
                note.pitch = one.pitch;
                note.level = one.level;
                map->notes.push_back(note);
            }

            return map;
        };

        djr::NoteEditorView editor;
        editor.setSize(1000, 576);
        editor.setNoteMap(makeMap(), nullptr);
        editor.setTempoSource([] { return 120.0; });
        editor.resized();
        auto told = 0;
        editor.onEditsChanged = [&] { ++told; };
        const auto edit = [&] (int i) { return editor.getEdits()[static_cast<size_t>(i)]; };
        const auto mouse = [&] (juce::Point<int> at, juce::ModifierKeys mods)
        {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(),
                                    mods.withFlags(juce::ModifierKeys::leftButtonModifier), 1.0f, 0, 0, 0, 0,
                                    &editor, &editor, juce::Time::getCurrentTime(), at.toFloat(), juce::Time::getCurrentTime(), 1, false);
        };
        const auto middleOf = [&] (int i) { return editor.getNoteArea(i).getCentre().roundToInt(); };
        const auto dragUp = [&] (int i, int pixels)
        {
            const auto from = middleOf(i);
            editor.mouseDown(mouse(from, {}));
            editor.mouseDrag(mouse(from.translated(0, -pixels / 2), {}));
            editor.mouseDrag(mouse(from.translated(0, -pixels), {}));
            editor.mouseUp(mouse(from.translated(0, -pixels), {}));
        };
        const auto buttonEnabled = [&] (const juce::String& name)
        {
            for (auto* child : editor.getChildren())
                if (child->getName() == name)
                    return child->isEnabled();

            return false;
        };

        check(buttonEnabled("Amplitude tool") && buttonEnabled("Timing tool") && buttonEnabled("Note separation tool")
                  && buttonEnabled("Correct pitch") && buttonEnabled("Quantize time") && buttonEnabled("Leveling")
                  && ! buttonEnabled("Formant tool") && ! buttonEnabled("Sibilant tool"),
              "note editor: the Amplitude, Timing and Separation tools and the three macros can be clicked; Formant and Sibilant not yet");

        // The Amplitude tool.
        editor.setTool(djr::NoteEditorView::Tool::amplitude);
        const auto heightBefore = editor.getNoteArea(0).getHeight();
        dragUp(0, 30);
        check(std::abs(edit(0).gain - 3.0) < 1.0e-6 && told == 1 && edit(0).pitchShift == 0.0 && edit(0).timeShift == 0.0,
              "amplitude tool: dragged up thirty pixels, the note is 3 dB louder and nothing else, said once");
        check(editor.getNoteArea(0).getHeight() > heightBefore, "amplitude tool: and drawn thicker");
        dragUp(2, -400);
        check(std::abs(edit(2).gain - djr::NoteEditorView::quietestGain) < 1.0e-6,
              "amplitude tool: a drum hit too, down only as far as the quietest a note can be made");
        editor.mouseDoubleClick(mouse(middleOf(1), {}));
        check(edit(1).muted && edit(1).gain == 0.0, "amplitude tool: a double-click mutes the note");
        editor.mouseDoubleClick(mouse(middleOf(1), {}));
        check(! edit(1).muted, "amplitude tool: and another brings it back");
        editor.undo();
        check(edit(1).muted, "amplitude tool: muting is a step undo takes back one at a time");

        // The inspector's Amplitude row.
        editor.setSelection({ 0 });
        const auto amplitudeBar = editor.getParameterBar(djr::NoteEditorView::amplitudeRow);
        check(! amplitudeBar.isEmpty(), "inspector: the Amplitude row is there");
        editor.mouseDown(mouse({ amplitudeBar.getX() + amplitudeBar.getWidth() * 3 / 4, amplitudeBar.getCentreY() }, {}));
        editor.mouseUp(mouse({ amplitudeBar.getX() + amplitudeBar.getWidth() * 3 / 4, amplitudeBar.getCentreY() }, {}));
        check(std::abs(edit(0).gain - 6.0) < 0.15, "inspector: three quarters along the Amplitude bar is +6 dB (got " + juce::String(edit(0).gain, 2) + ")");
        editor.setSelection({ 1 });
        editor.mouseDown(mouse(editor.getParameterReset(djr::NoteEditorView::amplitudeRow).getCentre(), {}));
        check(! edit(1).muted && edit(1).gain == 0.0, "inspector: the Amplitude reset unmutes it and takes its gain back to as sung");
        editor.setSelection({ 2 });
        editor.setParameter(djr::NoteEditorView::amplitudeRow, -4.0);
        check(std::abs(edit(2).gain + 4.0) < 1.0e-6, "inspector: a drum hit's amplitude can be set too");

        // Correct pitch.
        editor.setNoteMap(makeMap(), nullptr);
        told = 0;
        check(editor.macroNotes().size() == 3, "macros: with nothing selected they work on every note");
        editor.correctPitch(editor.macroNotes(), 1.0, 0.5, false);
        check(std::abs(editor.getShownPitch(0) - 69.0f) < 1.0e-4f && std::abs(editor.getShownPitch(1) - 73.0f) < 1.0e-4f
                  && std::abs(edit(0).drift - 0.5) < 1.0e-6 && std::abs(edit(0).modulation - 1.0) < 1.0e-6 && edit(2).isNeutral()
                  && told == 1 && editor.canUndo(),
              "correct pitch: 100 % puts each note on its nearest semitone, half its drift gone, its vibrato kept, the hit untouched - one step");
        editor.undo();
        editor.correctPitch(editor.macroNotes(), 1.0, 0.0, true);
        check(std::abs(editor.getShownPitch(1) - 72.0f) < 1.0e-4f && std::abs(edit(1).drift - 1.0) < 1.0e-6,
              "correct pitch: onto the scale, A#4 60 cents sharp goes to C5 - the nearest note of A minor - not B4 or C#5");
        editor.undo();
        editor.correctPitch({ 0 }, 0.5, 0.0, false);
        check(std::abs(editor.getShownPitch(0) - 69.15f) < 1.0e-4f && edit(1).isNeutral(),
              "correct pitch: 50 % takes it half the way, and only the notes asked for");
        editor.undo();

        // Quantize time.
        editor.quantizeTime(editor.macroNotes(), 0.25, 1.0);
        check(std::abs(editor.getPlacedStart(0) - 12000.0) < 1.0 && std::abs(editor.getPlacedStart(1) - 24000.0) < 1.0
                  && std::abs(editor.getPlacedStart(2) - 48000.0) < 1.0 && std::abs(edit(0).stretch - 1.0) < 1.0e-9,
              "quantize time: 100 % starts each note on the nearest sixteenth at 120 BPM, its length kept");
        editor.undo();
        editor.quantizeTime(editor.macroNotes(), 0.25, 0.5);
        check(std::abs(editor.getPlacedStart(0) - 12240.0) < 1.0, "quantize time: 50 % moves it half the way");
        editor.undo();

        // Leveling.
        const auto heardDb = [&] (int i)
        {
            return juce::Decibels::gainToDecibels(static_cast<double>(editor.getNoteMap()->notes[static_cast<size_t>(i)].level)) + edit(i).gain;
        };
        editor.levelNotes(editor.macroNotes(), 1.0, 1.0);
        check(std::abs(heardDb(0) - heardDb(1)) < 0.01 && std::abs(heardDb(1) - heardDb(2)) < 0.01 && std::abs(edit(0).gain) < 0.01
                  && edit(0).pitchShift == 0.0 && edit(0).timeShift == 0.0,
              "leveling: 100 % both ways makes every note as loud as their average, pitch and time untouched");
        editor.undo();
        editor.levelNotes(editor.macroNotes(), 0.5, 0.0);
        check(std::abs(edit(1).gain + 3.01) < 0.02 && std::abs(edit(2).gain) < 1.0e-6,
              "leveling: loud notes 50 %, quiet ones 0 %: the loud one comes half way down, the quiet one stays (got "
                  + juce::String(edit(1).gain, 2) + " dB)");
        editor.undo();
        editor.toggleMute({ 1 });
        editor.levelNotes(editor.macroNotes(), 1.0, 1.0);
        check(std::abs(heardDb(0) - heardDb(2)) < 0.01 && std::abs(edit(1).gain) < 1.0e-6,
              "leveling: a muted note is left out of the average and left alone");
        editor.undo();
        editor.undo();

        // Through their cards.
        editor.showMacro(djr::NoteEditorView::Macro::correctPitch);
        auto* card = editor.getMacroCard();
        check(card != nullptr && card->getNumSliders() == 2 && std::abs(card->getValue(0) - 0.7) < 1.0e-9 && card->isToScale(),
              "macro card: Correct pitch opens at 70 % center, toward the scale of the key");

        if (card != nullptr)
        {
            card->setValue(0, 1.0);
            card->setValue(1, 0.0);
            card->setToScale(false);
            const auto steps = told;
            card->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
            check(editor.getMacroCard() == nullptr && std::abs(editor.getShownPitch(1) - 73.0f) < 1.0e-4f && told == steps + 1,
                  "macro card: Apply runs it with what was set, and the card goes");
        }

        editor.showMacro(djr::NoteEditorView::Macro::correctPitch);
        card = editor.getMacroCard();
        check(card != nullptr && std::abs(card->getValue(0) - 1.0) < 1.0e-9 && ! card->isToScale(),
              "macro card: opened again, it remembers what was set last");

        if (card != nullptr)
        {
            const auto steps = told;
            card->setValue(0, 0.2);
            card->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
            check(editor.getMacroCard() == nullptr && told == steps, "macro card: Escape closes it with nothing changed");
        }

        editor.setSelection({ 0 });
        editor.showMacro(djr::NoteEditorView::Macro::quantizeTime);
        card = editor.getMacroCard();

        if (card != nullptr)
        {
            card->setGridBeats(0.25);
            const auto bar = card->getSliderBar(0);
            const auto end = juce::Point<float>(static_cast<float>(bar.getRight() - 1), static_cast<float>(bar.getCentreY()));
            card->mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), end,
                                             juce::ModifierKeys::leftButtonModifier, 1.0f, 0, 0, 0, 0, card, card, juce::Time::getCurrentTime(),
                                             end, juce::Time::getCurrentTime(), 1, false));
            card->mouseUp(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), end,
                                           juce::ModifierKeys::leftButtonModifier, 1.0f, 0, 0, 0, 0, card, card, juce::Time::getCurrentTime(),
                                           end, juce::Time::getCurrentTime(), 1, false));
            check(std::abs(card->getValue(0) - 1.0) < 1.0e-9, "macro card: a press at the end of a slider sets it to 100 %");
            card->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
            check(std::abs(editor.getPlacedStart(0) - 12000.0) < 1.0 && std::abs(editor.getPlacedStart(1) - 24960.0) < 1.0,
                  "macro card: Quantize time on the selected note only");
        }
        else
        {
            check(false, "macro card: Quantize time opens");
        }

        editor.showMacro(djr::NoteEditorView::Macro::leveling);
        check(editor.getMacroCard() != nullptr && editor.getMacroCard()->getNumSliders() == 2, "macro card: Leveling has its two sliders");
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    }

    // --- Note editor: a drum part read as hits, no pitch ----------------------
    {
        constexpr double rate = 44100.0;
        const auto length = static_cast<int>(rate * 2.2);
        juce::AudioBuffer<float> loop(1, length);
        loop.clear();
        juce::Random random(11);
        const double hits[] { 0.25, 0.9, 1.6 };

        for (const auto at : hits)
        {
            const auto first = static_cast<int>(at * rate);

            for (int i = 0; i < static_cast<int>(rate * 0.12); ++i)
                loop.setSample(0, first + i, 0.8f * std::exp(-static_cast<float>(i) / static_cast<float>(rate * 0.02))
                                                 * (random.nextFloat() * 2.0f - 1.0f));
        }

        const auto map = djr::analyseNotes(loop, 0, length, rate, djr::NoteDetection::percussive);
        auto right = map != nullptr && map->notes.size() == 3;

        for (size_t i = 0; right && i < 3; ++i)
            right = ! map->notes[i].isPitched() && std::abs(map->notes[i].start / rate - hits[i]) < 0.03
                    && map->notes[i].end() / rate < hits[i] + 0.3;

        if (! right && map != nullptr)
            for (const auto& note : map->notes)
                std::fprintf(stderr, "  hit: %.3f to %.3f s, level %.2f\n", note.start / rate, note.end() / rate,
                             static_cast<double>(note.level));

        check(right, "note editor: three drum hits read as three hits, where they strike, each ending as it dies away");
    }

    // --- Note editor: a note moved, the rest of the audio left alone ----------
    {
        constexpr double rate = 44100.0;
        const auto length = static_cast<int>(rate * 4.0);

        // Two sung notes with silence around them: A3 from 0.5 to 1.5 s, C4
        // from 2.0 to 3.2 s, the second with a vibrato of a third of a semitone.
        const auto sing = [&] (bool vibrato)
        {
            juce::AudioBuffer<float> voice(2, length);
            voice.clear();
            const struct { double from, to, midi, wobble; } notes[] { { 0.5, 1.5, 57.0, 0.0 }, { 2.0, 3.2, 60.0, vibrato ? 0.35 : 0.0 } };

            for (const auto& note : notes)
            {
                auto phase = 0.0;

                for (int i = static_cast<int>(note.from * rate); i < static_cast<int>(note.to * rate); ++i)
                {
                    const auto t = i / rate - note.from;
                    const auto midi = note.midi + note.wobble * std::sin(juce::MathConstants<double>::twoPi * 5.5 * t);
                    phase += juce::MathConstants<double>::twoPi * 440.0 * std::pow(2.0, (midi - 69.0) / 12.0) / rate;
                    const auto fade = juce::jmin(1.0, t / 0.02, (note.to - note.from - t) / 0.02);
                    const auto value = static_cast<float>(0.3 * fade * (std::sin(phase) + 0.5 * std::sin(2.0 * phase) + 0.25 * std::sin(3.0 * phase)));
                    voice.setSample(0, i, value);
                    voice.setSample(1, i, value * 0.8f);
                }
            }

            return voice;
        };

        const auto voice = sing(true);
        const auto map = djr::analyseNotes(voice, 0, length, rate, djr::NoteDetection::melodic);
        check(map != nullptr && map->notes.size() == 2, "note render: the two sung notes are read as two");

        if (map != nullptr && map->notes.size() == 2)
        {
            const auto heardIn = [&] (const juce::AudioBuffer<float>& audio)
            {
                const auto heard = djr::analyseNotes(audio, 0, length, rate, djr::NoteDetection::melodic);
                return heard != nullptr ? heard->notes : std::vector<djr::NoteMap::Note> {};
            };

            const auto rms = [&] (const juce::AudioBuffer<float>& audio, double from, double to)
            {
                return audio.getRMSLevel(0, static_cast<int>(from * rate), static_cast<int>((to - from) * rate));
            };

            const auto identical = [&] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, double from, double to)
            {
                for (int channel = 0; channel < 2; ++channel)
                    for (int i = static_cast<int>(from * rate); i < static_cast<int>(to * rate); ++i)
                        if (std::abs(a.getSample(channel, i) - b.getSample(channel, i)) > 1.0e-7f)
                            return false;

                return true;
            };

            // Nothing asked: the source, untouched.
            const auto same = djr::NoteRender::render(voice, *map, std::vector<djr::NoteEdit>(2));
            check(same.getNumSamples() == length && identical(same, voice, 0.0, 4.0),
                  "note render: with no note changed, the audio comes back exactly as it was");

            // The first note up two semitones.
            std::vector<djr::NoteEdit> up(2);
            up[0].pitchShift = 2.0;
            const auto raised = djr::NoteRender::render(voice, *map, up);
            const auto raisedNotes = heardIn(raised);
            const auto levelChange = juce::Decibels::gainToDecibels(rms(raised, 0.7, 1.3) / rms(voice, 0.7, 1.3));
            check(raisedNotes.size() == 2 && std::abs(raisedNotes[0].pitch - 59.0f) < 0.1f
                      && std::abs(raisedNotes[1].pitch - map->notes[1].pitch) < 0.05f,
                  "note render: A3 moved up two semitones is heard as B3, and the other note stays where it was (heard "
                      + (raisedNotes.empty() ? juce::String("nothing") : juce::String(raisedNotes[0].pitch, 2)) + ")");
            check(raisedNotes.size() == 2 && std::abs(raisedNotes[0].length - map->notes[0].length) < 0.05 * rate
                      && std::abs(raisedNotes[0].start - map->notes[0].start) < 0.03 * rate,
                  "note render: the moved note keeps its place and its length");
            check(std::abs(levelChange) < 1.5f, "note render: and its loudness (" + juce::String(levelChange, 2) + " dB)");
            check(identical(raised, voice, 0.0, 0.4) && identical(raised, voice, 1.6, 4.0),
                  "note render: the audio away from the moved note is the source, sample for sample");

            // The second down three, its vibrato carried along.
            std::vector<djr::NoteEdit> down(2);
            down[1].pitchShift = -3.0;
            const auto lowered = djr::NoteRender::render(voice, *map, down);
            const auto loweredMap = djr::analyseNotes(lowered, 0, length, rate, djr::NoteDetection::melodic);
            auto spread = 0.0f;

            if (loweredMap != nullptr && loweredMap->notes.size() == 2)
            {
                const auto& note = loweredMap->notes[1];
                auto lowest = 200.0f, highest = 0.0f;

                for (int f = note.firstFrame + 15; f < note.firstFrame + note.numFrames - 15; ++f)
                {
                    const auto pitch = loweredMap->track.pitch[static_cast<size_t>(f)];

                    if (pitch >= 0.0f)
                    {
                        lowest = juce::jmin(lowest, pitch);
                        highest = juce::jmax(highest, pitch);
                    }
                }

                spread = highest - lowest;
            }

            check(loweredMap != nullptr && loweredMap->notes.size() == 2 && std::abs(loweredMap->notes[1].pitch - 57.0f) < 0.15f
                      && spread > 0.45f && spread < 0.95f,
                  "note render: C4 moved down three semitones is heard as A3, its vibrato still in it (spread "
                      + juce::String(spread, 2) + ")");
            check(identical(lowered, voice, 0.0, 1.9), "note render: and the first note is untouched");

            // Time: a note moved, one stretched, one moved and raised at once.
            std::vector<djr::NoteEdit> later(2);
            later[0].timeShift = std::round(0.2 * rate);
            const auto moved = djr::NoteRender::render(voice, *map, later);
            const auto movedNotes = heardIn(moved);
            const auto movedLevel = juce::Decibels::gainToDecibels(rms(moved, 0.9, 1.5) / rms(voice, 0.7, 1.3));
            check(movedNotes.size() == 2 && std::abs(movedNotes[0].start - map->notes[0].start - 0.2 * rate) < 0.03 * rate
                      && std::abs(movedNotes[0].length - map->notes[0].length) < 0.05 * rate
                      && std::abs(movedNotes[0].pitch - map->notes[0].pitch) < 0.1f
                      && std::abs(movedNotes[1].start - map->notes[1].start) < 0.02 * rate,
                  "note render: the first note moved 0.2 s later is heard there, as long and at its pitch, and the second where it was (heard at "
                      + (movedNotes.empty() ? juce::String("nothing") : juce::String(movedNotes[0].start / rate, 3)) + " s)");
            check(std::abs(movedLevel) < 1.5f, "note render: and as loud (" + juce::String(movedLevel, 2) + " dB)");
            check(identical(moved, voice, 0.0, 0.4) && identical(moved, voice, 2.1, 4.0),
                  "note render: before it, and past the gap it moved into, the source sample for sample");

            std::vector<djr::NoteEdit> longer(2);
            longer[1].stretch = 1.25;
            const auto stretched = djr::NoteRender::render(voice, *map, longer);
            const auto stretchedNotes = heardIn(stretched);
            check(stretchedNotes.size() == 2 && std::abs(stretchedNotes[1].length - map->notes[1].length * 1.25) < 0.06 * rate
                      && std::abs(stretchedNotes[1].pitch - map->notes[1].pitch) < 0.15f
                      && std::abs(stretchedNotes[1].start - map->notes[1].start) < 0.02 * rate,
                  "note render: the second note made a quarter longer is heard that long, from where it started, at its pitch (heard "
                      + (stretchedNotes.size() < 2 ? juce::String("-") : juce::String(stretchedNotes[1].length / rate, 3)) + " s)");
            check(identical(stretched, voice, 0.0, 1.9), "note render: and the first note is untouched");

            // The vibrato flattened, and widened, on the curve and in the sound.
            const auto spreadOf = [] (const std::vector<float>& pitches, size_t trim)
            {
                auto lowest = 200.0f, highest = 0.0f;

                for (size_t f = trim; f + trim < pitches.size(); ++f)
                {
                    if (pitches[f] >= 0.0f)
                    {
                        lowest = juce::jmin(lowest, pitches[f]);
                        highest = juce::jmax(highest, pitches[f]);
                    }
                }

                return highest - lowest;
            };
            const auto trackOf = [] (const djr::NoteMap& heard, int index)
            {
                const auto& note = heard.notes[static_cast<size_t>(index)];
                return std::vector<float>(heard.track.pitch.begin() + note.firstFrame, heard.track.pitch.begin() + note.firstFrame + note.numFrames);
            };

            djr::NoteEdit flat, wide;
            flat.modulation = 0.0;
            wide.modulation = 2.0;
            const auto sungSpread = spreadOf(trackOf(*map, 1), 15);
            const auto asSung = djr::NoteRender::pitchCurve(*map, 1, {});
            const auto flatSpread = spreadOf(djr::NoteRender::pitchCurve(*map, 1, flat), 15);
            const auto wideSpread = spreadOf(djr::NoteRender::pitchCurve(*map, 1, wide), 15);
            check(asSung.size() == trackOf(*map, 1).size() && std::abs(spreadOf(asSung, 15) - sungSpread) < 1.0e-4,
                  "pitch curve: with nothing changed it is the pitch as sung");
            check(flatSpread < 0.15f && wideSpread > sungSpread * 1.6f && wideSpread < sungSpread * 2.4f,
                  "pitch curve: modulation 0 flattens the vibrato, 200 % doubles it (spread " + juce::String(sungSpread, 2) + " -> "
                      + juce::String(flatSpread, 2) + " / " + juce::String(wideSpread, 2) + ")");

            std::vector<djr::NoteEdit> straight(2);
            straight[1].modulation = 0.0;
            const auto straightened = djr::NoteRender::render(voice, *map, straight);
            const auto straightMap = djr::analyseNotes(straightened, 0, length, rate, djr::NoteDetection::melodic);
            const auto straightSpread = straightMap != nullptr && straightMap->notes.size() == 2 ? spreadOf(trackOf(*straightMap, 1), 15) : 9.0f;
            check(straightMap != nullptr && straightMap->notes.size() == 2 && straightSpread < sungSpread * 0.4f
                      && std::abs(straightMap->notes[1].pitch - map->notes[1].pitch) < 0.1f,
                  "note render: the vibrato flattened is heard nearly flat, on the same note (spread " + juce::String(sungSpread, 2) + " -> "
                      + juce::String(straightSpread, 2) + ")");
            check(identical(straightened, voice, 0.0, 1.9), "note render: and the first note is untouched");

            // Kept with a session, and read back.
            djr::NoteSession saved;
            saved.map = std::make_shared<const djr::NoteMap>(*map);
            saved.edits = straight;
            saved.edits[1].drift = 0.5;
            djr::NoteSession back;
            back.restoreFromXml(*saved.toXml());
            check(back.savedNoteEdits.size() == 2 && std::abs(back.savedNoteEdits[1].modulation) < 1.0e-6
                      && std::abs(back.savedNoteEdits[1].drift - 0.5) < 1.0e-6 && back.savedNoteEdits[0].isNeutral(),
                  "note session: modulation and drift are saved with the notes");

            std::vector<djr::NoteEdit> both(2);
            both[0].pitchShift = 2.0;
            both[0].timeShift = std::round(-0.1 * rate);
            const auto bothNotes = heardIn(djr::NoteRender::render(voice, *map, both));
            check(bothNotes.size() == 2 && std::abs(bothNotes[0].start - map->notes[0].start + 0.1 * rate) < 0.03 * rate
                      && std::abs(bothNotes[0].pitch - 59.0f) < 0.1f,
                  "note render: moved earlier and raised at once, the note is heard earlier, as B3");

            // A note that wanders up most of a semitone as it is held: drift 0 holds it level.
            juce::AudioBuffer<float> glide(1, length);
            glide.clear();
            auto glidePhase = 0.0;

            for (int i = static_cast<int>(0.5 * rate); i < static_cast<int>(1.5 * rate); ++i)
            {
                const auto t = i / rate - 0.5;
                glidePhase += juce::MathConstants<double>::twoPi * 440.0 * std::pow(2.0, (57.0 + 0.8 * t - 69.0) / 12.0) / rate;
                const auto fade = juce::jmin(1.0, t / 0.02, (1.0 - t) / 0.02);
                glide.setSample(0, i, static_cast<float>(0.3 * fade * (std::sin(glidePhase) + 0.5 * std::sin(2.0 * glidePhase))));
            }

            const auto glideMap = djr::analyseNotes(glide, 0, length, rate, djr::NoteDetection::melodic);

            if (glideMap != nullptr && glideMap->notes.size() == 1)
            {
                djr::NoteEdit level;
                level.drift = 0.0;
                const auto sungRange = spreadOf(trackOf(*glideMap, 0), 15);
                const auto levelRange = spreadOf(djr::NoteRender::pitchCurve(*glideMap, 0, level), 15);
                const auto levelled = djr::NoteRender::render(glide, *glideMap, { level });
                const auto heardLevel = djr::analyseNotes(levelled, 0, length, rate, djr::NoteDetection::melodic);
                const auto heardRange = heardLevel != nullptr && heardLevel->notes.size() == 1 ? spreadOf(trackOf(*heardLevel, 0), 15) : 9.0f;
                check(sungRange > 0.5f && levelRange < 0.2f && heardRange < 0.3f,
                      "pitch drift: a note gliding up " + juce::String(sungRange, 2) + " semitones is held level with drift 0 (curve "
                          + juce::String(levelRange, 2) + ", heard " + juce::String(heardRange, 2) + ")");
            }
            else
            {
                check(false, "pitch drift: the gliding note is read as one note");
            }

            // Level: a note quieter, one muted, the rest the source.
            std::vector<djr::NoteEdit> quieter(2);
            quieter[0].gain = -6.0;
            const auto softened = djr::NoteRender::render(voice, *map, quieter);
            const auto softenedBy = juce::Decibels::gainToDecibels(rms(softened, 0.7, 1.3) / rms(voice, 0.7, 1.3));
            check(std::abs(softenedBy + 6.0f) < 0.2f, "note level: a note given -6 dB is heard 6 dB quieter (" + juce::String(softenedBy, 2) + " dB)");
            check(identical(softened, voice, 0.0, 0.4) && identical(softened, voice, 1.6, 4.0),
                  "note level: everything away from it is the source, sample for sample");

            std::vector<djr::NoteEdit> silenced(2);
            silenced[1].muted = true;
            silenced[1].gain = 4.0;
            const auto muted = djr::NoteRender::render(voice, *map, silenced);
            check(rms(muted, 2.1, 3.1) < 1.0e-6f && identical(muted, voice, 0.0, 1.9),
                  "note level: a muted note is silent, whatever its gain, and the other note untouched");

            std::vector<djr::NoteEdit> raisedLouder(2);
            raisedLouder[0].pitchShift = 2.0;
            raisedLouder[0].gain = 3.0;
            const auto raisedLoud = djr::NoteRender::render(voice, *map, raisedLouder);
            const auto louderBy = juce::Decibels::gainToDecibels(rms(raisedLoud, 0.7, 1.3) / rms(raised, 0.7, 1.3));
            const auto raisedLoudNotes = heardIn(raisedLoud);
            check(std::abs(louderBy - 3.0f) < 0.2f && raisedLoudNotes.size() == 2 && std::abs(raisedLoudNotes[0].pitch - 59.0f) < 0.1f,
                  "note level: raised and made 3 dB louder at once, it is both (" + juce::String(louderBy, 2) + " dB)");

            djr::NoteSession levelSaved;
            levelSaved.map = std::make_shared<const djr::NoteMap>(*map);
            levelSaved.edits = silenced;
            levelSaved.edits[0].gain = -2.5;
            djr::NoteSession levelBack;
            levelBack.restoreFromXml(*levelSaved.toXml());
            check(levelBack.savedNoteEdits.size() == 2 && std::abs(levelBack.savedNoteEdits[0].gain + 2.5) < 1.0e-6
                      && ! levelBack.savedNoteEdits[0].muted && levelBack.savedNoteEdits[1].muted
                      && std::abs(levelBack.savedNoteEdits[1].gain - 4.0) < 1.0e-6,
                  "note session: gain and mute are saved with the notes");

            // The whole way: the Audio Editor's note editor, a note moved, the
            // clip, a window closed, a project saved and opened again.
            const auto waitForNotes = [] (djr::SampleEditorView& view)
            {
                for (int i = 0; i < 500 && view.isReadingNotes(); ++i)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
            };
            const auto pitchOfFirst = [&] (const djr::AudioEditorProcessor& processor)
            {
                const auto notes = heardIn(*const_cast<djr::AudioEditorProcessor&>(processor).getEditedClip()->getSharedSamples());
                return notes.empty() ? -1.0f : notes[0].pitch;
            };
            const auto openOn = [] (djr::SampleEditorView& view, djr::AudioEditorProcessor& processor)
            {
                view.setSize(1000, 576);
                view.setClipSource([&processor] { return processor.getEditedClip(); }, "voice");
                view.setNoteSession(processor.getNoteSession());
                view.setBeforeEditCallback([&processor] (const juce::String& name) { processor.pushUndo(name); });
                view.setEditCallback([&processor] (const juce::String& name) { if (name.isNotEmpty()) processor.commitClipEdits(); });
            };

            const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                    .getChildFile("djr-note-session-" + juce::Uuid().toDashedString().substring(0, 8));
            djr::AudioEditorProcessor processor;
            processor.prepareToPlay(rate, 512);
            processor.setWorkingFolder(folder);
            processor.adoptAudio(voice, length, rate, "voice");
            const auto sung = processor.getEditedClip()->getSharedSamples();
            juce::MemoryBlock state;

            {
                djr::SampleEditorView view;
                openOn(view, processor);
                view.startNoteAnalysis(djr::NoteDetection::melodic);
                waitForNotes(view);
                auto* notes = view.getNoteEditor();
                check(view.isNoteEditorShown() && notes != nullptr && notes->getNoteMap()->notes.size() == 2 && ! processor.hasEditableNotes(),
                      "note session: the notes are read in the Audio Editor, nothing edited yet");

                if (notes != nullptr && notes->getNoteMap()->notes.size() == 2)
                {
                    notes->shiftNotes({ 0 }, 2.0);
                    const auto moved = processor.getEditedClip()->getSharedSamples();
                    check(moved != sung && std::abs(pitchOfFirst(processor) - 59.0f) < 0.1f,
                          "note session: a note moved up two semitones is heard so in the clip (heard "
                              + juce::String(pitchOfFirst(processor), 2) + ")");
                    check(view.isNoteEditorShown() && notes->isShowing(moved) && processor.hasEditableNotes()
                              && processor.getNoteSession()->original == sung && processor.canUndo(),
                          "note session: the note editor stays open on the edited audio, the audio as sung kept, the edit a step back");

                    notes->shiftNotes({ 0 }, -2.0);
                    const auto& back = *processor.getEditedClip()->getSharedSamples();
                    check(identical(back, voice, 0.0, 4.0) && ! processor.hasEditableNotes(),
                          "note session: moved back, the clip is the voice as sung again, sample for sample - rendered from the original, not from the edit");
                    notes->undo();
                    check(std::abs(pitchOfFirst(processor) - 59.0f) < 0.1f, "note session: the note editor's undo is heard too");

                    // To piano roll: the notes as edited, from the start of what was read.
                    std::vector<djr::AudioAnalysis::Note> sent;
                    view.setNotesCallback([&] (const std::vector<djr::AudioAnalysis::Note>& got, double, const juce::String&) { sent = got; });

                    if (notes->onSendToPianoRoll)
                        notes->onSendToPianoRoll();

                    check(sent.size() == 2 && sent[0].midi == 59 && sent[1].midi == 60
                              && std::abs(sent[0].startSamples - notes->getNoteMap()->notes[0].start) < 1.0,
                          "note session: To piano roll sends the notes with the edit in them - B3, then C4");

                    notes->moveNotes({ 0 }, std::round(0.05 * rate));
                    notes->toggleMute({ 1 });

                    if (notes->onSendToPianoRoll)
                        notes->onSendToPianoRoll();

                    check(sent.size() == 1 && sent[0].midi == 59
                              && std::abs(sent[0].startSamples - notes->getNoteMap()->notes[0].start - std::round(0.05 * rate)) < 1.0,
                          "note session: To piano roll sends a note where it was moved to, and leaves a muted one out");
                    notes->undo();
                    notes->undo();

                    // A split, kept with the session.
                    const auto middle = (notes->getPlacedStart(1) + notes->getPlacedEnd(1)) * 0.5;
                    check(notes->splitNote(1, middle) && notes->getNoteMap()->notes.size() == 3
                              && std::abs(pitchOfFirst(processor) - 59.0f) < 0.1f,
                          "note session: the second note split in two, nothing heard changes");
                }
            }

            {
                djr::SampleEditorView again;
                openOn(again, processor);
                again.openNoteEditor();
                check(again.isNoteEditorShown() && ! again.isReadingNotes() && again.getNoteEditor() != nullptr
                          && std::abs(again.getNoteEditor()->getEdits()[0].pitchShift - 2.0) < 1.0e-6,
                      "note session: the window closed and opened again, the same notes and edits are there, not read again");
            }

            processor.getStateInformation(state);
            const auto sungFiles = folder.findChildFiles(juce::File::findFiles, false, "*-sung.flac");
            check(sungFiles.size() == 1, "note session: saved, the audio as sung is written beside the project as FLAC");

            {
                djr::AudioEditorProcessor reopened;
                reopened.prepareToPlay(rate, 512);
                reopened.setWorkingFolder(folder);
                reopened.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
                const auto edited = reopened.getEditedClip() != nullptr ? reopened.getEditedClip()->getSharedSamples() : nullptr;
                check(reopened.hasEditableNotes() && reopened.getNoteSession()->map == nullptr
                          && reopened.getNoteSession()->savedNotes.size() == 3 && reopened.getNoteSession()->savedNoteEdits.size() == 3
                          && std::abs(reopened.getNoteSession()->savedNoteEdits[0].pitchShift - 2.0) < 1.0e-6
                          && std::abs(pitchOfFirst(reopened) - 59.0f) < 0.1f,
                      "note session: opened again, the edited audio plays and its edits are still editable");

                djr::SampleEditorView view;
                openOn(view, reopened);
                view.openNoteEditor();
                waitForNotes(view);
                check(view.isNoteEditorShown() && view.getNoteEditor() != nullptr
                          && std::abs(view.getNoteEditor()->getEdits()[0].pitchShift - 2.0) < 1.0e-6
                          && view.getNoteEditor()->getEdits()[1].isNeutral()
                          && view.getNoteEditor()->getNoteMap()->notes.size() == 3
                          && reopened.getEditedClip()->getSharedSamples() == edited,
                      "note session: Edit notes reads the audio as sung again and brings back the notes as they were left - split and all - with their edits, the clip left as it was");

                if (view.getNoteEditor() != nullptr && view.getNoteEditor()->getNoteMap() != nullptr)
                {
                    view.getNoteEditor()->resetNotes({ 0 });
                    // Within 24-bit FLAC's own rounding of the float voice.
                    const auto& reset = *reopened.getEditedClip()->getSharedSamples();
                    auto worst = 0.0f;

                    for (int channel = 0; channel < 2; ++channel)
                        for (int i = 0; i < length; ++i)
                            worst = juce::jmax(worst, std::abs(reset.getSample(channel, i) - voice.getSample(channel, i)));

                    check(worst < 1.0e-6f, "note session: and reset there brings back the voice as sung, from the FLAC (worst difference "
                                               + juce::String(worst, 9) + ")");
                    view.getNoteEditor()->undo();
                }

                reopened.setNoteKeepChoice(djr::NoteKeepChoice::applyEdits);
                reopened.applyNoteEdits();
                juce::MemoryBlock applied;
                reopened.getStateInformation(applied);
                const auto xml = juce::AudioProcessor::getXmlFromBinary(applied.getData(), static_cast<int>(applied.getSize()));
                check(! reopened.hasEditableNotes() && std::abs(pitchOfFirst(reopened) - 59.0f) < 0.1f && xml != nullptr
                          && xml->getChildByName("NoteSession") == nullptr && xml->getStringAttribute("noteKeep") == "apply",
                      "note session: Apply edits keeps the edited audio and drops the session; the choice is saved with the project");

                djr::AudioEditorProcessor third;
                third.setWorkingFolder(folder);
                third.setStateInformation(applied.getData(), static_cast<int>(applied.getSize()));
                check(third.getNoteKeepChoice() == djr::NoteKeepChoice::applyEdits && ! third.hasEditableNotes(),
                      "note session: and comes back with it");
            }

            folder.deleteRecursively();
        }
    }

    // --- Audio editor: slicing at the hits -----------------------------------
    {
        constexpr double rate = 44100.0;
        const auto length = static_cast<int>(rate * 3.5);
        juce::AudioBuffer<float> loop(2, length);
        loop.clear();
        juce::Random noise(7);
        const double hits[] { 0.5, 1.0, 1.5, 2.5 };

        for (const auto at : hits)
        {
            const auto start = static_cast<int>(at * rate);

            for (int i = 0; i < 6000 && start + i < length; ++i)
            {
                const auto value = (noise.nextFloat() * 2.0f - 1.0f) * std::exp(-static_cast<float>(i) / 1200.0f) * 0.8f;
                loop.setSample(0, start + i, value);
                loop.setSample(1, start + i, value);
            }
        }

        const auto found = djr::AudioAnalysis::detectSlices(loop, length, rate, 0.5);
        auto onTime = found.size() == 4;

        for (size_t i = 0; i < found.size() && onTime && i < 4; ++i)
            onTime = std::abs(found[i] / rate - hits[i]) < 0.03;

        check(onTime, "slice: one onset per drum hit, each within 30 ms of where it struck");

        juce::AudioBuffer<float> silence(2, length);
        silence.clear();
        check(djr::AudioAnalysis::detectSlices(silence, length, rate, 1.0).empty(), "slice: silence has nothing to cut at");
    }

    // --- Audio editor: regions go out as files of their own ------------------
    {
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr-regions-send");
        folder.deleteRecursively();
        folder.createDirectory();
        juce::AudioBuffer<float> audio(2, 48000);

        for (int i = 0; i < 48000; ++i)
            for (int channel = 0; channel < 2; ++channel)
                audio.setSample(channel, i, 0.25f);

        djr::AudioEditorProcessor editor;
        editor.setWorkingFolder(folder);
        editor.adoptAudio(audio, 48000, 48000.0, "loop");
        std::vector<djr::AudioEditorProcessor::RegionFile> sent;
        auto wentToSampler = false;
        editor.setSendRegionsCallback([&] (const std::vector<djr::AudioEditorProcessor::RegionFile>& files, bool toSampler, const juce::String&)
                                      {
                                          sent = files;
                                          wentToSampler = toSampler;
                                      });
        auto xml = std::make_unique<juce::XmlElement>("Marks");

        for (const auto& [start, end] : { std::pair { 12000, 24000 }, std::pair { 24000, 48000 } })
        {
            auto* region = xml->createNewChildElement("Region");
            region->setAttribute("start", start);
            region->setAttribute("end", end);
            region->setAttribute("name", "Slice " + juce::String(start));
        }

        editor.storeMarks(std::move(xml));
        editor.sendRegions(true);
        check(sent.size() == 2 && wentToSampler, "regions: each marked region is handed over, with where it was meant to go");
        check(sent.size() == 2 && sent[0].file.existsAsFile() && sent[1].file.existsAsFile()
                  && std::abs(sent[0].offsetSeconds) < 1.0e-9 && std::abs(sent[1].offsetSeconds - 0.25) < 1.0e-6,
              "regions: written to files of their own, placed relative to the first");
        folder.deleteRecursively();
    }

    // --- Audio editor: volume and pan envelope --------------------------------
    {
        namespace Tools = djr::SampleTools;
        juce::AudioBuffer<float> audio(2, 1001);

        for (int channel = 0; channel < 2; ++channel)
            for (int i = 0; i < 1001; ++i)
                audio.setSample(channel, i, 0.5f);

        const Tools::Envelope ramp { { 0.0, 0.0f }, { 1.0, 1.0f } };
        Tools::applyEnvelope(audio, 0, 1001, ramp, {});
        check(std::abs(audio.getSample(0, 0)) < 1.0e-6f && std::abs(audio.getSample(0, 500) - 0.25f) < 1.0e-3f
                  && std::abs(audio.getSample(1, 1000) - 0.5f) < 1.0e-6f,
              "envelope: a volume ramp climbs straight from silence to the original level");

        for (int i = 0; i < 1001; ++i)
        {
            audio.setSample(0, i, 0.5f);
            audio.setSample(1, i, 0.5f);
        }

        Tools::applyEnvelope(audio, 0, 1001, {}, { { 0.0, 1.0f } });
        check(std::abs(audio.getSample(0, 10)) < 1.0e-3f && std::abs(audio.getSample(1, 10) - 0.5f) < 1.0e-6f,
              "envelope: panned hard right, the left side goes quiet and the right keeps its level");
        check(! Tools::envelopeChanges({ { 0.0, 1.0f }, { 1.0, 1.0f } }, 1.0f) && Tools::envelopeChanges(ramp, 1.0f),
              "envelope: a flat curve at the neutral value changes nothing");

        // As a clip edit: replayed from a project it gives the same audio.
        juce::AudioBuffer<float> source(2, 2000);

        for (int channel = 0; channel < 2; ++channel)
            for (int i = 0; i < 2000; ++i)
                source.setSample(channel, i, 0.5f);

        auto clip = djr::AudioClip::createFromBuffer("env", source, 2000, 48000.0);
        djr::AudioClip::EditParams params;
        params.volume = ramp;
        params.pan = { { 0.0, -0.5f }, { 1.0, 0.5f } };
        check(clip->applySampleEdit(djr::AudioClip::SampleEdit::envelope, 0, 2000, params), "envelope: applies to a clip");
        check(! clip->applySampleEdit(djr::AudioClip::SampleEdit::envelope, 0, 2000, {}), "envelope: no curves, no edit");

        auto reopened = djr::AudioClip::createFromBuffer("env", source, 2000, 48000.0);
        reopened->applyStateFromVar(clip->toVar());
        auto same = reopened->getSampleEdits().size() == 1;

        for (int i = 0; i < 2000 && same; i += 13)
        {
            float a0 = 0, a1 = 0, b0 = 0, b1 = 0;
            clip->getSampleRange(0, i, 1, a0, a1);
            reopened->getSampleRange(0, i, 1, b0, b1);
            same = std::abs(a0 - b0) < 1.0e-5f && std::abs(a1 - b1) < 1.0e-5f;
        }

        check(same, "envelope: saved in the project as its curves and replayed to the same audio");
    }

    // --- Audio editor: a take stops by itself at its length ------------------
    {
        djr::SampleCapture cap;
        cap.prepareRing(1000.0, 2);
        juce::AudioBuffer<float> existing(2, 50);
        existing.clear();
        cap.adopt(existing, 50, 1000.0);
        cap.setTakeSeconds(0.1);
        cap.start();
        juce::AudioBuffer<float> block(2, 64);
        block.clear();

        for (int i = 0; i < 3; ++i)
            cap.captureBlock(block);

        cap.drain();
        check(! cap.isCapturing() && cap.hasReachedLimit(), "take length: the take stops by itself when its length is up");
        check(cap.getNumCapturedSamples() == 150, "take length: counted from where the take began, so appending adds exactly that much");
    }

    // --- Crash recovery: a copy of unsaved work, found again after a crash --
    {
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr-recovery-test");
        folder.deleteRecursively();
        const auto original = folder.getChildFile("projects").getChildFile("Song.djrs");

        djr::ProjectManager manager;
        manager.getProject().tempo = 133.0;
        manager.getProject().projectFile = original;
        juce::String error;
        const auto copy = djr::CrashRecovery::snapshotFor(folder, original);
        folder.createDirectory();
        check(manager.saveSnapshot(copy, error) && copy.existsAsFile(), "recovery: a copy of the project is written");
        check(manager.getProject().projectFile == original, "recovery: writing a copy does not make it the project's file");
        check(! original.existsAsFile(), "recovery: and does not touch the project file itself");
        check(djr::CrashRecovery::writeNote(folder, original), "recovery: the copy is labelled with its project");

        // A project never saved has a copy too.
        const auto lonely = djr::CrashRecovery::snapshotFor(folder, juce::File());
        check(manager.saveSnapshot(lonely, error) && djr::CrashRecovery::writeNote(folder, juce::File()),
              "recovery: so does a project that was never saved");
        check(lonely != copy, "recovery: and the two do not share a file");

        const auto found = djr::CrashRecovery::find(folder);
        auto foundSong = false;
        auto foundLonely = false;

        for (const auto& entry : found)
        {
            foundSong = foundSong || (entry.original == original && entry.snapshot == copy);
            foundLonely = foundLonely || (entry.original == juce::File() && entry.snapshot == lonely);
        }

        check(found.size() == 2 && foundSong && foundLonely, "recovery: after a crash both are found, with what they are copies of");

        djr::ProjectManager reopened;
        check(reopened.loadProject(copy, error) && std::abs(reopened.getProject().tempo - 133.0) < 1.0e-9,
              "recovery: the copy opens with the work in it");

        djr::CrashRecovery::discard(folder, original);
        check(! copy.existsAsFile() && djr::CrashRecovery::find(folder).size() == 1,
              "recovery: saving throws the copy away, and only that project's");
        folder.deleteRecursively();
    }

    // --- Audio editor: beats, chords and tempo survive a save and reopen -----
    {
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr-marks-test");
        folder.deleteRecursively();
        folder.createDirectory();

        juce::AudioBuffer<float> audio(2, 4800);

        for (int i = 0; i < 4800; ++i)
            for (int channel = 0; channel < 2; ++channel)
                audio.setSample(channel, i, std::sin(static_cast<float>(i) * 0.05f) * 0.5f);

        juce::MemoryBlock saved;
        {
            djr::AudioEditorProcessor editor;
            editor.setWorkingFolder(folder);
            editor.adoptAudio(audio, 4800, 48000.0, "marks");
            auto marks = std::make_unique<juce::XmlElement>("Marks");
            marks->setAttribute("beats", "0.0 2400.0");
            marks->setAttribute("tempo", "120.0 BPM");
            editor.storeMarks(std::move(marks));
            check(editor.getCurrentMarks() != nullptr, "marks: kept while the audio is the audio they were found in");
            editor.getStateInformation(saved);

            editor.getEditedClip()->applySampleEdit(djr::AudioClip::SampleEdit::reverse, 0, 4800);
            editor.commitClipEdits();
            check(editor.getCurrentMarks() == nullptr, "marks: dropped once the audio is edited");
        }

        djr::AudioEditorProcessor reopened;
        reopened.setWorkingFolder(folder);
        reopened.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        const auto back = reopened.getCurrentMarks();
        check(back != nullptr && back->getStringAttribute("beats") == "0.0 2400.0"
                  && back->getStringAttribute("tempo") == "120.0 BPM",
              "marks: written into the project and read back after reopening");
        folder.deleteRecursively();
    }

    // --- Sample editor: the key and pitch shown belong to the audio on screen -
    {
        juce::AudioBuffer<float> first(1, 4800), second(1, 4800);
        first.clear();
        second.clear();
        auto clipA = djr::AudioClip::createFromBuffer("Bb2", first, 4800, 48000.0);
        auto clipB = djr::AudioClip::createFromBuffer("C4", second, 4800, 48000.0);
        djr::AudioClip* shown = clipA.get();

        djr::SampleEditorView view;
        view.setSize(1000, 576);
        view.setClipSource([&] { return shown; }, "test");

        juce::XmlElement found("Marks");
        found.setAttribute("key", "Bb major");
        found.setAttribute("pitchNote", "A#1");
        view.importMarks(found);

        const auto says = [&view] (const juce::String& caption)
        {
            for (const auto& line : view.getInfoText())
                if (line.startsWith(caption + ":"))
                    return true;

            return false;
        };

        check(says("Key") && says("Pitch"), "info strip: the key and pitch found are shown");

        shown = clipB.get();
        view.refresh();
        check(! says("Key") && ! says("Pitch"), "info strip: another file loaded does not show the last one's key and pitch");

        shown = clipA.get();
        view.refresh();
        check(says("Key"), "info strip: and back on the audio they were found in, they are shown again");
    }

    // --- Sample editor: chord flags look the same painted whole or in strips -
    // Playback repaints only a thin strip around the playhead. A flag crowded
    // out by the one before it must stay out in a strip too, or each strip
    // draws its own sliver of it and the playhead leaves stripes behind.
    {
        juce::AudioBuffer<float> quiet(1, 4 * 48000);
        quiet.clear();
        auto song = djr::AudioClip::createFromBuffer("song", quiet, quiet.getNumSamples(), 48000.0);

        djr::SampleEditorView view;
        view.setSize(1000, 576);
        view.setClipSource([&] { return song.get(); }, "test");

        // Two chords close together, so the second's flag would overlap the first's.
        juce::XmlElement marks("Marks");
        for (const auto& [start, name] : { std::pair<double, const char*> { 48000.0, "F" }, { 50400.0, "Bb" },
                                           { 96000.0, "Gm" }, { 98400.0, "Dm" }, { 144000.0, "Eb" } })
        {
            auto* chord = marks.createNewChildElement("Chord");
            chord->setAttribute("start", start);
            chord->setAttribute("length", 2400.0);
            chord->setAttribute("name", name);
        }
        view.importMarks(marks);

        juce::Image whole(juce::Image::ARGB, 1000, 576, true);
        {
            juce::Graphics g(whole);
            view.paintEntireComponent(g, false);
        }

        juce::Image strips(juce::Image::ARGB, 1000, 576, true);
        for (int x = 0; x < 1000; x += 4)
        {
            juce::Graphics g(strips);
            g.reduceClipRegion(x, 0, 4, 576);
            view.paintEntireComponent(g, false);
        }

        // Edges cut by a strip come out a shade different in places, all over
        // the view; only a clear change of colour is a flag drawn or not drawn.
        auto differing = 0;
        for (int y = 0; y < 576; ++y)
            for (int x = 0; x < 1000; ++x)
            {
                const auto a = whole.getPixelAt(x, y), b = strips.getPixelAt(x, y);
                if (std::abs(a.getRed() - b.getRed()) > 48 || std::abs(a.getGreen() - b.getGreen()) > 48
                    || std::abs(a.getBlue() - b.getBlue()) > 48 || std::abs(a.getAlpha() - b.getAlpha()) > 48)
                    ++differing;
            }

        check(view.getChordMarkers().size() == 5 && differing == 0,
              "chord flags: painted in thin strips, as during playback, they look as painted whole ("
                  + juce::String(differing) + " pixels differ)");
    }

    // --- MP3 files can be read ------------------------------------------------
    {
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr-mp3-test");
        folder.deleteRecursively();
        folder.createDirectory();
        const auto file = folder.getChildFile("sine.mp3");
        check(file.replaceWithData(sine440Mp3, sizeof(sine440Mp3)), "mp3: the test file is written");

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        check(reader != nullptr, "mp3: a reader is made for an .mp3 file");

        if (reader != nullptr)
        {
            check(std::abs(reader->sampleRate - 44100.0) < 1.0, "mp3: at its own sample rate");
            // An encoder pads both ends, so the length is near 0.6 s, not exact.
            check(reader->lengthInSamples > 22000 && reader->lengthInSamples < 32000, "mp3: about the length that was encoded");

            juce::AudioBuffer<float> audio(1, static_cast<int>(reader->lengthInSamples));
            reader->read(&audio, 0, audio.getNumSamples(), 0, true, true);

            // Pitch by counting rising zero crossings in the steady middle.
            const auto from = audio.getNumSamples() / 4;
            const auto to = audio.getNumSamples() * 3 / 4;
            auto crossings = 0;

            for (int i = from + 1; i < to; ++i)
                if (audio.getSample(0, i - 1) < 0.0f && audio.getSample(0, i) >= 0.0f)
                    ++crossings;

            const auto hertz = crossings / (static_cast<double>(to - from) / 44100.0);
            check(std::abs(hertz - 440.0) < 15.0, "mp3: and it decodes to the tone that was encoded");
        }

        // The audio editor's own Load goes through the same formats.
        djr::AudioEditorProcessor editor;
        editor.setWorkingFolder(folder);
        check(editor.loadFile(file).isEmpty() && editor.getEditedClip() != nullptr, "mp3: the audio editor loads it");
        folder.deleteRecursively();
    }

    // --- Audio editor: a clip opened from the playlist gets its marks back ---
    {
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr-marks-reopen-clip-test");
        folder.deleteRecursively();
        folder.createDirectory();

        juce::AudioBuffer<float> audio(2, 48000);
        audio.clear();

        djr::AudioEditorProcessor editor;
        editor.setWorkingFolder(folder);
        editor.adoptAudio(audio, 48000, 48000.0, "clip");
        auto marks = std::make_unique<juce::XmlElement>("Marks");
        marks->setAttribute("beats", "0.0 12000.0 36000.0");
        auto* chord = marks->createNewChildElement("Chord");
        chord->setAttribute("start", 12000.0);
        chord->setAttribute("length", 12000.0);
        chord->setAttribute("name", "Am");
        editor.storeMarks(std::move(marks));
        editor.setSendToPlaylistCallback([] (const juce::File&, const juce::String&) {});
        const auto onClip = editor.getMarksForFile();

        // The clip opened again, whole: the audio is a new buffer.
        djr::AudioEditorProcessor reopened;
        reopened.setWorkingFolder(folder);
        reopened.adoptAudio(audio, 48000, 48000.0, "clip");
        check(reopened.getCurrentMarks() == nullptr, "clip marks: new audio starts without any");
        reopened.setMarksFromClip(onClip, 0.0);
        const auto back = reopened.getCurrentMarks();
        check(back != nullptr && back->getStringAttribute("beats") == "0.0 12000.0 36000.0"
                  && back->getChildByName("Chord") != nullptr
                  && back->getChildByName("Chord")->getStringAttribute("name") == "Am"
                  && std::abs(back->getChildByName("Chord")->getDoubleAttribute("start") - 12000.0) < 1.0e-6,
              "clip marks: opened from the playlist, they are back where they were");

        // Trimmed: the audio starts 12000 samples into the file. Marks before
        // it are gone, the rest move up by the trim.
        djr::AudioEditorProcessor trimmed;
        trimmed.setWorkingFolder(folder);
        juce::AudioBuffer<float> part(2, 36000);
        part.clear();
        trimmed.adoptAudio(part, 36000, 48000.0, "clip");
        trimmed.setMarksFromClip(onClip, 12000.0);
        const auto moved = trimmed.getCurrentMarks();
        check(moved != nullptr && moved->getStringAttribute("beats") == "0.0 24000.0"
                  && std::abs(moved->getChildByName("Chord")->getDoubleAttribute("start") - 0.0) < 1.0e-6,
              "clip marks: a trimmed clip's marks follow the trim, those before it are dropped");

        // And a window that is already open is told.
        std::unique_ptr<juce::XmlElement> shown;
        djr::AudioEditorProcessor open;
        open.setWorkingFolder(folder);
        open.adoptAudio(audio, 48000, 48000.0, "clip");
        open.setMarksConsumer([&shown] (const juce::XmlElement& told) { shown = std::make_unique<juce::XmlElement>(told); });
        open.setMarksFromClip(onClip, 0.0);
        check(shown != nullptr && shown->getStringAttribute("beats").isNotEmpty(),
              "clip marks: an editor window already open is shown them");
        folder.deleteRecursively();
    }

    // --- Audio editor: marks survive sending to the playlist and closing the window
    {
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr-marks-close-test");
        folder.deleteRecursively();
        folder.createDirectory();

        juce::AudioBuffer<float> audio(2, 48000);

        for (int i = 0; i < 48000; ++i)
            for (int channel = 0; channel < 2; ++channel)
                audio.setSample(channel, i, std::sin(static_cast<float>(i) * 0.05f) * 0.5f);

        djr::AudioEditorProcessor editor;
        editor.setWorkingFolder(folder);
        editor.adoptAudio(audio, 48000, 48000.0, "closing");

        auto marks = std::make_unique<juce::XmlElement>("Marks");
        marks->setAttribute("beats", "0.0 24000.0");
        auto* chord = marks->createNewChildElement("Chord");
        chord->setAttribute("start", 0.0);
        chord->setAttribute("length", 24000.0);
        chord->setAttribute("name", "Am");
        editor.storeMarks(std::move(marks));

        auto sentBeats = 0;
        auto sentChords = 0;
        editor.setSendToPlaylistCallback([&] (const juce::File&, const juce::String&)
        {
            const auto sent = editor.getMarksForFile();
            sentBeats = static_cast<int>(sent.beatSeconds.size());
            sentChords = static_cast<int>(sent.chords.size());
        });

        {
            std::unique_ptr<juce::AudioProcessorEditor> window(editor.createEditor());
            window->setSize(1000, 576);
            editor.sendToPlaylist();
            check(sentBeats == 2 && sentChords == 1, "marks: sent to the playlist along with the clip");
        }

        const auto afterClose = editor.getCurrentMarks();
        check(afterClose != nullptr && afterClose->getStringAttribute("beats").isNotEmpty()
                  && afterClose->getChildByName("Chord") != nullptr,
              "marks: still there after the window was closed");

        {
            std::unique_ptr<juce::AudioProcessorEditor> window(editor.createEditor());
            window->setSize(1000, 576);
        }

        const auto afterReopen = editor.getCurrentMarks();
        check(afterReopen != nullptr && afterReopen->getStringAttribute("beats").isNotEmpty(),
              "marks: and after the window was opened and closed again");
        folder.deleteRecursively();
    }

    // --- Audio editor: a window open before the project's state arrives -----
    // A project opened with the editor's window already up: the window starts
    // empty, then the state brings the marks. A save after that must not
    // write the window's emptiness over them.
    {
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr-marks-late-test");
        folder.deleteRecursively();
        folder.createDirectory();

        juce::AudioBuffer<float> audio(2, 4800);
        audio.clear();
        juce::MemoryBlock saved;
        {
            djr::AudioEditorProcessor editor;
            editor.setWorkingFolder(folder);
            editor.adoptAudio(audio, 4800, 48000.0, "late");
            auto marks = std::make_unique<juce::XmlElement>("Marks");
            marks->setAttribute("beats", "0.0 2400.0");
            editor.storeMarks(std::move(marks));
            editor.getStateInformation(saved);
        }

        // Stands for the window: it holds what it was told, as the view does.
        std::unique_ptr<juce::XmlElement> shown;
        djr::AudioEditorProcessor reopened;
        reopened.setWorkingFolder(folder);
        reopened.setMarksProvider([&shown] { return shown != nullptr ? std::make_unique<juce::XmlElement>(*shown) : nullptr; });
        reopened.setMarksConsumer([&shown] (const juce::XmlElement& marks) { shown = std::make_unique<juce::XmlElement>(marks); });
        reopened.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        check(shown != nullptr && shown->getStringAttribute("beats") == "0.0 2400.0",
              "marks: an open window is shown the marks the project brings");

        juce::MemoryBlock again;
        reopened.getStateInformation(again);
        djr::AudioEditorProcessor third;
        third.setWorkingFolder(folder);
        third.setStateInformation(again.getData(), static_cast<int>(again.getSize()));
        check(third.getCurrentMarks() != nullptr, "marks: saving after the window was already open keeps them");
        folder.deleteRecursively();
    }

    // --- DJR Drums' Demo tab: the grooves, their preview, the drop ----------
    {
        namespace dr = djr::drums;
        auto wellFormed = ! dr::grooves().empty();
        juce::StringArray ids;

        for (const auto& groove : dr::grooves())
        {
            wellFormed = wellFormed && groove.id.isNotEmpty() && ! ids.contains(groove.id) && groove.name.isNotEmpty()
                      && std::abs(groove.lengthBeats - 8.0) < 1.0e-9 && ! groove.hits.empty() && groove.bpm >= 60.0
                      && groove.bpm <= 180.0;
            ids.add(groove.id);
            auto previous = -1.0;

            for (const auto& hit : groove.hits)
            {
                wellFormed = wellFormed && juce::isPositiveAndBelow(hit.voice, (int) dr::numVoices) && hit.beat >= previous
                          && hit.beat >= 0.0 && hit.beat < groove.lengthBeats && hit.velocity > 0.0f && hit.velocity <= 1.0f;
                previous = hit.beat;
            }
        }

        check(wellFormed && dr::grooveStyles().size() >= 3 && dr::grooves().size() >= 12,
              "drum grooves: every groove is two bars of real drums, in order, under its own id");
        check(dr::findGroove("house-four-floor") != nullptr && dr::findGroove("no-such-groove") == nullptr,
              "drum grooves: found by id");

        const auto& house = *dr::findGroove("house-four-floor");
        const auto notes = dr::grooveNotes(house, 4.0);
        auto kicks = 0;
        auto onGm = true;

        for (const auto& note : notes)
        {
            kicks += note.pitch == 36 ? 1 : 0;
            onGm = onGm && dr::voiceForNote(note.pitch) >= 0 && note.startBeat >= 4.0 && note.startBeat < 12.0;
        }

        check(notes.size() == (int) house.hits.size() && kicks == 8 && onGm,
              "drum grooves: become pattern notes on the General MIDI drums, from where they are put");

        // Swing: the off sixteenth of a swung groove leans late, a straight one does not.
        const auto offBeatHat = [] (const dr::Groove& groove)
        {
            for (const auto& hit : groove.hits)
                if (hit.voice == dr::closedHat && hit.beat > 0.2 && hit.beat < 0.5)
                    return hit.beat;
            return -1.0;
        };
        check(offBeatHat(*dr::findGroove("rock-driving")) == 0.25 && offBeatHat(*dr::findGroove("funk-ghosts")) > 0.25,
              "drum grooves: swing pushes the off sixteenths late, only where a groove swings");

        // The preview plays the groove round and round, through the kit.
        djr::DrumsProcessor drums;
        drums.prepareToPlay(48000.0, 480);
        juce::AudioBuffer<float> out(2, 480);
        juce::MidiBuffer none;
        drums.startGroovePreview("house-four-floor", 120.0);
        check(drums.getPreviewingGroove() == "house-four-floor", "groove preview: says what it plays");

        // Two bars at 120 BPM: four seconds, 400 blocks of 10 ms.
        for (int block = 0; block < 400; ++block)
            drums.processBlock(out, none);
        check(drums.getHitCount(dr::kick) == 8 && drums.getHitCount(dr::clap) == 4 && drums.getHitCount(dr::crash) == 1,
              "groove preview: every hit of the groove sounds, once, in its two bars");

        for (int block = 0; block < 400; ++block)
            drums.processBlock(out, none);
        check(drums.getHitCount(dr::kick) == 16 && drums.getHitCount(dr::crash) == 2, "groove preview: and goes round again");

        drums.stopGroovePreview();
        for (int block = 0; block < 400; ++block)
            drums.processBlock(out, none);
        check(drums.getHitCount(dr::kick) == 16 && drums.getPreviewingGroove().isEmpty(), "groove preview: stops when told");

        // Dropped on the piano roll: from the bar under the pointer, next to
        // what is there, swing and all, as one undo step.
        djr::MidiClip clip;
        djr::PianoRollModel model;
        model.setTargetClip(&clip);
        model.setSnapBeats(0.25);
        model.addNote(72, 0.0, 1.0, 0.8f);
        auto edits = 0;
        model.onBeforeEdit = [&] { ++edits; };
        djr::Transport rollTransport;
        djr::PianoRollView roll(model, rollTransport);
        roll.setSize(900, 500);

        const juce::String description = dr::grooveDragPrefix + "funk-ghosts";
        juce::Component source;
        check(roll.isInterestedInDragSource({ description, &source, {} })
                  && ! roll.isInterestedInDragSource({ juce::String("djr:file:/tmp/x.wav"), &source, {} }),
              "groove drop: the piano roll takes a groove, and nothing else this way");

        const auto x = roll.beatToX(5.3);
        check(roll.grooveDropBeat(x) == 4.0, "groove drop: lands on the start of the bar under the pointer");
        check(roll.dropGroove("funk-ghosts", x), "groove drop: goes in");

        const auto& funk = *dr::findGroove("funk-ghosts");
        const auto after = clip.getNotesSnapshot();
        auto swungKept = false;
        for (const auto& note : after)
            swungKept = swungKept || (note.startBeat > 4.25 && note.startBeat < 4.5);
        check(after.size() == 1 + (int) funk.hits.size() && after.getFirst().pitch == 72 && swungKept && edits == 1,
              "groove drop: added beside the notes there, its swing kept, as one undo step");
    }

    // --- The loop region is saved with the project --------------------------
    {
        djr::Project saved;
        saved.songLoopStart = 8.0;
        saved.songLoopEnd = 16.0;
        saved.songLoopOn = true;
        saved.patternLoopStart = 4.0;
        saved.patternLoopEnd = 6.0;
        saved.patternLoopOn = true;

        djr::Project read;
        read.fromVar(juce::JSON::parse(juce::JSON::toString(saved.toVar())));
        check(read.songLoopStart == 8.0 && read.songLoopEnd == 16.0 && read.songLoopOn,
              "project: the loop region and its button come back as saved");
        check(read.patternLoopStart == 4.0 && read.patternLoopEnd == 6.0 && read.patternLoopOn,
              "project: so do the pattern's");

        djr::Project old;
        old.fromVar(juce::JSON::parse(R"({"name":"old","tempo":100})"));
        check(old.songLoopEnd <= old.songLoopStart && ! old.songLoopOn,
              "project: a file from before loop regions opens without one");
    }

    // --- Large plugin states are kept beside the project, not in it ---------
    {
        const auto directory = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr-state-files-test");
        directory.deleteRecursively();
        directory.createDirectory();

        const auto stateOf = [] (int size, juce::uint8 seed)
        {
            juce::MemoryBlock block(static_cast<size_t>(size));
            for (int i = 0; i < size; ++i)
                static_cast<juce::uint8*>(block.getData())[i] = static_cast<juce::uint8>(seed + i * 7);
            return block.toBase64Encoding();
        };

        const auto entry = [] (const juce::String& name, const juce::String& state)
        {
            auto* object = new juce::DynamicObject();
            object->setProperty("name", name);
            object->setProperty("state", state);
            return juce::var(object);
        };

        const auto big = stateOf(600 * 1024, 3);
        const auto small = stateOf(500, 9);

        djr::Project project;
        project.name = "one";
        djr::ProjectTrackState track;
        track.name = "Audio";
        track.pluginStates.add(entry("Big", big));
        track.pluginStates.add(entry("Small", small));
        project.tracks.add(track);

        const djr::ProjectSerializer serializer;
        const auto file = directory.getChildFile("one.djrs");
        juce::String error;
        check(serializer.save(project, file, error), "state files: the project saves");
        check(file.getSize() < 64 * 1024, "state files: and the project file stays small (" + juce::String(file.getSize()) + " bytes)");
        check(project.tracks.getReference(0).pluginStates[0].getProperty("state", {}).toString() == big,
              "state files: saving leaves the project in memory as it was");

        const auto folder = directory.getChildFile("PluginStates").getChildFile("one");
        check(folder.getNumberOfChildFiles(juce::File::findFiles, "*.bin") == 1,
              "state files: only the large state became a file");

        djr::Project read;
        check(serializer.load(read, file, error) && read.tracks.size() == 1, "state files: it opens again");
        const auto& readStates = read.tracks.getReference(0).pluginStates;
        check(readStates[0].getProperty("state", {}).toString() == big && readStates[1].getProperty("state", {}).toString() == small,
              "state files: both states come back exactly as they were");
        check(! readStates[0].hasProperty("stateFile"), "state files: with no trace of the file name left in memory");

        // Another project in the same folder keeps its files when this one is saved.
        djr::Project other;
        other.name = "two";
        djr::ProjectTrackState otherTrack;
        otherTrack.pluginStates.add(entry("Big", stateOf(400 * 1024, 40)));
        other.tracks.add(otherTrack);
        check(serializer.save(other, directory.getChildFile("two.djrs"), error), "state files: a second project saves beside it");

        // A state that changed leaves its old file behind no longer.
        project.tracks.getReference(0).pluginStates.set(0, entry("Big", stateOf(700 * 1024, 77)));
        check(serializer.save(project, file, error), "state files: saved again after a change");
        check(folder.getNumberOfChildFiles(juce::File::findFiles, "*.bin") == 1,
              "state files: the old state's file is gone, not left to pile up");
        check(directory.getChildFile("PluginStates").getChildFile("two").getNumberOfChildFiles(juce::File::findFiles, "*.bin") == 1,
              "state files: and the other project's file was not touched");

        // Without any large state the folder goes too.
        project.tracks.getReference(0).pluginStates.set(0, entry("Big", small));
        check(serializer.save(project, file, error) && ! folder.exists(), "state files: nothing large, no folder");

        // Opening a file from before this: the state is inline.
        const auto legacy = directory.getChildFile("legacy.djrs");
        djr::Project legacyProject;
        legacyProject.tracks.add(track);
        legacy.replaceWithText(juce::JSON::toString(legacyProject.toVar(), true));
        djr::Project legacyRead;
        check(serializer.load(legacyRead, legacy, error)
                  && legacyRead.tracks.getReference(0).pluginStates[0].getProperty("state", {}).toString() == big,
              "state files: a project written before this still opens with its state");

        // A state file that went missing: the project still opens.
        project.tracks.getReference(0).pluginStates.set(0, entry("Big", big));
        serializer.save(project, file, error);
        folder.deleteRecursively();
        djr::Project lost;
        check(serializer.load(lost, file, error) && lost.tracks.size() == 1,
              "state files: a missing file does not stop the project opening");

        directory.deleteRecursively();
    }

    // --- The change-detection hash does not write out a plugin's whole state --
    {
        const auto entry = [] (const juce::String& state)
        {
            auto* object = new juce::DynamicObject();
            object->setProperty("name", "Big");
            object->setProperty("state", state);
            return juce::var(object);
        };

        const auto stateOf = [] (juce::uint8 seed)
        {
            juce::MemoryBlock block(600 * 1024);
            for (size_t i = 0; i < block.getSize(); ++i)
                static_cast<juce::uint8*>(block.getData())[i] = static_cast<juce::uint8>(seed + i * 5);
            return block.toBase64Encoding();
        };

        const auto first = stateOf(1);
        djr::Project project;
        djr::ProjectTrackState track;
        track.pluginStates.add(entry(first));
        project.tracks.add(track);

        const auto before = project.getContentHash();
        check(project.getContentHash() == before, "content hash: the same project hashes the same");
        check(project.tracks.getReference(0).pluginStates[0].getProperty("state", {}).toString() == first,
              "content hash: and taking it leaves the plugin state in the project alone");

        project.tracks.getReference(0).pluginStates.set(0, entry(stateOf(2)));
        check(project.getContentHash() != before, "content hash: a changed plugin state still changes it");

        project.tracks.getReference(0).pluginStates.set(0, entry(first));
        check(project.getContentHash() == before, "content hash: and putting it back puts the hash back");
    }

    // --- Selection is announced once, to everyone ---------------------------
    {
        djr::SessionState session;

        struct Watcher final : public juce::ChangeListener
        {
            void changeListenerCallback(juce::ChangeBroadcaster*) override { ++hits; }
            int hits = 0;
        };

        Watcher first;
        Watcher second;
        session.addChangeListener(&first);
        session.addChangeListener(&second);

        session.setSelectedTrack(3);
        // ChangeBroadcaster queues its callbacks; deliver them now.
        session.dispatchPendingMessages();

        check(session.getSelectedTrack() == 3, "the session remembers the selection");
        check(first.hits == 1 && second.hits == 1, "every listener is told exactly once");

        session.setSelectedTrack(3);
        session.dispatchPendingMessages();
        check(first.hits == 1, "re-selecting the same track does not re-broadcast");

        session.removeChangeListener(&first);
        session.removeChangeListener(&second);
    }

    // --- Export renders real audio, not silence -----------------------------
    {
        djr::Mixer exportMixer;
        exportMixer.prepare(sampleRate, blockSize);

        auto* voice = findFirstMidiTrack(exportMixer);
        check(voice != nullptr, "there is a track to export");

        if (voice != nullptr)
        {
            voice->setClipNotes(makeFourBarChord());

            const auto wav = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                 .getChildFile("djr_engine_test_export.wav");
            wav.deleteFile();

            djr::ExportManager exporter;
            djr::ExportManager::Options options;
            options.sampleRate = sampleRate;
            options.blockSize = blockSize;
            options.tempoBpm = tempoBpm;
            options.lengthBeats = 4.0;
            options.songMode = false;

            juce::String error;
            auto lastProgress = 0.0;
            const auto rendered = exporter.render(exportMixer, wav, options, error,
                                                  [&lastProgress] (double p) { lastProgress = p; });

            check(rendered, "export reports success" + (error.isEmpty() ? juce::String() : ": " + error));
            check(wav.existsAsFile(), "the export file exists");
            check(lastProgress > 0.99, "progress reaches the end");

            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(wav));

            check(reader != nullptr, "the export can be read back");

            if (reader != nullptr)
            {
                check(reader->numChannels == 2, "the export is stereo");
                check(std::abs(reader->sampleRate - sampleRate) < 1.0, "the export keeps the sample rate");

                // Two bars at 120 BPM is 2 seconds, plus the decay tail.
                check(reader->lengthInSamples > static_cast<juce::int64>(sampleRate * 1.9),
                      "the export is at least as long as the song");

                juce::AudioBuffer<float> readBack(static_cast<int>(reader->numChannels),
                                                  static_cast<int>(reader->lengthInSamples));
                reader->read(&readBack, 0, readBack.getNumSamples(), 0, true, true);

                auto peak = 0.0f;
                for (int channel = 0; channel < readBack.getNumChannels(); ++channel)
                    peak = std::max(peak, readBack.getMagnitude(channel, 0, readBack.getNumSamples()));

                check(! isSilent(peak), "the export contains audio, not silence");
            }

            reader.reset();
            wav.deleteFile();

            // A zero length request must be refused rather than writing junk.
            options.lengthBeats = 0.0;
            juce::String zeroError;
            check(! exporter.render(exportMixer, wav, options, zeroError),
                  "a zero length export is refused");
            check(zeroError.isNotEmpty(), "and it says why");
        }
    }

    // --- A render starts at the faders, not ramping in from the last block --
    {
        djr::Mixer repeatMixer;
        repeatMixer.prepare(sampleRate, blockSize);

        auto* lead = dynamic_cast<djr::MidiTrack*>(repeatMixer.getTrack(1));
        check(lead != nullptr, "the repeat-render session has a MIDI track");

        if (lead != nullptr)
        {
            lead->setClipNotes(makeFourBarChord());

            // Moved after prepare and before anything was processed: the first
            // render used to ramp in from the old positions, the second not.
            lead->setVolume(0.3f);
            lead->setPan(0.5f);
            repeatMixer.getMasterBus().setGain(0.5f);

            const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("djr_engine_test_repeat_render");
            root.deleteRecursively();

            djr::ExportManager exporter;
            djr::ExportManager::Options options;
            options.sampleRate = sampleRate;
            options.blockSize = blockSize;
            options.tempoBpm = tempoBpm;
            options.lengthBeats = 2.0;
            options.songMode = false;
            options.bitDepth = 32;
            options.trimSilentTail = false;

            const auto first = root.getChildFile("first.wav");
            const auto second = root.getChildFile("second.wav");
            juce::String error;
            check(exporter.render(repeatMixer, first, options, error)
                      && exporter.render(repeatMixer, second, options, error),
                  "both renders succeed" + (error.isEmpty() ? juce::String() : ": " + error));

            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> firstReader(formats.createReaderFor(first));
            std::unique_ptr<juce::AudioFormatReader> secondReader(formats.createReaderFor(second));
            check(firstReader != nullptr && secondReader != nullptr
                      && firstReader->lengthInSamples == secondReader->lengthInSamples
                      && firstReader->lengthInSamples > 0,
                  "both renders are read back at the same length");

            if (firstReader != nullptr && secondReader != nullptr
                && firstReader->lengthInSamples == secondReader->lengthInSamples)
            {
                const auto channels = static_cast<int>(firstReader->numChannels);
                const auto length = static_cast<int>(firstReader->lengthInSamples);
                juce::AudioBuffer<float> a(channels, length), b(channels, length);
                firstReader->read(&a, 0, length, 0, true, true);
                secondReader->read(&b, 0, length, 0, true, true);

                auto worst = 0.0f;
                for (int channel = 0; channel < channels; ++channel)
                    for (int i = 0; i < length; ++i)
                        worst = std::max(worst, std::abs(a.getSample(channel, i) - b.getSample(channel, i)));

                check(! isSilent(a.getMagnitude(0, length)), "the repeated render has sound in it");
                check(worst < 1.0e-6f, "rendering the same mix twice gives the same file (worst error "
                                           + juce::String(worst, 7) + ")");
            }

            firstReader.reset();
            secondReader.reset();
            root.deleteRecursively();
        }
    }

    // --- Stem export: one file per track, adding back up to the mixdown -----
    {
        djr::Mixer stemMixer;
        stemMixer.prepare(sampleRate, blockSize);

        // Default tracks: Drums, Bass, Pad, Vox, FX, Keys.
        auto* bass = dynamic_cast<djr::MidiTrack*>(stemMixer.getTrack(1));
        auto* pad = dynamic_cast<djr::MidiTrack*>(stemMixer.getTrack(2));
        auto* keys = dynamic_cast<djr::MidiTrack*>(stemMixer.getTrack(5));
        auto* bus = stemMixer.addTrack(std::make_unique<djr::BusTrack>("Glue Bus"));
        check(bass != nullptr && pad != nullptr && keys != nullptr && bus != nullptr,
              "the stem session has its tracks");

        if (bass != nullptr && pad != nullptr && keys != nullptr && bus != nullptr)
        {
            bass->setClipNotes(makeFourBarChord());
            pad->setClipNotes(makeFourBarChord());
            keys->setClipNotes(makeFourBarChord());

            // Fader, pan and a bus with its own fader all have to end up in
            // the stem, or the stems would not add back up to the mix.
            pad->setVolume(0.4f);
            pad->setPan(-0.6f);
            check(stemMixer.setTrackOutput(1, stemMixer.indexOf(bus)), "bass can be routed through the bus");
            bus->setVolume(0.5f);
            keys->setMuted(true);

            const auto stemIndices = djr::ExportManager::stemTrackIndices(stemMixer);
            check(std::find(stemIndices.begin(), stemIndices.end(), 5) == stemIndices.end(),
                  "a muted track gets no stem");
            check(std::find(stemIndices.begin(), stemIndices.end(), stemMixer.indexOf(bus)) == stemIndices.end(),
                  "a bus gets no stem of its own");

            const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("djr_engine_test_stems");
            root.deleteRecursively();

            djr::ExportManager exporter;
            djr::ExportManager::Options options;
            options.sampleRate = sampleRate;
            options.blockSize = blockSize;
            options.tempoBpm = tempoBpm;
            options.lengthBeats = 4.0;
            options.songMode = false;
            options.bitDepth = 32;
            options.trimSilentTail = false;

            const auto mixFile = root.getChildFile("mix.wav");
            juce::String mixError;
            check(exporter.render(stemMixer, mixFile, options, mixError),
                  "the reference mixdown renders" + (mixError.isEmpty() ? juce::String() : ": " + mixError));

            // Normalising would scale each stem on its own; renderStems must
            // ignore it so the levels still match the mix.
            auto stemRequest = options;
            stemRequest.normalise = true;
            stemRequest.trimSilentTail = true;

            const auto folder = root.getChildFile("stems");
            std::vector<djr::ExportManager::Stem> stems;
            juce::StringArray skipped;
            juce::String stemError;
            auto lastProgress = 0.0;
            const auto rendered = exporter.renderStems(stemMixer, folder, stemRequest, stems, skipped, stemError,
                                                       [&lastProgress] (double p) { lastProgress = p; });

            check(rendered, "stem export reports success" + (stemError.isEmpty() ? juce::String() : ": " + stemError));
            check(lastProgress > 0.99, "stem progress reaches the end");
            check(stemMixer.getIsolatedTrack() == -1, "the mixer plays every track again afterwards");
            check(stems.size() == 2, "only the two audible tracks get a stem (got "
                                         + juce::String(static_cast<int>(stems.size())) + ")");
            check(skipped.contains("Drums") && skipped.contains("Vox") && skipped.contains("FX"),
                  "empty tracks are reported as skipped, not written: " + skipped.joinIntoString(", "));
            check(folder.getNumberOfChildFiles(juce::File::findFiles) == static_cast<int>(stems.size()),
                  "no empty files are left behind in the stem folder");

            if (stems.size() == 2)
            {
                check(stems[0].file.getFileName() == "02 Bass.wav" && stems[1].file.getFileName() == "03 Pad.wav",
                      "stems are named by mixer position: " + stems[0].file.getFileName()
                          + ", " + stems[1].file.getFileName());
            }

            juce::AudioFormatManager formats;
            formats.registerBasicFormats();

            const auto readAll = [&formats] (const juce::File& file)
            {
                juce::AudioBuffer<float> buffer;
                std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));

                if (reader != nullptr)
                {
                    buffer.setSize(static_cast<int>(reader->numChannels), static_cast<int>(reader->lengthInSamples));
                    reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, true);
                }

                return buffer;
            };

            const auto mix = readAll(mixFile);
            juce::AudioBuffer<float> sum(mix.getNumChannels(), mix.getNumSamples());
            sum.clear();
            auto lengthsMatch = mix.getNumSamples() > 0;
            auto everyStemSounds = true;

            for (const auto& stem : stems)
            {
                const auto audio = readAll(stem.file);
                lengthsMatch = lengthsMatch && audio.getNumSamples() == mix.getNumSamples()
                                            && audio.getNumChannels() == mix.getNumChannels();
                everyStemSounds = everyStemSounds && ! isSilent(audio.getMagnitude(0, audio.getNumSamples()));

                if (audio.getNumSamples() == sum.getNumSamples() && audio.getNumChannels() == sum.getNumChannels())
                    for (int channel = 0; channel < sum.getNumChannels(); ++channel)
                        sum.addFrom(channel, 0, audio, channel, 0, sum.getNumSamples());
            }

            check(lengthsMatch, "every stem is exactly as long as the mixdown");
            check(everyStemSounds, "every stem written has sound in it");

            auto worst = 0.0f;
            for (int channel = 0; channel < sum.getNumChannels(); ++channel)
                for (int i = 0; i < sum.getNumSamples(); ++i)
                    worst = std::max(worst, std::abs(sum.getSample(channel, i) - mix.getSample(channel, i)));

            check(! isSilent(mix.getMagnitude(0, mix.getNumSamples())), "the reference mixdown has sound in it");
            check(worst < 1.0e-4f, "the stems add up to the mixdown (worst error "
                                       + juce::String(worst, 7) + ")");

            // The user's own solo does not decide what a stem contains.
            pad->setSoloed(true);
            const auto soloFolder = root.getChildFile("solo");
            check(exporter.renderStems(stemMixer, soloFolder, options, stems, skipped, stemError)
                      && stems.size() == 2,
                  "a soloed track does not silence the other stems");
            pad->setSoloed(false);

            check(djr::ExportManager::stemFileName(9, "  Lead/Synth: 1 ", djr::ExportManager::Format::flac)
                      == "10 LeadSynth 1.flac",
                  "stem file names drop characters a file system refuses: "
                      + djr::ExportManager::stemFileName(9, "  Lead/Synth: 1 ", djr::ExportManager::Format::flac));

            root.deleteRecursively();
        }
    }

    // --- Stems: sends, shared bus effects, and nothing to export ------------
    {
        const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                              .getChildFile("djr_engine_test_stems_routing");
        root.deleteRecursively();

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        const auto readAll = [&formats] (const juce::File& file)
        {
            juce::AudioBuffer<float> buffer;
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));

            if (reader != nullptr)
            {
                buffer.setSize(static_cast<int>(reader->numChannels), static_cast<int>(reader->lengthInSamples));
                reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, true);
            }

            return buffer;
        };

        djr::ExportManager::Options options;
        options.sampleRate = sampleRate;
        options.blockSize = blockSize;
        options.tempoBpm = tempoBpm;
        options.lengthBeats = 4.0;
        options.songMode = false;
        options.bitDepth = 32;
        options.trimSilentTail = false;

        // Renders the mixdown, then the stems, and returns how far the stems'
        // sum strays from the mixdown (or -1 when either could not be read).
        const auto stemsVersusMix = [&] (djr::Mixer& mixer, const juce::String& name,
                                         std::vector<djr::ExportManager::Stem>& stems)
        {
            djr::ExportManager exporter;
            const auto mixFile = root.getChildFile(name + " mix.wav");
            juce::String error;
            juce::StringArray skipped;

            if (! exporter.render(mixer, mixFile, options, error)
                || ! exporter.renderStems(mixer, root.getChildFile(name), options, stems, skipped, error))
                return -1.0f;

            const auto mix = readAll(mixFile);
            juce::AudioBuffer<float> sum(mix.getNumChannels(), mix.getNumSamples());
            sum.clear();

            for (const auto& stem : stems)
            {
                const auto audio = readAll(stem.file);

                if (audio.getNumSamples() != sum.getNumSamples() || audio.getNumChannels() != sum.getNumChannels())
                    return -1.0f;

                for (int channel = 0; channel < sum.getNumChannels(); ++channel)
                    sum.addFrom(channel, 0, audio, channel, 0, sum.getNumSamples());
            }

            auto worst = 0.0f;
            for (int channel = 0; channel < sum.getNumChannels(); ++channel)
                for (int i = 0; i < sum.getNumSamples(); ++i)
                    worst = std::max(worst, std::abs(sum.getSample(channel, i) - mix.getSample(channel, i)));

            return isSilent(mix.getMagnitude(0, mix.getNumSamples())) ? -1.0f : worst;
        };

        // A track whose main output goes into a muted group but which still
        // sends to an open reverb bus is heard in the mix - so it needs a stem.
        {
            djr::Mixer mixer;
            mixer.prepare(sampleRate, blockSize);
            auto* bass = dynamic_cast<djr::MidiTrack*>(mixer.getTrack(1));
            auto* group = mixer.addTrack(std::make_unique<djr::BusTrack>("Group"));
            auto* reverb = mixer.addTrack(std::make_unique<djr::BusTrack>("Reverb"));
            check(bass != nullptr && group != nullptr && reverb != nullptr, "the send session has its tracks");

            if (bass != nullptr && group != nullptr && reverb != nullptr)
            {
                bass->setClipNotes(makeFourBarChord());
                check(mixer.setTrackOutput(1, mixer.indexOf(group)), "bass can go into the group");
                check(mixer.setTrackSend(1, 0, djr::TrackSend { mixer.indexOf(reverb), 0.5f, false }),
                      "bass can send to the reverb bus");
                group->setMuted(true);

                const auto indices = djr::ExportManager::stemTrackIndices(mixer);
                check(std::find(indices.begin(), indices.end(), 1) != indices.end(),
                      "a track heard only through a send still gets a stem");

                std::vector<djr::ExportManager::Stem> stems;
                const auto worst = stemsVersusMix(mixer, "send", stems);
                check(stems.size() == 1 && worst >= 0.0f && worst < 1.0e-4f,
                      "the send-only stem adds up to the mixdown (stems "
                          + juce::String(static_cast<int>(stems.size())) + ", worst error " + juce::String(worst, 7) + ")");

                // And with the send switched off nothing of it reaches master.
                mixer.setTrackSend(1, 0, djr::TrackSend {});
                const auto none = djr::ExportManager::stemTrackIndices(mixer);
                check(std::find(none.begin(), none.end(), 1) == none.end(),
                      "a track routed only into a muted bus gets no stem");
            }
        }

        // An echo on a bus that two stems run through must not carry the end
        // of one render into the start of the next.
        {
            djr::Mixer mixer;
            mixer.prepare(sampleRate, blockSize);
            auto* bass = dynamic_cast<djr::MidiTrack*>(mixer.getTrack(1));
            auto* pad = dynamic_cast<djr::MidiTrack*>(mixer.getTrack(2));
            auto* bus = mixer.addTrack(std::make_unique<djr::BusTrack>("Echo Bus"));
            check(bass != nullptr && pad != nullptr && bus != nullptr, "the echo session has its tracks");

            if (bass != nullptr && pad != nullptr && bus != nullptr)
            {
                bass->setClipNotes(makeFourBarChord());
                pad->setClipNotes(makeFourBarChord());
                mixer.setTrackOutput(1, mixer.indexOf(bus));
                mixer.setTrackOutput(2, mixer.indexOf(bus));

                auto echo = std::make_unique<FakeEchoPluginInstance>();
                echo->prepareToPlay(sampleRate, blockSize);
                bus->addPlugin(std::move(echo));

                std::vector<djr::ExportManager::Stem> stems;
                const auto worst = stemsVersusMix(mixer, "echo", stems);
                check(stems.size() == 2 && worst >= 0.0f && worst < 1.0e-4f,
                      "stems through a shared echo bus add up to the mixdown (stems "
                          + juce::String(static_cast<int>(stems.size())) + ", worst error " + juce::String(worst, 7) + ")");
            }
        }

        // Nothing to export leaves no empty folder behind, and is not
        // reported as a success.
        {
            djr::Mixer mixer;               // default tracks, no notes: audible but silent
            mixer.prepare(sampleRate, blockSize);

            djr::ExportManager exporter;
            std::vector<djr::ExportManager::Stem> stems;
            juce::StringArray skipped;
            juce::String error;
            const auto silentFolder = root.getChildFile("all silent");
            const auto ok = exporter.renderStems(mixer, silentFolder, options, stems, skipped, error);
            check(! ok && error.isNotEmpty() && stems.empty(),
                  "a project where every track renders silent is an error, not \"0 stems exported\"");
            check(! silentFolder.exists(), "and it leaves no empty stem folder behind");

            for (int index = 0; index < mixer.getNumTracks(); ++index)
                mixer.getTrack(index)->setMuted(true);

            const auto mutedFolder = root.getChildFile("all muted");
            error.clear();
            check(! exporter.renderStems(mixer, mutedFolder, options, stems, skipped, error) && error.isNotEmpty(),
                  "a project with every track muted has nothing to export");
            check(! mutedFolder.exists(), "and creates no stem folder either");

            // A folder that was already there is the user's: it stays.
            const auto existing = root.getChildFile("existing");
            existing.createDirectory();
            exporter.renderStems(mixer, existing, options, stems, skipped, error);
            check(existing.isDirectory(), "a folder that already existed is never removed");
        }

        root.deleteRecursively();
    }

    // --- Export formats, bit depths and normalising --------------------------
    {
        using Format = djr::ExportManager::Format;

        check(djr::ExportManager::resolveBitDepth(Format::flac, 32) == 24,
              "FLAC cannot hold float, so 32 bit comes down to 24");
        check(djr::ExportManager::resolveBitDepth(Format::aiff, 32) == 24,
              "AIFF export also tops out at 24 bit");
        check(djr::ExportManager::resolveBitDepth(Format::wav, 32) == 32, "wav keeps 32 bit float");
        check(djr::ExportManager::resolveBitDepth(Format::wav, 8) == 16,
              "a depth below every option goes up to the shallowest one");

        djr::Mixer formatMixer;
        formatMixer.prepare(sampleRate, blockSize);

        auto* voice = findFirstMidiTrack(formatMixer);
        check(voice != nullptr, "there is a track for the format export check");

        if (voice != nullptr)
        {
            voice->setClipNotes(makeFourBarChord());

            juce::AudioFormatManager formats;
            formats.registerBasicFormats();

            const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                    .getChildFile("djr_engine_test_export_formats");
            folder.deleteRecursively();

            djr::ExportManager exporter;
            djr::ExportManager::Options options;
            options.sampleRate = sampleRate;
            options.blockSize = blockSize;
            options.tempoBpm = tempoBpm;
            options.lengthBeats = 4.0;
            options.songMode = false;

            // Renders, reads the whole file back, and hands back its peak.
            const auto renderAndRead = [&] (const juce::File& file, int& bitsOut, bool& floatOut,
                                            juce::String& formatNameOut)
            {
                juce::String error;
                const auto ok = exporter.render(formatMixer, file, options, error);
                check(ok, "export to " + file.getFileName() + " succeeds" + (error.isEmpty() ? juce::String() : ": " + error));

                std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
                check(reader != nullptr, file.getFileName() + " can be read back");

                if (reader == nullptr)
                    return -1.0f;

                bitsOut = static_cast<int>(reader->bitsPerSample);
                floatOut = reader->usesFloatingPointData;
                formatNameOut = reader->getFormatName();

                juce::AudioBuffer<float> readBack(static_cast<int>(reader->numChannels),
                                                  static_cast<int>(reader->lengthInSamples));
                reader->read(&readBack, 0, readBack.getNumSamples(), 0, true, true);

                auto peak = 0.0f;
                for (int channel = 0; channel < readBack.getNumChannels(); ++channel)
                    peak = std::max(peak, readBack.getMagnitude(channel, 0, readBack.getNumSamples()));

                return peak;
            };

            struct Case { Format format; int requested; int expectedBits; bool expectedFloat; const char* name; };
            const Case cases[] {
                { Format::wav,  16, 16, false, "WAV" },
                { Format::wav,  32, 32, true,  "WAV" },
                { Format::flac, 16, 16, false, "FLAC" },
                { Format::flac, 24, 24, false, "FLAC" },
                { Format::flac, 32, 24, false, "FLAC" },
                { Format::aiff, 24, 24, false, "AIFF" },
            };

            for (const auto& c : cases)
            {
                options.format = c.format;
                options.bitDepth = c.requested;
                options.normalise = false;

                const auto file = folder.getChildFile("mix-" + juce::String(c.requested)
                                                      + djr::ExportManager::extensionFor(c.format));
                int bits = 0;
                bool isFloat = false;
                juce::String formatName;
                const auto peak = renderAndRead(file, bits, isFloat, formatName);
                const auto label = juce::String(c.name) + " " + juce::String(c.requested) + " bit";

                check(formatName.containsIgnoreCase(c.name), label + " is written as " + c.name + " (got " + formatName + ")");
                check(bits == c.expectedBits, label + " is stored at " + juce::String(c.expectedBits)
                                                  + " bit (got " + juce::String(bits) + ")");
                check(isFloat == c.expectedFloat, label + (c.expectedFloat ? " is float" : " is integer"));
                check(! isSilent(peak), label + " contains audio, not silence");
            }

            // Normalising: the loudest sample lands on the target, whatever
            // the mix's own level was. 24-bit integer rounding is far below
            // the tolerance here.
            options.format = Format::wav;
            options.bitDepth = 24;
            options.normalise = false;
            int bits = 0;
            bool isFloat = false;
            juce::String formatName;
            const auto rawPeak = renderAndRead(folder.getChildFile("raw.wav"), bits, isFloat, formatName);

            options.normalise = true;
            options.normaliseTargetDb = -0.3f;
            const auto normalisedPeak = renderAndRead(folder.getChildFile("normalised.wav"), bits, isFloat, formatName);
            const auto target = juce::Decibels::decibelsToGain(-0.3f);

            check(std::abs(normalisedPeak - target) < 0.002f,
                  "a normalised export peaks at -0.3 dBFS (raw " + juce::String(rawPeak, 4)
                      + ", normalised " + juce::String(normalisedPeak, 4) + ")");
            check(std::abs(rawPeak - target) > 0.01f,
                  "and the raw mix did not already peak there, so normalising actually did something");

            // No scratch file is left behind next to the export.
            auto leftovers = 0;
            for (const auto& entry : juce::RangedDirectoryIterator(folder, false, "*", juce::File::findFiles, juce::File::FollowSymlinks::no))
                if (entry.getFile().getFileName().contains("rendering"))
                    ++leftovers;

            check(leftovers == 0, "the hidden scratch render is removed after export");

            folder.deleteRecursively();
        }
    }

    // --- The export tail keeps advancing, not stuck replaying one block -----
    // The bug: the render loop lost `beat = context.endBeat` in its tail
    // phase, so every tail block re-read the exact same source position. A
    // frozen track reads straight from its render at `context.startBeat`, so
    // freezing a source whose loudness ramps up over time makes a frozen
    // beat directly audible: the whole tail would stay as quiet as its very
    // first instant instead of following the ramp.
    {
        djr::Mixer tailMixer;
        tailMixer.prepare(sampleRate, blockSize);

        auto* track = findFirstMidiTrack(tailMixer);
        check(track != nullptr, "there is a track to freeze for the tail check");

        if (track != nullptr)
        {
            const auto sourceFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                        .getChildFile("djr_engine_test_tail_source.wav");
            sourceFile.deleteFile();

            // Quiet for the first two seconds - what the main render plays -
            // then a steady amplitude ramp for two more, long enough to cover
            // the export's 1.5 second tail with room to spare.
            {
                juce::WavAudioFormat wavFormat;
                std::unique_ptr<juce::FileOutputStream> stream(sourceFile.createOutputStream());
                std::unique_ptr<juce::AudioFormatWriter> writer(
                    wavFormat.createWriterFor(stream.get(), sampleRate, 2, 16, {}, 0));

                check(writer != nullptr, "tail source writer opens");

                if (writer != nullptr)
                {
                    stream.release();

                    const auto totalSamples = static_cast<int>(sampleRate * 4.0);
                    juce::AudioBuffer<float> source(2, totalSamples);
                    double phase = 0.0;

                    for (int sample = 0; sample < totalSamples; ++sample)
                    {
                        const auto seconds = sample / sampleRate;
                        const auto amplitude = seconds < 2.0 ? 0.4 : 0.05 + (seconds - 2.0) / 2.0 * 0.85;
                        const auto value = static_cast<float>(std::sin(phase) * amplitude);
                        phase += juce::MathConstants<double>::twoPi * 220.0 / sampleRate;

                        for (int channel = 0; channel < 2; ++channel)
                            source.setSample(channel, sample, value);
                    }

                    writer->writeFromAudioSampleBuffer(source, 0, totalSamples);
                    writer.reset();
                }
            }

            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            juce::String loadError;
            auto tailClip = djr::AudioClip::createFromFile(sourceFile, sampleRate, formats, loadError);
            check(tailClip != nullptr, "the tail source loads back as a clip: " + loadError);

            if (tailClip != nullptr)
            {
                tailClip->setWarpEnabled(false);
                track->setFrozenAudio(std::move(tailClip));

                const auto renderFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                            .getChildFile("djr_engine_test_tail_export.wav");
                renderFile.deleteFile();

                djr::ExportManager tailExporter;
                djr::ExportManager::Options tailOptions;
                tailOptions.sampleRate = sampleRate;
                tailOptions.blockSize = blockSize;
                tailOptions.tempoBpm = tempoBpm;
                tailOptions.lengthBeats = 4.0; // two seconds at 120 BPM
                tailOptions.songMode = false;

                juce::String tailError;
                const auto tailRendered = tailExporter.render(tailMixer, renderFile, tailOptions, tailError);
                check(tailRendered, "the tail export renders: " + tailError);

                if (tailRendered)
                {
                    juce::AudioFormatManager readFormats;
                    readFormats.registerBasicFormats();
                    std::unique_ptr<juce::AudioFormatReader> tailReader(readFormats.createReaderFor(renderFile));
                    check(tailReader != nullptr, "the tail export can be read back");

                    if (tailReader != nullptr)
                    {
                        const auto mainSamples = static_cast<juce::int64>(sampleRate * 2.0);
                        check(tailReader->lengthInSamples > mainSamples,
                              "the export has a tail past the main render");

                        const auto tailLength = tailReader->lengthInSamples - mainSamples;
                        const auto probeLength = static_cast<int>(juce::jmin<juce::int64>(
                            tailLength / 4, static_cast<juce::int64>(sampleRate * 0.2)));

                        if (probeLength > 0)
                        {
                            juce::AudioBuffer<float> earlyTail(static_cast<int>(tailReader->numChannels), probeLength);
                            tailReader->read(&earlyTail, 0, probeLength, mainSamples, true, true);

                            juce::AudioBuffer<float> lateTail(static_cast<int>(tailReader->numChannels), probeLength);
                            tailReader->read(&lateTail, 0, probeLength,
                                             tailReader->lengthInSamples - probeLength, true, true);

                            auto earlyPeak = 0.0f;
                            auto latePeak = 0.0f;

                            for (int channel = 0; channel < earlyTail.getNumChannels(); ++channel)
                            {
                                earlyPeak = std::max(earlyPeak, earlyTail.getMagnitude(channel, 0, probeLength));
                                latePeak = std::max(latePeak, lateTail.getMagnitude(channel, 0, probeLength));
                            }

                            check(latePeak > earlyPeak * 1.3f,
                                  "the tail keeps advancing through the frozen source instead of "
                                  "repeating its first block");
                        }
                    }

                    tailReader.reset();
                }

                renderFile.deleteFile();
            }

            sourceFile.deleteFile();
        }
    }

    // --- Recording writes a real file ---------------------------------------
    {
        const auto wav = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("djr_engine_test_take.wav");
        wav.deleteFile();

        djr::Recorder recorder;
        check(recorder.startRecording(wav, sampleRate, 2), "recorder opens a wav file");

        juce::AudioBuffer<float> tone(2, blockSize);
        double phase = 0.0;

        for (int block = 0; block < 90; ++block)
        {
            for (int sample = 0; sample < blockSize; ++sample)
            {
                const auto value = static_cast<float>(std::sin(phase)) * 0.5f;
                phase += juce::MathConstants<double>::twoPi * 440.0 / sampleRate;

                for (int channel = 0; channel < tone.getNumChannels(); ++channel)
                    tone.setSample(channel, sample, value);
            }

            recorder.processInputBlock(tone.getArrayOfReadPointers(), 2, blockSize);
        }

        check(recorder.isRecording(), "recorder reports itself active");
        recorder.stop();
        check(! recorder.isRecording(), "stop closes the recorder");

        check(wav.existsAsFile() && wav.getSize() > 1024, "the take is written to disk");

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        if (auto reader = std::unique_ptr<juce::AudioFormatReader>(formats.createReaderFor(wav)))
        {
            check(reader->numChannels == 2, "the take is stereo");
            check(std::abs(reader->sampleRate - sampleRate) < 1.0, "the take keeps the device sample rate");

            juce::AudioBuffer<float> readBack(static_cast<int>(reader->numChannels), blockSize);
            reader->read(&readBack, 0, blockSize, blockSize * 10, true, true);
            check(! isSilent(readBack.getMagnitude(0, 0, blockSize)), "the take contains the audio we fed in");
        }
        else
        {
            check(false, "the take can be read back");
        }

        wav.deleteFile();
    }

    // --- MIDI recording captures what was played ----------------------------
    {
        juce::AudioDeviceManager devices;
        djr::Transport recordTransport;
        djr::MidiEngine midi(devices, recordTransport);

        midi.setRecordingArmed(true);
        recordTransport.setPositionBeats(2.0);
        midi.postLiveMessage(juce::MidiMessage::noteOn(1, 60, 0.8f));

        recordTransport.setPositionBeats(3.0);
        midi.postLiveMessage(juce::MidiMessage::noteOff(1, 60));

        const auto captured = midi.takeRecordedNotes();
        check(captured.size() == 1, "a played note is captured while armed");

        if (! captured.isEmpty())
        {
            const auto& note = captured.getReference(0);
            check(note.pitch == 60, "the captured note keeps its pitch");
            check(std::abs(note.startBeat - 2.0) < 1.0e-6, "the note starts where the transport was");
            check(std::abs(note.lengthBeats - 1.0) < 1.0e-6, "the note length matches how long it was held");
        }

        check(midi.takeRecordedNotes().isEmpty(), "collecting drains the queue");

        midi.setRecordingArmed(false);
        midi.discardRecordedNotes();
        midi.postLiveMessage(juce::MidiMessage::noteOn(1, 62, 0.8f));
        midi.postLiveMessage(juce::MidiMessage::noteOff(1, 62));
        check(midi.takeRecordedNotes().isEmpty(), "nothing is captured once disarmed");
    }

    // --- A controller ticked in Preferences -> MIDI reaches the engine ------
    // Ticking an input only opens it in the device manager; MidiEngine has to
    // be listening to it as well, or the controller shows up, opens, and is
    // never heard. ALSA's kernel "Midi Through" port loops what is sent to it
    // back out as an input, so it stands in for a real controller here.
    {
        juce::String throughInput, throughOutput;

        for (const auto& device : juce::MidiInput::getAvailableDevices())
            if (device.name.containsIgnoreCase("Midi Through"))
                throughInput = device.identifier;

        for (const auto& device : juce::MidiOutput::getAvailableDevices())
            if (device.name.containsIgnoreCase("Midi Through"))
                throughOutput = device.identifier;

        auto output = throughOutput.isNotEmpty() ? juce::MidiOutput::openDevice(throughOutput) : nullptr;

        if (throughInput.isEmpty() || output == nullptr)
        {
            std::cout << "skip : no ALSA Midi Through port, hardware MIDI input check skipped\n";
        }
        else
        {
            juce::AudioDeviceManager devices;
            djr::Transport inputTransport;
            djr::MidiEngine midi(devices, inputTransport);

            // What the on-screen keys are lit from: the controller sounded, but
            // the keys never heard about it and stayed dark.
            juce::Array<juce::MidiMessage> mirrored;
            auto mirroredOnMessageThread = true;
            midi.onHardwareMessage = [&] (const juce::MidiMessage& message)
            {
                mirroredOnMessageThread = mirroredOnMessageThread
                                       && juce::MessageManager::getInstance()->isThisTheMessageThread();
                mirrored.add(message);
            };

            // What the Preferences checkbox does.
            devices.setMidiInputDeviceEnabled(throughInput, true);

            output->sendMessageNow(juce::MidiMessage::noteOn(1, 64, 0.5f));

            const auto deadline = juce::Time::getMillisecondCounter() + 2000;

            while (midi.getLastNote() != 64 && juce::Time::getMillisecondCounter() < deadline)
                juce::Thread::sleep(5);

            check(midi.getLastNote() == 64,
                  "a note from an input enabled in the device manager reaches MidiEngine");

            output->sendMessageNow(juce::MidiMessage::noteOff(1, 64));

            const auto mirrorDeadline = juce::Time::getMillisecondCounter() + 2000;

            while (mirrored.size() < 2 && juce::Time::getMillisecondCounter() < mirrorDeadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil(10);

            check(mirrored.size() == 2
                      && mirrored.getReference(0).isNoteOn() && mirrored.getReference(0).getNoteNumber() == 64
                      && mirrored.getReference(1).isNoteOff() && mirrored.getReference(1).getNoteNumber() == 64,
                  "a controller's note on and off are handed on so the on-screen keys light up");
            check(mirroredOnMessageThread, "the controller's notes are handed on on the message thread");

            // The on-screen keyboard posts its own notes; echoing those back
            // would feed them into the engine a second time.
            mirrored.clearQuick();
            midi.postLiveMessage(juce::MidiMessage::noteOn(1, 67, 0.5f));
            midi.postLiveMessage(juce::MidiMessage::noteOff(1, 67));
            juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
            check(mirrored.isEmpty(), "notes from the on-screen keyboard are not handed back to it");

            devices.setMidiInputDeviceEnabled(throughInput, false);
            midi.onHardwareMessage = nullptr;
        }
    }

    // --- Time stretch: the tempo moves, the pitch does not ------------------
    {
        const auto stretchRate = 44100.0;
        const auto seconds = 2.0;
        const auto toneHz = 440.0;
        const auto length = static_cast<int>(stretchRate * seconds);

        juce::AudioBuffer<float> tone(1, length);

        for (int i = 0; i < length; ++i)
            tone.setSample(0, i, std::sin(juce::MathConstants<double>::twoPi * toneHz
                                              * static_cast<double>(i) / stretchRate));

        // Counting rising zero crossings is enough to read a sine's pitch, and
        // needs nothing a test would have to pull in.
        const auto measureHz = [stretchRate] (const juce::AudioBuffer<float>& buffer)
        {
            auto crossings = 0;

            for (int i = 1; i < buffer.getNumSamples(); ++i)
                if (buffer.getSample(0, i - 1) <= 0.0f && buffer.getSample(0, i) > 0.0f)
                    ++crossings;

            const auto duration = buffer.getNumSamples() / stretchRate;
            return duration > 0.0 ? crossings / duration : 0.0;
        };

        check(std::abs(measureHz(tone) - toneHz) < 2.0, "the test tone reads as its own pitch");

        // Slower: the same audio spread over more time.
        const auto slower = djr::TimeStretch::process(tone, 0.5);
        check(std::abs(slower.getNumSamples() - length * 2) < stretchRate * 0.05,
              "stretching to half speed makes the audio about twice as long");
        check(std::abs(measureHz(slower) - toneHz) < 10.0,
              "and leaves the pitch where it was");

        // Faster, the direction a warped loop usually goes.
        const auto faster = djr::TimeStretch::process(tone, 2.0);
        check(std::abs(faster.getNumSamples() - length / 2) < stretchRate * 0.05,
              "stretching to double speed makes it about half as long");
        check(std::abs(measureHz(faster) - toneHz) < 10.0,
              "and still leaves the pitch alone");

        // The comparison that gives the feature its name: resampling, which is
        // what the old warp did, moves the pitch by exactly the rate.
        juce::AudioBuffer<float> resampled(1, length / 2);

        for (int i = 0; i < resampled.getNumSamples(); ++i)
            resampled.setSample(0, i, tone.getSample(0, juce::jmin(length - 1, i * 2)));

        check(measureHz(resampled) > toneHz * 1.5,
              "resampling the same tone does move its pitch, which is the difference");

        const auto unchanged = djr::TimeStretch::process(tone, 1.0);
        check(unchanged.getNumSamples() == length,
              "a rate of one returns the audio at its own length");
    }

    // --- Latency compensation: the delay that lines tracks up ---------------
    {
        const auto pdcRate = 48000.0;
        const auto pdcBlock = 64;

        djr::AlignmentDelay delay;
        delay.prepare(1, pdcRate);

        const auto impulseAt = [&delay, pdcBlock] (int blocks)
        {
            // One impulse in the very first sample, then silence. Where it comes
            // out is exactly how many samples the line is holding.
            for (int block = 0; block < blocks; ++block)
            {
                juce::AudioBuffer<float> buffer(1, pdcBlock);
                buffer.clear();

                if (block == 0)
                    buffer.setSample(0, 0, 1.0f);

                delay.process(buffer);

                for (int sample = 0; sample < pdcBlock; ++sample)
                    if (buffer.getSample(0, sample) > 0.5f)
                        return block * pdcBlock + sample;
            }

            return -1;
        };

        delay.setDelaySamples(0);
        delay.reset();
        check(impulseAt(1) == 0, "no compensation leaves the audio where it was");

        delay.setDelaySamples(17);
        delay.reset();
        check(impulseAt(1) == 17, "a delay shorter than a block lands on the right sample");

        // The case that catches an off-by-one in the wrap: the impulse has to
        // survive being written in one block and read back in a later one.
        delay.setDelaySamples(pdcBlock + 5);
        delay.reset();
        check(impulseAt(4) == pdcBlock + 5, "a delay longer than a block still lands right");

        delay.setDelaySamples(1000000);
        check(delay.getDelaySamples() <= static_cast<int>(pdcRate * djr::AlignmentDelay::maxDelaySeconds),
              "an absurd delay is clamped to what the line can hold");

        // Preparing again at a lower rate makes the line shorter. A delay left
        // over from the faster one would send process() reading at a negative
        // index - writePosition - delay + capacity drops below zero, and C++
        // leaves that remainder negative - so it has to be clamped again there.
        delay.setDelaySamples(1000000);
        delay.prepare(1, 8000.0);

        check(delay.getDelaySamples()
                  <= static_cast<int>(8000.0 * djr::AlignmentDelay::maxDelaySeconds),
              "and clamped again when a slower rate shortens the line");

        // Actually read it back at that delay: this is what a sanitizer build
        // has to walk over if the clamp ever goes missing again.
        juce::AudioBuffer<float> shortened(1, pdcBlock);
        shortened.clear();
        delay.process(shortened);
    }

    // --- Latency compensation: what the mixer works out ---------------------
    {
        djr::Mixer pdcMixer;
        pdcMixer.prepare(48000.0, 256);
        pdcMixer.refreshLatencyCompensation();

        // Nothing in the session reports latency, so nobody waits for anybody.
        check(pdcMixer.getReportedLatencySamples() == 0,
              "a session with no plugins reports no latency to compensate");
        check(pdcMixer.getLatencyCompensationSamples(0) == 0,
              "and holds no track back");

        // The arithmetic, without needing a plugin that reports latency.
        // Two sources straight to master, one of them slow.
        {
            auto longest = 0;
            const auto holds = djr::Mixer::computeLatencyHolds({ 0, 100 },
                                                               { false, false },
                                                               { -1, -1 },
                                                               longest);
            check(longest == 100, "the slowest track sets what everything waits for");
            check(holds.size() == 2 && holds[0] == 100,
                  "the track with no latency is held back to match it");
            check(holds.size() == 2 && holds[1] == 0,
                  "and the slow one is not held back at all");
        }

        // Track 0 -> bus 2 -> master, track 1 straight to master. The bus adds
        // fifty of its own, so track 1 has to wait for the whole path.
        {
            auto longest = 0;
            const auto holds = djr::Mixer::computeLatencyHolds({ 0, 0, 50 },
                                                               { false, false, true },
                                                               { 2, -1, -1 },
                                                               longest);
            check(longest == 50, "a bus's own latency counts towards the path through it");
            check(holds.size() == 3 && holds[0] == 0,
                  "the track feeding the bus waits for nothing");
            check(holds.size() == 3 && holds[1] == 50,
                  "the track going straight out waits for the bus");
            check(holds.size() == 3 && holds[2] == 0,
                  "and the bus is never held back itself");
        }

        // Two sources into the same bus, one slow. They have to meet at the
        // bus input, not merely at the master.
        {
            auto longest = 0;
            const auto holds = djr::Mixer::computeLatencyHolds({ 20, 0, 50 },
                                                               { false, false, true },
                                                               { 2, 2, -1 },
                                                               longest);
            check(longest == 70, "the longest path runs through the slower source");
            check(holds.size() == 3 && holds[0] == 0 && holds[1] == 20,
                  "two sources into one bus are lined up with each other");
        }
    }

    // --- The mixer is sized for the device's real channel count -------------
    // The bug: prepare() always sized the summing buffers and the alignment
    // delays for two channels, no matter what was asked for. A device with
    // more outputs than that would grow the buffers on the audio thread on
    // first use, and the alignment delay - never resized - would go on
    // compensating only its first two channels forever.
    {
        djr::Mixer channelMixer;
        channelMixer.prepare(sampleRate, blockSize, 6);
        check(channelMixer.getPreparedChannelCount() == 6,
              "prepare sizes the mixer for the channel count it is given");

        // The default keeps working for every call site that never mentions one.
        djr::Mixer defaultMixer;
        defaultMixer.prepare(sampleRate, blockSize);
        check(defaultMixer.getPreparedChannelCount() == 2,
              "leaving numChannels out still prepares a stereo mixer");

        // A count past what a track's own plugin chain can carry would just add
        // channels nothing downstream can fill - clamped, not taken as asked.
        djr::Mixer clampedMixer;
        clampedMixer.prepare(sampleRate, blockSize, 64);
        check(clampedMixer.getPreparedChannelCount() == djr::PluginChain::maxPluginChannels,
              "an unreasonable channel count is clamped to what plugins can carry");
    }

    // --- Project round trip: what survives closing the app ------------------
    {
        djr::Project saved;
        saved.tempo = 128.0;

        saved.patternNames.add("Intro");
        saved.patternNames.add("");          // never renamed, keeps its default
        saved.patternLengths.add(8.0);       // pinned to two bars
        saved.patternLengths.add(0.0);       // follows its notes

        djr::ProjectTrackState drums;
        drums.name = "Drums";
        drums.type = "midi";
        drums.laneHeight = 72;
        drums.inputChannel = 1;              // the second socket, on its own
        drums.inputStereo = false;
        saved.tracks.add(drums);

        djr::ProjectTrackState bass;
        bass.name = "Bass";
        bass.type = "midi";
        bass.laneHeight = 0;                 // never resized
        saved.tracks.add(bass);

        djr::Project loaded;
        loaded.fromVar(saved.toVar());

        check(loaded.patternNames.size() >= 2 && loaded.patternNames[0] == "Intro",
              "a pattern name survives a save and load");
        check(loaded.patternNames.size() >= 2 && loaded.patternNames[1].isEmpty(),
              "an unnamed pattern stays unnamed");
        check(loaded.patternLengths.size() >= 2 && std::abs(loaded.patternLengths[0] - 8.0) < 1.0e-9,
              "a pinned pattern length survives");
        check(loaded.patternLengths.size() >= 2 && loaded.patternLengths[1] <= 0.0,
              "an auto length stays auto");
        check(loaded.tracks.size() == 2, "both tracks come back");
        check(loaded.tracks.size() == 2 && loaded.tracks.getReference(0).laneHeight == 72,
              "a resized lane keeps its height");
        check(loaded.tracks.size() == 2 && loaded.tracks.getReference(1).laneHeight == 0,
              "an untouched lane stays on the default");
        check(loaded.tracks.size() == 2 && loaded.tracks.getReference(0).inputChannel == 1,
              "a track remembers which input it records from");
        check(loaded.tracks.size() == 2 && ! loaded.tracks.getReference(0).inputStereo,
              "and remembers that the input is mono");
        check(loaded.tracks.size() == 2 && loaded.tracks.getReference(1).inputChannel == 0
                  && loaded.tracks.getReference(1).inputStereo,
              "a track that was never pointed anywhere keeps the old default");

        // A file written before these fields existed must still open.
        auto* legacy = new juce::DynamicObject();
        legacy->setProperty("name", "Old Project");
        legacy->setProperty("tempo", 120.0);
        djr::Project old;
        old.fromVar(juce::var(legacy));
        check(old.patternNames.isEmpty() && old.patternLengths.isEmpty(),
              "an older project without the new fields still loads");
    }

    // --- A muted note is drawn but never played -----------------------------
    {
        djr::Mixer muteMixer;
        muteMixer.prepare(sampleRate, blockSize);

        auto* track = findFirstMidiTrack(muteMixer);
        check(track != nullptr, "there is a MIDI track for the mute check");

        if (track != nullptr)
        {
            juce::Array<djr::MidiNote> notes;
            notes.add({ 60, 0.9f, 0.0, 2.0, false });
            track->setClipNotes(notes);

            settle(muteMixer);
            check(! isSilent(renderPeak(muteMixer, true, 8)), "an unmuted note sounds");

            notes.getReference(0).muted = true;
            track->setClipNotes(notes);

            settle(muteMixer);
            check(isSilent(renderPeak(muteMixer, true, 8)), "a muted note makes no sound");
            check(track->getClip().getNumNotes() == 1, "but it is still in the clip");

            // And it survives a save and load as muted.
            const auto restored = djr::MidiNote::fromVar(notes.getReference(0).toVar());
            check(restored.muted, "the muted flag survives a save and load");
        }
    }

    // --- Panic (FL's Ctrl+H): every note let go of, at once ------------------
    {
        djr::Mixer mixer;
        mixer.prepare(sampleRate, blockSize);
        auto* track = findFirstMidiTrack(mixer);
        check(track != nullptr, "panic: there is a track to try it on");

        if (track != nullptr)
        {
            const auto index = [&]
            {
                for (int i = 0; i < mixer.getNumTracks(); ++i)
                    if (mixer.getTrack(i) == track)
                        return i;

                return -1;
            }();

            const auto send = [&] (std::initializer_list<juce::MidiMessage> messages)
            {
                juce::MidiBuffer midi;

                for (const auto& message : messages)
                    midi.addEvent(message, 0);

                return renderPeak(mixer, false, 2, nullptr, 0.0, &midi);
            };

            auto owned = std::make_unique<FakeInstrument>();
            auto* instrument = owned.get();
            track->setInstrument(std::move(owned));
            track->setClipNotes({});
            mixer.setLiveMidiTarget(index);

            // A note whose note-off never came: the stuck note panic is for.
            send({ juce::MidiMessage::noteOn(1, 60, 0.9f), juce::MidiMessage::controllerEvent(1, 64, 127) });
            check(! instrument->held.empty(), "panic: a stuck note is sounding");

            mixer.panic();
            check(isSilent(send({})) && instrument->held.empty() && ! instrument->pedal && instrument->soundsOff > 0,
                  "panic: the instrument lets go of every note, the pedal too, and drops what rings");

            check(! isSilent(send({ juce::MidiMessage::noteOn(1, 64, 0.9f) })), "panic: and plays again afterwards");
        }
    }

    // --- A track silenced while a note is held does not keep it ---------------
    // Mute returned before the instrument and solo skipped the track outright,
    // so the note-off that came meanwhile never arrived and the note droned on
    // once the track could be heard again.
    for (const auto solo : { false, true })
    {
        const juce::String how = solo ? "hanging notes: solo elsewhere: " : "hanging notes: mute: ";

        djr::Mixer mixer;
        mixer.prepare(sampleRate, blockSize);
        auto* track = findFirstMidiTrack(mixer);
        auto* other = findFirstAudioTrack(mixer);
        check(track != nullptr && other != nullptr, how + "there are tracks to try it on");

        if (track == nullptr || other == nullptr)
            continue;

        const auto index = [&]
        {
            for (int i = 0; i < mixer.getNumTracks(); ++i)
                if (mixer.getTrack(i) == track)
                    return i;

            return -1;
        }();

        const auto silence = [&] (bool silent) { solo ? other->setSoloed(silent) : track->setMuted(silent); };
        const auto send = [&] (std::initializer_list<juce::MidiMessage> messages)
        {
            juce::MidiBuffer midi;

            for (const auto& message : messages)
                midi.addEvent(message, 0);

            return renderPeak(mixer, false, 2, nullptr, 0.0, &midi);
        };

        auto owned = std::make_unique<FakeInstrument>();
        auto* instrument = owned.get();
        track->setInstrument(std::move(owned));
        track->setClipNotes({});
        mixer.setLiveMidiTarget(index);

        // A key held while the track is silenced, and let go of meanwhile.
        check(! isSilent(send({ juce::MidiMessage::noteOn(1, 60, 0.9f) })), how + "a held key sounds");
        silence(true);
        check(isSilent(send({})), how + "nothing is heard while silenced");
        check(instrument->held.empty(), how + "the instrument is told to let go");
        check(instrument->soundsOff > 0, how + "and to drop what is still ringing");
        send({ juce::MidiMessage::noteOff(1, 60) });
        silence(false);
        check(isSilent(send({})), how + "the note is not there afterwards");

        // Every channel, and the pedal, which holds notes of its own.
        send({ juce::MidiMessage::noteOn(3, 40, 0.9f), juce::MidiMessage::controllerEvent(3, 64, 127) });
        silence(true);
        send({});
        silence(false);
        check(isSilent(send({})) && ! instrument->pedal, how + "nor are other channels or the sustain pedal");

        // Silenced, it costs nothing: one block to let go, then none.
        send({ juce::MidiMessage::noteOn(1, 60, 0.9f) });
        silence(true);
        const auto before = instrument->blocks;
        renderPeak(mixer, false, 20);
        check(instrument->blocks == before + 1, how + "the instrument runs once more and then rests");
        silence(false);

        // Keys pressed again are heard as usual.
        check(! isSilent(send({ juce::MidiMessage::noteOn(1, 62, 0.9f) })), how + "playing afterwards works");
        check(isSilent(send({ juce::MidiMessage::noteOff(1, 62) })) || instrument->held.empty(), how + "and stops when let go");

        // The sequence: silenced inside a note, heard again after its end.
        juce::Array<djr::MidiNote> notes;
        notes.add({ 64, 0.9f, 0.0, 1.0, false });
        track->setClipNotes(notes);
        renderPeak(mixer, false, 2);
        check(! isSilent(renderPeak(mixer, true, 4, nullptr, 0.0)), how + "a sequenced note sounds");
        silence(true);
        renderPeak(mixer, true, 4, nullptr, 1.5);
        silence(false);
        check(isSilent(renderPeak(mixer, true, 4, nullptr, 2.0)), how + "a sequenced note that ended meanwhile is gone");

        // A pad still being held when the track comes back is heard again.
        notes.getReference(0).lengthBeats = 4.0;
        track->setClipNotes(notes);
        renderPeak(mixer, false, 2);
        renderPeak(mixer, true, 4, nullptr, 0.0);
        silence(true);
        check(isSilent(renderPeak(mixer, true, 4, nullptr, 1.0)), how + "a long note is silent while silenced");
        silence(false);
        check(! isSilent(renderPeak(mixer, true, 4, nullptr, 2.0)), how + "and heard again if it is still being held");
        renderPeak(mixer, false, 2);
        check(instrument->held.empty(), how + "and let go of when the transport stops");

        // The same with the preview synth, for a track without an instrument.
        track->setInstrument(nullptr);
        renderPeak(mixer, false, 90);
        check(! isSilent(send({ juce::MidiMessage::noteOn(1, 60, 0.9f) })), how + "the preview synth sounds");
        silence(true);
        send({ juce::MidiMessage::noteOff(1, 60) });
        renderPeak(mixer, false, 90);
        silence(false);
        renderPeak(mixer, false, 1);
        check(isSilent(renderPeak(mixer, false, 2)), how + "the preview synth lets go too");
    }

    // --- Tap tempo ------------------------------------------------------------
    {
        djr::TapTempo tapper;
        const auto near = [] (double a, double b, double tolerance) { return std::abs(a - b) < tolerance; };

        check(tapper.tap(1000.0) == 0.0 && tapper.getNumTaps() == 1, "tap tempo: the first tap has nothing to measure yet");
        check(near(tapper.tap(1500.0), 120.0, 1.0e-9), "tap tempo: two taps half a second apart are 120 BPM");
        check(near(tapper.tap(2000.0), 120.0, 1.0e-9) && near(tapper.tap(2500.0), 120.0, 1.0e-9),
              "tap tempo: steady taps hold the tempo");

        // The last of eight taps 40 ms late: the gap it made is 8% of a beat,
        // and the tempo moves by a seventh of that, not by all of it.
        tapper.reset();
        double last = 0.0;
        for (int i = 0; i < 8; ++i)
            last = tapper.tap(i * 500.0 + (i == 7 ? 40.0 : 0.0));
        check(last < 120.0 && near(last, 120.0, 2.0), "tap tempo: one uneven tap barely moves the tempo");

        // Only the last eight taps count, so the tempo follows a change of speed.
        tapper.reset();
        for (int i = 0; i < 6; ++i)
            tapper.tap(i * 500.0);
        double fast = 0.0;
        for (int i = 1; i <= 8; ++i)
            fast = tapper.tap(2500.0 + i * 400.0);
        check(tapper.getNumTaps() == djr::TapTempo::maxTaps && near(fast, 150.0, 1.0e-6),
              "tap tempo: only the last eight taps count, so it follows a change of speed");

        // A pause starts a new count rather than averaging in the silence.
        const auto afterPause = tapper.tap(2500.0 + 8 * 400.0 + djr::TapTempo::maxGapMs + 1.0);
        check(afterPause == 0.0 && tapper.getNumTaps() == 1, "tap tempo: a long pause starts a new count");

        // A clock that stepped back is no reason to report a negative tempo.
        tapper.reset();
        tapper.tap(5000.0);
        check(tapper.tap(4000.0) == 0.0 && tapper.getNumTaps() == 1, "tap tempo: a tap that is not later than the last starts again");

        // The slowest and fastest the transport takes both come out of taps.
        tapper.reset();
        tapper.tap(0.0);
        check(near(tapper.tap(2400.0), 25.0, 1.0e-9), "tap tempo: 2.4 seconds between taps is 25 BPM");
    }

    // --- Metronome and count-in ---------------------------------------------
    {
        djr::Metronome metronome;
        metronome.prepare(sampleRate);

        juce::AudioBuffer<float> clickBuffer(2, blockSize);

        // One block long enough to contain a beat at 120 bpm: half a second.
        const auto beatsPerBlock = (static_cast<double>(blockSize) / sampleRate) * (120.0 / 60.0);

        const auto renderBlock = [&] (double startBeat)
        {
            clickBuffer.clear();
            metronome.process(clickBuffer, startBeat, startBeat + beatsPerBlock, 4.0);
            return clickBuffer.getMagnitude(0, blockSize);
        };

        check(! metronome.isEnabled(), "the click starts switched off");
        check(isSilent(renderBlock(0.0)), "a disabled metronome writes nothing");

        metronome.setEnabled(true);
        check(metronome.isEnabled(), "the click can be switched on");

        // Beat zero falls inside this block, so it must click.
        check(renderBlock(0.0) > 0.0f, "a beat inside the block produces a click");

        // A block that contains no whole beat, with nothing still ringing.
        metronome.reset();
        check(isSilent(renderBlock(0.30)), "a block between beats stays silent");

        // --- How loud, and what it sounds like ------------------------------
        {
            const auto clickAt = [&] (djr::Metronome::Sound sound, float level)
            {
                metronome.setSound(sound);
                metronome.setVolume(level);
                metronome.reset();
                clickBuffer.clear();
                metronome.process(clickBuffer, 0.0, beatsPerBlock, 4.0);
                return clickBuffer;
            };

            // Where the click is not near its own soft ceiling the volume is a
            // plain gain; above that it only gets fuller.
            const auto lowA = clickAt(djr::Metronome::Sound::beep, 0.1f).getMagnitude(0, blockSize);
            const auto lowB = clickAt(djr::Metronome::Sound::beep, 0.2f).getMagnitude(0, blockSize);
            const auto normal = clickAt(djr::Metronome::Sound::beep, 1.0f).getMagnitude(0, blockSize);
            const auto louder = clickAt(djr::Metronome::Sound::beep, 2.0f).getMagnitude(0, blockSize);
            check(std::abs(lowB / lowA - 2.0f) < 0.05f && lowB < normal && normal < louder
                      && isSilent(clickAt(djr::Metronome::Sound::beep, 0.0f).getMagnitude(0, blockSize)),
                  "metronome: the volume scales the click, and 0 is silent");

            metronome.setVolume(9.0f);
            check(metronome.getVolume() == djr::Metronome::maxVolume, "metronome: the volume stops at its maximum");

            // Every sound is heard, none clips, and no two are the same.
            juce::Array<juce::AudioBuffer<float>> heard;
            bool allAudible = true;

            for (int i = 0; i < djr::Metronome::numSounds; ++i)
            {
                heard.add(clickAt(static_cast<djr::Metronome::Sound>(i), 1.0f));
                const auto peak = heard.getReference(i).getMagnitude(0, blockSize);
                allAudible = allAudible && peak > 0.1f && peak < 0.9f
                          && djr::Metronome::getSoundName(static_cast<djr::Metronome::Sound>(i)).isNotEmpty();
            }

            auto allDifferent = true;

            for (int a = 0; a < heard.size(); ++a)
                for (int b = a + 1; b < heard.size(); ++b)
                {
                    auto difference = 0.0f;

                    for (int n = 0; n < blockSize; ++n)
                        difference = juce::jmax(difference, std::abs(heard.getReference(a).getSample(0, n) - heard.getReference(b).getSample(0, n)));

                    allDifferent = allDifferent && difference > 0.05f;
                }

            check(allAudible && allDifferent, "metronome: four sounds, each audible, none clipping, all different");

            // Loud enough to be heard over a finished mix. The click goes in
            // after the master limiter, and used to be about 8 dB quieter than
            // this and to ring for a few milliseconds only - under any loud
            // track. Measured over its first 50 ms, each sound sits between
            // -13 and -17 dBFS RMS at the normal volume; at the top of the range
            // it still never reaches full scale, whatever the sound.
            // The test block is only a few milliseconds long and the click rings
            // for more than that, so the level is read off a block of its own.
            const auto windowSamples = static_cast<int>(0.05 * sampleRate);
            juce::AudioBuffer<float> window(2, windowSamples);
            const auto windowBeats = (static_cast<double>(windowSamples) / sampleRate) * (120.0 / 60.0);
            auto loudEnough = true;
            auto neverClips = true;
            auto weakest = 100.0f, strongest = -100.0f;

            for (int i = 0; i < djr::Metronome::numSounds; ++i)
            {
                metronome.setSound(static_cast<djr::Metronome::Sound>(i));
                metronome.setVolume(1.0f);
                metronome.reset();
                window.clear();
                metronome.process(window, 0.0, windowBeats, 4.0);

                auto sum = 0.0;

                for (int n = 0; n < windowSamples; ++n)
                    sum += static_cast<double>(window.getSample(0, n)) * static_cast<double>(window.getSample(0, n));

                const auto rmsDb = juce::Decibels::gainToDecibels(static_cast<float>(std::sqrt(sum / windowSamples)));
                loudEnough = loudEnough && rmsDb > -19.0f;
                weakest = juce::jmin(weakest, rmsDb);
                strongest = juce::jmax(strongest, rmsDb);

                metronome.setVolume(djr::Metronome::maxVolume);
                metronome.reset();
                window.clear();
                metronome.process(window, 0.0, windowBeats, 4.0);
                neverClips = neverClips && window.getMagnitude(0, 0, windowSamples) < 1.0f && window.getMagnitude(1, 0, windowSamples) < 1.0f;
            }

            check(loudEnough, "metronome: every sound is loud enough at the normal volume to cut through a mix");
            check(strongest - weakest < 5.0f, "metronome: the four sounds sit within 5 dB of each other");
            check(neverClips, "metronome: at the maximum volume no sound reaches full scale");
            metronome.setVolume(1.0f);
            metronome.setSound(djr::Metronome::Sound::beep);

            // A preview clicks while the metronome is off and the transport parked.
            metronome.setEnabled(false);
            metronome.setSound(djr::Metronome::Sound::beep);
            metronome.setVolume(1.0f);
            metronome.reset();
            metronome.preview(true);
            clickBuffer.clear();
            metronome.process(clickBuffer, 3.3, 3.3, 4.0);
            const auto previewed = clickBuffer.getMagnitude(0, blockSize) > 0.1f;

            // Its tail rings out over the next blocks, then nothing more.
            for (int block = 0; block < 1 + static_cast<int>(sampleRate * 0.2) / blockSize; ++block)
            {
                clickBuffer.clear();
                metronome.process(clickBuffer, 3.3, 3.3, 4.0);
            }

            check(previewed && isSilent(clickBuffer.getMagnitude(0, blockSize)),
                  "metronome: a preview clicks once while it is off, then nothing");
            metronome.setEnabled(true);
        }

        // --- Count-in ----------------------------------------------------
        metronome.setEnabled(false);
        metronome.reset();
        check(! metronome.isCountingIn(), "nothing is counting in yet");

        metronome.startCountIn(4, 120.0, 4.0);
        check(metronome.isCountingIn(), "a requested count-in is pending");

        // The count-in clicks even though the metronome itself is off and the
        // transport is parked: same start and end beat.
        clickBuffer.clear();
        metronome.process(clickBuffer, 0.0, 0.0, 4.0);
        check(clickBuffer.getMagnitude(0, blockSize) > 0.0f,
              "the count-in clicks with the transport stopped and the click off");

        // Drive it to the end; four beats at 120 bpm is two seconds.
        auto guard = 0;
        while (metronome.isCountingIn() && guard < 1000)
        {
            clickBuffer.clear();
            metronome.process(clickBuffer, 0.0, 0.0, 4.0);
            ++guard;
        }

        check(! metronome.isCountingIn(), "the count-in finishes on its own");
        check(guard > 1 && guard < 1000, "and it takes a sensible number of blocks");

        metronome.startCountIn(4, 120.0, 4.0);
        metronome.cancelCountIn();
        check(! metronome.isCountingIn(), "a count-in can be cancelled");
    }

    // --- Time signature -----------------------------------------------------
    {
        djr::Transport sigTransport;

        check(sigTransport.getTimeSignatureNumerator() == 4
              && sigTransport.getTimeSignatureDenominator() == 4,
              "a new transport starts in 4/4");
        check(std::abs(sigTransport.getBeatsPerBar() - 4.0) < 1.0e-9, "4/4 is four beats to the bar");

        sigTransport.setTimeSignature(3, 4);
        check(std::abs(sigTransport.getBeatsPerBar() - 3.0) < 1.0e-9, "3/4 is three beats");

        // Beats are quarter notes, so eighth note signatures are not just the
        // numerator: 6/8 is six eighths, which is three beats.
        sigTransport.setTimeSignature(6, 8);
        check(std::abs(sigTransport.getBeatsPerBar() - 3.0) < 1.0e-9, "6/8 is three beats, not six");

        sigTransport.setTimeSignature(7, 8);
        check(std::abs(sigTransport.getBeatsPerBar() - 3.5) < 1.0e-9, "7/8 is three and a half beats");

        sigTransport.setTimeSignature(5, 4);
        check(std::abs(sigTransport.getBeatsPerBar() - 5.0) < 1.0e-9, "5/4 is five beats");

        // A denominator that is not a power of two would give a nonsense bar.
        sigTransport.setTimeSignature(4, 5);
        check(sigTransport.getTimeSignatureDenominator() == 4, "an odd denominator falls back to quarters");

        sigTransport.setTimeSignature(0, 4);
        check(sigTransport.getTimeSignatureNumerator() >= 1, "a bar always has at least one beat");

        // --- It survives a save and load ---------------------------------
        djr::Project saved;
        saved.timeSigNumerator = 7;
        saved.timeSigDenominator = 8;

        djr::Project loaded;
        loaded.fromVar(saved.toVar());
        check(loaded.timeSigNumerator == 7 && loaded.timeSigDenominator == 8,
              "the time signature survives a save and load");

        auto* legacy = new juce::DynamicObject();
        legacy->setProperty("tempo", 120.0);
        djr::Project old;
        old.fromVar(juce::var(legacy));
        check(old.timeSigNumerator == 4 && old.timeSigDenominator == 4,
              "a project saved before signatures existed opens as 4/4");
    }

    // --- Undo: what destructive sample edits leave in memory ----------------
    {
        djr::Mixer audioMixer;
        audioMixer.prepare(48000.0, 64);
        auto* audioTrack = dynamic_cast<djr::AudioTrack*>(audioMixer.addTrack(std::make_unique<djr::AudioTrack>("Vocal")));
        constexpr int length = 48000 * 60;
        constexpr size_t clipBytes = size_t(length) * 2u * sizeof(float);
        juce::AudioBuffer<float> take(2, length);

        for (int i = 0; i < length; ++i)
            for (int channel = 0; channel < 2; ++channel)
                take.setSample(channel, i, 0.3f * std::sin(float(i) * (0.01f + 0.005f * float(channel))));

        audioTrack->addClip(djr::AudioClip::createFromBuffer("take", take, length, 48000.0));
        djr::EditHistory history(audioMixer);

        // Each reverse of the whole clip makes a new buffer; the history keeps
        // the old one alive. Twenty of them is 460 MB unless something says no.
        for (int step = 0; step < 20; ++step)
        {
            history.pushSnapshot("Reverse");
            audioTrack->getClip(0)->applySampleEdit(djr::AudioClip::SampleEdit::reverse);
        }

        // Trimmed when a step is taken, before its edit: the edit that follows
        // can put it over by the one buffer it replaced, and no more.
        check(history.getHeldAudioBytes() <= djr::EditHistory::maxAudioBytes + clipBytes,
              "undo memory: destructive sample edits keep no more old audio than the history's budget");
        check(history.canUndo() && history.undo(),
              "undo memory: and the steps within it still undo");
    }

    // --- Undo and redo ------------------------------------------------------
    {
        djr::Mixer undoMixer;
        undoMixer.prepare(sampleRate, blockSize);

        auto* track = dynamic_cast<djr::MidiTrack*>(undoMixer.getTrack(0));
        check(track != nullptr, "there is a MIDI track for the undo checks");

        if (track != nullptr)
        {
            djr::EditHistory history(undoMixer);

            check(! history.canUndo(), "a fresh history has nothing to undo");
            check(! history.canRedo(), "and nothing to redo");
            check(! history.undo(), "undo on an empty history is refused");

            // --- Placements -------------------------------------------------
            track->clearPlacements();
            history.pushSnapshot("Taruh clip");
            track->addPlacement({ 0, 4.0, 4.0, 0.0, false });
            check(track->getPlacements().size() == 1u, "the clip is placed");
            check(history.canUndo(), "and there is something to undo");
            check(history.getUndoName() == "Taruh clip", "the step remembers its name");

            check(history.undo(), "undo runs");
            check(track->getPlacements().empty(), "undo takes the clip away again");
            check(history.canRedo(), "redo becomes available");

            check(history.redo(), "redo runs");
            check(track->getPlacements().size() == 1u, "redo puts the clip back");

            // --- Notes, and that undo does not disturb its neighbours --------
            juce::Array<djr::MidiNote> notes;
            notes.add({ 60, 0.8f, 0.0, 1.0 });
            track->getClip(0).setNotes(notes);

            history.pushSnapshot("Tambah note");
            notes.add({ 64, 0.8f, 1.0, 1.0 });
            track->getClip(0).setNotes(notes);
            check(track->getClip(0).getNumNotes() == 2, "the second note is in");

            check(history.undo(), "undo runs for notes");
            check(track->getClip(0).getNumNotes() == 1, "undo removes only the new note");
            check(track->getPlacements().size() == 1u, "and leaves the placement alone");

            // --- A new edit throws away the redo branch ---------------------
            check(history.canRedo(), "the note edit can be redone");
            history.pushSnapshot("Hapus clip");
            track->clearPlacements();
            check(! history.canRedo(), "a fresh edit drops the redo branch");
            check(history.undo() && track->getPlacements().size() == 1u,
                  "the clip comes back after undoing its removal");

            // --- Depth is bounded -------------------------------------------
            history.clear();
            check(! history.canUndo(), "clear empties the history");

            for (int i = 0; i < djr::EditHistory::maxDepth + 20; ++i)
            {
                history.pushSnapshot("Geser clip");
                auto placement = track->getPlacement(0);
                placement.startBeat += 1.0;
                track->updatePlacement(0, placement);
            }

            auto steps = 0;
            while (history.undo())
                ++steps;

            check(steps == djr::EditHistory::maxDepth,
                  "the history stops at its depth limit instead of growing forever");
        }
    }

    // --- Undo covers song settings, but only what it also records -----------
    {
        djr::Mixer settingsMixer;
        settingsMixer.prepare(sampleRate, blockSize);

        djr::Transport settingsTransport;
        djr::SessionState settingsSession;
        djr::EditHistory history(settingsMixer, &settingsTransport, &settingsSession);

        // --- Time signature ---------------------------------------------
        settingsTransport.setTimeSignature(4, 4);
        history.pushSnapshot("Time signature");
        settingsTransport.setTimeSignature(7, 8);
        check(settingsTransport.getTimeSignatureNumerator() == 7, "the signature changed to 7/8");

        check(history.undo(), "undo runs for the signature");
        check(settingsTransport.getTimeSignatureNumerator() == 4
              && settingsTransport.getTimeSignatureDenominator() == 4,
              "undo puts the time signature back");

        // --- Pattern name and length -------------------------------------
        settingsSession.setPatternName(0, "Intro");
        settingsSession.setPatternLengthBeats(0, 8.0);

        history.pushSnapshot("Ganti nama pattern");
        settingsSession.setPatternName(0, "Verse");
        check(settingsSession.getPatternName(0) == "Verse", "the pattern was renamed");

        check(history.undo(), "undo runs for the rename");
        check(settingsSession.getPatternName(0) == "Intro", "undo restores the old name");
        check(std::abs(settingsSession.getPatternLengthBeats(0) - 8.0) < 1.0e-9,
              "and leaves the pattern length alone");

        // --- Tempo is deliberately NOT restored ---------------------------
        // Restoring a value that is never recorded would let an unrelated undo
        // drag it back without the user asking.
        settingsTransport.setTempoBpm(140.0);
        history.pushSnapshot("Taruh clip");
        settingsTransport.setTempoBpm(90.0);

        check(history.undo(), "undo runs after a tempo change");
        check(std::abs(settingsTransport.getTempoBpm() - 90.0) < 1.0e-9,
              "undo leaves tempo exactly where the user put it");
    }

    // --- Automation: the curve model ---------------------------------------
    {
        djr::AutomationTarget volumeTarget;
        volumeTarget.kind = djr::AutomationTarget::Kind::trackVolume;

        djr::AutomationLane lane(volumeTarget);
        check(lane.isEmpty(), "a new automation lane has no points");

        // Deliberately out of order: the lane is responsible for sorting.
        lane.addPoint(8.0, 0.0);
        lane.addPoint(0.0, 1.0);

        const auto points = lane.getPoints();
        check(points.size() == 2 && points[0].beat < points[1].beat,
              "points are kept in beat order however they arrive");

        check(std::abs(lane.getValueAtBeat(-4.0) - 1.0) < 1.0e-9,
              "before the first point the curve holds its value");
        check(std::abs(lane.getValueAtBeat(99.0) - 0.0) < 1.0e-9,
              "and after the last point it holds too");
        check(std::abs(lane.getValueAtBeat(4.0) - 0.5) < 1.0e-9,
              "a straight segment reads linearly");

        lane.addPoint(0.0, 0.25);
        check(lane.getNumPoints() == 2, "dropping a point onto an existing one moves it");
        check(std::abs(lane.getValueAtBeat(0.0) - 0.25) < 1.0e-9, "and it takes the new value");

        lane.setPoints({ { 0.0, 0.0, 0.0 }, { 8.0, 1.0, 0.0 } });
        lane.setPointCurve(1, 1.0);
        check(lane.getValueAtBeat(4.0) < 0.5, "positive tension holds the previous value longer");

        lane.setPointCurve(1, -1.0);
        check(lane.getValueAtBeat(4.0) > 0.5, "negative tension races towards the next one");

        lane.setPointCurve(1, 0.0);
        check(std::abs(lane.getValueAtBeat(4.0) - 0.5) < 1.0e-9, "and zero is a straight line again");

        // Sub-block sampling: the audio thread asks for a whole block's worth of
        // values under one lock rather than one lock per sub-block.
        double sampled[5] = {};
        check(lane.sampleRange(0.0, 8.0, sampled, 5), "a range can be sampled in one go");
        check(std::abs(sampled[0] - 0.0) < 1.0e-9 && std::abs(sampled[4] - 1.0) < 1.0e-9,
              "the ends of the range land on the ends of the curve");
        check(std::abs(sampled[2] - 0.5) < 1.0e-9, "and the middle sample sits in the middle");

        double single = -1.0;
        check(lane.sampleRange(2.0, 8.0, &single, 1) && std::abs(single - 0.25) < 1.0e-9,
              "asking for one value reads the start of the range");

        lane.setEnabled(false);
        check(! lane.sampleRange(0.0, 8.0, sampled, 5), "a bypassed lane refuses to be sampled");
        lane.setEnabled(true);
    }

    // --- Automation: the curve read from a snapshot, with no lane ------------
    {
        // Drawing uses this so a repaint never contends with the audio thread.
        const std::vector<djr::AutomationPoint> points { { 0.0, 0.2, 0.0 }, { 4.0, 0.8, 0.0 } };

        check(std::abs(djr::AutomationLane::valueAt(points, -1.0) - 0.2) < 1.0e-9,
              "a snapshot holds before its first point");
        check(std::abs(djr::AutomationLane::valueAt(points, 2.0) - 0.5) < 1.0e-9,
              "and interpolates the same way the lane does");
        check(std::abs(djr::AutomationLane::valueAt({}, 2.0)) < 1.0e-9,
              "an empty snapshot answers zero rather than reading off the end");
    }

    // --- Automation: parameter ranges --------------------------------------
    {
        djr::AutomationTarget volumeTarget;
        volumeTarget.kind = djr::AutomationTarget::Kind::trackVolume;
        check(std::abs(volumeTarget.toParameterValue(0.5) - 1.0) < 1.0e-9, "track volume runs 0..2");
        check(std::abs(volumeTarget.fromParameterValue(0.8) - 0.4) < 1.0e-9, "and maps back again");

        djr::AutomationTarget panTarget;
        panTarget.kind = djr::AutomationTarget::Kind::trackPan;
        check(std::abs(panTarget.toParameterValue(0.5)) < 1.0e-9, "half way up a pan lane is centre");
        check(std::abs(panTarget.toParameterValue(1.0) - 1.0) < 1.0e-9, "and the top is hard right");

        djr::AutomationTarget pluginTarget;
        pluginTarget.kind = djr::AutomationTarget::Kind::pluginParameter;
        check(std::abs(pluginTarget.toParameterValue(0.35) - 0.35) < 1.0e-9,
              "plugin parameters are already normalised");
    }

    // --- Automation: project round trip ------------------------------------
    {
        djr::AutomationTarget target;
        target.kind = djr::AutomationTarget::Kind::pluginParameter;
        target.pluginSlot = 2;
        target.parameterIndex = 7;
        target.label = "Reverb: Mix";

        djr::AutomationLane lane(target);
        lane.setPoints({ { 0.0, 0.2, 0.0 }, { 4.0, 0.9, 0.5 } });
        lane.setEnabled(false);
        lane.setLaneHeight(70);

        auto restored = djr::AutomationLane::fromVar(lane.toVar());
        check(restored != nullptr, "a lane survives a var round trip");

        if (restored != nullptr)
        {
            check(restored->getTarget().pluginSlot == 2 && restored->getTarget().parameterIndex == 7,
                  "the target comes back pointing at the same parameter");
            check(restored->getTarget().label == "Reverb: Mix", "and keeps the name it was given");
            check(! restored->isEnabled(), "a bypassed lane reopens bypassed");
            check(restored->getLaneHeight() == 70, "the lane height is kept");

            const auto restoredPoints = restored->getPoints();
            check(restoredPoints.size() == 2 && std::abs(restoredPoints[1].curve - 0.5) < 1.0e-9,
                  "and the curve comes back with its tension");
        }
    }

    // --- Automation: it really drives the track ----------------------------
    {
        djr::Mixer automationMixer;
        automationMixer.prepare(sampleRate, blockSize);

        auto* track = findFirstMidiTrack(automationMixer);
        check(track != nullptr, "there is a MIDI track for the automation checks");

        if (track != nullptr)
        {
            juce::Array<djr::MidiNote> notes;
            djr::MidiNote held;
            held.pitch = 60;
            held.velocity = 0.9f;
            held.startBeat = 0.0;
            held.lengthBeats = 16.0;
            notes.add(held);
            track->getClip(0).setNotes(notes);

            check(! isSilent(renderPeak(automationMixer, true, 8)),
                  "the held note sounds with no automation on the track");

            settle(automationMixer);

            djr::AutomationTarget target;
            target.kind = djr::AutomationTarget::Kind::trackVolume;
            target.label = "Volume";

            auto* lane = track->addAutomationLane(target);
            check(lane != nullptr, "a volume lane can be added to a track");

            if (lane != nullptr)
            {
                lane->setPoints({ { 0.0, 0.0, 0.0 } });
                check(isSilent(renderPeak(automationMixer, true, 8)),
                      "a curve pinned at zero silences the same note");

                settle(automationMixer);
                lane->setPoints({ { 0.0, 1.0, 0.0 }, { 8.0, 0.0, 0.0 } });

                renderPeak(automationMixer, true, 1, nullptr, 0.0);
                check(track->isVolumeAutomated(), "the track reports its volume as automated");
                check(std::abs(track->getEffectiveVolume() - 2.0f) < 0.05f,
                      "at the top of the curve the fader reads full");

                renderPeak(automationMixer, true, 1, nullptr, 4.0);
                check(std::abs(track->getEffectiveVolume() - 1.0f) < 0.1f,
                      "half way along it reads half way down");

                renderPeak(automationMixer, true, 1, nullptr, 8.0);
                check(track->getEffectiveVolume() < 0.05f, "and at the end it reads silence");

                // Bypass hands the fader back to whoever was holding it.
                const auto stored = track->getVolume();
                lane->setEnabled(false);
                renderPeak(automationMixer, true, 1, nullptr, 8.0);
                check(! track->isVolumeAutomated(), "bypassing a lane gives the fader back");
                check(std::abs(track->getEffectiveVolume() - stored) < 1.0e-6f,
                      "and the stored level is what applies again");
            }
        }
    }

    // --- Automation: undo ---------------------------------------------------
    {
        djr::Mixer undoAutomationMixer;
        undoAutomationMixer.prepare(sampleRate, blockSize);

        auto* track = undoAutomationMixer.getTrack(0);
        check(track != nullptr, "there is a track for the automation undo checks");

        if (track != nullptr)
        {
            djr::EditHistory history(undoAutomationMixer);

            djr::AutomationTarget target;
            target.kind = djr::AutomationTarget::Kind::trackPan;
            target.label = "Pan";

            history.pushSnapshot("Tambah lane automation");

            if (auto* lane = track->addAutomationLane(target))
                lane->addPoint(2.0, 0.75);

            check(track->getNumAutomationLanes() == 1, "the lane is on the track");
            check(history.undo(), "undo runs for an automation edit");
            check(track->getNumAutomationLanes() == 0, "undo takes the lane away again");

            check(history.redo(), "redo runs");
            check(track->getNumAutomationLanes() == 1, "redo puts the lane back");

            if (const auto* restored = track->getAutomationLane(0))
            {
                check(restored->getNumPoints() == 1, "with the point that was on it");
                check(std::abs(restored->getPoints()[0].value - 0.75) < 1.0e-9, "at the value it had");
                check(restored->getTarget().kind == djr::AutomationTarget::Kind::trackPan,
                      "and still aimed at pan");
            }
        }
    }

    // --- Renaming a track ---------------------------------------------------
    {
        djr::Mixer renameMixer;
        renameMixer.prepare(sampleRate, blockSize);

        auto* track = renameMixer.getTrack(0);
        check(track != nullptr, "there is a track to rename");

        if (track != nullptr)
        {
            const auto original = track->getName();

            track->setName("Lead");
            check(track->getName() == "Lead", "a track takes a new name");

            track->setName("  Sub Bass  ");
            check(track->getName() == "Sub Bass", "and the name is trimmed");

            track->setName("   ");
            check(track->getName() == "Sub Bass", "a blank name is refused, not stored");

            djr::EditHistory history(renameMixer);
            history.pushSnapshot("Ganti nama track");
            track->setName("Pluck");

            check(track->getName() == "Pluck", "the rename went through");
            check(history.undo() && track->getName() == "Sub Bass", "undo puts the old name back");
            check(history.redo() && track->getName() == "Pluck", "and redo returns the new one");

            // The name has to be recorded on every snapshot, not just on a
            // rename, or an unrelated undo would drag it backwards.
            history.pushSnapshot("Taruh clip");
            track->setName("Keys");
            check(history.undo() && track->getName() == "Pluck",
                  "a snapshot taken for another edit still carries the name");

            track->setName(original);
        }
    }

    // --- A project round trip keeps the track name --------------------------
    {
        djr::Project project;
        djr::ProjectTrackState state;
        state.name = "Sub Bass";
        state.type = "midi";
        project.tracks.add(state);

        djr::Project reopened;
        reopened.fromVar(project.toVar());

        check(reopened.tracks.size() == 1 && reopened.tracks.getReference(0).name == "Sub Bass",
              "a renamed track survives being saved and reopened");
    }

    // --- Opening a project rebuilds the track list ---------------------------
    {
        djr::Project saved;

        const auto addTrackState = [&saved] (const juce::String& name, const juce::String& type)
        {
            djr::ProjectTrackState state;
            state.name = name;
            state.type = type;
            saved.tracks.add(state);
        };

        // Seven tracks, and not the kinds the mixer starts with: both the count
        // and the kinds have to be made to match.
        addTrackState("Kick", "midi");
        addTrackState("Gitar", "audio");   // the mixer has a MIDI track here
        addTrackState("Sub", "midi");
        addTrackState("Vocal", "audio");
        addTrackState("Room", "audio");
        addTrackState("Lead", "midi");
        addTrackState("Tape", "audio");    // the seventh, silently dropped before

        djr::Project reopened;
        reopened.fromVar(saved.toVar());
        check(reopened.tracks.size() == 7, "all seven tracks survive the file");

        djr::Mixer layoutMixer;
        layoutMixer.prepare(sampleRate, blockSize);
        check(layoutMixer.getNumTracks() == 6, "the mixer starts with its six default tracks");

        // A note on a track the project keeps as MIDI: rebuilding the list must
        // not throw that track away, or its clips and plugins would be lost on
        // every load.
        auto* kept = dynamic_cast<djr::MidiTrack*>(layoutMixer.getTrack(0));
        check(kept != nullptr, "the first default track is a MIDI track");

        if (kept != nullptr)
        {
            juce::Array<djr::MidiNote> notes;
            notes.add({ 60, 0.9f, 0.0, 1.0, false });
            kept->setClipNotes(notes);
        }

        check(djr::applyProjectTrackLayout(layoutMixer, reopened.tracks),
              "the track list reports that it changed");
        check(layoutMixer.getNumTracks() == 7, "the seventh track exists to be loaded into");
        check(layoutMixer.getTrack(0) == kept, "a track of the right kind is kept, not rebuilt");
        check(kept != nullptr && kept->getClip(0).getNumNotes() == 1, "so its clip is still there");
        check(dynamic_cast<djr::AudioTrack*>(layoutMixer.getTrack(1)) != nullptr,
              "a MIDI slot the project calls audio becomes an audio track");
        check(dynamic_cast<djr::MidiTrack*>(layoutMixer.getTrack(5)) != nullptr,
              "and a MIDI one stays MIDI");
        check(dynamic_cast<djr::AudioTrack*>(layoutMixer.getTrack(6)) != nullptr,
              "the seventh track is built as the kind the project asks for");

        // The session applies the saved state on top; the point is that there is
        // now something at index 6 to apply it to.
        for (int i = 0; i < reopened.tracks.size(); ++i)
            if (auto* track = layoutMixer.getTrack(i))
                track->setName(reopened.tracks.getReference(i).name);

        check(layoutMixer.getTrack(6) != nullptr && layoutMixer.getTrack(6)->getName() == "Tape",
              "the seventh track's state is no longer dropped");

        check(! djr::applyProjectTrackLayout(layoutMixer, reopened.tracks),
              "a list that already matches is left alone");

        // Fewer tracks than the mixer holds: the leftovers have to go, or a small
        // project opens with the previous song's tracks still hanging off it.
        djr::Project smaller;
        djr::ProjectTrackState single;
        single.name = "Solo";
        single.type = "midi";
        smaller.tracks.add(single);

        check(djr::applyProjectTrackLayout(layoutMixer, smaller.tracks), "a shorter list changes the mixer");
        check(layoutMixer.getNumTracks() == 1, "a smaller project leaves no stale tracks behind");
        check(layoutMixer.getTrack(0) == kept, "and the track that survives is the one that fit");

        // A file written before tracks were saved names none at all; that says
        // nothing about the list, so it must not empty the mixer.
        djr::Project untracked;
        check(! djr::applyProjectTrackLayout(layoutMixer, untracked.tracks),
              "a project without any tracks reports no change");
        check(layoutMixer.getNumTracks() == 1, "and leaves the session's tracks alone");

        // More tracks than the mixer can hold: it fills up and stops.
        djr::Project overfull;
        for (int i = 0; i < djr::Mixer::maxTracks + 8; ++i)
        {
            djr::ProjectTrackState state;
            state.name = "Track " + juce::String(i + 1);
            state.type = i % 2 == 0 ? "midi" : "audio";
            overfull.tracks.add(state);
        }

        djr::applyProjectTrackLayout(layoutMixer, overfull.tracks);
        check(layoutMixer.getNumTracks() == djr::Mixer::maxTracks,
              "a project with more tracks than the mixer holds stops at the limit");
        check(dynamic_cast<djr::AudioTrack*>(layoutMixer.getTrack(djr::Mixer::maxTracks - 1)) != nullptr,
              "the last track it did fit in still gets the right kind");
    }

    // --- A project from before the track type was saved ----------------------
    {
        djr::Mixer legacyMixer;
        legacyMixer.prepare(sampleRate, blockSize);

        djr::Project legacy;
        for (int i = 0; i < 4; ++i)
        {
            djr::ProjectTrackState state;     // type left empty, as an old file has it
            state.name = "Old " + juce::String(i + 1);
            legacy.tracks.add(state);
        }

        djr::applyProjectTrackLayout(legacyMixer, legacy.tracks);
        check(legacyMixer.getNumTracks() == 4, "an old project still sets the number of tracks");
        check(dynamic_cast<djr::MidiTrack*>(legacyMixer.getTrack(0)) != nullptr,
              "a slot without a saved type keeps the kind it had");
        check(dynamic_cast<djr::AudioTrack*>(legacyMixer.getTrack(3)) != nullptr,
              "including the audio one");
    }

    // --- Bus routing: audio reaches master through a bus ---------------------
    {
        djr::Mixer busMixer;
        busMixer.prepare(sampleRate, blockSize);

        auto* source = findFirstMidiTrack(busMixer);
        check(source != nullptr, "there is a MIDI track to route");

        auto* bus = dynamic_cast<djr::BusTrack*>(busMixer.addTrack(std::make_unique<djr::BusTrack>("Reverb")));
        check(bus != nullptr, "a bus track can be added to the mixer");

        if (source != nullptr && bus != nullptr)
        {
            const auto busIndex = busMixer.indexOf(bus);
            const auto sourceIndex = busMixer.indexOf(source);
            check(busIndex > sourceIndex, "the bus lands after the track in the list");

            source->getClip(0).setNotes(makeFourBarChord());

            const auto direct = renderPeak(busMixer, true, 8);
            check(! isSilent(direct), "the track is audible straight into master");

            settle(busMixer);

            // Route the track through the bus instead of to master.
            check(busMixer.setTrackOutput(sourceIndex, busIndex), "the track can be routed to the bus");
            check(source->getOutputDestination() == busIndex, "and it remembers where it points");

            const auto throughBus = renderPeak(busMixer, true, 8);
            check(! isSilent(throughBus), "audio still reaches master through the bus");

            settle(busMixer);

            // A muted bus takes everything routed into it with it.
            bus->setMuted(true);
            check(isSilent(renderPeak(busMixer, true, 8)), "muting the bus silences what feeds it");
            bus->setMuted(false);
            settle(busMixer);

            // The bus is processed after the track that feeds it, always.
            const auto order = busMixer.getProcessOrder();
            const auto positionOf = [&order] (int trackIndex)
            {
                return static_cast<int>(std::distance(order.begin(),
                                                      std::find(order.begin(), order.end(), trackIndex)));
            };

            check(order.size() == static_cast<size_t>(busMixer.getNumTracks()),
                  "every track appears in the process order exactly once");
            check(positionOf(sourceIndex) < positionOf(busIndex),
                  "and a feeder is always processed before its bus");
        }
    }

    // --- Routing refuses to feed back ---------------------------------------
    {
        djr::Mixer loopMixer;
        loopMixer.prepare(sampleRate, blockSize);

        auto* busA = loopMixer.addTrack(std::make_unique<djr::BusTrack>("Bus A"));
        auto* busB = loopMixer.addTrack(std::make_unique<djr::BusTrack>("Bus B"));
        check(busA != nullptr && busB != nullptr, "two buses can be added");

        if (busA != nullptr && busB != nullptr)
        {
            const auto a = loopMixer.indexOf(busA);
            const auto b = loopMixer.indexOf(busB);

            check(! loopMixer.canRoute(a, a), "a bus cannot feed itself");
            check(loopMixer.canRoute(a, b), "but it can feed another bus");
            check(loopMixer.setTrackOutput(a, b), "and that route is accepted");

            // B now feeds off A, so sending B back into A would close the loop.
            check(! loopMixer.canRoute(b, a), "the route back round is refused");
            check(! loopMixer.setTrackOutput(b, a), "and setting it changes nothing");
            check(busB->getOutputDestination() == djr::Track::masterDestination,
                  "the refused track still points at master");

            // A send closes a loop just as surely as a main output does.
            check(! loopMixer.setTrackSend(b, 0, { a, 0.5f, false }),
                  "a send that would loop is refused too");

            check(! loopMixer.canRoute(0, 1), "a track that is not a bus cannot receive");
        }
    }

    // --- Sends: level, pre-fader, and what the fader does to them ------------
    {
        djr::Mixer sendMixer;
        sendMixer.prepare(sampleRate, blockSize);

        auto* source = findFirstMidiTrack(sendMixer);
        auto* bus = sendMixer.addTrack(std::make_unique<djr::BusTrack>("Send bus"));

        if (source != nullptr && bus != nullptr)
        {
            const auto sourceIndex = sendMixer.indexOf(source);
            const auto busIndex = sendMixer.indexOf(bus);

            source->getClip(0).setNotes(makeFourBarChord());

            // Only the send reaches master, so what arrives is the send alone.
            check(sendMixer.setTrackOutput(sourceIndex, busIndex), "route the track into the bus");
            check(sendMixer.setTrackSend(sourceIndex, 0, { busIndex, 0.0f, false }),
                  "a send at zero is still a legal route");

            bus->setMuted(true);
            check(isSilent(renderPeak(sendMixer, true, 8)), "with the bus muted nothing gets out");
            bus->setMuted(false);
            settle(sendMixer);

            // Back to master, and measure the send on its own into a muted bus.
            check(sendMixer.setTrackOutput(sourceIndex, djr::Track::masterDestination),
                  "the track goes back to master");

            source->setVolume(1.0f);
            check(sendMixer.setTrackSend(sourceIndex, 0, { busIndex, 1.0f, true }),
                  "a pre-fader send can be set");

            const auto loudFader = renderPeak(sendMixer, true, 8);
            check(! isSilent(loudFader), "the track is heard with the fader up");

            settle(sendMixer);

            // Pre-fader: pulling the fader right down must not take the send
            // with it, so the bus still carries the signal.
            source->setVolume(0.0f);
            const auto preFaderOnly = renderPeak(sendMixer, true, 8);
            check(! isSilent(preFaderOnly),
                  "a pre-fader send survives the fader being pulled to silence");

            settle(sendMixer);

            // Post-fader: the same fader now takes the send down with it.
            check(sendMixer.setTrackSend(sourceIndex, 0, { busIndex, 1.0f, false }),
                  "the same slot can be made post-fader");
            check(isSilent(renderPeak(sendMixer, true, 8)),
                  "a post-fader send follows the fader down to silence");

            source->setVolume(0.8f);
        }
    }

    // --- Removing a track takes the routing with it --------------------------
    {
        djr::Mixer removeMixer;
        removeMixer.prepare(sampleRate, blockSize);

        auto* first = removeMixer.addTrack(std::make_unique<djr::BusTrack>("Bus one"));
        auto* second = removeMixer.addTrack(std::make_unique<djr::BusTrack>("Bus two"));

        if (first != nullptr && second != nullptr)
        {
            const auto firstIndex = removeMixer.indexOf(first);
            const auto secondIndex = removeMixer.indexOf(second);

            check(removeMixer.setTrackOutput(0, firstIndex), "track 0 feeds the first bus");
            check(removeMixer.setTrackSend(1, 0, { secondIndex, 0.5f, false }), "track 1 sends to the second");

            // Drop the first bus: track 0 loses its destination, and track 1's
            // send has to follow the second bus down to its new index.
            check(removeMixer.removeTrack(firstIndex), "the first bus is removed");

            check(removeMixer.getTrack(0)->getOutputDestination() == djr::Track::masterDestination,
                  "a track pointing at the removed bus falls back to master");
            check(removeMixer.getTrack(1)->getSend(0).destination == secondIndex - 1,
                  "and a send above the hole slides down with it");
            check(removeMixer.getTrack(1)->getSend(0).destination == removeMixer.indexOf(second),
                  "which is exactly where that bus now lives");
        }
    }

    // --- Routing survives undo and a project round trip ----------------------
    {
        djr::Mixer routingMixer;
        routingMixer.prepare(sampleRate, blockSize);

        auto* bus = routingMixer.addTrack(std::make_unique<djr::BusTrack>("Bus"));

        if (bus != nullptr)
        {
            const auto busIndex = routingMixer.indexOf(bus);
            djr::EditHistory history(routingMixer);

            routingMixer.setTrackOutput(0, busIndex);
            routingMixer.setTrackSend(0, 0, { busIndex, 0.4f, true });

            history.pushSnapshot("Routing");
            routingMixer.setTrackOutput(0, djr::Track::masterDestination);
            routingMixer.setTrackSend(0, 0, {});

            check(routingMixer.getTrack(0)->getOutputDestination() == djr::Track::masterDestination,
                  "the route was changed");
            check(history.undo(), "undo runs for routing");
            check(routingMixer.getTrack(0)->getOutputDestination() == busIndex,
                  "undo puts the output back on the bus");

            const auto restored = routingMixer.getTrack(0)->getSend(0);
            check(restored.destination == busIndex && restored.preFader,
                  "and restores the send with its pre-fader flag");
            check(std::abs(restored.level - 0.4f) < 1.0e-6f, "at the level it had");
        }
    }

    {
        djr::Project project;
        djr::ProjectTrackState state;
        state.name = "Reverb";
        state.type = "bus";
        state.outputDestination = 3;

        auto* sendObject = new juce::DynamicObject();
        sendObject->setProperty("destination", 2);
        sendObject->setProperty("level", 0.65);
        sendObject->setProperty("preFader", true);
        state.sends.add(juce::var(sendObject));

        project.tracks.add(state);

        djr::Project reopened;
        reopened.fromVar(project.toVar());

        check(reopened.tracks.size() == 1, "the bus track is written to the project");

        if (reopened.tracks.size() == 1)
        {
            const auto& loaded = reopened.tracks.getReference(0);
            check(loaded.type == "bus", "a bus reopens as a bus");
            check(loaded.outputDestination == 3, "its output destination survives");
            check(loaded.sends.size() == 1, "and so does its send");

            if (auto* loadedSend = loaded.sends[0].getDynamicObject())
            {
                check(static_cast<int>(loadedSend->getProperty("destination")) == 2,
                      "the send still points where it did");
                check(static_cast<bool>(loadedSend->getProperty("preFader")),
                      "and is still pre-fader");
            }
        }

        // Freeze is remembered by the path of its render, so reopening a project
        // does not have to render everything again.
        djr::Project frozenProject;
        djr::ProjectTrackState frozenState;
        frozenState.name = "Keys";
        frozenState.type = "midi";
        frozenState.frozenFile = "/tmp/djr-freeze-keys.wav";
        frozenProject.tracks.add(frozenState);

        djr::Project frozenReopened;
        frozenReopened.fromVar(frozenProject.toVar());
        check(frozenReopened.tracks.size() == 1
                  && frozenReopened.tracks.getReference(0).frozenFile == "/tmp/djr-freeze-keys.wav",
              "a frozen track reopens still pointing at its render");

        // A file written before routing existed must still open, aimed at master.
        djr::Project legacy;
        djr::ProjectTrackState old;
        old.name = "Bass";
        old.type = "midi";
        legacy.tracks.add(old);

        auto legacyVar = legacy.toVar();
        legacyVar.getDynamicObject()->getProperty("tracks").getArray()
            ->getReference(0).getDynamicObject()->removeProperty("outputDestination");

        djr::Project legacyReopened;
        legacyReopened.fromVar(legacyVar);
        check(legacyReopened.tracks.size() == 1
                  && legacyReopened.tracks.getReference(0).outputDestination == -1,
              "a project from before routing opens pointing at master");
    }

    // --- Freeze: render one track, then play the render instead --------------
    {
        djr::Mixer freezeMixer;
        freezeMixer.prepare(sampleRate, blockSize);

        auto* track = findFirstMidiTrack(freezeMixer);
        check(track != nullptr, "there is a MIDI track to freeze");

        if (track != nullptr)
        {
            track->getClip(0).setNotes(makeFourBarChord());

            const auto renderFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                        .getChildFile("djr_freeze_test.wav");

            djr::TrackRenderer renderer;
            djr::TrackRenderer::Options options;
            options.sampleRate = sampleRate;
            options.blockSize = blockSize;
            options.tempoBpm = tempoBpm;
            options.lengthBeats = 4.0;
            options.songMode = false;
            options.tailSeconds = 0.5;

            juce::String error;
            const auto rendered = renderer.render(*track, renderFile, options, error);
            check(rendered, "a single track renders to a file: " + error);

            if (rendered)
            {
                check(renderFile.getSize() > 1000, "and the file has audio in it, not just a header");

                juce::AudioFormatManager formats;
                formats.registerBasicFormats();

                juce::String loadError;
                auto clip = djr::AudioClip::createFromFile(renderFile, sampleRate, formats, loadError);
                check(clip != nullptr, "the render loads back as a clip: " + loadError);

                if (clip != nullptr)
                {
                    // The render must actually contain the chord, not silence.
                    juce::AudioBuffer<float> probe(2, blockSize);
                    probe.clear();
                    clip->setWarpEnabled(false);
                    clip->addToBuffer(probe, 0.5, tempoBpm, sampleRate);

                    auto renderPeakLevel = 0.0f;
                    for (int channel = 0; channel < probe.getNumChannels(); ++channel)
                        renderPeakLevel = std::max(renderPeakLevel,
                                                   probe.getMagnitude(channel, 0, probe.getNumSamples()));

                    check(! isSilent(renderPeakLevel), "the rendered audio is not silence");

                    settle(freezeMixer);

                    // Frozen: the notes are still in the clip, but they must not
                    // be what is heard - the render is.
                    track->setFrozenAudio(std::move(clip));
                    check(track->isFrozen(), "the track reports itself frozen");
                    check(track->getFrozenFile() == renderFile, "and remembers where the render came from");
                    check(track->getClip(0).getNumNotes() > 0,
                          "freezing leaves the notes alone, so it can be undone");

                    const auto frozenPeak = renderPeak(freezeMixer, true, 8);
                    check(! isSilent(frozenPeak), "a frozen track is still audible");

                    settle(freezeMixer);

                    // The fader stays live: the render is pre-fader, so pulling
                    // the fader down still silences the track.
                    const auto stored = track->getVolume();
                    track->setVolume(0.0f);
                    // The first block ramps down to the new gain rather than
                    // snapping to it - that ramp is itself audio, and would
                    // otherwise read as the fader not having taken effect.
                    renderPeak(freezeMixer, true, 1);
                    check(isSilent(renderPeak(freezeMixer, true, 8)),
                          "the fader still works on a frozen track");
                    track->setVolume(stored);

                    settle(freezeMixer);

                    track->setFrozenAudio(nullptr);
                    check(! track->isFrozen(), "unfreezing puts the track back");
                    check(! isSilent(renderPeak(freezeMixer, true, 8)),
                          "and it makes its own sound again");
                }
            }

            renderFile.deleteFile();
        }
    }

    // Destructive sample edits: the two things the timeline cannot do to a clip.
    {
        const auto wav = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("djr_sample_edit_test.wav");
        wav.deleteFile();

        // A ramp rather than a tone: every sample is different, so reversing it
        // is something an assertion can actually see.
        const auto totalSamples = static_cast<int>(sampleRate);

        {
            juce::WavAudioFormat wavFormat;
            std::unique_ptr<juce::FileOutputStream> stream(wav.createOutputStream());
            std::unique_ptr<juce::AudioFormatWriter> writer(
                wavFormat.createWriterFor(stream.get(), sampleRate, 1, 24, {}, 0));

            if (writer != nullptr)
            {
                stream.release();

                juce::AudioBuffer<float> ramp(1, totalSamples);

                for (int sample = 0; sample < totalSamples; ++sample)
                    ramp.setSample(0, sample,
                                   0.5f * static_cast<float>(sample) / static_cast<float>(totalSamples - 1));

                writer->writeFromAudioSampleBuffer(ramp, 0, totalSamples);
                writer.reset();
            }
        }

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        juce::String error;
        auto clip = djr::AudioClip::createFromFile(wav, sampleRate, formats, error);
        check(clip != nullptr, "the ramp loads as a clip: " + error);

        if (clip != nullptr)
        {
            const auto sampleAt = [] (const djr::AudioClip& source, int index)
            {
                float lowest = 0.0f;
                float highest = 0.0f;
                source.getSampleRange(0, index, 1, lowest, highest);
                return lowest;
            };

            const auto peakOf = [] (const djr::AudioClip& source)
            {
                float lowest = 0.0f;
                float highest = 0.0f;
                source.getSampleRange(0, 0, source.getNumSourceSamples(), lowest, highest);
                return std::max(std::abs(lowest), std::abs(highest));
            };

            check(clip->getNumSourceSamples() == totalSamples,
                  "the clip can say how many samples it holds");
            check(std::abs(peakOf(*clip) - 0.5f) < 0.01f, "and the ramp peaks where it was written");

            // A clip made before the edit must not hear about it -------------
            auto sibling = clip->duplicate();

            check(clip->canApplySampleEdit(djr::AudioClip::SampleEdit::normalise),
                  "a clip at half scale has room to be normalised");
            check(clip->applySampleEdit(djr::AudioClip::SampleEdit::normalise),
                  "and normalising it succeeds");
            check(std::abs(peakOf(*clip) - 1.0f) < 0.01f, "normalising lifts the peak to full scale");
            check(clip->getNumSourceSamples() == totalSamples,
                  "and does not change how long the audio is");
            check(sibling != nullptr && std::abs(peakOf(*sibling) - 0.5f) < 0.01f,
                  "a clip that shared the samples is left alone");

            check(! clip->canApplySampleEdit(djr::AudioClip::SampleEdit::normalise),
                  "normalising again would change nothing, and says so");

            // Reverse ---------------------------------------------------------
            const auto firstBefore = sampleAt(*clip, 0);
            const auto lastBefore = sampleAt(*clip, totalSamples - 1);

            check(clip->applySampleEdit(djr::AudioClip::SampleEdit::reverse), "reversing succeeds");
            check(std::abs(sampleAt(*clip, 0) - lastBefore) < 1.0e-4f
                      && std::abs(sampleAt(*clip, totalSamples - 1) - firstBefore) < 1.0e-4f,
                  "reversing puts the end of the audio at its start");

            // Only the part the clip plays ------------------------------------
            {
                auto trimmed = djr::AudioClip::createFromFile(wav, sampleRate, formats, error);

                if (trimmed != nullptr)
                {
                    // The back half only, so the front half is a control. Trimmed
                    // rather than offset: sliding the offset alone is clamped so
                    // the clip still fits, which on a full-length clip is no move
                    // at all.
                    trimmed->trimStart(1.0, 120.0);
                    trimmed->applySampleEdit(djr::AudioClip::SampleEdit::normalise);

                    const auto untouched = sampleAt(*trimmed, totalSamples / 4);
                    const auto expected = 0.5f * static_cast<float>(totalSamples / 4)
                                        / static_cast<float>(totalSamples - 1);

                    check(std::abs(untouched - expected) < 0.01f,
                          "an edit leaves the part of the source the clip does not play alone");
                    check(std::abs(peakOf(*trimmed) - 1.0f) < 0.01f,
                          "and does reach full scale inside the part it does");
                }
            }

            // Exporting -------------------------------------------------------
            {
                auto exported = djr::AudioClip::createFromFile(wav, sampleRate, formats, error);

                if (exported != nullptr)
                {
                    // The back half, normalised, so the file has to differ from
                    // the source in both length and level to be right.
                    exported->trimStart(1.0, 120.0);
                    exported->applySampleEdit(djr::AudioClip::SampleEdit::normalise);

                    const auto out = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                         .getChildFile("djr_sample_export.wav");
                    out.deleteFile();

                    juce::String exportError;
                    const auto written = exported->exportPlayedRegion(out, formats, exportError);

                    check(written == out, "the sample exports to the file it was asked for: " + exportError);

                    auto readBack = djr::AudioClip::createFromFile(written, sampleRate, formats, error);
                    check(readBack != nullptr, "and the export loads back as audio");

                    if (readBack != nullptr)
                    {
                        check(std::abs(readBack->getSourceLengthSeconds() - 0.5) < 0.01,
                              "the export holds the part the clip plays, not the whole source");
                        check(std::abs(peakOf(*readBack) - 1.0f) < 0.02f,
                              "and the edit is baked into it rather than replayed at load");
                        check(! readBack->hasSampleEdits(),
                              "an exported file carries no edit list: it is already the audio");
                    }

                    // An extension nothing can write --------------------------
                    const auto odd = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                         .getChildFile("djr_sample_export.qqq");
                    odd.deleteFile();

                    const auto fallback = exported->exportPlayedRegion(odd, formats, exportError);
                    check(fallback.hasFileExtension("wav"),
                          "an extension nothing can write falls back to wav rather than failing");

                    fallback.deleteFile();
                    out.deleteFile();
                }
            }

            // Reopening -------------------------------------------------------
            {
                const auto saved = clip->toVar();
                auto reopened = djr::AudioClip::createFromFile(wav, sampleRate, formats, error);

                if (reopened != nullptr)
                {
                    reopened->applyStateFromVar(saved);

                    check(std::abs(peakOf(*reopened) - 1.0f) < 0.01f,
                          "a reopened project replays the normalise over the original file");
                    check(std::abs(sampleAt(*reopened, 0) - sampleAt(*clip, 0)) < 1.0e-4f,
                          "and the reverse with it, in the order they were made");
                    check(reopened->getSampleEdits().size() == 2,
                          "both edits are remembered, not just their result");
                }

                auto plain = djr::AudioClip::createFromFile(wav, sampleRate, formats, error);

                if (plain != nullptr)
                {
                    check(! plain->hasSampleEdits(), "a freshly loaded clip has no edits on it");
                    check(std::abs(peakOf(*plain) - 0.5f) < 0.01f,
                          "and the file on disk was never written to");
                }
            }
        }

        wav.deleteFile();
    }

    // --- A checked-out sample buffer is released off the audio thread -------
    // The bug: addToBuffer copies the samples shared_ptr under a try-lock,
    // but if a destructive edit swaps the pointer while that copy is still
    // alive, the audio thread's copy can end up the last reference - and
    // its destructor, which may call free(), has no business running there.
    // hasPendingRelease exposes the handoff this is fixed with: the audio
    // thread parks what it used instead of releasing it inline, and only a
    // message-thread edit actually clears the parked reference.
    {
        const auto wav = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("djr_deferred_release_test.wav");
        wav.deleteFile();

        {
            juce::WavAudioFormat wavFormat;
            std::unique_ptr<juce::FileOutputStream> stream(wav.createOutputStream());
            std::unique_ptr<juce::AudioFormatWriter> writer(
                wavFormat.createWriterFor(stream.get(), sampleRate, 1, 16, {}, 0));

            if (writer != nullptr)
            {
                stream.release();

                const auto totalSamples = static_cast<int>(sampleRate);
                juce::AudioBuffer<float> tone(1, totalSamples);
                tone.clear();

                writer->writeFromAudioSampleBuffer(tone, 0, totalSamples);
                writer.reset();
            }
        }

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        juce::String error;
        auto clip = djr::AudioClip::createFromFile(wav, sampleRate, formats, error);
        check(clip != nullptr, "the deferred-release clip loads: " + error);

        if (clip != nullptr)
        {
            check(! clip->hasPendingRelease(), "a freshly loaded clip has nothing parked");

            juce::AudioBuffer<float> probe(1, blockSize);
            probe.clear();
            clip->addToBuffer(probe, 0.0, tempoBpm, sampleRate);

            check(clip->hasPendingRelease(),
                  "addToBuffer parks the buffer it used instead of releasing it inline");

            // A destructive edit is the one place that swaps the pointer out
            // from under a concurrent block - and the one place that has to
            // sweep the parked reference before it does.
            check(clip->applySampleEdit(djr::AudioClip::SampleEdit::reverse),
                  "the edit that provokes the race succeeds");

            check(! clip->hasPendingRelease(),
                  "the edit sweeps the parked buffer before swapping in its own");
        }

        wav.deleteFile();
    }

    // The channel's own stage: the envelope, the LFO, the filter and the
    // arpeggiator, driven directly so the assertions do not depend on whatever
    // the preview synth happens to sound like.
    {
        using Channel = djr::ChannelSettings;

        // A block of MIDI holding one note down, and a block of steady signal
        // to hear what the channel does to it.
        const auto silenceGate = [] (Channel& channel, int numSamples)
        {
            juce::MidiBuffer empty;
            channel.processMidi(empty, numSamples, tempoBpm);
        };

        const auto renderGain = [] (Channel& channel, int numSamples)
        {
            juce::AudioBuffer<float> buffer(2, numSamples);

            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                juce::FloatVectorOperations::fill(buffer.getWritePointer(ch), 1.0f, numSamples);

            channel.processAudio(buffer);
            return buffer.getMagnitude(0, 0, numSamples);
        };

        {
            Channel channel;
            channel.prepare(sampleRate);

            Channel::Envelope envelope;
            envelope.enabled = true;
            envelope.delay = 0.0f;
            // Squared knobs: 0.5 is a quarter of the four-second longest, so a
            // second of attack - long enough to be unambiguous in one block.
            envelope.attack = 0.5f;
            envelope.hold = 0.0f;
            envelope.decay = 0.0f;
            envelope.sustain = 1.0f;
            envelope.release = 0.5f;
            channel.setEnvelope(Channel::Target::volume, envelope);

            check(isSilent(renderGain(channel, blockSize)),
                  "a volume envelope with no note holds the channel silent");

            juce::MidiBuffer noteOn;
            noteOn.addEvent(juce::MidiMessage::noteOn(1, 60, 0.9f), 0);
            channel.processMidi(noteOn, blockSize, tempoBpm);

            const auto opening = renderGain(channel, blockSize);
            check(! isSilent(opening) && opening < 0.2f,
                  "the note opens the envelope, and a slow attack starts quietly");

            auto climbing = opening;
            auto everFell = false;

            for (int block = 0; block < 20; ++block)
            {
                silenceGate(channel, blockSize);
                const auto next = renderGain(channel, blockSize);
                everFell = everFell || next < climbing - 1.0e-5f;
                climbing = next;
            }

            check(! everFell, "the attack keeps climbing while the note is held");

            // Twenty-one blocks is about a quarter of a second, and the attack
            // is a second long, so it should be about a quarter of the way up.
            check(climbing > 0.15f && climbing < 0.4f,
                  "and a second-long attack is a quarter of the way up after a quarter second");

            juce::MidiBuffer noteOff;
            noteOff.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
            channel.processMidi(noteOff, blockSize, tempoBpm);

            // The first block of the release still peaks where the envelope was
            // when the note went, so the fall shows a block or two later.
            renderGain(channel, blockSize);

            for (int block = 0; block < 3; ++block)
            {
                silenceGate(channel, blockSize);
                renderGain(channel, blockSize);
            }

            silenceGate(channel, blockSize);
            const auto releasing = renderGain(channel, blockSize);
            check(releasing < climbing, "letting go starts the release");

            for (int block = 0; block < 200; ++block)
            {
                silenceGate(channel, blockSize);
                renderGain(channel, blockSize);
            }

            check(isSilent(renderGain(channel, blockSize)),
                  "and the release runs all the way down to silence");
        }

        {
            // A filter that is nearly shut takes the top off a signal that is
            // nothing but top: alternating samples are the highest frequency
            // the sample rate can carry.
            Channel channel;
            channel.prepare(sampleRate);
            channel.setFilterEnabled(true);
            channel.setFilterCutoff(0.1f);
            channel.setFilterResonance(0.0f);

            juce::AudioBuffer<float> buffer(2, blockSize);

            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                for (int sample = 0; sample < blockSize; ++sample)
                    buffer.setSample(ch, sample, sample % 2 == 0 ? 1.0f : -1.0f);

            channel.processAudio(buffer);
            check(buffer.getMagnitude(0, blockSize / 2, blockSize / 2) < 0.1f,
                  "a low cutoff takes the top off the channel");
        }

        {
            Channel channel;
            channel.prepare(sampleRate);
            channel.setArpDirection(Channel::ArpDirection::up);
            channel.setArpRange(2);
            channel.setArpTime(0.0f);
            channel.setArpGate(0.5f);

            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.9f), 0);
            midi.addEvent(juce::MidiMessage::noteOn(1, 64, 0.9f), 0);
            channel.processMidi(midi, blockSize, tempoBpm);

            juce::Array<int> played;

            for (const auto metadata : midi)
                if (metadata.getMessage().isNoteOn())
                    played.add(metadata.getMessage().getNoteNumber());

            // A sixteenth at 120bpm is ~5500 samples, so one 512-sample block
            // holds the first step and nothing else.
            check(played.size() == 1 && played[0] == 60,
                  "the arpeggiator plays the bottom of the chord first");

            for (int block = 0; block < 40; ++block)
            {
                juce::MidiBuffer next;
                channel.processMidi(next, blockSize, tempoBpm);

                for (const auto metadata : next)
                    if (metadata.getMessage().isNoteOn())
                        played.add(metadata.getMessage().getNoteNumber());
            }

            check(played.size() >= 4, "and keeps stepping while the chord is held");
            check(played.contains(64), "it reaches the notes above the root");
            check(played.contains(72), "and the range takes it into the next octave");

            juce::MidiBuffer release;
            release.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
            release.addEvent(juce::MidiMessage::noteOff(1, 64), 0);
            channel.processMidi(release, blockSize, tempoBpm);

            auto stillPlaying = false;

            for (int block = 0; block < 40; ++block)
            {
                juce::MidiBuffer next;
                channel.processMidi(next, blockSize, tempoBpm);

                for (const auto metadata : next)
                    if (metadata.getMessage().isNoteOn())
                        stillPlaying = true;
            }

            check(! stillPlaying, "and it stops when the chord is let go");
        }

        {
            Channel channel;
            Channel::Envelope envelope;
            envelope.enabled = true;
            envelope.attack = 0.42f;
            envelope.sustain = 0.3f;
            channel.setEnvelope(Channel::Target::modX, envelope);
            channel.setFilterEnabled(true);
            channel.setFilterCutoff(0.33f);
            channel.setArpDirection(Channel::ArpDirection::upDown);
            channel.setArpRange(3);

            Channel reopened;
            reopened.fromVar(channel.toVar());

            const auto restored = reopened.getEnvelope(Channel::Target::modX);
            check(restored.enabled
                      && juce::approximatelyEqual(restored.attack, 0.42f)
                      && juce::approximatelyEqual(restored.sustain, 0.3f),
                  "the channel's envelope survives a save and a reload");
            check(reopened.isFilterEnabled()
                      && juce::approximatelyEqual(reopened.getFilterCutoff(), 0.33f),
                  "so does the filter");
            check(reopened.getArpDirection() == Channel::ArpDirection::upDown
                      && reopened.getArpRange() == 3,
                  "and so does the arpeggiator");

            Channel untouched;
            untouched.fromVar({});
            check(! untouched.isActive(),
                  "a project from before any of this reads back as a channel that does nothing");
        }
    }

    // The sample editor's capture: the audio thread's half only ever copies
    // into the ring, and the growing half is checked here because that is where
    // the mistakes would be silent - a hole in a recording that nothing reports.
    {
        djr::SampleCapture capture;
        capture.prepareRing(48000.0, 2);

        juce::AudioBuffer<float> block(2, 512);

        const auto pushBlocks = [&capture, &block] (int count, float value)
        {
            for (int i = 0; i < count; ++i)
            {
                for (int channel = 0; channel < block.getNumChannels(); ++channel)
                    juce::FloatVectorOperations::fill(block.getWritePointer(channel), value, block.getNumSamples());

                capture.captureBlock(block);
            }
        };

        pushBlocks(4, 0.5f);
        check(capture.drain() == 0 && capture.getNumCapturedSamples() == 0,
              "audio that arrives before Record is not captured");

        capture.start();
        pushBlocks(4, 0.5f);
        const auto arrived = capture.drain();
        check(arrived == 4 * 512 && capture.getNumCapturedSamples() == 4 * 512,
              "everything pushed while armed comes back out of the ring");
        check(juce::approximatelyEqual(capture.getAudio().getSample(0, 0), 0.5f)
                  && juce::approximatelyEqual(capture.getAudio().getSample(1, 4 * 512 - 1), 0.5f),
              "and it comes back as the samples that went in");

        // Two drains rather than one long push: the store has to grow without
        // losing what it already held.
        pushBlocks(4, -0.25f);
        capture.drain();
        check(capture.getNumCapturedSamples() == 8 * 512,
              "a second drain appends rather than replaces");
        check(juce::approximatelyEqual(capture.getAudio().getSample(0, 0), 0.5f)
                  && juce::approximatelyEqual(capture.getAudio().getSample(0, 4 * 512), -0.25f),
              "and the two takes sit end to end in the order they arrived");

        capture.stop();
        pushBlocks(2, 1.0f);
        capture.drain();
        check(capture.getNumCapturedSamples() == 8 * 512,
              "Stop means stop: nothing after it is captured");

        auto clip = djr::AudioClip::createFromBuffer("captured",
                                                     capture.getAudio(),
                                                     capture.getNumCapturedSamples(),
                                                     capture.getSampleRate());
        check(clip != nullptr && clip->getNumSourceSamples() == 8 * 512,
              "the capture becomes a clip the sample editor can draw");
        check(clip != nullptr && clip->getFile() == juce::File(),
              "a captured clip has no file behind it, and does not pretend to");

        capture.clear();
        check(capture.getNumCapturedSamples() == 0 && ! capture.isCapturing(),
              "Clear leaves nothing behind");
    }

    // The ring is fixed and the drain is not guaranteed to keep up. What must
    // not happen is losing audio quietly.
    {
        djr::SampleCapture capture;
        capture.prepareRing(48000.0, 2);
        capture.start();

        juce::AudioBuffer<float> block(2, 4096);
        block.clear();

        // Three seconds pushed into a two second ring with nobody draining.
        for (int i = 0; i < 36; ++i)
            capture.captureBlock(block);

        capture.drain();
        check(capture.getDroppedSamples() > 0,
              "a ring nobody drained says how much audio it lost");
    }

    // The channel's echo. Audible behaviour nobody can check by looking, and
    // the delay time is derived from the tempo, so it is worth pinning down.
    {
        djr::ChannelSettings channel;
        channel.prepare(48000.0);
        channel.setTempo(120.0);
        channel.setEchoFeedback(0.5f);
        channel.setEchoTime(0.0f);   // the short end of the knob: a sixteenth
        channel.setEchoPan(0.0f);

        // A sixteenth at 120 BPM is an eighth of a second: 6000 samples at 48k.
        juce::AudioBuffer<float> block(2, 16000);
        block.clear();
        block.setSample(0, 0, 1.0f);
        block.setSample(1, 0, 1.0f);

        channel.processAudio(block);

        check(juce::approximatelyEqual(block.getSample(0, 0), 1.0f),
              "the echo leaves the dry signal where it was");
        check(std::abs(block.getSample(0, 6000) - 0.5f) < 1.0e-4f,
              "the first repeat lands a sixteenth later, at the feedback level");
        check(std::abs(block.getSample(0, 12000) - 0.25f) < 1.0e-4f,
              "and the second is the first fed back through again");

        djr::ChannelSettings silent;
        silent.prepare(48000.0);
        silent.setTempo(120.0);
        silent.setEchoFeedback(0.0f);

        juce::AudioBuffer<float> untouched(2, 16000);
        untouched.clear();
        untouched.setSample(0, 0, 1.0f);
        silent.processAudio(untouched);

        check(juce::approximatelyEqual(untouched.getSample(0, 6000), 0.0f),
              "no feedback means no repeats at all");

        // Tempo decides where the repeat lands, so a slower one must move it.
        djr::ChannelSettings slower;
        slower.prepare(48000.0);
        slower.setTempo(60.0);
        slower.setEchoFeedback(0.5f);
        slower.setEchoTime(0.0f);

        juce::AudioBuffer<float> slowBlock(2, 16000);
        slowBlock.clear();
        slowBlock.setSample(0, 0, 1.0f);
        slower.processAudio(slowBlock);

        check(std::abs(slowBlock.getSample(0, 12000) - 0.5f) < 1.0e-4f,
              "at half the tempo the repeat waits twice as long");

        // Pitch reads the line faster than it is written, so the repeat comes
        // back early as well as high - the two are the same fact about tape.
        djr::ChannelSettings pitched;
        pitched.prepare(48000.0);
        pitched.setTempo(120.0);
        pitched.setEchoFeedback(0.5f);
        pitched.setEchoTime(0.0f);
        pitched.setEchoPitch(1.0f);   // an octave up: read twice as fast

        juce::AudioBuffer<float> pitchedBlock(2, 16000);
        pitchedBlock.clear();

        for (int i = 0; i < 200; ++i)
            pitchedBlock.setSample(0, i, 1.0f);

        pitched.processAudio(pitchedBlock);

        const auto energyBetween = [] (const juce::AudioBuffer<float>& b, int from, int to)
        {
            auto sum = 0.0f;

            for (int i = from; i < to; ++i)
                sum += std::abs(b.getSample(0, i));

            return sum;
        };

        // Half the length at twice the speed, and the second repeat arrives
        // sooner still - both follow from reading the line faster.
        check(energyBetween(pitchedBlock, 5900, 6120) > 0.0f,
              "a detuned echo still repeats");
        check(energyBetween(pitchedBlock, 6000, 6100) > energyBetween(pitchedBlock, 6100, 6200),
              "an octave up returns the repeat in half the time it went in");
    }

    // The channel's pitch, which is done to the notes rather than to the audio.
    {
        const auto notesFrom = [] (const juce::MidiBuffer& buffer)
        {
            std::vector<int> notes;

            for (const auto metadata : buffer)
                if (metadata.getMessage().isNoteOn())
                    notes.push_back(metadata.getMessage().getNoteNumber());

            return notes;
        };

        djr::ChannelSettings channel;
        channel.prepare(48000.0);
        channel.setPitchSemitones(5);

        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
        midi.addEvent(juce::MidiMessage::noteOff(1, 60), 200);
        channel.processMidi(midi, 512, 120.0);

        const auto shifted = notesFrom(midi);
        check(shifted.size() == 1 && shifted[0] == 65,
              "a channel pitched up five semitones plays five semitones up");

        djr::ChannelSettings straight;
        straight.prepare(48000.0);

        juce::MidiBuffer untouched;
        untouched.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
        straight.processMidi(untouched, 512, 120.0);

        check(notesFrom(untouched) == std::vector<int> { 60 },
              "and a channel at zero leaves the notes where they were written");

        // Off the end of the keyboard is dropped, not wrapped: a wrapped note
        // would sound ten octaves from where it was written.
        djr::ChannelSettings high;
        high.prepare(48000.0);
        high.setPitchSemitones(12);

        juce::MidiBuffer edge;
        edge.addEvent(juce::MidiMessage::noteOn(1, 120, 1.0f), 0);
        high.processMidi(edge, 512, 120.0);

        check(notesFrom(edge).empty(),
              "a note pushed past the top of the keyboard is dropped rather than wrapped");
    }

    // A clip's own pitch: audio has no notes to move, so it is read faster and
    // stretched back. What must not move is where the clip sits or how long it
    // lasts - only the pitch.
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory)
                              .getChildFile("djr_engine_test_pitch.wav");
        file.deleteFile();

        // Two seconds of tone, the same way the clip tests above make one.
        {
            juce::WavAudioFormat wavFormat;
            std::unique_ptr<juce::FileOutputStream> stream(file.createOutputStream());
            std::unique_ptr<juce::AudioFormatWriter> writer(
                wavFormat.createWriterFor(stream.get(), 48000.0, 2, 16, {}, 0));

            if (writer != nullptr)
            {
                stream.release();

                const auto totalSamples = 96000;
                juce::AudioBuffer<float> tone(2, totalSamples);
                double phase = 0.0;

                for (int i = 0; i < totalSamples; ++i)
                {
                    const auto value = static_cast<float>(std::sin(phase)) * 0.5f;
                    tone.setSample(0, i, value);
                    tone.setSample(1, i, value);
                    phase += juce::MathConstants<double>::twoPi * 220.0 / 48000.0;
                }

                writer->writeFromAudioSampleBuffer(tone, 0, totalSamples);
            }
        }

        juce::String error;
        auto clip = djr::AudioClip::createFromFile(file, 48000.0, formats, error);

        check(clip != nullptr, "the pitch test clip loads");

        if (clip != nullptr)
        {
            clip->setWarpEnabled(false);
            const auto beforeLength = clip->getLengthBeats(120.0);
            const auto beforeSource = clip->getNumSourceSamples();

            clip->setPitchSemitones(12);
            clip->prepareWarp(120.0);

            check(clip->getPitchSemitones() == 12, "the clip keeps the pitch it was given");
            check(std::abs(clip->getLengthBeats(120.0) - beforeLength) < 1.0e-9,
                  "pitching a clip does not change how long it lasts on the timeline");
            check(clip->getNumSourceSamples() == beforeSource,
                  "and does not rewrite the audio it came from");

            // An octave up is read twice as fast, so the copy behind it has to
            // be twice as long for the clip to still end where it did.
            juce::AudioBuffer<float> block(2, 4096);
            block.clear();
            clip->addToBuffer(block, 0.0, 120.0, 48000.0);

            check(block.getMagnitude(0, 0, block.getNumSamples()) > 0.01f,
                  "a pitched clip still plays");

            clip->setPitchSemitones(0);
            clip->prepareWarp(120.0);

            check(clip->getPitchSemitones() == 0,
                  "and it can be put back where it was");
        }

        file.deleteFile();
    }

    // Reading a tempo and a pitch back out of audio. Both are guesses, so what
    // is pinned down is that they are the right guess for material where the
    // answer is known, and that they refuse rather than invent for material
    // where there is none.
    {
        constexpr double rate = 44100.0;

        // Four seconds of A440.
        juce::AudioBuffer<float> tone(1, static_cast<int>(rate * 4.0));
        double phase = 0.0;

        for (int i = 0; i < tone.getNumSamples(); ++i)
        {
            tone.setSample(0, i, static_cast<float>(std::sin(phase)) * 0.5f);
            phase += juce::MathConstants<double>::twoPi * 440.0 / rate;
        }

        const auto pitch = djr::AudioAnalysis::detectPitch(tone, tone.getNumSamples(), rate);

        check(std::abs(pitch.frequencyHz - 440.0) < 5.0,
              "a sine at 440 Hz is heard as 440 Hz");
        check(pitch.midiNote == 69, "which is the A above middle C");
        check(std::abs(pitch.frequencyHz - 440.0) < 0.6 && std::abs(pitch.centsOff) < 2.0,
              "a held A is dead on, not four cents out (got " + juce::String(pitch.frequencyHz, 2) + " Hz, " + juce::String(pitch.centsOff, 1) + " cents)");

        for (const auto hz : { 82.41, 220.0, 261.63, 1318.5 })
        {
            juce::AudioBuffer<float> other(1, static_cast<int>(rate * 2.0));
            double angle = 0.0;

            for (int i = 0; i < other.getNumSamples(); ++i)
            {
                other.setSample(0, i, 0.5f * static_cast<float>(std::sin(angle)));
                angle += juce::MathConstants<double>::twoPi * hz / rate;
            }

            const auto heard = djr::AudioAnalysis::detectPitch(other, other.getNumSamples(), rate);
            check(std::abs(heard.centsOff) < 6.0 && std::abs(heard.frequencyHz / hz - 1.0) < 0.004,
                  "a sine at " + juce::String(hz, 2) + " Hz is within a few cents (got " + juce::String(heard.frequencyHz, 2) + ")");
        }


        // A real instrument: partials a little sharp of exact multiples, as a
        // piano's are, and a note that dies away. Autocorrelation alone read
        // these 8 to 15 cents sharp, and the piano recordings 20 to 30.
        const auto stretched = [rate] (double fundamental, float upper)
        {
            juce::AudioBuffer<float> note(1, static_cast<int>(rate * 2.0));

            for (int i = 0; i < note.getNumSamples(); ++i)
            {
                const auto time = i / rate;
                auto value = 0.0;

                for (int partial = 1; partial <= 8; ++partial)
                {
                    const auto hertz = partial * fundamental * std::sqrt(1.0 + 5.7e-4 * partial * partial);
                    value += (partial == 1 ? 1.0 : upper / partial) * std::sin(juce::MathConstants<double>::twoPi * hertz * time);
                }

                note.setSample(0, i, static_cast<float>(0.2 * value * std::exp(-2.0 * time)));
            }

            return note;
        };

        for (const auto& [fundamental, upper] : { std::pair<double, float> { 440.0, 0.8f }, { 261.63, 0.4f } })
        {
            const auto note = stretched(fundamental, upper);
            const auto heard = djr::AudioAnalysis::detectPitch(note, note.getNumSamples(), rate);
            const auto cents = 1200.0 * std::log2(heard.frequencyHz / fundamental);
            check(std::abs(cents) < 3.0,
                  "a piano-like " + juce::String(fundamental, 2) + " Hz with sharp partials is within 3 cents, not pulled sharp (got "
                      + juce::String(cents, 1) + " cents)");
        }

        // No fundamental at all, only its harmonics: still the note, and the
        // measuring step leaves it alone rather than chasing noise.
        {
            juce::AudioBuffer<float> hollow(1, static_cast<int>(rate * 2.0));

            for (int i = 0; i < hollow.getNumSamples(); ++i)
            {
                auto value = 0.0;

                for (int partial = 2; partial <= 6; ++partial)
                    value += std::sin(juce::MathConstants<double>::twoPi * 200.0 * partial * i / rate) / partial;

                hollow.setSample(0, i, static_cast<float>(0.3 * value));
            }

            const auto heard = djr::AudioAnalysis::detectPitch(hollow, hollow.getNumSamples(), rate);
            check(std::abs(1200.0 * std::log2(heard.frequencyHz / 200.0)) < 5.0,
                  "a note with no fundamental is still heard at its pitch (got " + juce::String(heard.frequencyHz, 2) + " Hz)");
        }

        check(pitch.getName() == "A3" && djr::AudioAnalysis::Pitch().getName().isEmpty(),
              "named as the piano roll names it, and nameless when there is no pitch");

        // Eight seconds of clicks at 120 BPM: one every half second.
        juce::AudioBuffer<float> clicks(1, static_cast<int>(rate * 8.0));
        clicks.clear();

        for (int beat = 0; beat < 16; ++beat)
        {
            const auto at = static_cast<int>(beat * rate * 0.5);

            for (int i = 0; i < 400 && at + i < clicks.getNumSamples(); ++i)
                clicks.setSample(0, at + i, (i % 2 == 0 ? 0.8f : -0.8f) * (1.0f - i / 400.0f));
        }

        const auto tempo = djr::AudioAnalysis::detectTempo(clicks, clicks.getNumSamples(), rate);

        check(std::abs(tempo.bpm - 120.0) < 3.0,
              "clicks every half second are heard as 120 BPM");
        check(tempo.confidence > 0.15, "and the answer is confident enough to show");

        // Silence has no tempo and no pitch, and saying so is the point.
        juce::AudioBuffer<float> silence(1, static_cast<int>(rate * 8.0));
        silence.clear();

        check(djr::AudioAnalysis::detectPitch(silence, silence.getNumSamples(), rate).midiNote < 0,
              "silence is not given a pitch");
        check(djr::AudioAnalysis::detectTempo(silence, silence.getNumSamples(), rate).bpm <= 0.0,
              "and not given a tempo either");
    }

    // The beat grid: tempo to a tenth of a BPM, and where the beats fall. Built
    // on sounds whose beats are known to the sample - clicks, and a drum loop
    // over a held chord - so a wrong tempo or a grid that drifts has nowhere
    // to hide.
    {
        namespace A = djr::AudioAnalysis;
        constexpr double rate = 44100.0;
        auto noiseState = 12345u;
        const auto noise = [&noiseState]
        {
            noiseState = noiseState * 1664525u + 1013904223u;
            return static_cast<float>(noiseState >> 8) / 8388608.0f - 1.0f;
        };

        const auto clickTrack = [&] (double bpm, double seconds, double offsetSeconds)
        {
            juce::AudioBuffer<float> audio(1, static_cast<int>(rate * seconds));
            audio.clear();

            for (int k = 0;; ++k)
            {
                const auto at = static_cast<int>(std::lround((offsetSeconds + k * 60.0 / bpm) * rate));

                if (at >= audio.getNumSamples())
                    break;

                for (int i = 0; i < 400 && at + i < audio.getNumSamples(); ++i)
                    audio.setSample(0, at + i, (i % 2 == 0 ? 0.8f : -0.8f) * (1.0f - i / 400.0f));
            }

            return audio;
        };

        // Kick on every beat, snare on the second and fourth, hats between,
        // a held two-note chord under all of it.
        const auto drumLoop = [&] (double bpm, double seconds, double offsetSeconds)
        {
            juce::AudioBuffer<float> audio(1, static_cast<int>(rate * seconds));
            audio.clear();
            const auto total = audio.getNumSamples();

            for (int i = 0; i < total; ++i)
            {
                const auto t = i / rate;
                audio.setSample(0, i, 0.04f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * t)
                                                               + std::sin(2.0 * juce::MathConstants<double>::pi * 330.0 * t)));
            }

            const auto beat = 60.0 / bpm;

            for (int k = 0;; ++k)
            {
                const auto start = static_cast<int>(std::lround((offsetSeconds + k * beat) * rate));

                if (start >= total)
                    break;

                for (int i = 0; i < 4000 && start + i < total; ++i)
                {
                    const auto t = i / rate;
                    auto value = 0.8f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * 60.0 * t) * std::exp(-t / 0.04));

                    if (k % 2 == 1 && i < 5000)
                        value += 0.5f * noise() * static_cast<float>(std::exp(-t / 0.05));

                    audio.addSample(0, start + i, value);
                }

                const auto hat = static_cast<int>(std::lround((offsetSeconds + (k + 0.5) * beat) * rate));
                float previous = 0.0f;

                for (int i = 0; i < 900 && hat + i < total; ++i)
                {
                    const auto current = noise();
                    audio.addSample(0, hat + i, 0.25f * (current - previous) * static_cast<float>(std::exp(-(i / rate) / 0.012)));
                    previous = current;
                }
            }

            return audio;
        };

        const auto firstBeatErrorMs = [&] (const A::BeatGrid& grid, double offsetSeconds)
        {
            return std::abs(grid.firstBeatSamples / rate - offsetSeconds) * 1000.0;
        };

        // Clicks: the simplest case has to be exact.
        {
            const auto audio = clickTrack(120.0, 12.0, 0.13);
            const auto grid = A::detectBeats(audio, audio.getNumSamples(), rate);
            check(grid.isValid() && std::abs(grid.bpm - 120.0) < 0.1, "beats: clicks at 120 BPM read as 120.0 (got " + juce::String(grid.bpm, 3) + ")");
            check(firstBeatErrorMs(grid, 0.13) < 8.0, "beats: and the first beat is found where it is (off by "
                                                          + juce::String(firstBeatErrorMs(grid, 0.13), 1) + " ms)");
            check(std::abs(grid.beatLengthSamples - 0.5 * rate) < 20.0, "beats: a beat is half a second long at 120 BPM");
            check(grid.countBeats(10.0 * rate) == 20 && grid.countBeats(0.1 * rate) == 0,
                  "beats: the beats inside ten seconds are counted, and none before the first");
            check(grid.confidence > 0.5, "beats: clicks are a confident answer");
        }

        // A tempo that is not a whole number, over a drum loop with a chord.
        {
            const auto audio = drumLoop(111.9, 40.0, 0.21);
            const auto grid = A::detectBeats(audio, audio.getNumSamples(), rate);
            check(grid.isValid() && std::abs(grid.bpm - 111.9) < 0.1, "beats: a drum loop at 111.9 BPM reads as 111.9 (got " + juce::String(grid.bpm, 3) + ")");
            check(firstBeatErrorMs(grid, 0.21) < 12.0, "beats: the loop's first kick is the first beat (off by "
                                                           + juce::String(firstBeatErrorMs(grid, 0.21), 1) + " ms)");
        }

        // The tempo only shows itself in full over the whole song: two minutes
        // on, a grid a twentieth of a BPM out would be half a beat late.
        {
            const auto audio = drumLoop(111.9, 120.0, 0.21);
            const auto grid = A::detectBeats(audio, audio.getNumSamples(), rate);
            const auto last = static_cast<int>((120.0 - 1.0) / (60.0 / 111.9));
            const auto expected = 0.21 + last * 60.0 / 111.9;
            const auto lateBy = std::abs(grid.getBeatPosition(last) / rate - expected) * 1000.0;
            check(grid.isValid() && std::abs(grid.bpm - 111.9) < 0.03, "beats: two minutes of the loop still read as 111.9 (got " + juce::String(grid.bpm, 3) + ")");
            check(lateBy < 15.0, "beats: and the beat after two minutes is where the grid says (off by " + juce::String(lateBy, 1) + " ms)");
        }

        // Slow and fast: neither is mistaken for half or double itself. (A bare,
        // even click train past about 170 BPM cannot be told from one at half
        // the speed - every other click explains it just as well - and goes to
        // the slower, the more usual of the two. Music with accents can.)
        for (const auto bpm : { 75.0, 90.0, 150.0, 160.0 })
        {
            const auto audio = clickTrack(bpm, 20.0, 0.1);
            const auto grid = A::detectBeats(audio, audio.getNumSamples(), rate);
            check(grid.isValid() && std::abs(grid.bpm - bpm) < 0.1,
                  "beats: clicks at " + juce::String(bpm, 0) + " BPM are not taken for another octave (got " + juce::String(grid.bpm, 2) + ")");
        }

        // A short region: all that is asked of it is to be close.
        {
            const auto audio = drumLoop(128.0, 5.0, 0.05);
            const auto grid = A::detectBeats(audio, audio.getNumSamples(), rate);
            check(grid.isValid() && std::abs(grid.bpm - 128.0) < 1.5, "beats: five seconds are enough to be close (got " + juce::String(grid.bpm, 2) + ")");
        }

        // The old tempo question gives the same answer.
        {
            const auto audio = clickTrack(100.0, 10.0, 0.0);
            const auto tempo = A::detectTempo(audio, audio.getNumSamples(), rate);
            check(std::abs(tempo.bpm - 100.0) < 0.1, "beats: detectTempo is the grid's tempo");
        }

        // Nothing to keep time with: noise, silence, and too little.
        {
            juce::AudioBuffer<float> rain(1, static_cast<int>(rate * 10.0));

            for (int i = 0; i < rain.getNumSamples(); ++i)
                rain.setSample(0, i, 0.3f * noise());

            const auto grid = A::detectBeats(rain, rain.getNumSamples(), rate);
            check(grid.confidence < 0.15, "beats: steady noise is not confident of a tempo (confidence " + juce::String(grid.confidence, 2) + ")");

            juce::AudioBuffer<float> silence(1, static_cast<int>(rate * 10.0));
            silence.clear();
            check(! A::detectBeats(silence, silence.getNumSamples(), rate).isValid(), "beats: silence has no beats");

            const auto brief = clickTrack(120.0, 3.0, 0.0);
            check(! A::detectBeats(brief, brief.getNumSamples(), rate).isValid(), "beats: under four seconds is too little to say");
        }
    }

    // The flag button and the Detect card in the sample editor: what they
    // read, where the markers go, and when they go away again.
    {
        constexpr double rate = 44100.0;
        const auto clicksAt = [&] (double bpm, double seconds)
        {
            juce::AudioBuffer<float> audio(2, static_cast<int>(rate * seconds));
            audio.clear();

            for (int k = 0;; ++k)
            {
                const auto at = static_cast<int>(std::lround((0.1 + k * 60.0 / bpm) * rate));

                if (at >= audio.getNumSamples())
                    break;

                for (int i = 0; i < 400 && at + i < audio.getNumSamples(); ++i)
                    for (int channel = 0; channel < 2; ++channel)
                        audio.setSample(channel, at + i, (i % 2 == 0 ? 0.8f : -0.8f) * (1.0f - i / 400.0f));
            }

            return audio;
        };

        const auto wave = clicksAt(120.0, 10.0);
        auto clip = djr::AudioClip::createFromBuffer("clicks", wave, wave.getNumSamples(), rate);
        djr::SampleEditorView view;
        view.setSize(1000, 540);
        view.setClipSource([&] { return clip.get(); }, "clicks");

        check(view.getBeatMarkers().empty(), "beat markers: none before anything is detected");
        view.detectBeatMarkers();
        auto markers = view.getBeatMarkers();
        check(markers.size() == 20 && std::abs(markers[0] / rate - 0.1) < 0.008 && std::abs(markers[19] / rate - 9.6) < 0.015,
              "beat markers: twenty beats in ten seconds at 120 BPM, first at 0.1 s (got " + juce::String(static_cast<int>(markers.size())) + ")");
        check(view.getDetectedTempoText() == "120.0 BPM", "beat markers: the tempo reads to a tenth in the info strip (got " + view.getDetectedTempoText() + ")");

        // Painted: the flags and lines are drawn without trouble, zoomed in and out.
        {
            juce::Image image(juce::Image::ARGB, 1000, 540, true);
            juce::Graphics g(image);
            view.paintEntireComponent(g, false);
            view.setSelection(static_cast<int>(1.0 * rate), static_cast<int>(3.0 * rate));
            view.perform(djr::SampleEditorView::Command::zoomToSelection);
            view.paintEntireComponent(g, false);
            view.setSelection(0, 0);
            check(view.getVisibleLength() < 3.0 * rate && ! view.getBeatMarkers().empty(),
                  "beat markers: painted whole and zoomed in, and still there");
        }

        // With nothing selected a second click takes them away.
        view.detectBeatMarkers();
        check(view.getBeatMarkers().empty(), "beat markers: a second click with nothing selected clears them");

        // A selection reads that part, and only marks that part.
        view.setSelection(static_cast<int>(2.0 * rate), static_cast<int>(6.0 * rate));
        view.detectBeatMarkers();
        markers = view.getBeatMarkers();
        check(! markers.empty() && markers.front() >= 2.0 * rate - 1.0 && markers.back() < 6.0 * rate
                  && markers.size() >= 7 && markers.size() <= 9,
              "beat markers: a selection marks only its own beats (got " + juce::String(static_cast<int>(markers.size())) + ")");

        // With a selection a click reads it again rather than clearing.
        view.detectBeatMarkers();
        check(! view.getBeatMarkers().empty(), "beat markers: with a selection a click reads again");

        // Editing the audio moves the beats: the markers go.
        view.setSelection(static_cast<int>(1.0 * rate), static_cast<int>(1.5 * rate));
        check(view.keyPressed(juce::KeyPress('s', {}, 's')) && view.getBeatMarkers().empty(),
              "beat markers: an edit takes them away, since the beats are no longer there");

        // A drum loop with a chord under it names a tempo but no pitch.
        {
            // A drum loop with a chord under it, 111.9 BPM, ten seconds.
            juce::AudioBuffer<float> loop(2, static_cast<int>(rate * 10.0));
            loop.clear();
            auto seed = 7u;
            const auto rnd = [&seed] { seed = seed * 1664525u + 1013904223u; return static_cast<float>(seed >> 8) / 8388608.0f - 1.0f; };
            for (int i = 0; i < loop.getNumSamples(); ++i)
                for (int channel = 0; channel < 2; ++channel)
                    loop.setSample(channel, i, 0.05f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * i / rate)));
            const auto beat = 60.0 / 111.9;
            for (int k = 0; k < 40; ++k)
            {
                const auto start = static_cast<int>((0.21 + k * beat) * rate);
                for (int i = 0; i < 6000 && start + i < loop.getNumSamples(); ++i)
                {
                    const auto time = i / rate;
                    auto value = 0.8f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * 60.0 * time) * std::exp(-time / 0.05));
                    if (k % 2 == 1) value += 0.5f * rnd() * static_cast<float>(std::exp(-time / 0.05));
                    loop.addSample(0, start + i, value);
                    loop.addSample(1, start + i, value);
                }
            }
            auto loopClip = djr::AudioClip::createFromBuffer("loop", loop, loop.getNumSamples(), rate);
            djr::SampleEditorView snapView;
            snapView.setSize(1000, 540);
            snapView.setClipSource([&] { return loopClip.get(); }, "Justin loop 111.9");
            snapView.detectTempoAndPitch();
            check(snapView.getDetectedPitchText().isEmpty(),
                  "detect: a drum loop has no single pitch to name (got " + snapView.getDetectedPitchText() + ")");
        }

        // Too short, and nothing to find.
        const auto brief = clicksAt(120.0, 2.0);
        auto briefClip = djr::AudioClip::createFromBuffer("brief", brief, brief.getNumSamples(), rate);
        djr::SampleEditorView briefView;
        briefView.setSize(1000, 540);
        briefView.setClipSource([&] { return briefClip.get(); }, "brief");
        briefView.detectBeatMarkers();
        check(briefView.getBeatMarkers().empty(), "beat markers: two seconds are too few to mark");

        // A recording that opens with a crowd and no beat: the grid is built
        // from where the music keeps time, and says where that begins.
        {
            const auto beat = clicksAt(120.0, 60.0);
            juce::AudioBuffer<float> opening(2, static_cast<int>(40.0 * rate) + beat.getNumSamples());
            opening.clear();
            auto seed = 99u;

            for (int i = 0; i < static_cast<int>(40.0 * rate); ++i)
            {
                seed = seed * 1664525u + 1013904223u;
                const auto hiss = 0.05f * (static_cast<float>(seed >> 8) / 8388608.0f - 1.0f);
                opening.setSample(0, i, hiss);
                opening.setSample(1, i, hiss);
            }

            for (int channel = 0; channel < 2; ++channel)
                opening.copyFrom(channel, static_cast<int>(40.0 * rate), beat, juce::jmin(channel, beat.getNumChannels() - 1), 0,
                                 beat.getNumSamples());

            const auto grid = djr::AudioAnalysis::detectBeats(opening, opening.getNumSamples(), rate);
            check(grid.isValid() && std::abs(grid.bpm - 120.0) < 0.2 && grid.confidence > 0.15,
                  "beats: music that follows a beatless opening still reads 120 (got " + juce::String(grid.bpm, 3) + ")");
            check(grid.reliableStartSamples >= 30.0 * rate && grid.reliableStartSamples <= 41.0 * rate,
                  "beats: and the grid says it starts where the beat does (got "
                      + juce::String(grid.reliableStartSamples / rate, 1) + " s)");
        }

        // The key is read from the whole recording, not only its first
        // forty-five seconds: hiss for fifty seconds, then a chord.
        {
            const auto total = static_cast<int>(70.0 * rate);
            juce::AudioBuffer<float> song(1, total);
            auto seed = 5u;

            for (int i = 0; i < total; ++i)
            {
                seed = seed * 1664525u + 1013904223u;
                auto value = 0.02f * (static_cast<float>(seed >> 8) / 8388608.0f - 1.0f);

                if (i >= static_cast<int>(50.0 * rate))
                    for (const auto frequency : { 220.0, 261.63, 329.63 })
                        value += 0.2f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * frequency * i / rate));

                song.setSample(0, i, value);
            }

            const auto key = djr::AudioAnalysis::detectKey(song, total, rate);
            check(key.tonic >= 0, "key: a chord late in the recording is still found");
        }

        // The Detect card reads a pitch off a single note.
        juce::AudioBuffer<float> note(1, static_cast<int>(rate * 1.0));

        for (int i = 0; i < note.getNumSamples(); ++i)
            note.setSample(0, i, 0.5f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / rate)));

        auto noteClip = djr::AudioClip::createFromBuffer("a", note, note.getNumSamples(), rate);
        djr::SampleEditorView noteView;
        noteView.setSize(1000, 540);
        noteView.setClipSource([&] { return noteClip.get(); }, "a");
        noteView.detectTempoAndPitch();
        check(noteView.getDetectedPitchText().startsWith("A3") && noteView.getDetectedPitchText().contains("Hz"),
              "detect: a held A is read as A3 with its frequency (got " + noteView.getDetectedPitchText() + ")");
        check(noteView.getDetectedTempoText().isEmpty(), "detect: and a second of one note has no tempo");

        // A mix of many beats has no single pitch to name.
        view.detectTempoAndPitch();
        check(view.getDetectedPitchText().isEmpty() || view.getDetectedPitchText().contains("Hz"),
              "detect: clicks either name a pitch with its frequency or none at all");
    }

    // The preview synth's own controls. What a channel sounds like before an
    // instrument is loaded is now settable, so the settings have to be proved
    // to reach the sound rather than only the window.
    {
        using Synth = djr::SimpleSynth;

        // One held note rendered through a synth, so two shapes can be compared.
        const auto renderNote = [] (Synth& synth, int numSamples)
        {
            juce::AudioBuffer<float> buffer(2, numSamples);
            buffer.clear();

            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);

            synth.render(buffer, midi);
            return buffer;
        };

        Synth sine;
        sine.prepare(sampleRate);
        const auto sineBuffer = renderNote(sine, 4096);

        check(sineBuffer.getMagnitude(0, sineBuffer.getNumSamples()) > 0.01f,
              "the preview synth answers a note with sound");

        Synth square;
        square.prepare(sampleRate);
        square.setWaveform(Synth::Waveform::square);
        const auto squareBuffer = renderNote(square, 4096);

        auto sameShape = true;
        for (int i = 1000; i < 4096 && sameShape; ++i)
            sameShape = std::abs(sineBuffer.getSample(0, i) - squareBuffer.getSample(0, i)) < 1.0e-4f;

        check(! sameShape, "and a different waveform is a different sound");

        // A square holds its level between edges, a sine spends most of its
        // period away from the peak - the crest factor is what separates them.
        const auto crest = [] (const juce::AudioBuffer<float>& buffer)
        {
            auto peak = 0.0f;
            auto sum = 0.0;

            for (int i = 1000; i < buffer.getNumSamples(); ++i)
            {
                const auto value = buffer.getSample(0, i);
                peak = juce::jmax(peak, std::abs(value));
                sum += static_cast<double>(value) * value;
            }

            const auto rms = std::sqrt(sum / (buffer.getNumSamples() - 1000));
            return rms > 0.0 ? peak / static_cast<float>(rms) : 0.0f;
        };

        check(crest(squareBuffer) < crest(sineBuffer),
              "a square sits closer to its peak than a sine does");

        // A long attack has to still be climbing where a short one has arrived.
        Synth slow;
        slow.prepare(sampleRate);
        slow.setEnvelope({ 2.0f, 0.12f, 0.75f, 0.18f });
        const auto slowBuffer = renderNote(slow, 4096);

        check(slowBuffer.getMagnitude(0, 4096) < sineBuffer.getMagnitude(0, 4096) * 0.5f,
              "a two second attack is still quiet where the default has opened");

        // The envelope is read when the note starts, so a knob turned during a
        // note must not retune the note already sounding.
        Synth changed;
        changed.prepare(sampleRate);
        juce::AudioBuffer<float> holding(2, 4096);
        holding.clear();
        juce::MidiBuffer noteOn;
        noteOn.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
        changed.render(holding, noteOn);
        changed.setEnvelope({ 2.0f, 0.12f, 0.75f, 0.18f });

        juce::AudioBuffer<float> after(2, 4096);
        after.clear();
        juce::MidiBuffer empty;
        changed.render(after, empty);

        check(after.getMagnitude(0, 4096) > 0.01f,
              "a note already sounding keeps the envelope it began with");

        // Round trip: what the window sets is what a project reads back.
        Synth saved;
        saved.setWaveform(Synth::Waveform::saw);
        saved.setEnvelope({ 0.3f, 0.4f, 0.5f, 0.6f });

        check(! saved.isDefault(), "a shaped preview synth knows it is not the default");

        // The reset button: puts a shaped synth back to what a fresh channel
        // sounds like, not just partway.
        Synth resetTest;
        resetTest.setWaveform(Synth::Waveform::square);
        resetTest.setEnvelope({ 1.5f, 0.5f, 0.2f, 1.0f });
        check(! resetTest.isDefault(), "the synth used for the reset check starts shaped away from default");

        resetTest.resetToDefault();
        check(resetTest.isDefault(), "resetToDefault puts the waveform and envelope back to the sine default");
        check(resetTest.getWaveform() == Synth::Waveform::sine, "specifically back to sine, not just some default");

        Synth loaded;
        loaded.fromVar(saved.toVar());

        check(loaded.getWaveform() == Synth::Waveform::saw,
              "the waveform survives a save and an open");
        check(std::abs(loaded.getEnvelope().attack - 0.3f) < 1.0e-4f
                  && std::abs(loaded.getEnvelope().release - 0.6f) < 1.0e-4f,
              "and so does the envelope");

        Synth untouched;
        untouched.fromVar(juce::var());

        check(untouched.isDefault(),
              "a project saved before any of this existed reads back as the old sine");

        // Nothing but the shape: a zero attack would click, so it is clamped.
        Synth clamped;
        clamped.setEnvelope({ -1.0f, 0.0f, 4.0f, -2.0f });

        check(clamped.getEnvelope().attack > 0.0f
                  && juce::approximatelyEqual(clamped.getEnvelope().sustain, 1.0f),
              "an impossible envelope is clamped rather than played");
    }

    // Meters are read in decibels. Drawn linearly, a note at a perfectly normal
    // level sat in the bottom fifth of the bar and riding the fader barely
    // moved it - which is what this arithmetic is here to keep fixed.
    {
        check(juce::approximatelyEqual(djr::Theme::meterPosition(0.0f), 0.0f),
              "silence leaves the meter empty");
        check(juce::approximatelyEqual(djr::Theme::meterPosition(1.0f), 1.0f),
              "full scale fills it");
        check(juce::approximatelyEqual(djr::Theme::meterPosition(2.0f), 1.0f),
              "and past full scale it stays full rather than overflowing");

        // -6 dBFS is half the amplitude and a tenth of the way down the meter.
        const auto half = djr::Theme::meterPosition(0.5f);
        check(half > 0.88f && half < 0.92f, "half the amplitude is 6 dB down, not half way down");

        // The level a preview note actually plays at.
        const auto normal = djr::Theme::meterPosition(0.14f);
        check(normal > 0.6f && normal < 0.75f, "a note at -17 dBFS fills most of the meter");

        check(djr::Theme::meterPosition(0.14f) < djr::Theme::meterPosition(0.26f),
              "and raising the fader moves it up");
        check(juce::approximatelyEqual(djr::Theme::meterPosition(0.001f), 0.0f),
              "-60 dBFS is the floor");

        // The number beside the master meter is read back from the meter's
        // position. Treating that position as an amplitude converted it to dB
        // a second time: a mix at -12.8 dBFS read as -2.1, and pulling a fader
        // or the velocity down 6 dB moved the number by barely one.
        const auto backToDb = [] (float amplitude)
        {
            return djr::Theme::meterPositionToDecibels(djr::Theme::meterPosition(amplitude));
        };

        check(std::abs(backToDb(0.229f) - -12.8f) < 0.05f,
              "the master readout shows the level the master bus is at");
        check(std::abs((backToDb(0.25f) - backToDb(0.5f)) - -6.02f) < 0.05f,
              "and halving the level takes 6 dB off it, not 1");
        check(std::abs(backToDb(1.0f)) < 0.001f, "full scale reads 0 dB");
    }

    // --- A loop coming round must not leave a note held down -----------------
    // The note-off a sustained note is waiting for sits at the end of the clip.
    // When the transport wraps back to the top, that note-off is behind the
    // playhead and never gets written, so the instrument goes on holding the
    // note while the next pass strikes it again. The release has to be sent at
    // the wrap instead, which is what this checks.
    {
        djr::MidiTrack track("Loop");
        track.prepare(sampleRate, blockSize);

        // One note long enough to still be sounding when the wrap happens.
        juce::Array<djr::MidiNote> notes;
        djr::MidiNote held;
        held.pitch = 60;
        held.velocity = 0.9f;
        held.startBeat = 0.0;
        held.lengthBeats = 4.0;
        notes.add(held);
        track.setClipNotes(notes);

        const auto beatsPerBlock = (static_cast<double>(blockSize) / sampleRate) * (tempoBpm / 60.0);

        juce::AudioBuffer<float> buffer(2, blockSize);
        juce::MidiBuffer midi;

        const auto renderAt = [&] (double startBeat)
        {
            djr::TrackPlaybackContext context;
            context.sampleRate = sampleRate;
            context.tempoBpm = tempoBpm;
            context.startBeat = startBeat;
            context.endBeat = startBeat + beatsPerBlock;
            context.isPlaying = true;
            context.songMode = false;

            buffer.clear();
            track.processAudio(buffer, midi, context);
        };

        // Where pitch 60 is struck or released, counted in the order the
        // instrument reads the block. -1 when the block does not mention it.
        // Position rather than sample offset: both land on sample 0 at a wrap,
        // so only the order tells them apart.
        const auto positionOf = [&] (bool wantNoteOn)
        {
            auto position = 0;

            for (const auto metadata : midi)
            {
                const auto message = metadata.getMessage();

                if (message.getNoteNumber() == 60
                    && (wantNoteOn ? message.isNoteOn() : message.isNoteOff()))
                    return position;

                ++position;
            }

            return -1;
        };

        renderAt(0.0);
        check(positionOf(true) >= 0, "a note at the top of the pattern is struck");
        check(positionOf(false) < 0, "and not released in the same block");

        // Halfway through the note: nothing to say, it is simply still held.
        renderAt(2.0);
        check(positionOf(true) < 0 && positionOf(false) < 0,
              "a block in the middle of a held note emits nothing");

        // The wrap: the playhead goes back to the top while the note is sounding.
        renderAt(0.0);

        const auto released = positionOf(false);
        const auto struck = positionOf(true);

        check(released >= 0, "a loop coming round releases the note it was holding");
        check(struck >= 0, "and strikes it again for the new pass");
        check(released >= 0 && struck >= 0 && released < struck,
              "in that order, so the instrument is not left holding two of them");
    }

    // --- Switching pattern mid-note must not leave it held down --------------
    // Sibling to the loop-wrap bug above, through a different door: emitNotes
    // tracks activeNotes by pitch alone, with no idea the notes it just read
    // came from a different pattern than the block before. Switch pattern
    // while a note is sounding and the new one owes that pitch nothing - no
    // note-off is ever coming for it unless the switch itself releases it.
    {
        djr::MidiTrack track("Switch");
        track.prepare(sampleRate, blockSize);

        juce::Array<djr::MidiNote> held;
        djr::MidiNote note;
        note.pitch = 60;
        note.velocity = 0.9f;
        note.startBeat = 0.0;
        note.lengthBeats = 4.0;
        held.add(note);
        track.getClip(0).setNotes(held);

        // Empty, so nothing it emits could coincidentally supply the
        // note-off pattern 0 owed.
        track.getClip(1).setNotes({});

        const auto beatsPerBlock = (static_cast<double>(blockSize) / sampleRate) * (tempoBpm / 60.0);

        juce::AudioBuffer<float> buffer(2, blockSize);
        juce::MidiBuffer midi;

        const auto renderAt = [&] (double startBeat)
        {
            djr::TrackPlaybackContext context;
            context.sampleRate = sampleRate;
            context.tempoBpm = tempoBpm;
            context.startBeat = startBeat;
            context.endBeat = startBeat + beatsPerBlock;
            context.isPlaying = true;
            context.songMode = false;

            buffer.clear();
            track.processAudio(buffer, midi, context);
        };

        const auto releasesPitch60 = [&]
        {
            for (const auto metadata : midi)
            {
                const auto message = metadata.getMessage();

                if (message.getNoteNumber() == 60 && message.isNoteOff())
                    return true;
            }

            return false;
        };

        track.setActivePattern(0);
        renderAt(0.0);
        check(! releasesPitch60(), "the note is freshly struck, not released, on its first block");

        // Halfway through the held note, switch to the empty pattern.
        track.setActivePattern(1);
        renderAt(2.0);

        check(releasesPitch60(),
              "switching pattern mid-note releases what the old one left holding");
    }

    // --- Chord: the intervals the piano roll's chord stamp writes -----------
    {
        using namespace djr::Chord;
        using djr::ChordType;

        const auto contains = [] (const std::vector<int>& intervals, int value)
        {
            return std::find(intervals.begin(), intervals.end(), value) != intervals.end();
        };

        // Spot-check the shapes a reader would actually recognise.
        {
            const auto& major = intervalsFor(ChordType::major);
            check(major.size() == 3 && contains(major, 0) && contains(major, 4) && contains(major, 7),
                  "major is a plain root-third-fifth triad");

            const auto& minor = intervalsFor(ChordType::minor);
            check(minor.size() == 3 && contains(minor, 0) && contains(minor, 3) && contains(minor, 7),
                  "minor flattens only the third");

            const auto& dominant7 = intervalsFor(ChordType::dominant7);
            check(dominant7.size() == 4 && contains(dominant7, 4) && contains(dominant7, 10),
                  "a dominant 7th keeps the major third and flattens the seventh");

            check(intervalsFor(ChordType::major) != intervalsFor(ChordType::minor),
                  "major and minor are not secretly the same shape");
        }

        // Every chord type: root present, every interval inside an octave and
        // a bit, and both name functions have something to say.
        for (int i = 0; i < static_cast<int>(ChordType::count); ++i)
        {
            const auto type = static_cast<ChordType>(i);
            const auto& intervals = intervalsFor(type);

            check(! intervals.empty(), "chord type " + juce::String(i) + " has at least one interval");
            check(contains(intervals, 0), "chord type " + juce::String(i) + " includes its own root");

            for (const auto interval : intervals)
                check(interval >= 0 && interval <= 11,
                      "chord type " + juce::String(i) + " keeps every interval within an octave of the root");

            check(nameFor(type).isNotEmpty(), "chord type " + juce::String(i) + " has a menu name");
            check(shortNameFor(type).isNotEmpty(), "chord type " + juce::String(i) + " has a badge name");
        }
    }

    // --- Chord stamp grouping: notes written together move together --------
    {
        djr::Mixer groupMixer;
        groupMixer.prepare(sampleRate, blockSize);

        auto* track = findFirstMidiTrack(groupMixer);
        check(track != nullptr, "there is a MIDI track for the chord-group check");

        if (track != nullptr)
        {
            djr::PianoRollModel model;
            model.setTargetClip(&track->getClip());

            juce::Array<djr::MidiNote> chord;
            for (const auto pitch : { 60, 64, 67 })
            {
                djr::MidiNote tone;
                tone.pitch = pitch;
                tone.startBeat = 0.0;
                tone.lengthBeats = 1.0;
                tone.chordGroupId = 3;
                chord.add(tone);
            }

            model.addNoteGroup(chord);
            check(track->getClip().getNumNotes() == 3, "a chord stamp writes every tone in one call");

            const auto written = model.getNotes();
            check(written.size() == 3
                      && written[0].chordGroupId == 3 && written[1].chordGroupId == 3
                      && written[2].chordGroupId == 3,
                  "every tone of the stamp shares the same chord group id");

            // The tag survives a save and load, unlike the stamp's own on/off
            // state, since it describes the notes rather than the tool.
            const auto restored = djr::MidiNote::fromVar(written[0].toVar());
            check(restored.chordGroupId == 3, "the chord group id survives a save and load");

            // A file written before grouping existed must still open, with
            // every note standing alone.
            auto* legacy = new juce::DynamicObject();
            legacy->setProperty("pitch", 60);
            legacy->setProperty("velocity", 0.8);
            legacy->setProperty("startBeat", 0.0);
            legacy->setProperty("lengthBeats", 1.0);
            legacy->setProperty("muted", false);
            const auto legacyNote = djr::MidiNote::fromVar(juce::var(legacy));
            check(legacyNote.chordGroupId == -1, "a note saved before chord grouping loads as ungrouped");
        }
    }

    // --- Scale: which piano roll rows the key highlight lights up -----------
    {
        using djr::Scale;
        using djr::ScaleType;

        {
            const Scale off;
            check(off.getType() == ScaleType::chromatic, "a default scale is chromatic - off");

            for (int pitch = 0; pitch < 128; pitch += 13)
                check(off.isInScale(pitch), "chromatic treats every pitch as in scale: " + juce::String(pitch));

            check(! off.isRoot(60), "chromatic has no root, even at what would be middle C");
        }

        // C major: white keys only. C4 is 60.
        {
            const Scale cMajor(0, ScaleType::major);
            const bool expectedInScale[12] = { true, false, true, false, true, true, false,
                                               true, false, true, false, true };

            for (int pc = 0; pc < 12; ++pc)
                check(cMajor.isInScale(60 + pc) == expectedInScale[pc],
                      "C major pitch class " + juce::String(pc) + " matches the white keys");

            check(cMajor.isInScale(60 + 12) && cMajor.isInScale(60 - 12),
                  "scale membership repeats every octave, not just near the root");
            check(cMajor.isRoot(60) && cMajor.isRoot(72) && cMajor.isRoot(48),
                  "the root lights up in every octave, not only the one it was set from");
            check(! cMajor.isRoot(62), "D is not the root of C major");
        }

        // A natural minor is C major's relative minor - same seven notes.
        {
            const Scale cMajor(0, ScaleType::major);
            const Scale aMinor(9, ScaleType::naturalMinor);

            for (int pitch = 60; pitch < 72; ++pitch)
                check(cMajor.isInScale(pitch) == aMinor.isInScale(pitch),
                      "A natural minor and C major share the same in-scale pitches: " + juce::String(pitch));

            check(! aMinor.isRoot(60) && aMinor.isRoot(69),
                  "the two scales agree on membership but not on which note is home");
        }

        // Root wraps into 0..11 whatever is handed to the constructor, and
        // isInScale/isRoot do the same for pitches outside that first octave.
        {
            const Scale wrapped(-1, ScaleType::major);
            const Scale unwrapped(11, ScaleType::major);
            check(wrapped.getRoot() == 11 && wrapped == unwrapped,
                  "a negative root wraps to the same scale as its positive equivalent");
        }

        check(Scale(0, ScaleType::major) == Scale(0, ScaleType::major),
              "two scales built the same way compare equal");
        check(Scale(0, ScaleType::major) != Scale(2, ScaleType::major),
              "a different root compares unequal");
        check(Scale(0, ScaleType::major) != Scale(0, ScaleType::naturalMinor),
              "a different type compares unequal");

        // Every real scale type: intervals are in range, always include the
        // root itself, and both name functions have something to say.
        for (int i = 0; i < static_cast<int>(ScaleType::count); ++i)
        {
            const auto type = static_cast<ScaleType>(i);
            const auto& intervals = Scale::intervalsFor(type);

            check(! intervals.empty(), "scale type " + juce::String(i) + " has at least one interval");
            check(std::find(intervals.begin(), intervals.end(), 0) != intervals.end(),
                  "scale type " + juce::String(i) + " includes its own root");

            for (const auto interval : intervals)
                check(interval >= 0 && interval < 12,
                      "scale type " + juce::String(i) + " has every interval within one octave");

            check(Scale::nameFor(type).isNotEmpty(), "scale type " + juce::String(i) + " has a menu name");
            check(Scale::shortNameFor(type).isNotEmpty(), "scale type " + juce::String(i) + " has a badge name");
        }

        check(Scale::pitchClassName(0) == "C" && Scale::pitchClassName(-1) == "B",
              "pitch class names wrap the same way the root does");
    }

    // --- Strum: fanning a chord out in time, lowest pitch first ------------
    {
        djr::Mixer strumMixer;
        strumMixer.prepare(sampleRate, blockSize);

        auto* track = findFirstMidiTrack(strumMixer);
        check(track != nullptr, "there is a MIDI track for the strum check");

        if (track != nullptr)
        {
            djr::PianoRollModel model;
            model.setTargetClip(&track->getClip());

            // Stacked out of pitch order, the way a marquee-selected or
            // chord-stamped group is not guaranteed to come back indexed.
            juce::Array<djr::MidiNote> chord;
            djr::MidiNote high; high.pitch = 67; high.startBeat = 2.0; high.lengthBeats = 1.0;
            djr::MidiNote low;  low.pitch = 60;  low.startBeat = 2.0; low.lengthBeats = 1.0;
            djr::MidiNote mid;  mid.pitch = 64;  mid.startBeat = 2.0; mid.lengthBeats = 1.0;
            chord.add(high);
            chord.add(low);
            chord.add(mid);
            model.setNotes(chord);

            model.strumNotes({ 0, 1, 2 }, 0.05);
            const auto strummed = model.getNotes();

            check(strummed.size() == 3, "strumming neither adds nor removes notes");

            const auto startOf = [&strummed] (int pitch)
            {
                for (const auto& note : strummed)
                    if (note.pitch == pitch)
                        return note.startBeat;
                return -1.0;
            };

            check(std::abs(startOf(60) - 2.0) < 1.0e-9, "the lowest note keeps the chord's original start");
            check(std::abs(startOf(64) - 2.05) < 1.0e-9, "the middle note lands one strum step later");
            check(std::abs(startOf(67) - 2.10) < 1.0e-9, "the highest note lands two strum steps later");

            for (const auto& note : strummed)
                check(std::abs(note.lengthBeats - 1.0) < 1.0e-9,
                      "strumming moves a note's start, not its length");

            // Already spread out rather than stacked: strumming fans out
            // from whichever of them starts earliest, not from beat zero.
            juce::Array<djr::MidiNote> uneven;
            djr::MidiNote first;  first.pitch = 60;  first.startBeat = 3.0; first.lengthBeats = 1.0;
            djr::MidiNote second; second.pitch = 64; second.startBeat = 3.5; second.lengthBeats = 1.0;
            uneven.add(first);
            uneven.add(second);
            model.setNotes(uneven);

            model.strumNotes({ 0, 1 }, 0.05);
            const auto unevenStrummed = model.getNotes();

            check(unevenStrummed.size() == 2
                      && std::abs(unevenStrummed[0].startBeat - 3.0) < 1.0e-9
                      && std::abs(unevenStrummed[1].startBeat - 3.05) < 1.0e-9,
                  "an already-spread selection fans out from its own earliest note");

            // A single note is not a chord: nothing to stagger against.
            juce::Array<djr::MidiNote> single;
            djr::MidiNote lone; lone.pitch = 60; lone.startBeat = 1.0; lone.lengthBeats = 1.0;
            single.add(lone);
            model.setNotes(single);

            model.strumNotes({ 0 }, 0.05);
            check(std::abs(model.getNotes()[0].startBeat - 1.0) < 1.0e-9,
                  "strumming a single note is a no-op");
        }
    }

    // --- Flam: a quieter grace note just ahead of the main hit --------------
    {
        djr::Mixer flamMixer;
        flamMixer.prepare(sampleRate, blockSize);

        auto* track = findFirstMidiTrack(flamMixer);
        check(track != nullptr, "there is a MIDI track for the flam check");

        if (track != nullptr)
        {
            djr::PianoRollModel model;
            model.setTargetClip(&track->getClip());

            juce::Array<djr::MidiNote> notes;
            djr::MidiNote main; main.pitch = 64; main.velocity = 1.0f; main.startBeat = 4.0; main.lengthBeats = 1.0;
            notes.add(main);
            model.setNotes(notes);

            model.flamNotes({ 0 }, 0.1, 0.5f);
            const auto flammed = model.getNotes();

            check(flammed.size() == 2, "flamming adds one grace note per note flammed");

            const auto& mainAfter = flammed[0];
            const auto& grace = flammed[1];

            check(std::abs(mainAfter.startBeat - 4.0) < 1.0e-9 && std::abs(mainAfter.velocity - 1.0f) < 1.0e-6,
                  "the main note itself is untouched");
            check(grace.pitch == mainAfter.pitch, "the grace note is the same pitch as the note it leads into");
            check(std::abs(grace.startBeat - 3.9) < 1.0e-9, "the grace note lands one flam offset ahead");
            check(std::abs(grace.lengthBeats - 0.1) < 1.0e-9, "the grace note ends exactly where the main note begins");
            check(std::abs(grace.velocity - 0.5f) < 1.0e-6, "the grace note is quieter by the given scale");

            // A note right at the start of the timeline has no room to spare
            // ahead of it - the grace note gets whatever is actually there.
            juce::Array<djr::MidiNote> atStart;
            djr::MidiNote early; early.pitch = 60; early.velocity = 0.8f; early.startBeat = 0.03; early.lengthBeats = 1.0;
            atStart.add(early);
            model.setNotes(atStart);

            model.flamNotes({ 0 }, 0.1, 0.5f);
            const auto clamped = model.getNotes();

            check(clamped.size() == 2 && std::abs(clamped[1].startBeat) < 1.0e-9,
                  "a grace note is clamped to beat zero rather than going negative");
            check(std::abs(clamped[1].lengthBeats - 0.03) < 1.0e-9,
                  "a clamped grace note is only as long as the room actually available");

            // No selection, nothing to do.
            model.setNotes(atStart);
            model.flamNotes({}, 0.1, 0.5f);
            check(model.getNotes().size() == 1, "flamming an empty selection is a no-op");
        }
    }

    // --- Arpeggiate: a stacked chord turned into a run --------------------
    {
        djr::Mixer arpMixer;
        arpMixer.prepare(sampleRate, blockSize);

        auto* track = findFirstMidiTrack(arpMixer);
        check(track != nullptr, "there is a MIDI track for the arpeggiate check");

        if (track != nullptr)
        {
            djr::PianoRollModel model;
            model.setTargetClip(&track->getClip());

            // Stacked out of pitch order, same as a marquee-selected group
            // is not guaranteed to come back indexed.
            juce::Array<djr::MidiNote> chord;
            djr::MidiNote high; high.pitch = 67; high.startBeat = 2.0; high.lengthBeats = 1.0;
            djr::MidiNote low;  low.pitch = 60;  low.startBeat = 2.0; low.lengthBeats = 1.0;
            djr::MidiNote mid;  mid.pitch = 64;  mid.startBeat = 2.0; mid.lengthBeats = 1.0;
            chord.add(high);
            chord.add(low);
            chord.add(mid);
            model.setNotes(chord);

            model.arpeggiateNotes({ 0, 1, 2 });
            const auto arpeggiated = model.getNotes();

            check(arpeggiated.size() == 3, "arpeggiating neither adds nor removes notes");

            const auto find = [&arpeggiated] (int pitch)
            {
                for (const auto& note : arpeggiated)
                    if (note.pitch == pitch)
                        return note;
                return djr::MidiNote {};
            };

            const auto lowest = find(60);
            const auto middle = find(64);
            const auto highest = find(67);
            constexpr double step = 1.0 / 3.0;

            check(std::abs(lowest.startBeat - 2.0) < 1.0e-9, "the lowest note keeps the chord's original start");
            check(std::abs(middle.startBeat - (2.0 + step)) < 1.0e-9, "the middle note starts one step later");
            check(std::abs(highest.startBeat - (2.0 + 2 * step)) < 1.0e-9, "the highest note starts two steps later");

            for (const auto& note : arpeggiated)
                check(std::abs(note.lengthBeats - step) < 1.0e-9,
                      "each note is shortened to its own slice of the original span");

            check(std::abs((highest.startBeat + highest.lengthBeats) - 3.0) < 1.0e-9,
                  "the run still ends exactly where the stacked chord did");

            // Not stacked evenly: the run spans from the earliest start to
            // the latest end, not just the first note's own length.
            juce::Array<djr::MidiNote> uneven;
            djr::MidiNote first;  first.pitch = 60;  first.startBeat = 1.0; first.lengthBeats = 1.0;
            djr::MidiNote second; second.pitch = 64; second.startBeat = 1.5; second.lengthBeats = 1.0;
            uneven.add(first);
            uneven.add(second);
            model.setNotes(uneven);

            model.arpeggiateNotes({ 0, 1 });
            const auto unevenArpeggiated = model.getNotes();

            check(unevenArpeggiated.size() == 2
                      && std::abs(unevenArpeggiated[0].startBeat - 1.0) < 1.0e-9
                      && std::abs(unevenArpeggiated[0].lengthBeats - 0.75) < 1.0e-9
                      && std::abs(unevenArpeggiated[1].startBeat - 1.75) < 1.0e-9
                      && std::abs(unevenArpeggiated[1].lengthBeats - 0.75) < 1.0e-9,
                  "an uneven selection splits its full earliest-to-latest span in two");

            // A single note is not a chord: nothing to sequence.
            juce::Array<djr::MidiNote> single;
            djr::MidiNote lone; lone.pitch = 60; lone.startBeat = 4.0; lone.lengthBeats = 1.0;
            single.add(lone);
            model.setNotes(single);

            model.arpeggiateNotes({ 0 });
            check(std::abs(model.getNotes()[0].startBeat - 4.0) < 1.0e-9
                      && std::abs(model.getNotes()[0].lengthBeats - 1.0) < 1.0e-9,
                  "arpeggiating a single note is a no-op");

            // Zero-length notes stacked on the same beat have no real span
            // to divide - the fallback step keeps the result sane instead
            // of collapsing every note onto the same instant.
            juce::Array<djr::MidiNote> zeroSpan;
            djr::MidiNote z1; z1.pitch = 60; z1.startBeat = 5.0; z1.lengthBeats = 0.0;
            djr::MidiNote z2; z2.pitch = 64; z2.startBeat = 5.0; z2.lengthBeats = 0.0;
            zeroSpan.add(z1);
            zeroSpan.add(z2);
            model.setNotes(zeroSpan);

            model.arpeggiateNotes({ 0, 1 });
            const auto zeroResult = model.getNotes();
            check(zeroResult.size() == 2 && std::abs(zeroResult[1].startBeat - zeroResult[0].startBeat) > 1.0e-6,
                  "a degenerate zero-length span still fans notes out rather than stacking them");
        }
    }

    // --- Quantize: notes pulled onto the snap grid ------------------------
    {
        djr::Mixer quantizeMixer;
        quantizeMixer.prepare(sampleRate, blockSize);

        auto* track = findFirstMidiTrack(quantizeMixer);
        check(track != nullptr, "there is a MIDI track for the quantize check");

        if (track != nullptr)
        {
            djr::PianoRollModel model;
            model.setTargetClip(&track->getClip());

            int undoPoints = 0;
            model.onBeforeEdit = [&undoPoints] { ++undoPoints; };

            juce::Array<djr::MidiNote> loose;
            djr::MidiNote early; early.pitch = 60; early.startBeat = 0.9;  early.lengthBeats = 0.3;
            djr::MidiNote late;  late.pitch = 62;  late.startBeat = 2.13; late.lengthBeats = 0.5;
            djr::MidiNote other; other.pitch = 64; other.startBeat = 3.6;  other.lengthBeats = 1.0;
            loose.add(early);
            loose.add(late);
            loose.add(other);
            model.setNotes(loose);
            undoPoints = 0;

            // Only the selection moves.
            const auto moved = model.quantizeNotes({ 0, 1 }, 0.25);
            auto result = model.getNotes();
            check(moved == 2, "quantize reports how many notes it moved");
            check(undoPoints == 1, "quantizing a selection is exactly one undo step");
            check(result.size() == 3, "quantizing neither adds nor removes notes");
            check(std::abs(result[0].startBeat - 1.0) < 1.0e-9, "0.9 snaps to beat 1.0 on a quarter-beat grid");
            check(std::abs(result[1].startBeat - 2.25) < 1.0e-9, "2.13 snaps to the nearest grid line, 2.25");
            check(std::abs(result[2].startBeat - 3.6) < 1.0e-9, "a note outside the selection is left alone");
            check(std::abs(result[0].lengthBeats - 0.3) < 1.0e-9
                      && std::abs(result[1].lengthBeats - 0.5) < 1.0e-9,
                  "quantize moves note starts but keeps each note's length");

            // An empty selection means every note, like FL's quick quantize.
            model.setNotes(loose);
            undoPoints = 0;
            model.quantizeNotes({}, 1.0);
            result = model.getNotes();
            check(std::abs(result[0].startBeat - 1.0) < 1.0e-9
                      && std::abs(result[1].startBeat - 2.0) < 1.0e-9
                      && std::abs(result[2].startBeat - 4.0) < 1.0e-9,
                  "with nothing selected, every note in the clip is quantized");

            // Already on the grid: nothing changes, so no undo point either.
            undoPoints = 0;
            const auto movedAgain = model.quantizeNotes({}, 1.0);
            check(undoPoints == 0, "quantizing notes that are already on the grid records no undo step");
            check(movedAgain == 0, "and reports that nothing moved");

            // A grid of zero (snap off) cannot be quantized to.
            model.setNotes(loose);
            undoPoints = 0;
            model.quantizeNotes({}, 0.0);
            check(undoPoints == 0 && std::abs(model.getNotes()[0].startBeat - 0.9) < 1.0e-9,
                  "a zero grid is a no-op");
        }
    }

    // --- Track::onPluginAboutToBeRemoved: told before the instance is freed -
    {
        // clearPlugins(): an insert.
        {
            djr::Track track("Insert removal", djr::TrackKind::audio);

            juce::AudioPluginInstance* notified = nullptr;
            bool aliveWhenNotified = false;
            track.onPluginAboutToBeRemoved = [&] (juce::AudioPluginInstance* plugin)
            {
                notified = plugin;
                // A freed instance reading garbage for its own name is exactly
                // the kind of thing that only sometimes crashes - this at
                // least checks it is not obviously already gone.
                aliveWhenNotified = plugin != nullptr && plugin->getName() == "Fake Plugin";
            };

            auto plugin = std::make_unique<FakeAudioPluginInstance>();
            auto* rawPointer = plugin.get();
            track.addPlugin(std::move(plugin));
            check(track.getPluginCount() == 1, "the plugin was added");

            track.clearPlugins();

            check(notified == rawPointer, "clearPlugins tells the callback exactly which instance is going away");
            check(aliveWhenNotified, "the instance is still alive and usable when the callback runs");
            check(track.getPluginCount() == 0, "and it is actually gone afterwards");
        }

        // clearInstrument(): the same hook, the instrument slot instead.
        {
            djr::Track track("Instrument removal", djr::TrackKind::instrument);

            juce::AudioPluginInstance* notified = nullptr;
            track.onPluginAboutToBeRemoved = [&] (juce::AudioPluginInstance* plugin) { notified = plugin; };

            auto plugin = std::make_unique<FakeAudioPluginInstance>();
            auto* rawPointer = plugin.get();
            track.setInstrument(std::move(plugin));
            check(track.hasInstrument(), "the instrument was set");

            track.clearInstrument();

            check(notified == rawPointer, "clearInstrument tells the callback which instance is going away");
            check(! track.hasInstrument(), "and the instrument is gone afterwards");
        }

        // setInstrument() replacing one instrument with another also frees
        // the old one - the callback has to fire for that too, not just for
        // an explicit clear.
        {
            djr::Track track("Instrument replace", djr::TrackKind::instrument);

            juce::AudioPluginInstance* notified = nullptr;
            track.onPluginAboutToBeRemoved = [&] (juce::AudioPluginInstance* plugin) { notified = plugin; };

            auto first = std::make_unique<FakeAudioPluginInstance>();
            auto* firstRaw = first.get();
            track.setInstrument(std::move(first));

            auto second = std::make_unique<FakeAudioPluginInstance>();
            track.setInstrument(std::move(second));

            check(notified == firstRaw, "swapping in a new instrument notifies about the one it replaced");
        }
    }

    // --- PluginChain: remove or reorder one insert without disturbing ------
    // --- the rest of the chain -----------------------------------------
    {
        // detachAt
        {
            djr::PluginChain chain;

            auto a = std::make_unique<FakeAudioPluginInstance>();
            auto b = std::make_unique<FakeAudioPluginInstance>();
            auto c = std::make_unique<FakeAudioPluginInstance>();
            auto* aRaw = a.get();
            auto* bRaw = b.get();
            auto* cRaw = c.get();

            chain.adoptPreparedPlugin(std::move(a));
            chain.adoptPreparedPlugin(std::move(b));
            chain.adoptPreparedPlugin(std::move(c));
            check(chain.size() == 3, "three plugins adopted");

            auto detached = chain.detachAt(1);
            check(detached.get() == bRaw, "detachAt returns exactly the instance at that index");
            check(chain.size() == 2, "the chain is one shorter afterwards");
            check(chain.getPlugin(0) == aRaw && chain.getPlugin(1) == cRaw,
                  "the remaining plugins close the gap, keeping their own order");

            check(chain.detachAt(5) == nullptr, "an out-of-range index detaches nothing");
            check(chain.size() == 2, "and leaves the chain untouched");
        }

        // moveTo
        {
            djr::PluginChain chain;

            auto a = std::make_unique<FakeAudioPluginInstance>();
            auto b = std::make_unique<FakeAudioPluginInstance>();
            auto c = std::make_unique<FakeAudioPluginInstance>();
            auto* aRaw = a.get();
            auto* bRaw = b.get();
            auto* cRaw = c.get();

            chain.adoptPreparedPlugin(std::move(a));
            chain.adoptPreparedPlugin(std::move(b));
            chain.adoptPreparedPlugin(std::move(c));

            chain.moveTo(0, 2);
            check(chain.getPlugin(0) == bRaw && chain.getPlugin(1) == cRaw && chain.getPlugin(2) == aRaw,
                  "moving the first plugin to the last slot shifts the other two up");

            chain.moveTo(2, 0);
            check(chain.getPlugin(0) == aRaw && chain.getPlugin(1) == bRaw && chain.getPlugin(2) == cRaw,
                  "moving it back restores the original order");

            chain.moveTo(0, 0);
            check(chain.getPlugin(0) == aRaw, "moving a plugin to its own slot is a no-op");

            chain.moveTo(-1, 1);
            chain.moveTo(0, 99);
            check(chain.getPlugin(0) == aRaw && chain.getPlugin(1) == bRaw && chain.getPlugin(2) == cRaw,
                  "an out-of-range index leaves the chain untouched");
        }
    }

    // --- Track::removePlugin / movePlugin: the same, from the track's own -
    // --- side, including the removal notification --------------------------
    {
        djr::Track track("Insert chain edit", djr::TrackKind::audio);

        auto a = std::make_unique<FakeAudioPluginInstance>();
        auto b = std::make_unique<FakeAudioPluginInstance>();
        auto c = std::make_unique<FakeAudioPluginInstance>();
        auto* aRaw = a.get();
        auto* bRaw = b.get();
        auto* cRaw = c.get();

        track.addPlugin(std::move(a));
        track.addPlugin(std::move(b));
        track.addPlugin(std::move(c));
        check(track.getPluginCount() == 3, "three inserts added");

        juce::AudioPluginInstance* notified = nullptr;
        track.onPluginAboutToBeRemoved = [&] (juce::AudioPluginInstance* plugin) { notified = plugin; };

        track.removePlugin(1);

        check(notified == bRaw, "removePlugin notifies about the exact instance it removed");
        check(track.getPluginCount() == 2, "only the targeted insert is gone");
        check(track.getPlugin(0) == aRaw && track.getPlugin(1) == cRaw,
              "the other two survive, in their original order");

        track.movePlugin(0, 1);
        check(track.getPlugin(0) == cRaw && track.getPlugin(1) == aRaw, "movePlugin reorders the remaining inserts");
    }

    // --- PluginChain / Track: bypass skips a plugin without removing it ----
    {
        // PluginChain level: process() actually skips the bypassed one.
        {
            djr::PluginChain chain;
            chain.prepare(sampleRate, blockSize);

            auto a = std::make_unique<FakeAudioPluginInstance>();
            auto b = std::make_unique<FakeAudioPluginInstance>();
            auto* aRaw = a.get();
            auto* bRaw = b.get();

            chain.adoptPreparedPlugin(std::move(a));
            chain.adoptPreparedPlugin(std::move(b));

            check(! chain.isBypassed(0) && ! chain.isBypassed(1), "neither plugin starts bypassed");

            chain.setBypassed(0, true);
            check(chain.isBypassed(0) && ! chain.isBypassed(1), "only the targeted slot is bypassed");

            juce::AudioBuffer<float> buffer(2, blockSize);
            juce::MidiBuffer midi;
            chain.process(buffer, midi);

            check(! aRaw->wasProcessed, "a bypassed plugin's processBlock is not called");
            check(bRaw->wasProcessed, "the other plugin still runs as normal");

            chain.setBypassed(0, false);
            aRaw->wasProcessed = false;
            bRaw->wasProcessed = false;
            chain.process(buffer, midi);

            check(aRaw->wasProcessed && bRaw->wasProcessed, "un-bypassing it lets it run again");

            check(! chain.isBypassed(5), "an out-of-range index reads as not bypassed rather than crashing");
            chain.setBypassed(5, true);
            check(! chain.isBypassed(0) && ! chain.isBypassed(1),
                  "setting an out-of-range index does not disturb the real slots");
        }

        // moveTo carries the bypass state along with the plugin.
        {
            djr::PluginChain chain;

            auto a = std::make_unique<FakeAudioPluginInstance>();
            auto b = std::make_unique<FakeAudioPluginInstance>();

            chain.adoptPreparedPlugin(std::move(a));
            chain.adoptPreparedPlugin(std::move(b));
            chain.setBypassed(0, true);

            chain.moveTo(0, 1);

            check(! chain.isBypassed(0) && chain.isBypassed(1),
                  "the bypass flag follows the plugin it belongs to, not the slot position");
        }

        // Track level: the same, through the wrapper.
        {
            djr::Track track("Bypass test", djr::TrackKind::audio);

            track.addPlugin(std::make_unique<FakeAudioPluginInstance>());
            check(! track.isPluginBypassed(0), "a freshly added insert is not bypassed");

            track.setPluginBypassed(0, true);
            check(track.isPluginBypassed(0), "Track::setPluginBypassed reaches the chain");
        }
    }

    // --- Saved plugins: a VST3 is saved by its bundle -------------------------
    {
        // A running VST3 reports the .so inside its bundle; saved like that,
        // Lemon Reverb on the master was gone the next time the project opened.
        juce::TemporaryFile folder;
        const auto bundle = folder.getFile().getChildFile("Fake Reverb.vst3");
        const auto library = bundle.getChildFile("Contents/x86_64-linux/Fake Reverb.so");
        library.getParentDirectory().createDirectory();
        library.replaceWithText("not really a library");

        juce::PluginDescription running;
        running.pluginFormatName = "VST3";
        running.fileOrIdentifier = library.getFullPathName();
        check(djr::withLoadablePluginFile(running).fileOrIdentifier == bundle.getFullPathName(),
              "saved plugins: a VST3 described by the library inside it is loaded by its bundle");

        juce::VST3PluginFormat vst3;
        check(vst3.fileMightContainThisPluginType(djr::withLoadablePluginFile(running).fileOrIdentifier),
              "saved plugins: which is a file the VST3 format takes");

        auto scanned = running;
        scanned.fileOrIdentifier = bundle.getFullPathName();
        check(djr::withLoadablePluginFile(scanned).fileOrIdentifier == bundle.getFullPathName(),
              "saved plugins: one already given by its bundle is left as it is");

        auto lv2 = running;
        lv2.pluginFormatName = "LV2";
        lv2.fileOrIdentifier = "http://example.org/plugin";
        check(djr::withLoadablePluginFile(lv2).fileOrIdentifier == "http://example.org/plugin",
              "saved plugins: other formats are left alone");

        // JUCE stamps the time a running plugin is described: saved, the
        // project never matched itself and asked to be saved on every close.
        auto earlier = scanned;
        auto later = scanned;
        earlier.lastInfoUpdateTime = juce::Time(1000000);
        later.lastInfoUpdateTime = juce::Time(2000000);
        check(djr::describedForProject(earlier).createXml()->toString()
                  == djr::describedForProject(later).createXml()->toString(),
              "saved plugins: the same plugin described twice is saved the same");
        check(djr::describedForProject(running).fileOrIdentifier == bundle.getFullPathName(),
              "saved plugins: and still by its bundle");

        bundle.deleteRecursively();
    }

    // --- Sample editor: a whole song is drawn from a summary of it ----------
    {
        // Zoomed out over a 3.5 minute file, every repaint - 30 a second while
        // the meter moved - read every sample twice: the editor stuttered.
        const int length = 100000;
        juce::AudioBuffer<float> audio(2, length);
        juce::Random random(3);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < length; ++i)
                audio.setSample(c, i, random.nextFloat() * 2.0f - 1.0f);
        audio.setSample(1, 54321, 1.5f);

        auto clip = djr::AudioClip::createFromBuffer("summary", audio, length, 48000.0);
        djr::PeakSummary summary;
        summary.update(clip->getSharedSamples());

        auto same = true;
        for (int round = 0; round < 2000 && same; ++round)
        {
            const auto channel = random.nextInt(2);
            const auto first = random.nextInt(length + 50) - 20;
            const auto count = random.nextBool() ? random.nextInt(600) : random.nextInt(length);
            float wantLow = 0, wantHigh = 0, gotLow = 0, gotHigh = 0;
            const auto want = clip->getSampleRange(channel, first, count, wantLow, wantHigh);
            const auto got = summary.getRange(channel, first, count, gotLow, gotHigh);
            same = want == got && (! want || (juce::exactlyEqual(wantLow, gotLow) && juce::exactlyEqual(wantHigh, gotHigh)));
        }
        check(same, "sample editor summary: any range reads the same as the samples themselves");

        summary.update(clip->getSharedSamples());
        check(summary.getBuildCount() == 1, "sample editor summary: the same audio is summarised once");

        // An edit replaces the clip's audio; the summary follows the new one.
        juce::AudioBuffer<float> quiet(2, length);
        quiet.clear();
        summary.update(std::make_shared<const juce::AudioBuffer<float>>(quiet));
        float low = 1, high = -1;
        check(summary.getBuildCount() == 2 && summary.getRange(1, 0, length, low, high)
                  && juce::exactlyEqual(low, 0.0f) && juce::exactlyEqual(high, 0.0f),
              "sample editor summary: new audio is summarised again");

        summary.update(nullptr);
        check(! summary.getRange(0, 0, 10, low, high), "sample editor summary: with no audio there is nothing to read");
    }

    // --- Playlist: copy, paste and duplicate clips --------------------------
    {
        // FL's Ctrl+C / Ctrl+V / Ctrl+B in the playlist did nothing here.
        djr::Mixer playlistMixer;
        auto* drums = dynamic_cast<djr::MidiTrack*>(playlistMixer.addTrack(std::make_unique<djr::MidiTrack>("Drums")));
        auto* vocal = dynamic_cast<djr::AudioTrack*>(playlistMixer.addTrack(std::make_unique<djr::AudioTrack>("Vocal")));
        // A new mixer comes with tracks of its own: these two are the last.
        const auto drumsIndex = playlistMixer.getNumTracks() - 2;
        const auto vocalIndex = playlistMixer.getNumTracks() - 1;
        djr::PatternPlacement intro;
        intro.patternIndex = 2;
        intro.startBeat = 4.0;
        intro.lengthBeats = 4.0;
        drums->addPlacement(intro);

        juce::AudioBuffer<float> second(1, 48000);
        second.clear();
        auto take = djr::AudioClip::createFromBuffer("take", second, 48000, 48000.0);   // 2 beats at 120
        take->setStartBeat(1.0);
        take->setGain(0.5f);
        vocal->addClip(std::move(take));

        const auto all = djr::getAllPlaylistClips(playlistMixer);
        check(all.size() == 2 && all[0] == djr::PlaylistClipboard::ClipRef { drumsIndex, 0 }
                  && all[1] == djr::PlaylistClipboard::ClipRef { vocalIndex, 0 },
              "playlist clipboard: select all finds the pattern and the audio clip");

        djr::PlaylistClipboard clipboard;
        clipboard.copy(playlistMixer, all, 120.0);
        check(! clipboard.isEmpty() && std::abs(clipboard.getStartBeat() - 1.0) < 1e-9
                  && std::abs(clipboard.getSpanBeats() - 7.0) < 1e-9,
              "playlist clipboard: held from the earliest start (beat 1) to the latest end (beat 8)");

        // Duplicate: to the right, right after what was copied.
        const auto added = clipboard.paste(playlistMixer, clipboard.getFirstTrack(),
                                           clipboard.getStartBeat() + clipboard.getSpanBeats());
        const auto placements = drums->getPlacements();
        const auto* copiedTake = vocal->getClip(1);
        check(added.size() == 2 && placements.size() == 2
                  && std::abs(placements[1].startBeat - 11.0) < 1e-9 && placements[1].patternIndex == 2
                  && copiedTake != nullptr && std::abs(copiedTake->getStartBeat() - 8.0) < 1e-9
                  && std::abs(copiedTake->getGain() - 0.5f) < 1e-6,
              "playlist clipboard: a duplicate keeps each clip's place in the group, and what it was");

        check(std::find(added.begin(), added.end(), djr::PlaylistClipboard::ClipRef { drumsIndex, 1 }) != added.end()
                  && std::find(added.begin(), added.end(), djr::PlaylistClipboard::ClipRef { vocalIndex, 1 }) != added.end(),
              "playlist clipboard: and says where the copies went, so they can be selected");

        // One track down: the pattern would land on the audio track, the
        // audio past the last track.
        check(clipboard.paste(playlistMixer, vocalIndex, 0.0).empty() && drums->getPlacements().size() == 2 && vocal->getNumClips() == 2,
              "playlist clipboard: a clip only goes to a track of its own kind");

        // Ctrl+V onto the track picked: a clip copied from one audio track
        // goes to another one; picked a MIDI track, it goes back where it came from.
        {
            auto* backing = dynamic_cast<djr::AudioTrack*>(playlistMixer.addTrack(std::make_unique<djr::AudioTrack>("Backing")));
            const auto backingIndex = playlistMixer.getNumTracks() - 1;

            djr::PlaylistClipboard one;
            one.copy(playlistMixer, { { vocalIndex, 0 } }, 120.0);

            const auto onBacking = one.pasteOnto(playlistMixer, backingIndex, 12.0);
            check(onBacking.size() == 1 && onBacking[0] == djr::PlaylistClipboard::ClipRef { backingIndex, 0 }
                      && backing->getNumClips() == 1 && std::abs(backing->getClip(0)->getStartBeat() - 12.0) < 1e-9
                      && vocal->getNumClips() == 2,
                  "playlist clipboard: pasted with another audio track picked, the clip goes to that track");

            const auto onDrums = one.pasteOnto(playlistMixer, drumsIndex, 16.0);
            check(onDrums.size() == 1 && onDrums[0].trackIndex == vocalIndex && vocal->getNumClips() == 3
                      && drums->getPlacements().size() == 2,
                  "playlist clipboard: with a MIDI track picked, audio goes back to the track it was copied from");

            const auto onItself = one.pasteOnto(playlistMixer, vocalIndex, 20.0);
            check(onItself.size() == 1 && onItself[0].trackIndex == vocalIndex && vocal->getNumClips() == 4,
                  "playlist clipboard: with its own track picked, it is pasted there as before");
        }
    }

    // --- Duplicate track: a second copy at the end of the list --------------
    {
        djr::Mixer dupMixer;
        dupMixer.prepare(48000.0, 512);
        auto* reverb = dupMixer.addTrack(std::make_unique<djr::BusTrack>("Reverb"));
        auto* vocal = dynamic_cast<djr::AudioTrack*>(dupMixer.addTrack(std::make_unique<djr::AudioTrack>("Vocal")));
        auto* keys = dynamic_cast<djr::MidiTrack*>(dupMixer.addTrack(std::make_unique<djr::MidiTrack>("Keys")));
        const auto reverbIndex = dupMixer.indexOf(reverb);
        const auto vocalIndex = dupMixer.indexOf(vocal);
        const auto keysIndex = dupMixer.indexOf(keys);

        juce::AudioBuffer<float> takeAudio(1, 48000);
        takeAudio.clear();
        auto take = djr::AudioClip::createFromBuffer("take", takeAudio, 48000, 48000.0);
        take->setStartBeat(3.0);
        take->setGain(0.5f);
        vocal->addClip(std::move(take));
        vocal->setVolume(0.6f);
        vocal->setPan(-0.4f);
        vocal->setTrimDb(-6.0f);
        vocal->setPhaseInverted(true);
        vocal->setMuted(true);
        vocal->setSoloed(true);
        auto eq = vocal->getChannelEq().getSettings();
        eq.lowDb = 4.0f;
        eq.midHz = 2500.0f;
        vocal->getChannelEq().setSettings(eq);
        dupMixer.setTrackOutput(vocalIndex, reverbIndex);
        djr::TrackSend send;
        send.destination = reverbIndex;
        send.level = 0.3f;
        send.preFader = true;
        dupMixer.setTrackSend(vocalIndex, 1, send);

        djr::AutomationTarget panTarget;
        panTarget.kind = djr::AutomationTarget::Kind::trackPan;
        panTarget.label = "Pan";
        if (auto* lane = vocal->addAutomationLane(panTarget))
        {
            lane->addPoint(0.0, 0.2);
            lane->addPoint(8.0, 0.9);
        }

        const auto before = dupMixer.getNumTracks();
        const auto copyIndex = dupMixer.duplicateTrack(vocalIndex, "Vocal (copy)");
        auto* vocalCopy = dynamic_cast<djr::AudioTrack*>(dupMixer.getTrack(copyIndex));

        check(copyIndex == before && dupMixer.getNumTracks() == before + 1 && vocalCopy != nullptr
                  && vocalCopy->getName() == "Vocal (copy)" && vocalCopy != vocal,
              "duplicate track: an audio track is copied to the end of the list, under the new name");

        if (vocalCopy != nullptr)
        {
            check(vocalCopy->getNumClips() == 1 && vocalCopy->getClip(0) != vocal->getClip(0)
                      && std::abs(vocalCopy->getClip(0)->getStartBeat() - 3.0) < 1e-9
                      && juce::exactlyEqual(vocalCopy->getClip(0)->getGain(), 0.5f)
                      && vocalCopy->getClip(0)->getSharedSamples() == vocal->getClip(0)->getSharedSamples(),
                  "duplicate track: the clips come along, as their own clips on the same audio");

            vocalCopy->getClip(0)->setStartBeat(10.0);
            check(std::abs(vocal->getClip(0)->getStartBeat() - 3.0) < 1e-9,
                  "duplicate track: moving a clip of the copy leaves the original where it was");

            check(juce::exactlyEqual(vocalCopy->getVolume(), 0.6f) && juce::exactlyEqual(vocalCopy->getPan(), -0.4f)
                      && juce::exactlyEqual(vocalCopy->getTrimDb(), -6.0f) && vocalCopy->isPhaseInverted()
                      && vocalCopy->isMuted() && ! vocalCopy->isSoloed(),
                  "duplicate track: volume, pan, trim, polarity and mute come along, solo does not");

            check(vocalCopy->getChannelEq().getSettings() == vocal->getChannelEq().getSettings(),
                  "duplicate track: the channel EQ comes along");

            const auto copiedSend = vocalCopy->getSend(1);
            check(vocalCopy->getOutputDestination() == reverbIndex && copiedSend.destination == reverbIndex
                      && juce::exactlyEqual(copiedSend.level, 0.3f) && copiedSend.preFader,
                  "duplicate track: the output and the sends go where the original's go");

            const auto* copiedLane = vocalCopy->getNumAutomationLanes() == 1 ? vocalCopy->getAutomationLane(0) : nullptr;
            check(copiedLane != nullptr && copiedLane->getNumPoints() == 2
                      && copiedLane->getTarget().kind == djr::AutomationTarget::Kind::trackPan
                      && copiedLane != vocal->getAutomationLane(0),
                  "duplicate track: automation comes along, as lanes of its own");
        }

        juce::Array<djr::MidiNote> riff;
        djr::MidiNote first;
        first.pitch = 64;
        first.startBeat = 0.5;
        first.lengthBeats = 1.0;
        riff.add(first);
        keys->getClip(3).setNotes(riff);
        djr::PatternPlacement placed;
        placed.patternIndex = 3;
        placed.startBeat = 8.0;
        placed.lengthBeats = 4.0;
        keys->addPlacement(placed);

        const auto keysCopyIndex = dupMixer.duplicateTrack(keysIndex, "Keys (copy)");
        auto* keysCopy = dynamic_cast<djr::MidiTrack*>(dupMixer.getTrack(keysCopyIndex));
        check(keysCopy != nullptr && keysCopy->getClip(3).getNotesSnapshot().size() == 1
                  && keysCopy->getClip(3).getNotesSnapshot()[0].pitch == 64
                  && keysCopy->getPlacements().size() == 1 && keysCopy->getPlacements()[0].patternIndex == 3
                  && std::abs(keysCopy->getPlacements()[0].startBeat - 8.0) < 1e-9,
              "duplicate track: a MIDI track brings its patterns and where they sit in the song");

        if (keysCopy != nullptr)
        {
            keysCopy->getClip(3).setNotes({});
            check(keys->getClip(3).getNotesSnapshot().size() == 1,
                  "duplicate track: clearing the copy's pattern leaves the original's notes");
        }

        const auto reverbCopyIndex = dupMixer.duplicateTrack(reverbIndex, "Reverb (copy)");
        check(dynamic_cast<djr::BusTrack*>(dupMixer.getTrack(reverbCopyIndex)) != nullptr,
              "duplicate track: a bus is copied as a bus");

        check(dupMixer.duplicateTrack(dupMixer.getNumTracks(), "nothing") == -1
                  && dupMixer.duplicateTrack(-1, "nothing") == -1,
              "duplicate track: there is nothing to copy past either end");
    }

    // --- Save new version (FL's Ctrl+N): numbered beside the project --------
    {
        juce::TemporaryFile folderFile;
        const auto folder = folderFile.getFile();
        folder.createDirectory();
        const auto song = folder.getChildFile("My Song.djrs");
        song.replaceWithText("{}");

        check(djr::Sessions::nextVersionFile(song) == folder.getChildFile("My Song_2.djrs"),
              "new version: the first is numbered 2, beside the project");

        folder.getChildFile("My Song_2.djrs").replaceWithText("{}");
        check(djr::Sessions::nextVersionFile(song) == folder.getChildFile("My Song_3.djrs"),
              "new version: a number already taken is skipped");

        check(djr::Sessions::nextVersionFile(folder.getChildFile("My Song_2.djrs")) == folder.getChildFile("My Song_3.djrs"),
              "new version: from a numbered one, the number goes up rather than growing a second one");

        check(djr::Sessions::nextVersionFile(folder.getChildFile("Mix_v2.djrs")) == folder.getChildFile("Mix_v2_2.djrs"),
              "new version: a name that only looks numbered keeps all of itself");

        folder.deleteRecursively();
    }

    // --- Shortcuts: FL Studio's keys ----------------------------------------
    {
        using djr::Shortcuts::Action;
        using djr::Shortcuts::Area;
        using juce::KeyPress;
        using juce::ModifierKeys;

        const auto ctrl = ModifierKeys::commandModifier;
        const auto shift = ModifierKeys::shiftModifier;
        const auto alt = ModifierKeys::altModifier;
        const auto is = [] (const KeyPress& key, Area area, Action action, bool typing = false)
        {
            const auto found = djr::Shortcuts::find(key, area, typing);
            return found.has_value() && *found == action;
        };
        const auto none = [] (const KeyPress& key, Area area, bool typing = false)
        {
            return ! djr::Shortcuts::find(key, area, typing).has_value();
        };

        check(is(KeyPress(KeyPress::F5Key), Area::anywhere, Action::togglePlaylist)
                  && is(KeyPress(KeyPress::F6Key), Area::anywhere, Action::showStepSequencer)
                  && is(KeyPress(KeyPress::F7Key), Area::anywhere, Action::showPianoRoll)
                  && is(KeyPress(KeyPress::F8Key), Area::anywhere, Action::togglePluginPicker)
                  && is(KeyPress(KeyPress::F9Key), Area::anywhere, Action::toggleMixer)
                  && is(KeyPress(KeyPress::F8Key, alt, 0), Area::anywhere, Action::toggleBrowser),
              "shortcuts: F5 playlist, F6 step sequencer, F7 piano roll, F8 plugins, F9 mixer, Alt+F8 browser");

        // Linux reports a letter with ctrl held as its uppercase key code.
        check(is(KeyPress('S', ctrl, 0), Area::anywhere, Action::saveProject)
                  && is(KeyPress('s', ctrl, 0), Area::anywhere, Action::saveProject)
                  && is(KeyPress('S', ctrl | shift, 0), Area::anywhere, Action::saveProjectAs)
                  && is(KeyPress('N', ctrl, 0), Area::anywhere, Action::saveNewVersion)
                  && is(KeyPress('O', ctrl, 0), Area::anywhere, Action::openProject)
                  && is(KeyPress('R', ctrl, 0), Area::anywhere, Action::exportWave),
              "shortcuts: FL's file keys - Ctrl+S, Ctrl+Shift+S, Ctrl+N new version, Ctrl+O, Ctrl+R export");

        check(is(KeyPress('Z', ctrl, 0), Area::anywhere, Action::undoOrRedo)
                  && is(KeyPress('Z', ctrl | alt, 0), Area::anywhere, Action::undoStep),
              "shortcuts: Ctrl+Z undoes or redoes the last edit, Ctrl+Alt+Z steps back");

        check(is(KeyPress(KeyPress::spaceKey), Area::anywhere, Action::playStop)
                  && is(KeyPress(KeyPress::spaceKey, ctrl, 0), Area::anywhere, Action::playPause)
                  && is(KeyPress('l'), Area::anywhere, Action::toggleSongMode)
                  && is(KeyPress('r'), Area::anywhere, Action::toggleRecording)
                  && is(KeyPress('M', ctrl, 0), Area::anywhere, Action::toggleMetronome)
                  && is(KeyPress('T', ctrl, 0), Area::anywhere, Action::toggleTypingKeyboard)
                  && is(KeyPress('H', ctrl, 0), Area::anywhere, Action::panic)
                  && is(KeyPress(KeyPress::backspaceKey), Area::anywhere, Action::toggleSnap),
              "shortcuts: transport - Space, Ctrl+Space, L, R, Ctrl+M, Ctrl+T, Ctrl+H, Backspace");

        check(is(KeyPress(KeyPress::numberPadAdd), Area::anywhere, Action::nextPattern)
                  && is(KeyPress(KeyPress::numberPadSubtract), Area::anywhere, Action::previousPattern),
              "shortcuts: NumPad + and - pick the next and previous pattern");

        check(is(KeyPress('S', ModifierKeys(ctrl | ModifierKeys::leftButtonModifier), 0), Area::anywhere, Action::saveProject),
              "shortcuts: a mouse button held at the time does not change the key");

        check(is(KeyPress('p'), Area::playlist, Action::toolDraw)
                  && is(KeyPress('b'), Area::playlist, Action::toolPaint)
                  && is(KeyPress('s'), Area::playlist, Action::toolSlip)
                  && is(KeyPress('c'), Area::pianoRoll, Action::toolSlice)
                  && is(KeyPress('d'), Area::pianoRoll, Action::toolDelete)
                  && is(KeyPress('e'), Area::pianoRoll, Action::toolSelect)
                  && is(KeyPress('t'), Area::pianoRoll, Action::toolMute)
                  && is(KeyPress('y'), Area::pianoRoll, Action::toolPlayback)
                  && is(KeyPress('z'), Area::pianoRoll, Action::toolZoom),
              "shortcuts: the tool letters, in the playlist and the piano roll");

        check(none(KeyPress('p'), Area::mixer) && is(KeyPress('s'), Area::mixer, Action::soloTrack),
              "shortcuts: a tool letter means nothing in the mixer, where S solos the track");

        check(is(KeyPress('B', ctrl, 0), Area::playlist, Action::duplicate)
                  && is(KeyPress('V', ctrl, 0), Area::playlist, Action::paste)
                  && none(KeyPress('B', ctrl, 0), Area::mixer),
              "shortcuts: Ctrl+B duplicates in the playlist, and is nothing where there is nothing to duplicate");

        check(is(KeyPress(KeyPress::F2Key), Area::mixer, Action::renameTrack)
                  && is(KeyPress(KeyPress::F2Key), Area::playlist, Action::renamePattern),
              "shortcuts: an area's own meaning comes before the one that holds anywhere");

        check(is(KeyPress('P', shift, 0), Area::playlist, Action::toolDraw, true)
                  && none(KeyPress('P', shift, 0), Area::playlist, false),
              "shortcuts: with the typing keyboard on, Shift + the letter picks the tool");

        check(djr::Shortcuts::describe(KeyPress('S', ctrl | shift, 0)) == "Ctrl+Shift+S"
                  && djr::Shortcuts::describe(KeyPress(KeyPress::F5Key)) == "F5"
                  && djr::Shortcuts::describe(KeyPress(KeyPress::F8Key, alt, 0)) == "Alt+F8"
                  && djr::Shortcuts::describe(KeyPress(KeyPress::numberPadAdd)) == "NumPad +"
                  && djr::Shortcuts::describe(KeyPress(KeyPress::spaceKey)) == "Space",
              "shortcuts: keys are written the way FL's manual writes them");

        auto clash = false;
        const auto& bindings = djr::Shortcuts::getBindings();

        for (size_t i = 0; i < bindings.size(); ++i)
            for (size_t j = i + 1; j < bindings.size(); ++j)
                clash = clash || (bindings[i].area == bindings[j].area && bindings[i].key == bindings[j].key);

        check(! bindings.empty() && ! clash, "shortcuts: no key means two things in the same place");
    }

    // --- Saved plugins: one that could not be loaded is saved anyway --------
    {
        // Lemon Reverb failed to load once, the project was saved, and it was
        // gone from the file for good - settings and all.
        const auto entry = [] (const juce::String& name)
        {
            auto* object = new juce::DynamicObject();
            object->setProperty("name", name);
            return juce::var(object);
        };
        const auto names = [] (const juce::Array<juce::var>& list)
        {
            juce::StringArray out;
            for (const auto& item : list)
                out.add(item.getProperty("name", {}).toString());
            return out.joinIntoString(",");
        };

        djr::MidiTrack track("Lead");
        // Saved as: Synth (instrument), A, Reverb, B, Delay - Synth, Reverb
        // and Delay did not load.
        track.keepUnloadedPlugin(true, 0, entry("Synth"));
        track.keepUnloadedPlugin(false, 1, entry("Reverb"));
        track.keepUnloadedPlugin(false, 3, entry("Delay"));

        check(names(djr::withUnloadedPlugins({ entry("A"), entry("B") }, false, track.getUnloadedPlugins()))
                  == "Synth,A,Reverb,B,Delay",
              "saved plugins: what did not load is saved back where it sat");

        check(names(djr::withUnloadedPlugins({ entry("Sampler"), entry("A"), entry("B") }, true, track.getUnloadedPlugins()))
                  == "Sampler,A,Reverb,B,Delay",
              "saved plugins: an instrument put in its place since replaces the one that did not load");

        check(names(djr::withUnloadedPlugins({}, false, track.getUnloadedPlugins())) == "Synth,Reverb,Delay",
              "saved plugins: with every loaded plugin since removed, the rest keep their order");

        // Still on its way in when saved: kept until it arrives, then the
        // plugin itself is what is saved.
        const auto id = track.keepUnloadedPlugin(false, 0, entry("Arriving"));
        track.forgetUnloadedPlugin(id);
        check(track.getUnloadedPlugins().size() == 3, "saved plugins: one that arrives is no longer kept as unloaded");

        track.clearUnloadedPlugins();
        check(track.getUnloadedPlugins().empty(), "saved plugins: and another project starts with none");
    }

    // --- Inserts with a sidechain: the sidechain stays on -------------------
    {
        // Lemon Vocoder and Lemon Limiter crashed the app (SEGV in their own
        // buffer setup) because the chain switched their sidechain off.
        djr::PluginChain chain;
        chain.prepare(48000.0, 256);
        auto sidechained = std::make_unique<FakeSidechainPluginInstance>(true);
        auto* fake = sidechained.get();
        chain.addPlugin(std::move(sidechained));

        check(fake->getBus(true, 1)->isEnabled() && fake->getTotalNumInputChannels() == 4,
              "sidechain: an insert's sidechain input is left switched on");
        check(fake->getTotalNumOutputChannels() == 2,
              "sidechain: its extra outputs are still switched off - nothing here routes a multi-out");

        juce::AudioBuffer<float> block(2, 256);
        block.clear();
        juce::MidiBuffer none;
        chain.process(block, none);
        check(fake->channelsSeen == 4 && fake->sidechainOnWhenProcessed,
              "sidechain: and it is given a buffer as wide as its inputs, the sidechain silent");

        FakeSidechainPluginInstance instrument;
        djr::PluginChain::configureAndPrepare(instrument, true, 48000.0, 256);
        check(! instrument.getBus(true, 0)->isEnabled() && instrument.getBus(true, 1)->isEnabled(),
              "sidechain: an instrument gets no main input, but keeps its sidechain");
    }

    // --- processWithChannelAdaptation: a plugin narrower than the track ---
    // (a mono effect on a stereo track, in practice - every track buffer in
    // this app is stereo) gets every buffer channel downmixed into its own,
    // and its result spread back across every buffer channel. The bug this
    // guards against: passing the full-width buffer straight through, which
    // only ever processes the first channel(s) a plugin's own bus width
    // covers and leaves the rest sitting there unprocessed, next to a
    // channel that was.

    {
        FakeDoublingPluginInstance mono;
        mono.setPlayConfigDetails(1, 1, sampleRate, blockSize);
        mono.prepareToPlay(sampleRate, blockSize);

        check(mono.getTotalNumInputChannels() == 1 && mono.getTotalNumOutputChannels() == 1,
              "the fake reports the mono layout it was configured with");

        juce::AudioBuffer<float> buffer(2, blockSize);
        buffer.clear();
        buffer.setSample(0, 0, 1.0f);
        buffer.setSample(1, 0, 3.0f);

        // A real chain's own scratch buffer, sized the way PluginChain
        // actually allocates it - not the track buffer itself, since the
        // narrower-than-buffer path needs somewhere of its own to build the
        // downmixed view before spreading the result back.
        juce::AudioBuffer<float> scratch(djr::PluginChain::maxPluginChannels, blockSize);
        juce::MidiBuffer midi;

        djr::PluginChain::processWithChannelAdaptation(mono, buffer, midi, scratch);

        check(mono.channelsSeen == 1, "the mono plugin's processBlock only ever saw 1 channel, not the track's 2");

        // Downmix of 1.0 and 3.0 is 2.0; the fake doubles whatever it sees.
        check(std::abs(buffer.getSample(0, 0) - 4.0f) < 1.0e-4f,
              "the left channel carries the plugin's processed result (downmix then double)");
        check(std::abs(buffer.getSample(1, 0) - 4.0f) < 1.0e-4f,
              "the right channel carries the SAME processed result - not the original, untouched signal sitting next to a processed left");
    }

    // --- Lv2TtlInspector: flags plugins whose patch:writable file/string ---
    // parameters JUCE's LV2 hosting silently drops, so a plugin like
    // drumkv1 (which loads and runs fine, but has no way to be given a
    // sample from this host) can be marked instead of just looking broken.
    {
        // The actual shape of drumkv1.ttl's declaration (P101_SAMPLE_FILE),
        // trimmed to what the parser looks at - a real-world case, not a
        // synthetic one, since that is the plugin this was written for.
        const juce::String drumkv1Shaped = R"(
            @prefix lv2:      <http://lv2plug.in/ns/lv2core#> .
            @prefix rdfs:     <http://www.w3.org/2000/01/rdf-schema#> .
            @prefix lv2atom:  <http://lv2plug.in/ns/ext/atom#> .
            @prefix lv2patch: <http://lv2plug.in/ns/ext/patch#> .
            @prefix drumkv1_lv2: <http://drumkv1.sourceforge.net/lv2#> .

            <http://drumkv1.sourceforge.net/lv2>
                a lv2:Plugin, lv2:InstrumentPlugin ;
                lv2patch:writable drumkv1_lv2:P101_SAMPLE_FILE,
                    drumkv1_lv2:P102_OFFSET_START ;
                lv2:port [ a lv2:InputPort ] .

            drumkv1_lv2:P101_SAMPLE_FILE
                a lv2:Parameter ;
                rdfs:label "P101 Sample File" ;
                rdfs:range lv2atom:Path .

            drumkv1_lv2:P102_OFFSET_START
                a lv2:Parameter ;
                rdfs:label "P102 Offset Start" ;
                rdfs:range lv2atom:Long .
        )";

        check(djr::Lv2TtlInspector::declaresUnsupportedPatchParameter(drumkv1Shaped),
              "a patch:writable parameter ranged atom:Path is flagged, even with the odd \"lv2atom\"/\"lv2patch\" aliases drumkv1 actually uses");

        const juce::String allNumeric = R"(
            @prefix lv2:    <http://lv2plug.in/ns/lv2core#> .
            @prefix rdfs:   <http://www.w3.org/2000/01/rdf-schema#> .
            @prefix atom:   <http://lv2plug.in/ns/ext/atom#> .
            @prefix patch:  <http://lv2plug.in/ns/ext/patch#> .
            @prefix eg:     <http://example.org/eg#> .

            <http://example.org/plugin>
                a lv2:Plugin ;
                patch:writable eg:gain, eg:enabled .

            eg:gain
                a lv2:Parameter ;
                rdfs:range atom:Float .

            eg:enabled
                a lv2:Parameter ;
                rdfs:range atom:Bool .
        )";

        check(! djr::Lv2TtlInspector::declaresUnsupportedPatchParameter(allNumeric),
              "a plugin whose patch:writable parameters are all numeric is not flagged");

        const juce::String fullUriRange = R"(
            @prefix lv2:   <http://lv2plug.in/ns/lv2core#> .
            @prefix rdfs:  <http://www.w3.org/2000/01/rdf-schema#> .
            @prefix patch: <http://lv2plug.in/ns/ext/patch#> .
            @prefix eg:    <http://example.org/eg#> .

            <http://example.org/plugin>
                a lv2:Plugin ;
                patch:writable eg:gain .

            eg:gain
                a lv2:Parameter ;
                rdfs:range <http://lv2plug.in/ns/ext/atom#Float> .
        )";

        check(! djr::Lv2TtlInspector::declaresUnsupportedPatchParameter(fullUriRange),
              "a range spelled as a full <...#Float> URI is recognised as the same safe type");

        const juce::String noPatchAtAll = R"(
            @prefix lv2: <http://lv2plug.in/ns/lv2core#> .
            <http://example.org/plugin> a lv2:Plugin .
        )";

        check(! djr::Lv2TtlInspector::declaresUnsupportedPatchParameter(noPatchAtAll),
              "a plugin with no patch:writable properties at all is not flagged");

        const juce::String undeclaredRange = R"(
            @prefix lv2:   <http://lv2plug.in/ns/lv2core#> .
            @prefix patch: <http://lv2plug.in/ns/ext/patch#> .
            @prefix eg:    <http://example.org/eg#> .

            <http://example.org/plugin>
                a lv2:Plugin ;
                patch:writable eg:mystery .
        )";

        check(! djr::Lv2TtlInspector::declaresUnsupportedPatchParameter(undeclaredRange),
              "a writable property with no discoverable range is not flagged - only a confirmed unsupported type is");

        // End to end: a bundle written to a temp folder, manifest.ttl
        // pointing at a separate file the way real bundles almost always
        // do, exercising the seeAlso-following and directory walk that the
        // pure-text checks above do not touch.
        const auto tempRoot = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("djr_lv2_inspector_test");
        tempRoot.deleteRecursively();
        const auto bundle = tempRoot.getChildFile("fake.lv2");
        bundle.createDirectory();

        bundle.getChildFile("manifest.ttl").replaceWithText(R"(
            @prefix lv2:  <http://lv2plug.in/ns/lv2core#> .
            @prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .

            <http://example.org/fake>
                a lv2:Plugin ;
                lv2:binary <fake.so> ;
                rdfs:seeAlso <fake.ttl> .
        )");

        bundle.getChildFile("fake.ttl").replaceWithText(R"(
            @prefix lv2:   <http://lv2plug.in/ns/lv2core#> .
            @prefix rdfs:  <http://www.w3.org/2000/01/rdf-schema#> .
            @prefix atom:  <http://lv2plug.in/ns/ext/atom#> .
            @prefix patch: <http://lv2plug.in/ns/ext/patch#> .
            @prefix eg:    <http://example.org/eg#> .

            <http://example.org/fake>
                patch:writable eg:sampleFile .

            eg:sampleFile
                a lv2:Parameter ;
                rdfs:range atom:Path .
        )");

        const juce::FileSearchPath searchPaths(tempRoot.getFullPathName());
        const auto flagged = djr::Lv2TtlInspector::findFlaggedPluginUris(searchPaths);

        check(flagged.contains("http://example.org/fake"),
              "findFlaggedPluginUris follows manifest.ttl's rdfs:seeAlso to find the range declared in a separate file");

        tempRoot.deleteRecursively();
    }

    // --- MidiSamplerProcessor: pad trigger, gain, note reassignment ---------
    // Exercises the real class directly (no plugin format manager needed,
    // it is our own): a real WAV on disk, loaded into a pad, triggered by
    // MIDI the way Track's own instrument slot would, checked for actual
    // audio out. Unlike AudioEditorProcessor (timer-driven, async capture -
    // not worth pulling into the headless suite for that reason), this
    // class's whole engine is synchronous and deterministic, so it is.
    {
        const auto wav = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("djr_sampler_diag.wav");
        wav.deleteFile();

        {
            juce::WavAudioFormat wavFormat;
            std::unique_ptr<juce::FileOutputStream> stream(wav.createOutputStream());
            std::unique_ptr<juce::AudioFormatWriter> writer(
                wavFormat.createWriterFor(stream.get(), sampleRate, 1, 16, {}, 0));

            if (writer != nullptr)
            {
                stream.release();
                const auto totalSamples = static_cast<int>(sampleRate * 0.3);
                juce::AudioBuffer<float> tone(1, totalSamples);

                for (int i = 0; i < totalSamples; ++i)
                    tone.setSample(0, i, 0.8f * std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / sampleRate));

                writer->writeFromAudioSampleBuffer(tone, 0, totalSamples);
            }
        }

        djr::MidiSamplerProcessor sampler;
        sampler.setPlayConfigDetails(0, 2, sampleRate, blockSize);
        sampler.prepareToPlay(sampleRate, blockSize);

        check(! sampler.getPad(0).hasSample(), "a fresh pad starts empty");

        const auto loadError = sampler.loadSampleIntoPad(0, wav);
        std::cout << "DIAG sampler load error: [" << loadError << "]\n";
        check(loadError.isEmpty(), "loading a real WAV into pad 0 succeeds");
        check(sampler.getPad(0).hasSample(), "pad 0 reports a sample after loading");

        const auto renderNote = [&] (int note) -> float
        {
            // releaseResources() stops every voice first - each call starts
            // clean, or a voice still finishing from the PREVIOUS call (the
            // sample is 0.3s = ~26 blocks, longer than one render below)
            // would bleed into this one's measurement.
            sampler.releaseResources();

            juce::AudioBuffer<float> buffer(2, blockSize);
            float peak = 0.0f;

            for (int block = 0; block < 30; ++block)
            {
                juce::MidiBuffer midi;

                if (block == 0)
                    midi.addEvent(juce::MidiMessage::noteOn(1, note, (juce::uint8) 100), 0);

                sampler.processBlock(buffer, midi);
                peak = juce::jmax(peak, buffer.getMagnitude(0, blockSize));
            }

            return peak;
        };

        const auto peakOnPadNote = renderNote(djr::MidiSamplerProcessor::firstPadNote);
        std::cout << "DIAG peak triggering pad 0's own note: " << peakOnPadNote << "\n";
        check(peakOnPadNote > 0.1f, "triggering pad 0's own MIDI note produces real audio output");

        const auto peakOnOtherNote = renderNote(djr::MidiSamplerProcessor::firstPadNote + 5);
        std::cout << "DIAG peak triggering an unmapped note: " << peakOnOtherNote << "\n";
        check(peakOnOtherNote < 0.01f, "a note with no pad mapped to it stays silent");

        sampler.setPadGain(0, 0.1f);
        const auto peakLowGain = renderNote(djr::MidiSamplerProcessor::firstPadNote);
        std::cout << "DIAG peak at gain 0.1: " << peakLowGain << "\n";
        check(peakLowGain < peakOnPadNote * 0.3f, "lowering the pad's gain measurably lowers the output");

        // Note 40 is pad 4's own default note (firstPadNote + 4) - moving pad
        // 0 onto it is a swap, not a steal: pad 4 should land on pad 0's old
        // note rather than losing its own trigger silently.
        sampler.setPadMidiNote(0, 40);
        check(sampler.findPadForNote(40) == 0, "moving a pad's note is reflected by findPadForNote");
        check(sampler.findPadForNote(djr::MidiSamplerProcessor::firstPadNote) == 4,
              "the pad that used to sit on note 40 was swapped onto the note pad 0 gave up, not left without one");

        sampler.clearPad(0);
        check(! sampler.getPad(0).hasSample(), "clearPad empties the pad");

        wav.deleteFile();
    }

    // --- StarterKitSamples: generated pad content ---------------------------
    // Every generator should hand back plausible, audible mono audio - not a
    // claim about how musical it sounds, just that it is not empty or
    // silent, which an app-level screenshot cannot check.
    {
        const auto checkGenerated = [&] (const juce::AudioBuffer<float>& buffer, double minSeconds, const juce::String& label)
        {
            check(buffer.getNumChannels() == 1, label + ": is mono");
            check(buffer.getNumSamples() > static_cast<int>(minSeconds * sampleRate),
                  label + ": is at least " + juce::String(minSeconds) + "s long");
            check(buffer.getMagnitude(0, buffer.getNumSamples()) > 0.05f, label + ": is not silent");
        };

        checkGenerated(djr::StarterKitSamples::makeKick(sampleRate), 0.1, "makeKick");
        checkGenerated(djr::StarterKitSamples::makeSnare(sampleRate), 0.05, "makeSnare");
        checkGenerated(djr::StarterKitSamples::makeClosedHihat(sampleRate), 0.02, "makeClosedHihat");
        checkGenerated(djr::StarterKitSamples::makeOpenHihat(sampleRate), 0.1, "makeOpenHihat");
        checkGenerated(djr::StarterKitSamples::makeClap(sampleRate), 0.05, "makeClap");
        checkGenerated(djr::StarterKitSamples::makeBassPluck(sampleRate), 0.3, "makeBassPluck");
        checkGenerated(djr::StarterKitSamples::makePadSwell(sampleRate), 1.0, "makePadSwell");
        checkGenerated(djr::StarterKitSamples::makeKeysPluck(sampleRate), 0.2, "makeKeysPluck");

        // The one audible difference between the two hats that a peak check
        // alone would not catch: the closed hat decays much faster, so it
        // should come out shorter than the open one.
        const auto closed = djr::StarterKitSamples::makeClosedHihat(sampleRate);
        const auto open = djr::StarterKitSamples::makeOpenHihat(sampleRate);
        check(closed.getNumSamples() < open.getNumSamples(), "the closed hat is shorter than the open hat");
    }

    // --- MidiSamplerProcessor: its window opens ready to load a sample ------
    // With nothing selected the "Load Sample..." button looked enabled and did
    // nothing at all when clicked.
    {
        djr::MidiSamplerProcessor sampler;
        juce::AudioBuffer<float> tone(1, 1024);
        tone.clear();
        sampler.loadGeneratedSampleIntoPad(0, tone, sampleRate, "Kick");

        const std::unique_ptr<juce::AudioProcessorEditor> editor(sampler.createEditor());
        juce::ListBox* padList = nullptr;
        juce::Button* loadButton = nullptr;

        for (auto* child : editor->getChildren())
        {
            if (auto* list = dynamic_cast<juce::ListBox*>(child))
                padList = list;
            else if (auto* button = dynamic_cast<juce::Button*>(child);
                     button != nullptr && button->getButtonText().startsWith("Load"))
                loadButton = button;
        }

        check(padList != nullptr && loadButton != nullptr, "sampler window: has a pad list and a load button");

        if (padList != nullptr && loadButton != nullptr)
        {
            check(padList->getSelectedRow() == 1, "sampler window: opens on the first pad without a sample");
            check(loadButton->isEnabled(), "sampler window: load is enabled while a pad is selected");

            padList->deselectAllRows();
            check(! loadButton->isEnabled(), "sampler window: load is disabled with no pad to load into");
        }
    }

    // --- MidiSamplerProcessor: generated pad content + persistence ---------
    // loadGeneratedSampleIntoPad() is what gives a fresh track a sound before
    // the user has loaded anything - it needs to (a) actually make the pad
    // playable, and (b) survive a save/reload, since a generated pad starts
    // with no file behind it at all.
    {
        djr::MidiSamplerProcessor sampler;
        sampler.setPlayConfigDetails(0, 2, sampleRate, blockSize);
        sampler.prepareToPlay(sampleRate, blockSize);

        auto kick = djr::StarterKitSamples::makeKick(sampleRate);
        sampler.loadGeneratedSampleIntoPad(0, kick, sampleRate, "Kick");
        check(sampler.getPad(0).hasSample(), "a generated buffer loaded into a pad reports a sample");
        check(sampler.getPad(0).name == "Kick", "the pad takes the name it was given");

        check(! sampler.getPad(0).keyboardMode, "a pad starts in plain (non-keyboard) mode");
        sampler.setPadKeyboardMode(0, true);
        check(sampler.getPad(0).keyboardMode, "setPadKeyboardMode() turns keyboard mode on");

        const auto renderFirstPad = [&] (djr::MidiSamplerProcessor& target) -> float
        {
            target.releaseResources();
            juce::AudioBuffer<float> buffer(2, blockSize);
            float peak = 0.0f;

            for (int block = 0; block < 40; ++block)
            {
                juce::MidiBuffer midi;

                if (block == 0)
                    midi.addEvent(juce::MidiMessage::noteOn(1, djr::MidiSamplerProcessor::firstPadNote, (juce::uint8) 100), 0);

                target.processBlock(buffer, midi);
                peak = juce::jmax(peak, buffer.getMagnitude(0, blockSize));
            }

            return peak;
        };

        check(renderFirstPad(sampler) > 0.1f, "a pad filled with a generated sample is actually triggerable");

        // getStateInformation() should write the generated pad's audio out
        // to a real file (it starts with none), and a fresh instance
        // restoring that state should end up with the same pad playable
        // again - not empty, the way it would be if the audio were silently
        // dropped on save.
        const auto workingFolder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                       .getChildFile("djr_sampler_starter_kit_test");
        workingFolder.deleteRecursively();
        sampler.setWorkingFolder(workingFolder);

        juce::MemoryBlock state;
        sampler.getStateInformation(state);

        check(sampler.getPad(0).sourceFile != juce::File(),
              "getStateInformation() writes a real file behind a generated pad");
        check(sampler.getPad(0).sourceFile.existsAsFile(), "the file it wrote actually exists on disk");

        djr::MidiSamplerProcessor reloaded;
        reloaded.setPlayConfigDetails(0, 2, sampleRate, blockSize);
        reloaded.prepareToPlay(sampleRate, blockSize);
        reloaded.setStateInformation(state.getData(), static_cast<int>(state.getSize()));

        check(reloaded.getPad(0).hasSample(), "a fresh instance restoring that state has the pad back, not empty");
        check(renderFirstPad(reloaded) > 0.1f, "the reloaded pad is actually triggerable, not just present in name");
        check(reloaded.getPad(0).keyboardMode, "keyboard mode survives a save/reload too");

        workingFolder.deleteRecursively();
    }

    // --- MidiSamplerProcessor: keyboard mode re-pitches, exact match wins --
    // A keyboard-mode pad is what lets a single bass/pad/keys sample answer
    // the whole piano roll (the feature the user asked for after finding the
    // Bass track only ever answered one note) - it needs to actually
    // re-pitch by the played note's distance from the pad's root, and an
    // exact-note pad must still win its own note even when a keyboard-mode
    // pad could also have answered it.
    {
        // Counts blocks until the voice's output drops to silence - a pad
        // played faster (pitched up) empties its buffer, and so goes quiet,
        // sooner than one played at its own pitch; slower (pitched down)
        // takes longer. Direct evidence of re-pitching without needing a
        // pitch detector.
        const auto blocksUntilSilent = [&] (djr::MidiSamplerProcessor& target, int note) -> int
        {
            target.releaseResources();
            juce::AudioBuffer<float> buffer(2, blockSize);
            int block = 0;

            for (; block < 300; ++block)
            {
                juce::MidiBuffer midi;

                if (block == 0)
                    midi.addEvent(juce::MidiMessage::noteOn(1, note, (juce::uint8) 100), 0);

                target.processBlock(buffer, midi);

                if (block > 0 && buffer.getMagnitude(0, blockSize) < 0.001f)
                    break;
            }

            return block;
        };

        djr::MidiSamplerProcessor keyboardSampler;
        keyboardSampler.setPlayConfigDetails(0, 2, sampleRate, blockSize);
        keyboardSampler.prepareToPlay(sampleRate, blockSize);

        auto pluck = djr::StarterKitSamples::makeKeysPluck(sampleRate);
        keyboardSampler.loadGeneratedSampleIntoPad(0, pluck, sampleRate, "Keys");
        keyboardSampler.setPadMidiNote(0, 60);
        keyboardSampler.setPadKeyboardMode(0, true);

        const auto blocksAtRoot = blocksUntilSilent(keyboardSampler, 60);
        const auto blocksOctaveUp = blocksUntilSilent(keyboardSampler, 72);
        const auto blocksOctaveDown = blocksUntilSilent(keyboardSampler, 48);

        std::cout << "DIAG keyboard-mode blocks at root/+12/-12: "
                  << blocksAtRoot << "/" << blocksOctaveUp << "/" << blocksOctaveDown << "\n";

        check(blocksAtRoot > 0, "a keyboard-mode pad answers its own root note");
        check(blocksOctaveUp > 0 && blocksOctaveUp < blocksAtRoot,
              "an octave above the root plays back faster (pitched up), finishing sooner");
        check(blocksOctaveDown > blocksAtRoot,
              "an octave below the root plays back slower (pitched down), taking longer");
        // Playback rate scales exactly with the pitch ratio, so these should
        // land close to 2x/0.5x - generous tolerance for the silence-
        // threshold cutoff rather than a precise sample count.
        check(blocksAtRoot > blocksOctaveUp * 1.5,
              "the octave-up timing is in the right ballpark for a 2x speed-up");
        check(blocksOctaveDown > blocksAtRoot * 1.5,
              "the octave-down timing is in the right ballpark for a 0.5x slow-down");

        // Exact match priority: a kit pad sitting on the played note must
        // answer it itself, even when a keyboard-mode pad elsewhere in the
        // same instrument could also have claimed the note.
        const auto makeKitPadOnNote40 = [&] (std::unique_ptr<djr::MidiSamplerProcessor>& target)
        {
            target = std::make_unique<djr::MidiSamplerProcessor>();
            target->setPlayConfigDetails(0, 2, sampleRate, blockSize);
            target->prepareToPlay(sampleRate, blockSize);
            auto kick = djr::StarterKitSamples::makeKick(sampleRate);
            target->loadGeneratedSampleIntoPad(0, kick, sampleRate, "Kick");
            target->setPadMidiNote(0, 40);
        };

        std::unique_ptr<djr::MidiSamplerProcessor> kitOnly;
        makeKitPadOnNote40(kitOnly);
        const auto naturalBlocks = blocksUntilSilent(*kitOnly, 40);
        check(naturalBlocks > 0, "the kit pad alone answers its own note");

        std::unique_ptr<djr::MidiSamplerProcessor> kitPlusKeyboard;
        makeKitPadOnNote40(kitPlusKeyboard);
        auto anotherKick = djr::StarterKitSamples::makeKick(sampleRate);
        kitPlusKeyboard->loadGeneratedSampleIntoPad(1, anotherKick, sampleRate, "Fallback");
        // 12 semitones below the played note - if this pad wrongly answered
        // note 40 instead of the exact-match pad, it would play back at 2x
        // speed and finish in roughly half the blocks.
        kitPlusKeyboard->setPadMidiNote(1, 28);
        kitPlusKeyboard->setPadKeyboardMode(1, true);

        const auto withFallbackPresent = blocksUntilSilent(*kitPlusKeyboard, 40);
        std::cout << "DIAG exact-match priority, natural/withFallbackPresent blocks: "
                  << naturalBlocks << "/" << withFallbackPresent << "\n";
        check(withFallbackPresent >= naturalBlocks - 2 && withFallbackPresent <= naturalBlocks + 2,
              "the exact-match pad still answers its own note, unaffected by a keyboard-mode pad that could also claim it");
    }

    // --- PluginShell: a zero-size editor is given a grace period, not
    // refused outright -----------------------------------------------------
    // A plugin's native GUI can come back from createEditorIfNeeded() as a
    // real, non-null Component that has not yet been given real bounds -
    // some LV2 UIs negotiate their size asynchronously, once their own
    // toolkit has had a chance to realise its window. First cut of this
    // guard rejected a zero-size editor immediately, which is exactly what
    // broke a plugin (AVLdrumkits) that was, on the machine that reported
    // it, actually working - fixing that machine's OpenGL made the crash
    // this guard exists for go away, but the immediate rejection then threw
    // away the now-working editor anyway, because its resize genuinely
    // hadn't arrived by the time the check ran. So: given the benefit of the
    // doubt immediately, swapped for the fallback only if it is still
    // zero-size once editorSizeGracePeriodMs has actually elapsed.
    {
        class ZeroSizeEditor final : public juce::AudioProcessorEditor
        {
        public:
            explicit ZeroSizeEditor(juce::AudioProcessor& p) : juce::AudioProcessorEditor(p) {}
            // Deliberately no setSize() call, ever - this is the genuinely
            // broken shape: a plugin's own failed GUI creation that will
            // never size itself, not just one running late.
        };

        // Resizes itself shortly after construction - the shape a plugin
        // whose UI negotiates its size asynchronously leaves behind on a
        // machine where its GUI actually works.
        class DelayedResizeEditor final : public juce::AudioProcessorEditor
        {
        public:
            explicit DelayedResizeEditor(juce::AudioProcessor& p) : juce::AudioProcessorEditor(p)
            {
                juce::Timer::callAfterDelay(80, [this] { setSize(500, 300); });
            }
        };

        class StubProcessor final : public juce::AudioProcessor
        {
        public:
            explicit StubProcessor(std::function<juce::AudioProcessorEditor*(juce::AudioProcessor&)> makeEditor)
                : juce::AudioProcessor(BusesProperties()), createEditorFn(std::move(makeEditor)) {}

            const juce::String getName() const override { return "Stub"; }
            void prepareToPlay(double, int) override {}
            void releaseResources() override {}
            using juce::AudioProcessor::processBlock;
            void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
            double getTailLengthSeconds() const override { return 0.0; }
            bool acceptsMidi() const override { return false; }
            bool producesMidi() const override { return false; }
            bool hasEditor() const override { return true; }
            juce::AudioProcessorEditor* createEditor() override { return createEditorFn(*this); }
            int getNumPrograms() override { return 1; }
            int getCurrentProgram() override { return 0; }
            void setCurrentProgram(int) override {}
            const juce::String getProgramName(int) override { return {}; }
            void changeProgramName(int, const juce::String&) override {}
            void getStateInformation(juce::MemoryBlock&) override {}
            void setStateInformation(const void*, int) override {}

        private:
            std::function<juce::AudioProcessorEditor*(juce::AudioProcessor&)> createEditorFn;
        };

        StubProcessor brokenProcessor([] (juce::AudioProcessor& p) -> juce::AudioProcessorEditor*
                                      { return new ZeroSizeEditor(p); });
        djr::PluginShell brokenShell(&brokenProcessor, nullptr);

        const auto immediateBounds = brokenShell.getPreferredBounds();
        std::cout << "DIAG PluginShell bounds immediately after a zero-size editor: "
                  << immediateBounds.getWidth() << "x" << immediateBounds.getHeight() << "\n";
        check(immediateBounds.getWidth() == 640,
              "a zero-size editor is embedded as-is immediately, given the benefit of the doubt");

        // Past the grace period, with no resize ever arriving.
        juce::MessageManager::getInstance()->runDispatchLoopUntil(
            djr::PluginShell::editorSizeGracePeriodMs + 300);

        const auto brokenBounds = brokenShell.getPreferredBounds();
        std::cout << "DIAG PluginShell bounds once the grace period elapsed: "
                  << brokenBounds.getWidth() << "x" << brokenBounds.getHeight() << "\n";
        check(brokenBounds.getWidth() != 640,
              "an editor still zero-size once its grace period elapses is swapped for the fallback");

        StubProcessor delayedProcessor([] (juce::AudioProcessor& p) -> juce::AudioProcessorEditor*
                                       { return new DelayedResizeEditor(p); });
        djr::PluginShell delayedShell(&delayedProcessor, nullptr);

        // The stub's own resize (80ms) has time to land, comfortably inside
        // the grace period (2000ms) - nowhere near long enough to swap it.
        juce::MessageManager::getInstance()->runDispatchLoopUntil(300);

        const auto delayedBounds = delayedShell.getPreferredBounds();
        std::cout << "DIAG PluginShell bounds after an in-time delayed resize: "
                  << delayedBounds.getWidth() << "x" << delayedBounds.getHeight() << "\n";
        check(delayedBounds.getWidth() == 500,
              "an editor that resizes itself within the grace period keeps its own editor, not the fallback");
    }

    // --- PluginShell: a plugin with no editor and no parameters gets a -----
    // notice explaining why - Carla's own LV2 plugins (Carla-Rack, etc.) get
    // a specific, actionable one pointing at External Apps instead of the
    // generic "nothing to show" every other such plugin gets. See
    // isCarlaPlugin() and buildFallbackEditor() in PluginWindow.cpp - the
    // field report that prompted this was a user hitting exactly the
    // generic message after loading Carla as an insert plugin.
    {
        class StubNoEditorInstance final : public juce::AudioPluginInstance
        {
        public:
            explicit StubNoEditorInstance(juce::String uri)
                : juce::AudioPluginInstance(BusesProperties()), identifier(std::move(uri)) {}

            const juce::String getName() const override { return "Stub"; }
            void fillInPluginDescription(juce::PluginDescription& description) const override
            {
                description.pluginFormatName = "LV2";
                description.fileOrIdentifier = identifier;
            }
            void prepareToPlay(double, int) override {}
            void releaseResources() override {}
            using juce::AudioProcessor::processBlock;
            void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
            double getTailLengthSeconds() const override { return 0.0; }
            bool acceptsMidi() const override { return false; }
            bool producesMidi() const override { return false; }
            bool hasEditor() const override { return false; }
            juce::AudioProcessorEditor* createEditor() override { return nullptr; }
            int getNumPrograms() override { return 1; }
            int getCurrentProgram() override { return 0; }
            void setCurrentProgram(int) override {}
            const juce::String getProgramName(int) override { return {}; }
            void changeProgramName(int, const juce::String&) override {}
            void getStateInformation(juce::MemoryBlock&) override {}
            void setStateInformation(const void*, int) override {}

        private:
            juce::String identifier;
        };

        StubNoEditorInstance carlaInstance("http://kxstudio.sf.net/carla/plugins/carlarack");
        djr::PluginShell carlaShell(&carlaInstance, nullptr);

        const auto carlaText = carlaShell.getFallbackNoticeText();
        std::cout << "DIAG Carla fallback notice: " << carlaText << "\n";
        check(carlaText.containsIgnoreCase("External Apps"),
              "Carla's own LV2 plugins get a notice pointing at External Apps, not the generic one");

        StubNoEditorInstance otherInstance("http://example.invalid/some-other-plugin");
        djr::PluginShell otherShell(&otherInstance, nullptr);

        const auto otherText = otherShell.getFallbackNoticeText();
        std::cout << "DIAG non-Carla fallback notice: " << otherText << "\n";
        check(! otherText.containsIgnoreCase("External Apps"),
              "a different plugin with no editor and no parameters still gets the generic notice");
        check(otherText.isNotEmpty(), "the generic notice is not itself empty");
    }


    // --- ParameterPanel: what a plugin without a GUI gets -------------------
    {
        class StubParamProcessor final : public juce::AudioProcessor
        {
        public:
            StubParamProcessor() : juce::AudioProcessor(BusesProperties())
            {
                addParameter(level = new juce::AudioParameterFloat({ "level", 1 }, "Level", 0.0f, 1.0f, 0.25f));
                addParameter(detune = new juce::AudioParameterFloat({ "detune", 1 }, "Detune", -12.0f, 12.0f, 0.0f));
                addParameter(voices = new juce::AudioParameterInt({ "voices", 1 }, "Voices", 1, 5, 2));
                addParameter(mono = new juce::AudioParameterBool({ "mono", 1 }, "Mono", false));
                addParameter(hidden = new juce::AudioParameterFloat({ "hidden", 1 }, "Hidden",
                    juce::NormalisableRange<float>(0.0f, 1.0f), 0.5f,
                    juce::AudioParameterFloatAttributes().withAutomatable(false)));

                auto group = std::make_unique<juce::AudioProcessorParameterGroup>("osc", "Oscillator", "|");
                group->addChild(std::unique_ptr<juce::AudioParameterChoice>(
                    shape = new juce::AudioParameterChoice({ "shape", 1 }, "Shape", { "Sine", "Saw", "Square" }, 1)));
                addParameterGroup(std::move(group));
            }

            const juce::String getName() const override { return "StubParams"; }
            void prepareToPlay(double, int) override {}
            void releaseResources() override {}
            using juce::AudioProcessor::processBlock;
            void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
            double getTailLengthSeconds() const override { return 0.0; }
            bool acceptsMidi() const override { return false; }
            bool producesMidi() const override { return false; }
            bool hasEditor() const override { return false; }
            juce::AudioProcessorEditor* createEditor() override { return nullptr; }
            int getNumPrograms() override { return 1; }
            int getCurrentProgram() override { return 0; }
            void setCurrentProgram(int) override {}
            const juce::String getProgramName(int) override { return {}; }
            void changeProgramName(int, const juce::String&) override {}
            void getStateInformation(juce::MemoryBlock&) override {}
            void setStateInformation(const void*, int) override {}

            juce::AudioParameterFloat* level = nullptr;
            juce::AudioParameterFloat* detune = nullptr;
            juce::AudioParameterInt* voices = nullptr;
            juce::AudioParameterBool* mono = nullptr;
            juce::AudioParameterFloat* hidden = nullptr;
            juce::AudioParameterChoice* shape = nullptr;
        };

        const auto controlsIn = [] (juce::Component& root)
        {
            std::vector<juce::Component*> found;
            std::function<void(juce::Component&)> walk = [&] (juce::Component& parent)
            {
                for (auto* child : parent.getChildren())
                {
                    if (dynamic_cast<juce::Slider*>(child) != nullptr || dynamic_cast<djr::SwitchButton*>(child) != nullptr
                        || dynamic_cast<juce::ComboBox*>(child) != nullptr)
                        found.push_back(child);
                    else
                        walk(*child);
                }
            };
            walk(root);
            return found;
        };

        StubParamProcessor processor;
        using Kind = djr::ParameterPanel::ControlKind;

        check(djr::ParameterPanel::controlKindFor(*processor.level) == Kind::knob, "parameter panel: a range gets a knob");
        check(djr::ParameterPanel::controlKindFor(*processor.mono) == Kind::toggle, "parameter panel: an on/off gets a switch");
        check(djr::ParameterPanel::controlKindFor(*processor.shape) == Kind::choice, "parameter panel: named choices get a list");
        check(djr::ParameterPanel::isBipolar(*processor.detune), "parameter panel: -12 to 12 fills from the middle");
        check(! djr::ParameterPanel::isBipolar(*processor.level), "parameter panel: 0 to 1 fills from the left");
        check(djr::ParameterPanel::columnsFor(12, 500) == 5 && djr::ParameterPanel::columnsFor(3, 500) == 3
                  && djr::ParameterPanel::columnsFor(0, 0) == 1,
              "parameter panel: as many columns as fit, never none and never more than there are controls");

        djr::ParameterPanel panel(processor);
        check(panel.getNumControls() == 5, "parameter panel: every automatable parameter has a control, in or out of a group");

        const auto controls = controlsIn(panel);
        auto* levelKnob = controls.size() == 5 ? dynamic_cast<juce::Slider*>(controls[0]) : nullptr;
        auto* voicesKnob = controls.size() == 5 ? dynamic_cast<juce::Slider*>(controls[2]) : nullptr;
        auto* monoSwitch = controls.size() == 5 ? dynamic_cast<djr::SwitchButton*>(controls[3]) : nullptr;
        auto* shapeBox = controls.size() == 5 ? dynamic_cast<juce::ComboBox*>(controls[4]) : nullptr;
        check(levelKnob != nullptr && voicesKnob != nullptr && monoSwitch != nullptr && shapeBox != nullptr,
              "parameter panel: each control is the kind its parameter asks for");

        if (levelKnob != nullptr && voicesKnob != nullptr && monoSwitch != nullptr && shapeBox != nullptr)
        {
            check(std::abs(levelKnob->getValue() - 0.25) < 1.0e-5 && shapeBox->getText() == "Saw",
                  "parameter panel: the controls come up at the plugin's values");

            levelKnob->setValue(0.8, juce::sendNotificationSync);
            check(std::abs(processor.level->get() - 0.8f) < 1.0e-5f, "parameter panel: turning a knob sets the parameter");

            voicesKnob->setValue(0.6, juce::sendNotificationSync);
            check(std::abs(voicesKnob->getValue() - 0.5) < 1.0e-5 && processor.voices->get() == 3,
                  "parameter panel: a stepped knob lands on whole steps");

            monoSwitch->setToggleState(true, juce::dontSendNotification);
            monoSwitch->onClick();
            check(processor.mono->get(), "parameter panel: the switch sets its parameter");

            shapeBox->setSelectedItemIndex(2, juce::sendNotificationSync);
            check(processor.shape->getIndex() == 2, "parameter panel: the list sets its parameter");

            processor.level->setValueNotifyingHost(0.1f);
            processor.shape->setValueNotifyingHost(0.0f);
            processor.mono->setValueNotifyingHost(0.0f);
            panel.refreshAll();
            check(std::abs(levelKnob->getValue() - 0.1) < 1.0e-5 && shapeBox->getText() == "Sine"
                      && ! monoSwitch->getToggleState(),
                  "parameter panel: the controls follow the plugin");
        }

        // Every control stays inside the panel at whatever width it is given.
        auto allInside = true;

        for (const auto width : { 360, 500, 900, 1600 })
        {
            panel.setSize(width, 400);

            for (auto* control : controlsIn(panel))
                allInside = allInside && panel.getLocalBounds().withHeight(100000)
                                             .contains(panel.getLocalArea(control, control->getLocalBounds()));
        }

        check(allInside, "parameter panel: no control is laid out past the panel's edge, narrow or wide");

        djr::PluginShell shell(&processor, nullptr);
        const auto preferred = shell.getPreferredBounds();
        shell.setSize(460, 240);
        check(shell.getPreferredBounds() == preferred && shell.getMinimumBounds().getHeight() <= 240,
              "parameter panel: shrinking the window neither moves its preferred size nor is refused");
        shell.setSize(1400, 900);
        check(shell.getPreferredBounds() == preferred, "parameter panel: growing the window leaves its preferred size alone");
    }

    // --- DJR Drums: the engine ---------------------------------------------
    {
        namespace dr = djr::drums;
        constexpr double rate = 48000.0;

        struct Hit { int at; int note; float velocity; juce::uint8 controller = 0; };

        // Rendered block by block, as a host would, with each hit on its own sample.
        const auto render = [&] (dr::DrumEngine& engine, const dr::Settings& settings, std::vector<Hit> hits, int length)
        {
            juce::AudioBuffer<float> out(2, length);
            out.clear();
            juce::AudioBuffer<float> block(2, 512);

            for (int start = 0; start < length; start += 512)
            {
                const auto size = juce::jmin(512, length - start);
                juce::AudioBuffer<float> view(block.getArrayOfWritePointers(), 2, size);
                juce::MidiBuffer midi;

                for (const auto& hit : hits)
                    if (hit.at >= start && hit.at < start + size)
                        midi.addEvent(hit.controller != 0 ? juce::MidiMessage::controllerEvent(10, hit.controller, 0)
                                                          : juce::MidiMessage::noteOn(10, hit.note, hit.velocity),
                                      hit.at - start);

                engine.process(view, midi, settings);

                for (int channel = 0; channel < 2; ++channel)
                    out.copyFrom(channel, start, view, channel, 0, size);
            }

            return out;
        };

        const auto peak = [] (const juce::AudioBuffer<float>& buffer, int channel = -1, int from = 0, int to = -1)
        {
            to = to < 0 ? buffer.getNumSamples() : to;
            float result = 0.0f;

            for (int c = 0; c < buffer.getNumChannels(); ++c)
                if (channel < 0 || c == channel)
                    result = juce::jmax(result, buffer.getMagnitude(c, from, to - from));

            return result;
        };

        const auto rms = [] (const juce::AudioBuffer<float>& buffer, double from, double to)
        {
            const auto a = static_cast<int>(from * rate), b = static_cast<int>(to * rate);
            return buffer.getRMSLevel(0, a, b - a);
        };

        const auto fresh = [&] { dr::DrumEngine engine; engine.prepare(rate); return engine; };
        const dr::Settings defaults;

        bool everyVoiceSounds = true, everyVoiceInRange = true;
        juce::String quiet;

        for (int voice = 0; voice < dr::numVoices; ++voice)
        {
            auto engine = fresh();
            const auto out = render(engine, defaults, { { 0, dr::noteForVoice(voice), 1.0f } }, 48000);
            const auto loudest = peak(out);
            everyVoiceSounds = everyVoiceSounds && loudest > 0.05f;
            everyVoiceInRange = everyVoiceInRange && std::isfinite(loudest) && loudest < 1.6f;

            if (loudest <= 0.05f)
                quiet << dr::voiceName(voice) << " ";
        }

        check(everyVoiceSounds, "drums: every pad sounds on its own General MIDI note " + quiet);
        check(everyVoiceInRange, "drums: and none of them is out of range at full strength");
        check(dr::voiceForNote(36) == dr::kick && dr::voiceForNote(38) == dr::snare && dr::voiceForNote(42) == dr::closedHat
                  && dr::voiceForNote(46) == dr::openHat && dr::voiceForNote(49) == dr::crash,
              "drums: kick, snare and hats sit where General MIDI puts them");

        {
            auto engine = fresh();
            check(peak(render(engine, defaults, { { 0, 60, 1.0f } }, 4800)) == 0.0f, "drums: a note outside the kit is silent");
        }

        {
            auto engine = fresh();
            const auto out = render(engine, defaults, { { 812, dr::noteForVoice(dr::kick), 1.0f } }, 2048);
            int first = -1;

            for (int i = 0; i < out.getNumSamples() && first < 0; ++i)
                if (std::abs(out.getSample(0, i)) > 1.0e-7f)
                    first = i;

            check(first == 812, "drums: a hit lands on its own sample, not on its block's start (got " + juce::String(first) + ")");
        }

        {
            auto loud = fresh(), soft = fresh();
            const auto snare = dr::noteForVoice(dr::snare);
            const auto full = peak(render(loud, defaults, { { 0, snare, 1.0f } }, 9600));
            const auto gentle = peak(render(soft, defaults, { { 0, snare, 0.3f } }, 9600));
            check(gentle < full * 0.5f && gentle > 0.0f, "drums: a softer hit is quieter");

            auto flat = defaults;
            flat.velocitySensitivity = 0.0f;
            auto a = fresh(), b = fresh();
            check(std::abs(peak(render(a, flat, { { 0, snare, 1.0f } }, 9600)) - peak(render(b, flat, { { 0, snare, 0.3f } }, 9600))) < 1.0e-4f,
                  "drums: with no velocity sensitivity every hit is as loud");
        }

        {
            const auto open = dr::noteForVoice(dr::openHat), closed = dr::noteForVoice(dr::closedHat);
            auto alone = fresh(), choked = fresh();
            const auto ringing = rms(render(alone, defaults, { { 0, open, 1.0f } }, 24000), 0.3, 0.45);
            const auto stopped = rms(render(choked, defaults, { { 0, open, 1.0f }, { 4800, closed, 1.0f } }, 24000), 0.3, 0.45);
            check(ringing > 0.01f && stopped < ringing * 0.05f, "drums: a closed hat stops the open one");
        }

        {
            const auto snare = dr::noteForVoice(dr::snare);
            auto shortSettings = defaults, longSettings = defaults;
            shortSettings.pads[dr::snare].decay = 0.5f;
            longSettings.pads[dr::snare].decay = 2.0f;
            auto a = fresh(), b = fresh();
            check(rms(render(b, longSettings, { { 0, snare, 1.0f } }, 24000), 0.2, 0.4)
                      > 4.0f * rms(render(a, shortSettings, { { 0, snare, 1.0f } }, 24000), 0.2, 0.4),
                  "drums: a longer decay rings longer");
        }

        {
            const auto crossings = [&] (const juce::AudioBuffer<float>& buffer)
            {
                int count = 0;

                for (int i = static_cast<int>(0.15 * rate); i < static_cast<int>(0.3 * rate); ++i)
                    count += (buffer.getSample(0, i - 1) < 0.0f) != (buffer.getSample(0, i) < 0.0f) ? 1 : 0;

                return count;
            };

            auto up = defaults;
            up.pads[dr::kick].tune = 12.0f;
            auto a = fresh(), b = fresh();
            const auto plain = crossings(render(a, defaults, { { 0, 36, 1.0f } }, 24000));
            const auto raised = crossings(render(b, up, { { 0, 36, 1.0f } }, 24000));
            check(raised > plain * 1.8f && raised < plain * 2.2f, "drums: tuning a pad up an octave doubles its pitch ("
                  + juce::String(plain) + " -> " + juce::String(raised) + ")");
        }

        {
            auto left = defaults, off = defaults;
            left.pads[dr::clap].pan = -1.0f;
            off.pads[dr::clap].levelDb = -40.0f;
            const auto clap = dr::noteForVoice(dr::clap);
            auto a = fresh(), b = fresh(), c = fresh();
            const auto panned = render(a, left, { { 0, clap, 1.0f } }, 9600);
            const auto centred = render(b, defaults, { { 0, clap, 1.0f } }, 9600);
            check(peak(panned, 1) < peak(panned, 0) * 0.01f, "drums: a pad panned hard left is only on the left");
            check(std::abs(peak(centred, 0) - peak(centred, 1)) < 1.0e-5f, "drums: a centred pad is even on both sides");
            check(peak(render(c, off, { { 0, clap, 1.0f } }, 9600)) == 0.0f, "drums: a pad turned all the way down is silent");
        }

        {
            std::vector<Hit> pattern;

            for (int step = 0; step < 32; ++step)
                pattern.push_back({ step * 3000, dr::noteForVoice(step % dr::numVoices), 0.5f + 0.5f * static_cast<float>(step % 3) / 2.0f });

            auto a = fresh(), b = fresh();
            const auto first = render(a, defaults, pattern, 96000);
            b.reset();
            const auto second = render(b, defaults, pattern, 96000);
            bool same = true;

            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < first.getNumSamples() && same; ++i)
                    same = first.getSample(c, i) == second.getSample(c, i);

            check(same, "drums: the same pattern renders the same, noise and all");
        }

        {
            auto engine = fresh();
            const auto out = render(engine, defaults, { { 0, dr::noteForVoice(dr::crash), 1.0f }, { 4800, 0, 0.0f, 120 } }, 9600);
            check(peak(out, -1, 4800 + 480) == 0.0f && engine.getNumActiveVoices() == 0,
                  "drums: all-sound-off silences a ringing cymbal within ten milliseconds");
        }

        {
            auto engine = fresh();
            std::vector<Hit> roll;

            for (int i = 0; i < 200; ++i)
                roll.push_back({ i * 120, dr::noteForVoice(i % 2 == 0 ? dr::crash : dr::ride), 1.0f });

            const auto out = render(engine, defaults, roll, 48000);
            check(engine.getNumActiveVoices() <= dr::DrumEngine::maxVoices && peak(out) < 2.0f,
                  "drums: a fast roll does not pile voices up or blow up");
        }

        {
            // What a busy pattern costs: four bars of every pad on sixteenths.
            auto engine = fresh();
            std::vector<Hit> busy;

            for (int step = 0; step < 64; ++step)
                for (int voice = 0; voice < dr::numVoices; voice += 2)
                    busy.push_back({ step * 6000, dr::noteForVoice(voice + (step % 2)), 0.8f });

            const auto started = juce::Time::getMillisecondCounterHiRes();
            render(engine, defaults, busy, 64 * 6000);
            const auto took = juce::Time::getMillisecondCounterHiRes() - started;
            std::cout << "DIAG drums: 8 s of a busy pattern rendered in " << took << " ms\n";
            check(took < 8000.0 * 0.25, "drums: a busy pattern takes well under a quarter of real time");
        }
    }

    // --- DJR Drums: the plugin ---------------------------------------------
    {
        djr::DrumsProcessor drums;
        check(drums.getParameters().size() == djr::DrumsProcessor::numParams && djr::DrumsProcessor::numParams == 13 * 5 + 2 + 10 * 4 + 1 + 13,
              "drums plugin: five knobs for each of thirteen pads, the kit's two, four per mixer strip and the master's mute");

    {
        // What a new project puts on its tracks: the kit on Drums, and only there.
        djr::Mixer fresh;
        int starters = 0;
        bool onMidi = true;

        for (int i = 0; i < fresh.getNumTracks(); ++i)
            if (auto* track = fresh.getTrack(i); track != nullptr && djr::DrumsProcessor::isStarterFor(track->getName()))
            {
                ++starters;
                onMidi = onMidi && track->getKind() == djr::TrackKind::midi;
            }

        check(starters == 1 && onMidi, "drums plugin: a new project's own Drums track is the one that starts with the kit");
        check(djr::DrumsProcessor::isStarterFor("drums ") && ! djr::DrumsProcessor::isStarterFor("Bass")
                  && ! djr::DrumsProcessor::isStarterFor("Drums 2") && ! djr::DrumsProcessor::isStarterFor("MIDI 4"),
              "drums plugin: other MIDI tracks keep the sampler and its starter sound");
    }

        juce::StringArray ids;

        for (int i = 0; i < djr::DrumsProcessor::numParams; ++i)
            ids.addIfNotAlreadyThere(djr::DrumsProcessor::paramId(i));

        check(ids.size() == djr::DrumsProcessor::numParams && ! ids.contains({}), "drums plugin: every parameter has an id of its own");
        check(djr::DrumsProcessor::paramId(djr::DrumsProcessor::paramIndex(djr::drums::kick, djr::DrumsProcessor::tune)) == "kick_tune",
              "drums plugin: ids read the way a project stores them");

        auto& tuneKnob = drums.getParam(djr::DrumsProcessor::paramIndex(djr::drums::snare, djr::DrumsProcessor::tune));
        auto& panKnob = drums.getParam(djr::DrumsProcessor::paramIndex(djr::drums::ride, djr::DrumsProcessor::pan));
        tuneKnob.setValueNotifyingHost(tuneKnob.convertTo0to1(-5.0f));
        panKnob.setValueNotifyingHost(panKnob.convertTo0to1(0.4f));
        check(std::abs(drums.getSettings().pads[djr::drums::snare].tune + 5.0f) < 0.06f, "drums plugin: a knob reaches the engine's settings");

        juce::MemoryBlock saved;
        drums.getStateInformation(saved);
        djr::DrumsProcessor reopened;
        reopened.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        check(std::abs(reopened.getSettings().pads[djr::drums::snare].tune + 5.0f) < 0.06f
                  && std::abs(reopened.getSettings().pads[djr::drums::ride].pan - 0.4f) < 0.011f
                  && std::abs(reopened.getSettings().pads[djr::drums::kick].decay - 1.0f) < 0.011f,
              "drums plugin: its state saves and opens again");

        juce::XmlElement partial("DJRDrums");
        partial.setAttribute("snare_tune", 3.0);
        partial.setAttribute("from_the_future", 1.0);
        juce::MemoryBlock partialData;
        juce::AudioProcessor::copyXmlToBinary(partial, partialData);
        reopened.setStateInformation(partialData.getData(), static_cast<int>(partialData.getSize()));
        check(std::abs(reopened.getSettings().pads[djr::drums::snare].tune - 3.0f) < 0.06f
                  && std::abs(reopened.getSettings().pads[djr::drums::ride].pan) < 0.011f,
              "drums plugin: a state missing knobs gives them their defaults, and unknown ones are skipped");

        const auto description = djr::DrumsProcessor::getDescription();
        check(djr::DrumsProcessor::matches(description) && description.isInstrument && description.pluginFormatName == "DJR"
                  && ! djr::SynthProcessor::matches(description) && description.uniqueId != djr::SynthProcessor::getDescription().uniqueId,
              "drums plugin: it describes itself as its own built-in instrument");

        drums.prepareToPlay(48000.0, 512);
        juce::AudioBuffer<float> out(2, 512);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(10, 36, 1.0f), 0);
        drums.processBlock(out, midi);
        check(out.getMagnitude(0, 0, 512) > 0.05f, "drums plugin: a kick note plays through the plugin");
    }

    // --- DJR Drums: kits -----------------------------------------------------
    {
        namespace dr = djr::drums;
        const auto& factory = dr::getFactoryKits();
        juce::StringArray names;

        for (const auto& kit : factory)
            names.add(kit.name);

        check(names == juce::StringArray({ "Standard", "Acoustic-ish", "Lo-fi / Hip-hop", "Electronic / House" }),
              "drum kits: four factory kits, the plain one first");

        djr::DrumsProcessor drums;
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr_drum_kits_test");
        folder.deleteRecursively();
        drums.setKitFolder(folder);

        check(drums.getCurrentKit() == 0 && drums.getKitName() == "Standard" && ! drums.isKitModified(),
              "drum kits: a fresh instance starts on the plain kit, unchanged");

        bool everyKitFits = true;

        for (int i = 0; i < static_cast<int>(factory.size()); ++i)
        {
            drums.loadKit(i);
            const auto loaded = drums.getSettings();
            const auto& wanted = factory[static_cast<size_t>(i)].settings;

            for (size_t v = 0; v < loaded.pads.size(); ++v)
                everyKitFits = everyKitFits && std::abs(loaded.pads[v].tune - wanted.pads[v].tune) < 0.06f
                            && std::abs(loaded.pads[v].decay - wanted.pads[v].decay) < 0.011f
                            && std::abs(loaded.pads[v].levelDb - wanted.pads[v].levelDb) < 0.06f
                            && std::abs(loaded.pads[v].pan - wanted.pads[v].pan) < 0.011f;

            everyKitFits = everyKitFits && ! drums.isKitModified() && drums.getCurrentKit() == i;
        }

        check(everyKitFits, "drum kits: every factory kit loads as written, within the knobs' ranges");

        drums.loadKit(1);
        auto& decayKnob = drums.getParam(djr::DrumsProcessor::paramIndex(dr::snare, djr::DrumsProcessor::decay));
        decayKnob.setValueNotifyingHost(decayKnob.convertTo0to1(3.0f));
        check(drums.isKitModified(), "drum kits: moving a knob marks the kit as changed");

        drums.stepKit(1);
        check(drums.getCurrentKit() == 2 && ! drums.isKitModified(), "drum kits: the arrow loads the next kit");
        drums.stepKit(-3);
        check(drums.getCurrentKit() == static_cast<int>(drums.getKits().size()) - 1, "drum kits: and goes round the ends");

        // The kits sound like what they are called: lo-fi darker than electronic.
        const auto brightness = [&] (int kit)
        {
            djr::DrumsProcessor player;
            player.setKitFolder(folder);
            player.loadKit(kit);
            player.prepareToPlay(48000.0, 512);
            juce::AudioBuffer<float> out(2, 512);
            double high = 0.0, all = 0.0;

            for (int block = 0; block < 40; ++block)
            {
                juce::MidiBuffer midi;

                if (block == 0)
                {
                    midi.addEvent(juce::MidiMessage::noteOn(10, 38, 1.0f), 0);
                    midi.addEvent(juce::MidiMessage::noteOn(10, 42, 1.0f), 0);
                }

                player.processBlock(out, midi);
                const auto* x = out.getReadPointer(0);

                for (int i = 1; i < 512; ++i)
                {
                    high += static_cast<double>((x[i] - x[i - 1]) * (x[i] - x[i - 1]));
                    all += static_cast<double>(x[i] * x[i]);
                }
            }

            return high / juce::jmax(1.0e-12, all);
        };

        const auto lofi = brightness(2), electronic = brightness(3);
        check(lofi < electronic * 0.8, "drum kits: the lo-fi kit is darker than the electronic one ("
              + juce::String(lofi, 3) + " < " + juce::String(electronic, 3) + ")");

        drums.loadKit(2);
        decayKnob.setValueNotifyingHost(decayKnob.convertTo0to1(2.5f));
        check(drums.saveKit("  My Kit  ") && drums.getKitName() == "My Kit" && ! drums.isKitModified()
                  && folder.getChildFile("My Kit.djrkit").existsAsFile(),
              "drum kits: the knobs save as a kit of the user's own");
        check(drums.getKits().size() == factory.size() + 1 && ! drums.getKits().back().isFactory()
                  && drums.getCurrentKit() == static_cast<int>(factory.size()),
              "drum kits: it is listed after the factory kits and is the one loaded");

        djr::DrumsProcessor other;
        other.setKitFolder(folder);
        other.loadKit(static_cast<int>(factory.size()));
        check(std::abs(other.getSettings().pads[dr::snare].decay - 2.5f) < 0.011f, "drum kits: another instance loads the saved kit");

        drums.loadKit(0);
        check(! drums.saveKit("my kit") && ! drums.saveKit("   "), "drum kits: another kit's name, or none, is refused");
        drums.loadKit(static_cast<int>(factory.size()));
        check(drums.saveKit("My Kit"), "drum kits: saving the loaded kit again updates it");

        drums.loadKit(2);
        juce::MemoryBlock saved;
        drums.getStateInformation(saved);
        djr::DrumsProcessor reopened;
        reopened.setKitFolder(folder);
        reopened.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        check(reopened.getKitName() == "Lo-fi / Hip-hop" && reopened.getCurrentKit() == 2 && ! reopened.isKitModified(),
              "drum kits: a project remembers its kit, unchanged");

        check(! drums.deleteKit(0) && drums.deleteKit(static_cast<int>(factory.size()))
                  && drums.getKits().size() == factory.size() && ! folder.getChildFile("My Kit.djrkit").existsAsFile(),
              "drum kits: the user's kit can be deleted, a factory one cannot");

        auto custom = dr::getFactoryKits()[3].settings;
        custom.pads[dr::ride].tune = 4.5f;
        const auto back = dr::settingsFromXml(*dr::settingsToXml(custom));
        check(std::abs(back.pads[dr::ride].tune - 4.5f) < 1.0e-5f && std::abs(back.velocitySensitivity - custom.velocitySensitivity) < 1.0e-5f,
              "drum kits: a kit reads back as it was written");

        folder.deleteRecursively();
    }

    // --- DJR Drums: a sample on a pad ----------------------------------------
    {
        namespace dr = djr::drums;
        constexpr double rate = 48000.0;
        // A tenth of a second of a 1 kHz tone at half scale: easy to tell
        // from any of the synthesis, and to measure.
        dr::Sample tone;
        tone.sampleRate = rate;
        tone.audio.setSize(1, 4800);

        for (int i = 0; i < 4800; ++i)
            tone.audio.setSample(0, i, 0.5f * std::sin(juce::MathConstants<float>::twoPi * 1000.0f * static_cast<float>(i) / static_cast<float>(rate)));

        const auto renderWith = [&] (const dr::Settings& settings, int length = 9600)
        {
            dr::DrumEngine engine;
            engine.prepare(rate);
            juce::AudioBuffer<float> out(2, length);
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(10, dr::noteForVoice(dr::kick), 1.0f), 0);
            engine.process(out, midi, settings);
            return out;
        };
        const auto peakIn = [] (const juce::AudioBuffer<float>& b, int from, int to) { return b.getMagnitude(0, from, to - from); };

        dr::Settings synthOnly;
        dr::Settings sampled;
        sampled.samples[dr::kick] = &tone;
        const auto sample = renderWith(sampled);

        check(std::abs(peakIn(sample, 0, 4700) - 0.5f) < 0.02f && peakIn(sample, 4900, 9600) == 0.0f,
              "drums sample: with Mix at full the pad plays its sample as recorded, and stops at its end");

        auto noMix = sampled;
        noMix.pads[dr::kick].blend = 0.0f;
        const auto synth = renderWith(synthOnly);
        auto sameAsSynth = true;

        for (int i = 0; i < 9600; ++i)
            sameAsSynth = sameAsSynth && renderWith(noMix).getSample(0, i) == synth.getSample(0, i);

        check(sameAsSynth, "drums sample: with Mix at none it is the synthesis alone, sample or not");

        auto half = sampled;
        half.pads[dr::kick].blend = 0.5f;
        const auto both = renderWith(half);
        float worst = 0.0f;

        for (int i = 0; i < 9600; ++i)
            worst = juce::jmax(worst, std::abs(both.getSample(0, i) - 0.5f * (synth.getSample(0, i) + sample.getSample(0, i))));

        check(worst < 1.0e-4f, "drums sample: Mix between plays the two together, each by its share");

        auto upAnOctave = sampled;
        upAnOctave.pads[dr::kick].tune = 12.0f;
        const auto fast = renderWith(upAnOctave);
        check(peakIn(fast, 0, 2300) > 0.4f && peakIn(fast, 2500, 9600) == 0.0f, "drums sample: Tune plays it faster, an octave twice as fast");

        auto shorter = sampled;
        shorter.pads[dr::kick].decay = 0.25f;
        check(peakIn(renderWith(shorter), 3600, 4700) < 0.5f * peakIn(sample, 3600, 4700),
              "drums sample: Decay turned down fades the sample out sooner");

        auto darker = sampled;
        darker.pads[dr::kick].tone = 0.0f;
        check(peakIn(renderWith(darker), 1000, 4700) < 0.6f * peakIn(sample, 1000, 4700),
              "drums sample: Tone turned down darkens it - a 1 kHz tone comes through quieter");

        dr::Settings none;
        none.samples[dr::kick] = &tone;
        none.channels[dr::kickChannel].mute = true;
        check(renderWith(none).getMagnitude(0, 9600) == 0.0f, "drums sample: it goes through its drum's mixer strip like the synthesis");

        dr::DrumEngine dropping;
        dropping.prepare(rate);
        juce::AudioBuffer<float> first(2, 480), rest(2, 4000);
        juce::MidiBuffer hit, nothing;
        hit.addEvent(juce::MidiMessage::noteOn(10, dr::noteForVoice(dr::kick), 1.0f), 0);
        auto onlySample = sampled;
        dropping.process(first, hit, onlySample);
        dropping.dropSample(&tone);
        onlySample.samples[dr::kick] = nullptr;
        dropping.process(rest, nothing, onlySample);
        check(first.getMagnitude(0, 480) > 0.3f && rest.getMagnitude(0, 4000) == 0.0f,
              "drums sample: a sample let go stops at once, so it can be freed");
    }

    // --- DJR Drums: samples in the plugin and its kits ----------------------
    {
        namespace dr = djr::drums;
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr_drums_sample_test");
        folder.deleteRecursively();
        folder.createDirectory();

        const auto writeWav = [] (const juce::File& file, int channels, int length)
        {
            juce::AudioBuffer<float> audio(channels, length);

            for (int c = 0; c < channels; ++c)
                for (int i = 0; i < length; ++i)
                    audio.setSample(c, i, 0.3f * std::sin(0.05f * static_cast<float>(i)));

            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream(file.createOutputStream().release());
            std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.get(), 44100.0, static_cast<unsigned int>(channels), 24, {}, 0));

            if (writer == nullptr)
                return false;

            stream.release();
            return writer->writeFromAudioSampleBuffer(audio, 0, length);
        };

        const auto kickFile = folder.getChildFile("my kick.wav");
        const auto crashFile = folder.getChildFile("crash.wav");
        const auto notAudio = folder.getChildFile("notes.txt");
        notAudio.replaceWithText("not a sound");
        check(writeWav(kickFile, 1, 4410) && writeWav(crashFile, 2, 88200), "drums samples: test files written");

        juce::String error;
        auto stereo = dr::readSampleFile(crashFile, error);
        check(stereo != nullptr && stereo->audio.getNumChannels() == 2 && stereo->audio.getNumSamples() == 88200 && stereo->sampleRate == 44100.0,
              "drums samples: a stereo file is read as it is");
        check(dr::readSampleFile(notAudio, error) == nullptr && error.isNotEmpty()
                  && dr::readSampleFile(folder.getChildFile("gone.wav"), error) == nullptr && error.isNotEmpty(),
              "drums samples: a file that is not audio, or not there, is refused with a reason");

        djr::DrumsProcessor drums;
        drums.setKitFolder(folder);
        drums.prepareToPlay(44100.0, 512);
        check(! drums.hasSample(dr::kick) && drums.getParam(djr::DrumsProcessor::blendParam(dr::kick)).get() < 0.001f
                  && drums.getSettings().pads[dr::kick].blend > 0.999f
                  && djr::DrumsProcessor::paramId(djr::DrumsProcessor::blendParam(dr::crash2)) == "crash2_synth",
              "drums samples: no pad has one to start with; each has a Mix knob, at 0 - the sample alone - by default");

        {
            // A project saved while Mix was the sample's share: 0.25 of the sample is 0.75 of synthesis now.
            juce::MemoryBlock oldState;
            drums.getStateInformation(oldState);
            auto xml = juce::AudioProcessor::getXmlFromBinary(oldState.getData(), static_cast<int>(oldState.getSize()));
            xml->removeAttribute("snare_synth");
            xml->setAttribute("snare_blend", 0.25);
            juce::MemoryBlock migrated;
            juce::AudioProcessor::copyXmlToBinary(*xml, migrated);
            djr::DrumsProcessor older;
            older.setStateInformation(migrated.getData(), static_cast<int>(migrated.getSize()));
            check(std::abs(older.getParam(djr::DrumsProcessor::blendParam(dr::snare)).get() - 0.75f) < 0.01f
                      && std::abs(older.getSettings().pads[dr::snare].blend - 0.25f) < 0.01f,
                  "drums samples: a project from before the Mix knob turned round sounds as it did");
        }

        check(drums.loadSample(dr::kick, notAudio).isNotEmpty() && ! drums.hasSample(dr::kick) && drums.getSampleFile(dr::kick) == juce::File(),
              "drums samples: loading what is not audio changes nothing");
        check(drums.loadSample(dr::kick, kickFile).isEmpty() && drums.hasSample(dr::kick) && drums.getSampleFile(dr::kick) == kickFile
                  && drums.isKitModified(),
              "drums samples: a sample loaded onto the kick is the kit changed");

        juce::AudioBuffer<float> out(2, 512);
        juce::MidiBuffer hit;
        hit.addEvent(juce::MidiMessage::noteOn(10, 36, 1.0f), 0);
        drums.processBlock(out, hit);
        check(std::abs(out.getMagnitude(0, 0, 512) - 0.3f) < 0.03f, "drums samples: the kick plays it");

        juce::MemoryBlock state;
        drums.getStateInformation(state);
        djr::DrumsProcessor reopened;
        reopened.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        check(reopened.hasSample(dr::kick) && reopened.getSampleFile(dr::kick) == kickFile && reopened.isKitModified(),
              "drums samples: a project keeps a pad's sample, and that it differs from the kit");

        const auto moved = folder.getChildFile("moved.wav");
        kickFile.moveFileTo(moved);
        djr::DrumsProcessor missing;
        missing.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        juce::MemoryBlock again;
        missing.getStateInformation(again);
        djr::DrumsProcessor later;
        moved.moveFileTo(kickFile);
        later.setStateInformation(again.getData(), static_cast<int>(again.getSize()));
        check(missing.isSampleMissing(dr::kick) && ! missing.hasSample(dr::kick) && later.hasSample(dr::kick),
              "drums samples: a sample moved away is kept by name through a save, and back once it returns");

        check(drums.loadSample(dr::crash, crashFile).isEmpty() && drums.saveKit("With samples"), "drums samples: a kit is saved with its samples");
        drums.loadKit(0);
        check(! drums.hasSample(dr::kick) && ! drums.hasSample(dr::crash), "drums samples: a factory kit has none, so loading one clears them");

        int mine = -1;

        for (size_t i = 0; i < drums.getKits().size(); ++i)
            if (drums.getKits()[i].name == "With samples")
                mine = static_cast<int>(i);

        drums.loadKit(mine);
        check(mine >= 0 && drums.getSampleFile(dr::kick) == kickFile && drums.hasSample(dr::crash) && ! drums.isKitModified(),
              "drums samples: the user's kit brings its samples back");

        drums.clearSample(dr::crash);
        check(! drums.hasSample(dr::crash) && drums.getSampleFile(dr::crash) == juce::File() && drums.isKitModified(),
              "drums samples: a pad's sample can be taken off again");

        folder.deleteRecursively();
    }

    // --- DJR Drums: importing a kit -----------------------------------------
    {
        namespace dr = djr::drums;
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr_drums_import_test");
        folder.deleteRecursively();
        folder.createDirectory();

        const auto writeWav = [] (const juce::File& file, int length = 2205, double rate = 44100.0)
        {
            file.getParentDirectory().createDirectory();
            juce::AudioBuffer<float> audio(1, length);

            for (int i = 0; i < length; ++i)
                audio.setSample(0, i, 0.25f * std::sin(0.07f * static_cast<float>(i)));

            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream(file.createOutputStream().release());
            std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.get(), rate, 1, 16, {}, 0));

            if (writer == nullptr)
                return false;

            stream.release();
            return writer->writeFromAudioSampleBuffer(audio, 0, length);
        };

        check(dr::voiceForName("Hi-Hat_Open") == dr::openHat && dr::voiceForName("hihat open") == dr::openHat && dr::voiceForName("OH") == dr::openHat
                  && dr::voiceForName("CH 01") == dr::closedHat && dr::voiceForName("BD") == dr::kick && dr::voiceForName("SD_hard") == dr::snare
                  && dr::voiceForName("Snare Rim") == dr::rim && dr::voiceForName("Crash2") == dr::crash2 && dr::voiceForName("Tom Hi") == dr::tomHigh
                  && dr::voiceForName("FloorTom") == dr::tomLow && dr::voiceForName("Cowbell") == dr::percussion && dr::voiceForName("Vox") == -1,
              "drum import: a file's name says which drum it is, however it is written");

        // A folder the way sample packs come: layers, subfolders, two crashes.
        const auto kitFolder = folder.getChildFile("My Pack");
        bool written = true;

        for (const auto* name : { "Kick/Kick_v1.wav", "Kick/Kick_v3.wav", "Snare 01.wav", "Snare/Rimshot.wav", "Hats/Closed.wav", "Hats/Open.wav",
                                  "Toms/Floor.wav", "Toms/Tom 2.wav", "Toms/Tom 1.wav", "Crash 16.wav", "Crash 18.wav", "Ride Bell.wav",
                                  "Cowbell.wav", "Vox.wav", "readme.txt" })
            written = written && (juce::String(name).endsWith(".txt") ? kitFolder.getChildFile(name).replaceWithText("hi") : writeWav(kitFolder.getChildFile(name)));

        const auto pack = dr::importFolder(kitFolder);
        const auto got = [&] (int voice) { return pack.samples[static_cast<size_t>(voice)].getRelativePathFrom(kitFolder); };
        check(written && pack.name == "My Pack" && got(dr::kick) == "Kick/Kick_v3.wav" && got(dr::snare) == "Snare 01.wav" && got(dr::rim) == "Snare/Rimshot.wav"
                  && got(dr::closedHat) == "Hats/Closed.wav" && got(dr::openHat) == "Hats/Open.wav",
              "drum import: a folder's files go to their drums - the loudest layer, a subfolder's name read too");
        check(got(dr::tomLow) == "Toms/Floor.wav" && got(dr::tomMid) == "Toms/Tom 2.wav" && got(dr::tomHigh) == "Toms/Tom 1.wav"
                  && got(dr::crash) == "Crash 16.wav" && got(dr::crash2) == "Crash 18.wav" && got(dr::ride) == "Ride Bell.wav"
                  && got(dr::percussion) == "Cowbell.wav" && got(dr::clap).isEmpty(),
              "drum import: toms by low/mid/high, a second crash of its own to Crash 2, and a drum with no file keeps its synthesis");
        check(pack.unused.contains("Vox") && pack.countMatched() == 12 && pack.error.isEmpty(), "drum import: what fits no drum is listed, not lost silently");
        check(dr::importFolder(folder.getChildFile("nothing")).error.isNotEmpty(), "drum import: a folder that is not there says so");

        // SFZ: comments, a default path, a path with a space, layers by velocity, note names.
        const auto sfzFolder = folder.getChildFile("sfz");
        written = writeWav(sfzFolder.getChildFile("samples/Kick Hard.wav")) && writeWav(sfzFolder.getChildFile("samples/Kick Soft.wav"))
               && writeWav(sfzFolder.getChildFile("samples/snare.wav")) && writeWav(sfzFolder.getChildFile("samples/fx.wav"))
               && writeWav(sfzFolder.getChildFile("samples/hat.wav"));
        const auto sfz = sfzFolder.getChildFile("kit.sfz");
        sfz.replaceWithText("// a kit\n<control> default_path=samples/\n"
                            "<group> pitch_keycenter=36\n"
                            "<region> sample=Kick Hard.wav key=36 hivel=127\n"
                            "<region> sample=Kick Soft.wav key=36 hivel=60 /* quiet */\n"
                            "<group>\n"
                            "<region> sample=snare.wav lokey=d2 hikey=d2 pitch_keycenter=d2\n"
                            "<region> sample=hat.wav key=40 lokey=40 hikey=42 pitch_keycenter=40\n"
                            "<region> sample=fx.wav key=90\n"
                            "<region> sample=gone.wav key=46\n");
        const auto fromSfz = dr::importSfz(sfz);
        check(written && fromSfz.samples[dr::kick].getFileName() == "Kick Hard.wav" && fromSfz.samples[dr::snare].getFileName() == "snare.wav"
                  && fromSfz.tune[dr::kick] == 0.0f && fromSfz.tune[dr::snare] == 0.0f,
              "drum import: an SFZ's regions go to the drums on their notes, the loudest layer of each");
        check(fromSfz.samples[dr::closedHat].getFileName() == "hat.wav" && std::abs(fromSfz.tune[dr::closedHat] - 2.0f) < 1.0e-4f,
              "drum import: a region recorded at another note is tuned to its drum's");
        check(fromSfz.unused.contains("fx.wav") && fromSfz.unused.contains("gone.wav (missing)") && fromSfz.samples[dr::openHat] == juce::File(),
              "drum import: an SFZ region on no drum note, or with its file gone, is listed");

        // What real kits do: Hydrogen's layers by word, short names, a note that is not its drum.
        check(dr::voiceForName("cc_01") == dr::crash && dr::voiceForName("ho_02") == dr::openHat && dr::voiceForName("rc_01") == dr::ride
                  && dr::voiceForName("t1_01") == dr::tomHigh && dr::voiceForName("t2_03") == dr::tomMid && dr::voiceForName("sr_01") == dr::rim,
              "drum import: the short names sample packs use - cc, ho, rc, t1, t2, sr");
        const auto hydrogen = folder.getChildFile("hydrogen");
        written = writeWav(hydrogen.getChildFile("Kick-Soft.wav")) && writeWav(hydrogen.getChildFile("Kick-Hardest.wav"))
               && writeWav(hydrogen.getChildFile("Kick-Med.wav")) && writeWav(hydrogen.getChildFile("Crash-Hard.wav"))
               && writeWav(hydrogen.getChildFile("Crash-Hardest.wav"));
        const auto fromHydrogen = dr::importFolder(hydrogen);
        check(written && fromHydrogen.samples[dr::kick].getFileName() == "Kick-Hardest.wav" && fromHydrogen.samples[dr::crash].getFileName() == "Crash-Hardest.wav"
                  && fromHydrogen.samples[dr::crash2] == juce::File(),
              "drum import: Soft to Hardest are layers of one sound - the hardest taken, not a second crash");
        const auto avl = folder.getChildFile("avl");
        written = writeWav(avl.getChildFile("48-HatSwish.wav")) && writeWav(avl.getChildFile("45-Tom.wav"));
        avl.getChildFile("kit.sfz").replaceWithText("<region> sample=48-HatSwish.wav key=48\n<region> sample=45-Tom.wav key=45\n");
        const auto fromAvl = dr::importSfz(avl.getChildFile("kit.sfz"));
        check(written && fromAvl.samples[dr::tomHigh] == juce::File() && fromAvl.samples[dr::tomMid].getFileName() == "45-Tom.wav"
                  && fromAvl.unused.contains("48-HatSwish.wav"),
              "drum import: a sample named for another drum on a drum's note is left out - the high tom keeps its own sound");

        // SF2, put together by hand: one drum preset (bank 128), an instrument
        // with three zones, a mono kick and a stereo snare pair.
        juce::MemoryOutputStream sf2;
        const auto chunk = [] (juce::MemoryOutputStream& to, const char* id, const juce::MemoryBlock& body)
        {
            to.write(id, 4);
            to.writeInt(static_cast<int>(body.getSize()));
            to.write(body.getData(), body.getSize());

            if (body.getSize() & 1)
                to.writeByte(0);
        };
        const auto name20 = [] (juce::MemoryOutputStream& to, const char* text)
        {
            char buffer[20] = {};
            std::strncpy(buffer, text, 19);
            to.write(buffer, 20);
        };

        juce::MemoryOutputStream smpl;

        for (int i = 0; i < 100; ++i) smpl.writeShort(1000);    // kick: 0..100
        for (int i = 0; i < 20; ++i) smpl.writeShort(0);
        for (int i = 0; i < 100; ++i) smpl.writeShort(-2000);   // snare left: 120..220
        for (int i = 0; i < 20; ++i) smpl.writeShort(0);
        for (int i = 0; i < 100; ++i) smpl.writeShort(3000);    // snare right: 240..340
        for (int i = 0; i < 46; ++i) smpl.writeShort(0);

        juce::MemoryOutputStream sdtaBody;
        sdtaBody.write("sdta", 4);
        chunk(sdtaBody, "smpl", smpl.getMemoryBlock());

        juce::MemoryOutputStream phdr, pbag, pmod, pgen, inst, ibag, imod, igen, shdr;
        name20(phdr, "Standard Drums"); phdr.writeShort(0); phdr.writeShort(128); phdr.writeShort(0); phdr.writeInt(0); phdr.writeInt(0); phdr.writeInt(0);
        name20(phdr, "EOP"); phdr.writeShort(0); phdr.writeShort(0); phdr.writeShort(1); phdr.writeInt(0); phdr.writeInt(0); phdr.writeInt(0);
        pbag.writeShort(0); pbag.writeShort(0); pbag.writeShort(1); pbag.writeShort(0);
        pmod.writeRepeatedByte(0, 10);
        pgen.writeShort(41); pgen.writeShort(0); pgen.writeShort(0); pgen.writeShort(0);
        name20(inst, "Kit"); inst.writeShort(0);
        name20(inst, "EOI"); inst.writeShort(3);
        for (const auto gen : { 0, 3, 6, 10 }) { ibag.writeShort(static_cast<short>(gen)); ibag.writeShort(0); }
        imod.writeRepeatedByte(0, 10);
        const auto keyRange = [&] (int lo, int hi) { igen.writeShort(43); igen.writeByte(static_cast<char>(lo)); igen.writeByte(static_cast<char>(hi)); };
        // The kick 10 dB down by its initial attenuation (48, centibels); the
        // hat half-tracking the key (scale tuning 56 at 50 cents a key).
        keyRange(36, 36); igen.writeShort(48); igen.writeShort(100); igen.writeShort(53); igen.writeShort(0);
        keyRange(38, 38); igen.writeShort(58); igen.writeShort(38); igen.writeShort(53); igen.writeShort(1);
        keyRange(42, 42); igen.writeShort(58); igen.writeShort(40); igen.writeShort(56); igen.writeShort(50); igen.writeShort(53); igen.writeShort(0);
        igen.writeShort(0); igen.writeShort(0);
        const auto sampleHeader = [&] (const char* name, int start, int end, int pitch, int link, int type)
        {
            name20(shdr, name);
            shdr.writeInt(start); shdr.writeInt(end); shdr.writeInt(start); shdr.writeInt(end); shdr.writeInt(22050);
            shdr.writeByte(static_cast<char>(pitch)); shdr.writeByte(0); shdr.writeShort(static_cast<short>(link)); shdr.writeShort(static_cast<short>(type));
        };
        sampleHeader("One Shot", 0, 100, 36, 0, 1);
        sampleHeader("Snare L", 120, 220, 60, 2, 4);
        sampleHeader("Snare R", 240, 340, 60, 1, 2);
        sampleHeader("EOS", 0, 0, 0, 0, 0);

        juce::MemoryOutputStream pdtaBody;
        pdtaBody.write("pdta", 4);
        chunk(pdtaBody, "phdr", phdr.getMemoryBlock()); chunk(pdtaBody, "pbag", pbag.getMemoryBlock());
        chunk(pdtaBody, "pmod", pmod.getMemoryBlock()); chunk(pdtaBody, "pgen", pgen.getMemoryBlock());
        chunk(pdtaBody, "inst", inst.getMemoryBlock()); chunk(pdtaBody, "ibag", ibag.getMemoryBlock());
        chunk(pdtaBody, "imod", imod.getMemoryBlock()); chunk(pdtaBody, "igen", igen.getMemoryBlock());
        chunk(pdtaBody, "shdr", shdr.getMemoryBlock());

        juce::MemoryOutputStream riffBody;
        riffBody.write("sfbk", 4);
        chunk(riffBody, "LIST", sdtaBody.getMemoryBlock());
        chunk(riffBody, "LIST", pdtaBody.getMemoryBlock());
        chunk(sf2, "RIFF", riffBody.getMemoryBlock());

        const auto sf2File = folder.getChildFile("Test Kit.sf2");
        sf2File.replaceWithData(sf2.getData(), sf2.getDataSize());
        const auto extracted = folder.getChildFile("extracted");
        const auto fromSf2 = dr::importKit(sf2File, extracted);

        juce::String error;
        const auto kickAudio = dr::readSampleFile(fromSf2.samples[dr::kick], error);
        const auto snareAudio = dr::readSampleFile(fromSf2.samples[dr::snare], error);
        check(fromSf2.error.isEmpty() && kickAudio != nullptr && kickAudio->audio.getNumSamples() == 100 && kickAudio->sampleRate == 22050.0
                  && std::abs(kickAudio->audio.getSample(0, 10) - 1000.0f / 32768.0f) < 1.0e-4f
                  && fromSf2.samples[dr::kick].isAChildOf(extracted.getChildFile("Test Kit")),
              "drum import: an SF2's drum preset is written out, sample by sample, as files for its pads");
        check(snareAudio != nullptr && snareAudio->audio.getNumChannels() == 2 && snareAudio->audio.getSample(0, 5) < 0.0f && snareAudio->audio.getSample(1, 5) > 0.0f
                  && fromSf2.tune[dr::snare] == 0.0f && std::abs(fromSf2.tune[dr::closedHat] - 1.0f) < 1.0e-4f && fromSf2.name.contains("Standard Drums"),
              "drum import: a stereo pair stays stereo, and each zone is tuned from its root note as far as it follows the key");
        check(std::abs(fromSf2.level[dr::kick] - -4.0f) < 1.0e-4f && fromSf2.level[dr::snare] == 0.0f && fromSf2.level[dr::closedHat] == 0.0f,
              "drum import: each zone's attenuation becomes its drum's level, the loudest at 0 dB, as FluidSynth plays it");
        check(fromSf2.samples[dr::ride] == juce::File() && dr::importSf2(sfz, extracted).error.isNotEmpty(),
              "drum import: a drum the SF2 has nothing for keeps its synthesis; a file that is not an SF2 is refused");

        {
            // Not a drum kit: the same SoundFont with its preset moved out of the drum bank,
            // so nothing but its names says what it is - and only the snare is named.
            juce::MemoryBlock organ;
            sf2File.loadFileAsData(organ);
            auto* bytes = static_cast<char*>(organ.getData());
            const char* const presetName = "Standard Drums";
            const auto preset = std::search(bytes, bytes + organ.getSize(), presetName, presetName + 14) - bytes;
            bytes[preset + 22] = 0;
            const auto organFile = folder.getChildFile("places/sf2/Organ.sf2");
            organFile.getParentDirectory().createDirectory();
            organFile.replaceWithData(organ.getData(), organ.getSize());
            const auto fromOrgan = dr::importSf2(organFile, extracted);
            check(fromOrgan.error.isNotEmpty() && fromOrgan.countMatched() == 0 && dr::countDrums(organFile) == 0 && dr::countDrums(sf2File) == 3,
                  "drum import: a SoundFont that is not a drum kit is refused, not spread over the pads");

            // Kits on the computer: a Hydrogen-style folder, an SF2 and a link to it, a guitar kit, the organ.
            const auto places = folder.getChildFile("places");
            written = writeWav(places.getChildFile("drumkits/Rock Kit/Kick-Hard.wav")) && writeWav(places.getChildFile("drumkits/Rock Kit/Snare-Hard.wav"))
                   && writeWav(places.getChildFile("drumkits/Rock Kit/HatClosed.wav")) && writeWav(places.getChildFile("drumkits/Guitar Strums/Strum C.wav"));
            sf2File.copyFileTo(places.getChildFile("sf2/Test_Kit.sf2"));
            places.getChildFile("sf2/Test_Kit.sf2").createSymbolicLink(places.getChildFile("sf2/default.sf2"), true);
            const auto kits = dr::findKits({ places.getChildFile("drumkits"), places.getChildFile("sf2"), places.getChildFile("nowhere") });
            check(written && kits.size() == 2 && kits[0].name == "Rock Kit" && kits[0].drums == 3 && kits[0].source.isDirectory()
                      && kits[1].name == "Test Kit" && kits[1].drums == 3,
                  "drum import: kits on the computer are found by name, each once, and what is no drum kit is left out");
        }

        djr::DrumsProcessor drums;
        drums.setKitFolder(folder.getChildFile("kits"));
        drums.loadSample(dr::clap, kitFolder.getChildFile("Vox.wav"));
        const auto imported = drums.importKit(kitFolder);
        check(imported.countMatched() == 12 && drums.hasSample(dr::kick) && drums.getSampleFile(dr::crash2) == kitFolder.getChildFile("Crash 18.wav")
                  && ! drums.hasSample(dr::clap) && drums.getKitName() == "My Pack" && drums.getCurrentKit() == -1 && ! drums.isKitModified(),
              "drums plugin: importing a folder makes it the kit, named after it; drums it had no file for go back to synthesis");

        const auto fromPluginSf2 = drums.importKit(sf2File);
        check(fromPluginSf2.countMatched() == 3 && drums.hasSample(dr::snare) && drums.getParam(djr::DrumsProcessor::paramIndex(dr::closedHat, djr::DrumsProcessor::tune)).get() == 1.0f
                  && std::abs(drums.getParam(djr::DrumsProcessor::paramIndex(dr::kick, djr::DrumsProcessor::level)).get() - -4.0f) < 1.0e-3f
                  && drums.getSampleFile(dr::snare).isAChildOf(folder.getChildFile("kits").getChildFile("Samples")),
              "drums plugin: an SF2's samples land with the user's kits, and its tuning on the Tune knobs");

        check(drums.importKit(folder.getChildFile("readme-folder-missing")).error.isNotEmpty() && drums.getKitName() == fromPluginSf2.name,
              "drums plugin: an import that finds nothing changes nothing");

        // A Hydrogen kit: its drumkit.xml names the drums, whatever the files are called.
        const auto h2 = folder.getChildFile("h2kit");
        written = true;

        for (const auto* name : { "1__tom-0105.wav", "1__tom-0105-soft.wav", "2__crunch.wav", "3__8bit.wav", "4__garage.wav", "5__pedal.wav",
                                  "6__light.wav", "7__open.wav", "8__trimo.wav", "9__boom.wav", "10__thin.wav", "11__fx.wav" })
            written = written && writeWav(h2.getChildFile(name));

        const auto instrument = [] (const char* name, const char* file, const char* softFile = nullptr)
        {
            juce::String xml;
            xml << "<instrument><name>" << name << "</name><pitchOffset>0</pitchOffset><instrumentComponent>";

            if (softFile != nullptr)
                xml << "<layer><filename>" << softFile << "</filename><min>0</min><max>0.5</max><pitch>0</pitch></layer>";

            xml << "<layer><filename>" << file << "</filename><min>" << (softFile != nullptr ? "0.5" : "0") << "</min><max>1</max><pitch>"
                << (juce::String(name) == "Cowbell" ? "2" : "0") << "</pitch></layer></instrumentComponent></instrument>";
            return xml;
        };

        h2.getChildFile("drumkit.xml").replaceWithText(
            "<?xml version='1.0' encoding='UTF-8'?>\n<drumkit_info xmlns=\"http://www.hydrogen-music.org/drumkit\"><name>Test H2</name><instrumentList>"
            + instrument("Kick", "1__tom-0105.wav", "1__tom-0105-soft.wav") + instrument("Stick", "2__crunch.wav")
            + instrument("Snare Jazz", "3__8bit.wav") + instrument("Snare Rock", "4__garage.wav") + instrument("Pedal HH", "5__pedal.wav")
            + instrument("Closed HH", "6__light.wav") + instrument("Open HH", "7__open.wav") + instrument("Cowbell", "8__trimo.wav")
            + instrument("Crash", "9__boom.wav") + instrument("Splash", "10__thin.wav") + instrument("17", "11__fx.wav")
            + instrument("Ride", "gone.wav") + "</instrumentList></drumkit_info>");
        const auto fromH2 = dr::importFolder(h2);
        const auto h2got = [&] (int voice) { return fromH2.samples[static_cast<size_t>(voice)].getFileName(); };
        check(written && fromH2.name == "Test H2" && h2got(dr::kick) == "1__tom-0105.wav" && h2got(dr::rim) == "2__crunch.wav"
                  && h2got(dr::snare) == "3__8bit.wav" && h2got(dr::closedHat) == "6__light.wav" && h2got(dr::openHat) == "7__open.wav",
              "drum import: a Hydrogen kit's drums come from its instruments' names - a kick called tom-0105 is the kick, the closed hat before the pedal one");
        check(h2got(dr::percussion) == "8__trimo.wav" && std::abs(fromH2.tune[dr::percussion] - 2.0f) < 1.0e-4f && h2got(dr::crash) == "9__boom.wav"
                  && h2got(dr::crash2) == "10__thin.wav" && h2got(dr::ride).isEmpty() && h2got(dr::tomHigh).isEmpty()
                  && fromH2.unused.contains("17") && fromH2.countMatched() == 8,
              "drum import: its layer's pitch tunes the drum, a splash is the second crash, a missing file and an instrument named for no drum are left out");

        {
            // What the import card offers: every sound of the kit, and what fills the gaps.
            const auto soundFor = [&] (const juce::String& fileName)
            {
                for (const auto& sound : fromH2.sounds)
                    if (sound.file.getFileName() == fileName)
                        return sound;

                return dr::ImportResult::Sound {};
            };
            check(fromH2.sounds.size() == 11 && soundFor("4__garage.wav").name == "Snare Rock" && soundFor("4__garage.wav").voice == dr::snare
                      && soundFor("11__fx.wav").voice == -1 && soundFor("1__tom-0105.wav").voice == dr::kick,
                  "drum import: the kit's every sound is listed with the drum it is for, those not taken too");

            const auto fills = dr::fillGaps(fromH2.samples, fromH2.tune, fromH2.sounds);
            const auto fill = [&] (int voice) { return fills[static_cast<size_t>(voice)].file.getFileName(); };
            check(fill(dr::clap) == "4__garage.wav" && fill(dr::kick).isEmpty() && fill(dr::ride).isEmpty() && fill(dr::tomHigh).isEmpty(),
                  "drum import: a gap takes a sound of the kit no drum plays and that is near it - the second snare for the clap - and none from nothing");

            dr::SampleFiles withToms = fromH2.samples;
            auto tunes = fromH2.tune;
            withToms[dr::tomLow] = h2.getChildFile("9__boom.wav");
            tunes[dr::tomLow] = 1.0f;
            const auto tomFills = dr::fillGaps(withToms, tunes, {});
            check(tomFills[dr::tomMid].file == withToms[dr::tomLow] && std::abs(tomFills[dr::tomMid].tune - 4.0f) < 1.0e-4f
                      && tomFills[dr::tomHigh].file == withToms[dr::tomLow] && std::abs(tomFills[dr::tomHigh].tune - 6.0f) < 1.0e-4f
                      && tomFills[dr::clap].file == juce::File(),
                  "drum import: with nothing else, a tom is another tom retuned apart from it");

            djr::DrumsProcessor carded;
            carded.setKitFolder(folder.getChildFile("kits"));
            carded.importKit(h2);
            const auto turnedOff = carded.setImportedDrum(dr::snare, {}, 0.0f);
            const auto filled = carded.setImportedDrum(dr::clap, h2.getChildFile("4__garage.wav"), -1.0f);
            check(turnedOff.isEmpty() && filled.isEmpty() && ! carded.hasSample(dr::snare) && carded.hasSample(dr::clap)
                      && std::abs(carded.getParam(djr::DrumsProcessor::paramIndex(dr::clap, djr::DrumsProcessor::tune)).get() + 1.0f) < 0.01f
                      && ! carded.isKitModified() && carded.getKitName() == "Test H2",
                  "drums plugin: a drum switched off or filled from the import's card is the kit as imported, not a change");
            check(carded.setImportedDrum(dr::rim, h2.getChildFile("drumkit.xml"), 0.0f).isNotEmpty() && carded.hasSample(dr::rim)
                      && carded.getSampleFile(dr::rim).getFileName() == "2__crunch.wav",
                  "drums plugin: a file the card cannot use says why and changes nothing");
        }

        // Files whose name says one format and whose contents another, and files that are no audio at all.
        {
            const auto aiffAsWav = folder.getChildFile("odd/Snare.wav");
            aiffAsWav.getParentDirectory().createDirectory();
            juce::AudioBuffer<float> audio(1, 2205);

            for (int i = 0; i < audio.getNumSamples(); ++i)
                audio.setSample(0, i, 0.25f * std::sin(0.05f * static_cast<float>(i)));

            juce::AiffAudioFormat aiff;
            std::unique_ptr<juce::OutputStream> stream(aiffAsWav.createOutputStream().release());
            std::unique_ptr<juce::AudioFormatWriter> writer(aiff.createWriterFor(stream.get(), 44100.0, 1, 16, {}, 0));
            const auto wroteAiff = writer != nullptr && (stream.release(), writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()));
            writer.reset();
            juce::String readError;
            check(wroteAiff && dr::readSampleFile(aiffAsWav, readError) != nullptr && readError.isEmpty(),
                  "drum samples: an AIFF file called .wav is read by what is in it");

            folder.getChildFile("odd/Kick.wav").replaceWithText("not audio");
            djr::DrumsProcessor oddKit;
            oddKit.setKitFolder(folder.getChildFile("kits"));
            const auto odd = oddKit.importKit(folder.getChildFile("odd"));
            check(odd.countMatched() == 1 && odd.unreadable.size() == 1 && odd.unreadable[0].endsWith("Kick.wav") && oddKit.hasSample(dr::snare)
                      && ! oddKit.hasSample(dr::kick) && ! oddKit.isSampleMissing(dr::kick) && oddKit.getSampleFile(dr::kick) == juce::File(),
                  "drums plugin: a kit file that is no audio leaves its drum its own sound and is named, not shown as missing");

            folder.getChildFile("odd/Snare.wav").replaceWithText("not audio either");
            const auto snareBefore = oddKit.getSampleFile(dr::snare);
            const auto none = oddKit.importKit(folder.getChildFile("odd"));
            check(none.countMatched() == 0 && none.error.isNotEmpty() && none.unreadable.size() == 2 && oddKit.getSampleFile(dr::snare) == snareBefore,
                  "drums plugin: when none of a kit's files can be read, the kit stays as it was");
        }

        {
            // Dropping a file onto the panel: it goes to the drum it lands on.
            using Editor = djr::DrumsEditor;
            djr::DrumsProcessor dropped;
            std::unique_ptr<juce::AudioProcessorEditor> panel(dropped.createEditorIfNeeded());
            auto* editor = dynamic_cast<Editor*>(panel.get());

            if (editor != nullptr)
            {
                editor->setScale(1.0f);
                const juce::Rectangle<float> stage(0.0f, 0.0f, 724.0f, 400.0f);
                const auto onKick = (Editor::pieceBounds(Editor::kitImageArea(stage), Editor::kickPiece).getCentre() + juce::Point<float>(12.0f, 106.0f)).toInt();
                check(editor->voiceAt(onKick) == dr::kick && editor->voiceAt({ 900, 600 }) == editor->getSelectedVoice(),
                      "drums panel: a drop on the kick in the picture is for the kick; elsewhere for the drum shown");

                check(! editor->isShowingNotice(), "drums panel: no notice up to begin with");
                editor->dropFile(kitFolder.getChildFile("readme.txt"), onKick);
                check(editor->isShowingNotice(), "drums panel: a file that is no use says so on the panel itself");
                editor->dropFile(kitFolder, onKick);
                check(editor->isShowingNotice() && dropped.getKitName() == "My Pack", "drums panel: an import says on the panel what it did");

                editor->dropFile(kitFolder.getChildFile("Snare 01.wav"), onKick);
                check(dropped.getSampleFile(dr::kick) == kitFolder.getChildFile("Snare 01.wav") && editor->getSelectedVoice() == dr::kick,
                      "drums panel: an audio file dropped on a drum becomes its sample, and that drum is shown");

                editor->showView(Editor::View::pads);
                int clapCell = 0;

                for (size_t i = 0; i < Editor::getPadOrder().size(); ++i)
                    if (Editor::getPadOrder()[i] == dr::clap)
                        clapCell = static_cast<int>(i);

                const auto onClap = (Editor::padBounds(stage, clapCell).getCentre() + juce::Point<float>(12.0f, 106.0f)).toInt();
                editor->dropFile(kitFolder.getChildFile("Cowbell.wav"), onClap);
                check(dropped.getSampleFile(dr::clap) == kitFolder.getChildFile("Cowbell.wav"), "drums panel: on the Pads page, the pad it lands on");

                // The Custom page: rows top to bottom kick, snare, rim... from 40 below its top, 26 apart.
                editor->showView(Editor::View::custom);
                const juce::Point<int> onSnareRow { 12 + 14 + 250 + 14 + 120, 106 + 14 + 26 + 26 + 13 };
                editor->dropFile(kitFolder.getChildFile("Vox.wav"), onSnareRow);
                check(editor->voiceAt(onSnareRow) == dr::snare && dropped.getSampleFile(dr::snare) == kitFolder.getChildFile("Vox.wav")
                          && editor->getView() == Editor::View::custom,
                      "drums panel: on the Custom page, a file dropped on a drum's row becomes its sample");
                dropped.editorBeingDeleted(editor);
            }
        }
        folder.deleteRecursively();
    }

    // --- Piano roll: a note clicked, drawn or dragged is heard, as in FL --------
    {
        djr::MidiClip clip;
        djr::PianoRollModel model;
        model.setTargetClip(&clip);
        djr::Transport rollTransport;
        djr::PianoRollView roll(model, rollTransport);
        roll.setSize(900, 500);
        juce::MidiKeyboardState heard;
        roll.setPreviewKeysState(&heard);

        const auto mouse = [&] (juce::Point<int> at, juce::Point<int> downAt)
        {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(),
                                    juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1.0f, 0, 0, 0, 0,
                                    &roll, &roll, juce::Time::getCurrentTime(), downAt.toFloat(), juce::Time::getCurrentTime(), 1, false);
        };
        const auto heldNotes = [&]
        {
            juce::Array<int> held;
            for (int n = 0; n < 128; ++n)
                if (heard.isNoteOn(1, n))
                    held.add(n);
            return held;
        };

        // Drawn: heard while the button is held, quiet once it is let go.
        const juce::Point<int> spot { 300, 250 };
        roll.setTool(djr::PianoRollView::Tool::draw);
        roll.mouseDown(mouse(spot, spot));
        const auto drawnPitch = model.getNotes().isEmpty() ? -1 : model.getNotes()[0].pitch;
        const auto heardDrawing = heldNotes();
        roll.mouseUp(mouse(spot, spot));
        check(drawnPitch >= 0 && heardDrawing.size() == 1 && heardDrawing[0] == drawnPitch && heldNotes().isEmpty(),
              "piano roll: a note drawn is heard while the mouse is held, and stops with it");

        // Clicked and dragged down: the old pitch stops, the new one sounds.
        roll.setTool(djr::PianoRollView::Tool::select);
        roll.mouseDown(mouse(spot, spot));
        const auto heardClick = heldNotes();
        const juce::Point<int> lower { spot.x, spot.y + 60 };
        roll.mouseDrag(mouse(lower, spot));
        const auto movedPitch = model.getNotes()[0].pitch;
        const auto heardDrag = heldNotes();
        roll.mouseUp(mouse(lower, spot));
        check(heardClick.size() == 1 && heardClick[0] == drawnPitch && movedPitch < drawnPitch
                  && heardDrag.size() == 1 && heardDrag[0] == movedPitch && heldNotes().isEmpty(),
              "piano roll: a note clicked is heard, dragged to a new pitch it is heard there instead");

        // The key column plays its keys.
        const juce::Point<int> key { 20, 250 };
        roll.mouseDown(mouse(key, key));
        const auto heardKey = heldNotes();
        roll.mouseUp(mouse(key, key));
        check(heardKey.size() == 1 && heldNotes().isEmpty(), "piano roll: a key clicked in the key column is heard");

        // Draw, held and dragged: one note, carried to where the button is let
        // go - not a trail of notes along the way.
        {
            djr::MidiClip drawClip;
            model.setTargetClip(&drawClip);
            roll.setTool(djr::PianoRollView::Tool::draw);

            const juce::Point<int> from { 300, 300 };
            const juce::Point<int> to { 460, 220 };
            roll.mouseDown(mouse(from, from));
            const auto placed = model.getNotes().isEmpty() ? djr::MidiNote {} : model.getNotes()[0];

            for (int step = 1; step <= 8; ++step)
            {
                const auto at = from + (to - from) * step / 8;
                roll.mouseDrag(mouse(at, from));
            }

            roll.mouseUp(mouse(to, from));
            const auto after = model.getNotes();
            check(after.size() == 1 && after[0].pitch > placed.pitch && after[0].startBeat > placed.startBeat
                      && std::abs(after[0].lengthBeats - placed.lengthBeats) < 1.0e-9,
                  "piano roll: draw held and dragged leaves one note, moved to where it was let go ("
                      + juce::String(after.size()) + " notes)");

            // A chord stamp travels as one chord, and is left unselected.
            roll.handleHelperBadgeClick(false, {});
            const juce::Point<int> chordAt { 300, 380 };
            const juce::Point<int> chordTo { 380, 340 };
            roll.mouseDown(mouse(chordAt, chordAt));
            const auto stamped = model.getNotes();
            roll.mouseDrag(mouse(chordTo, chordAt));
            roll.mouseUp(mouse(chordTo, chordAt));
            const auto carried = model.getNotes();
            roll.handleHelperBadgeClick(false, {});

            auto sameShape = stamped.size() == 4 && carried.size() == 4;
            if (sameShape)
            {
                const auto deltaPitch = carried[1].pitch - stamped[1].pitch;
                const auto deltaBeat = carried[1].startBeat - stamped[1].startBeat;
                sameShape = deltaPitch > 0 && deltaBeat > 0.0;
                for (int i = 1; i < 4; ++i)
                    sameShape = sameShape && carried[i].pitch - stamped[i].pitch == deltaPitch
                                && std::abs(carried[i].startBeat - stamped[i].startBeat - deltaBeat) < 1.0e-9;
            }

            check(sameShape && roll.getNumSelectedNotes() == 0,
                  "piano roll: a chord stamp drawn and dragged moves as one chord, then is left unselected ("
                      + juce::String(carried.size()) + " notes)");

            model.setTargetClip(&clip);
        }

        // A note picked in one pattern is no selection in the next: Quantize
        // there must pull every note in, not whatever sat at the same index.
        {
            roll.setPreviewKeysState(nullptr);
            const auto ctrlClick = [&] (juce::Point<int> at)
            {
                return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(),
                                        juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::ctrlModifier),
                                        1.0f, 0, 0, 0, 0, &roll, &roll, juce::Time::getCurrentTime(), at.toFloat(),
                                        juce::Time::getCurrentTime(), 1, false);
            };

            roll.setTool(djr::PianoRollView::Tool::select);
            roll.mouseDown(ctrlClick(lower));
            roll.mouseUp(ctrlClick(lower));

            djr::MidiClip otherPattern;
            juce::Array<djr::MidiNote> offGrid;
            offGrid.add({ 60, 0.8f, 1.1, 0.25 });
            offGrid.add({ 62, 0.8f, 2.1, 0.25 });
            offGrid.add({ 64, 0.8f, 3.1, 0.25 });
            otherPattern.setNotes(offGrid);
            model.setTargetClip(&otherPattern);

            const auto moved = roll.quantizeSelectedNotes();
            const auto after = model.getNotes();
            auto allOnBeat = after.size() == 3;
            for (const auto& note : after)
                allOnBeat = allOnBeat && std::abs(note.startBeat - std::round(note.startBeat)) < 1.0e-9;

            check(moved == 3 && allOnBeat,
                  "quantize: a selection made in another pattern is dropped, so all of this one's notes are pulled in");

            // A step toggled in the sequencer adds a note behind the roll's back:
            // the selection made before it is gone, not shifted onto other notes.
            const juce::Point<int> fresh { 520, 180 };
            roll.setTool(djr::PianoRollView::Tool::draw);
            roll.mouseDown(mouse(fresh, fresh));
            roll.mouseUp(mouse(fresh, fresh));
            roll.setTool(djr::PianoRollView::Tool::select);
            const auto drawnCount = model.getNotes().size();
            double drawnStart = -1.0;
            for (const auto& note : model.getNotes())
                if (note.pitch != 60 && note.pitch != 62 && note.pitch != 64)
                    drawnStart = note.startBeat;
            const juce::Point<int> onIt { roll.getKeyboardWidth() + juce::roundToInt((drawnStart + 0.1 - roll.getScrollBeats()) * roll.getPixelsPerBeat()),
                                          fresh.y };
            roll.mouseDown(ctrlClick(onIt));
            roll.mouseUp(ctrlClick(onIt));

            auto withMore = model.getNotes();
            withMore.insert(0, { 72, 0.8f, 0.6, 0.25 });
            withMore.insert(0, { 74, 0.8f, 1.6, 0.25 });
            model.setNotes(withMore);
            const auto pulledIn = roll.quantizeSelectedNotes();
            auto everyNoteOnGrid = true;
            for (const auto& note : model.getNotes())
                everyNoteOnGrid = everyNoteOnGrid && std::abs(note.startBeat * 4.0 - std::round(note.startBeat * 4.0)) < 1.0e-9;
            check(drawnCount == 4 && drawnStart >= 0.0 && pulledIn == 2 && everyNoteOnGrid,
                  "quantize: after notes are added from elsewhere, the old selection is dropped and every note is pulled in");

            model.setTargetClip(&clip);
            roll.setPreviewKeysState(&heard);
        }

        // Recording: nothing slips into the take.
        rollTransport.setRecording(true);
        roll.mouseDown(mouse(lower, lower));
        const auto heardRecording = heldNotes();
        roll.mouseUp(mouse(lower, lower));
        rollTransport.setRecording(false);
        check(heardRecording.isEmpty(), "piano roll: no preview while recording, so it is not recorded");
        roll.setPreviewKeysState(nullptr);
    }

    // --- Piano roll: FL's keys ------------------------------------------------
    {
        djr::MidiClip clip;
        djr::PianoRollModel model;
        model.setTargetClip(&clip);
        djr::Transport keysTransport;
        djr::PianoRollView roll(model, keysTransport);
        roll.setSize(900, 500);

        juce::Array<djr::MidiNote> three;
        for (int i = 0; i < 3; ++i)
            three.add({ 60, 0.8f, static_cast<double>(i), 0.25 });
        model.setNotes(three);

        const auto press = [&] (int keyCode, int modifiers) { return roll.keyPressed(juce::KeyPress(keyCode, juce::ModifierKeys(modifiers), 0)); };
        constexpr auto ctrl = juce::ModifierKeys::ctrlModifier;
        constexpr auto shift = juce::ModifierKeys::shiftModifier;

        check(press('A', ctrl) && roll.getNumSelectedNotes() == 3, "keys: Ctrl+A selects every note");

        press(juce::KeyPress::upKey, shift);
        press(juce::KeyPress::rightKey, shift);
        auto moved = model.getNotes();
        check(moved[0].pitch == 61 && moved[2].pitch == 61 && std::abs(moved[0].startBeat - 0.25) < 1.0e-9
                  && std::abs(moved[2].startBeat - 2.25) < 1.0e-9,
              "keys: Shift+Up moves the selection a semitone, Shift+Right a grid step");

        press(juce::KeyPress::downKey, shift);
        press(juce::KeyPress::leftKey, shift);
        moved = model.getNotes();
        check(moved[0].pitch == 60 && std::abs(moved[0].startBeat) < 1.0e-9, "keys: Shift+Down and Shift+Left move it back");

        check(press('D', ctrl) && roll.getNumSelectedNotes() == 0, "keys: Ctrl+D deselects");

        // Nothing selected: Ctrl+B repeats every note, a bar on.
        press('B', ctrl);
        const auto doubled = model.getNotes();
        check(doubled.size() == 6 && std::abs(doubled[3].startBeat - 4.0) < 1.0e-9 && std::abs(doubled[5].startBeat - 6.0) < 1.0e-9
                  && roll.getNumSelectedNotes() == 3,
              "keys: Ctrl+B duplicates the notes straight after themselves, on the next bar, and selects the copy");

        press('X', ctrl);
        const auto afterCut = model.getNotes().size();
        press('V', ctrl);
        check(afterCut == 3 && model.getNotes().size() == 6, "keys: Ctrl+X cuts the selection, Ctrl+V puts it back");

        const auto before = roll.getPixelsPerBeat();
        press(juce::KeyPress::pageUpKey, 0);
        const auto zoomedIn = roll.getPixelsPerBeat();
        press(juce::KeyPress::pageDownKey, 0);
        check(zoomedIn > before && roll.getPixelsPerBeat() < zoomedIn, "keys: Page Up zooms in, Page Down out");
    }

    // --- DJR Drums: the step sequencer and the typing keyboard -----------------
    {
        namespace dr = djr::drums;
        const auto kitLanes = djr::StepSequencerView::drumKitLanes();
        bool everyDrum = kitLanes.size() == static_cast<size_t>(dr::numVoices);

        for (int voice = 0; voice < dr::numVoices; ++voice)
            everyDrum = everyDrum && std::count_if(kitLanes.begin(), kitLanes.end(),
                                                   [&] (const auto& lane) { return lane.pitch == dr::noteForVoice(voice); }) == 1;

        check(everyDrum && kitLanes.front().pitch == 36 && djr::StepSequencerView::defaultLanes().size() == 4,
              "step sequencer: DJR Drums gets a row for each of its thirteen drums, kick first; anything else the four");

        djr::MidiClip clip;
        djr::PianoRollModel model;
        model.setTargetClip(&clip);
        djr::Transport steps;
        djr::StepSequencerView view(model, steps);
        view.setSize(700, 180);
        bool kitAsked = true;
        view.setLanesProvider([&] { return kitAsked ? djr::StepSequencerView::drumKitLanes() : djr::StepSequencerView::defaultLanes(); });
        check(view.getNumLanes() == 13, "step sequencer: the rows follow what the track plays");

        // The last row, the percussion, is below the fold: scroll to it and click its first step.
        auto lastPad = view.getPadBoundsForTest(12, 0);
        const auto belowFold = lastPad.getBottom() > view.getHeight();
        view.mouseWheelMove(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), lastPad.getCentre().toFloat(), {}, 1.0f, 0, 0, 0, 0,
                                             &view, &view, juce::Time::getCurrentTime(), lastPad.getCentre().toFloat(), juce::Time::getCurrentTime(), 1, false),
                            juce::MouseWheelDetails { 0.0f, -10.0f, false, false, false });
        lastPad = view.getPadBoundsForTest(12, 0);
        const auto at = lastPad.getCentre().toFloat();
        view.mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                                        1.0f, 0, 0, 0, 0, &view, &view, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false));
        check(belowFold && lastPad.getBottom() <= view.getHeight() && clip.getNumNotes() == 1
                  && model.getNotes()[0].pitch == dr::noteForVoice(dr::percussion),
              "step sequencer: rows that do not fit scroll, and a step on the last one writes its drum's note");

        // Rows of one's own: one added, one taken away, kept as the track keeps them.
        std::vector<djr::StepSequencerView::Lane> edited;
        view.onLanesEdited = [&] (const std::vector<djr::StepSequencerView::Lane>& rows) { edited = rows; };
        view.setKitNames(true);
        view.addLane(54);
        view.removeLane(2);
        const auto kept = djr::StepSequencerView::lanesFromVar(djr::StepSequencerView::lanesToVar(edited), true);
        check(edited.size() == 13 && edited.back().pitch == 54 && edited.back().name == "Tambourine" && edited[2].pitch == dr::noteForVoice(dr::clap)
                  && kept.size() == 13 && kept.back().pitch == 54 && kept[0].name == "Kick" && clip.getNumNotes() == 1,
              "step sequencer: rows can be added and taken away, are kept with the track, and a row taken away leaves the clip's notes alone");

        kitAsked = false;
        view.setLanes(djr::StepSequencerView::defaultLanes());
        check(view.getNumLanes() == 4 && view.getPadBoundsForTest(0, 0).getY() > 0, "step sequencer: back to four rows, scrolled back into view");

        // As the window hands a letter over: its key code upper case, the character typed.
        const auto letter = [] (char c) { return juce::KeyPress(static_cast<int>(c) - 'a' + 'A', {}, static_cast<juce::juce_wchar>(c)); };
        djr::TypingKeyboard typing;
        check(typing.isKeyMapped(letter('z')) && typing.isKeyMapped(letter('r')) && ! typing.isPlayingDrums(),
              "typing keyboard: plays the keymap - R is a note - with no kit taking it");
        juce::Array<djr::TypingKeyboard::DrumKey> kitKeys;
        kitKeys.add({ 'Q', 49 });
        kitKeys.add({ 'Z', 36 });
        kitKeys.add({ 'X', 38 });
        typing.setDrumKeys(kitKeys);
        check(typing.isPlayingDrums() && typing.isKeyMapped(letter('q')) && typing.isKeyMapped(letter('z'))
                  && ! typing.isKeyMapped(letter('r')) && ! typing.isKeyMapped(letter('m')),
              "typing keyboard: on a kit's track only its drum keys play, wherever the focus is, and R records again");
        typing.setDrumKeys({});
        check(! typing.isPlayingDrums() && typing.isKeyMapped(letter('r')), "typing keyboard: off the kit's track, the keymap is back");

        // FL: with the typing keyboard on, Shift + a letter is the shortcut
        // the letter is when it is off - Shift+P the draw tool - not a note.
        const auto shifted = [] (char c) { return juce::KeyPress(static_cast<int>(c) - 'a' + 'A', juce::ModifierKeys::shiftModifier,
                                                                 static_cast<juce::juce_wchar>(c - 'a' + 'A')); };
        check(! typing.isKeyMapped(shifted('p')) && ! typing.isKeyMapped(shifted('r')),
              "typing keyboard: Shift + a letter is left to the shortcuts");
    }

    // --- DJR Drums: the mixer ----------------------------------------------
    {
        namespace dr = djr::drums;
        const auto renderHit = [] (const dr::Settings& settings, int voice, int length = 9600)
        {
            dr::DrumEngine engine;
            engine.prepare(48000.0);
            juce::AudioBuffer<float> out(2, length);
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(10, dr::noteForVoice(voice), 1.0f), 0);
            engine.process(out, midi, settings);
            return out;
        };
        const auto loudest = [] (const juce::AudioBuffer<float>& b, int channel = -1)
        {
            return channel < 0 ? b.getMagnitude(0, b.getNumSamples()) : b.getMagnitude(channel, 0, b.getNumSamples());
        };

        dr::Settings plain;
        const auto snare = loudest(renderHit(plain, dr::snare));

        check(dr::noteForVoice(dr::crash2) == 57 && loudest(renderHit(plain, dr::crash2, 24000)) > 0.02f,
              "drums mixer: the second crash sounds on General MIDI's Crash 2, note 57");

        bool everyVoiceHasAChannel = true;

        for (int voice = 0; voice < dr::numVoices; ++voice)
            everyVoiceHasAChannel = everyVoiceHasAChannel && juce::isPositiveAndBelow(dr::channelForVoice(voice), static_cast<int>(dr::numChannels));

        check(everyVoiceHasAChannel && dr::channelForVoice(dr::rim) == dr::snareChannel && dr::channelForVoice(dr::openHat) == dr::hatChannel
                  && dr::channelForVoice(dr::crash2) == dr::crashChannel && dr::channelForVoice(dr::tomLow) == dr::floorChannel,
              "drums mixer: every voice goes through a channel; rim with snare, both hats, both crashes together");

        auto muted = plain;
        muted.channels[dr::snareChannel].mute = true;
        check(loudest(renderHit(muted, dr::snare)) == 0.0f && loudest(renderHit(muted, dr::kick)) > 0.02f,
              "drums mixer: a muted channel is silent, the others are not");

        auto soloed = plain;
        soloed.channels[dr::kickChannel].solo = true;
        check(loudest(renderHit(soloed, dr::snare)) == 0.0f && loudest(renderHit(soloed, dr::kick)) > 0.02f,
              "drums mixer: a soloed channel silences every one that is not");

        auto lowered = plain;
        lowered.channels[dr::snareChannel].levelDb = -6.0f;
        const auto ratio = loudest(renderHit(lowered, dr::snare)) / snare;
        check(ratio > 0.48f && ratio < 0.52f, "drums mixer: a fader at -6 dB halves its channel (" + juce::String(ratio, 3) + ")");

        auto bottom = plain;
        bottom.channels[dr::snareChannel].levelDb = -60.0f;
        check(loudest(renderHit(bottom, dr::snare)) == 0.0f, "drums mixer: a fader at the bottom is off");

        auto panned = plain;
        panned.channels[dr::snareChannel].pan = -1.0f;
        const auto hardLeft = renderHit(panned, dr::snare);
        check(loudest(hardLeft, 1) == 0.0f && std::abs(loudest(hardLeft, 0) - loudest(renderHit(plain, dr::snare), 0)) < 1.0e-4f,
              "drums mixer: a channel panned left keeps its left side and loses its right");

        auto masterDown = plain;
        masterDown.masterDb = -6.0f;
        const auto masterRatio = loudest(renderHit(masterDown, dr::snare)) / snare;
        auto masterMuted = plain;
        masterMuted.masterMute = true;
        check(masterRatio > 0.48f && masterRatio < 0.52f && loudest(renderHit(masterMuted, dr::snare)) == 0.0f,
              "drums mixer: the master fader and mute act on everything");

        // Muting a ringing cymbal fades it over one chunk rather than cutting it.
        {
            auto rideMuted = plain;
            rideMuted.channels[dr::rideChannel].mute = true;
            dr::DrumEngine engine;
            engine.prepare(48000.0);
            juce::AudioBuffer<float> first(2, 4800), second(2, 512), after(2, 512);
            juce::MidiBuffer hit, none;
            hit.addEvent(juce::MidiMessage::noteOn(10, dr::noteForVoice(dr::ride), 1.0f), 0);
            engine.process(first, hit, plain);
            engine.process(second, none, rideMuted);
            engine.process(after, none, rideMuted);
            check(second.getMagnitude(0, 0, 16) > 1.0e-3f && second.getMagnitude(0, dr::DrumEngine::chunkSize, 256) == 0.0f
                      && after.getMagnitude(0, 512) == 0.0f,
                  "drums mixer: muting a ringing cymbal fades it out over one chunk, then it is silent");
        }

        {
            dr::DrumEngine engine;
            engine.prepare(48000.0);
            juce::AudioBuffer<float> out(2, 2048);
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(10, 36, 1.0f), 0);
            engine.process(out, midi, plain);
            const auto kickPeak = engine.takeChannelPeak(dr::kickChannel);
            check(kickPeak > 0.05f && engine.takeChannelPeak(dr::snareChannel) == 0.0f && engine.takeChannelPeak(dr::kickChannel) == 0.0f
                      && engine.takeOutputPeak(0) > 0.05f && engine.getNumActiveVoices() == 1,
                  "drums mixer: each channel's meter reads its own peak once, and the voices ringing are counted");
        }

        djr::DrumsProcessor drums;
        juce::StringArray ids;

        for (int i = 0; i < djr::DrumsProcessor::numParams; ++i)
            ids.addIfNotAlreadyThere(djr::DrumsProcessor::paramId(i));

        check(ids.size() == djr::DrumsProcessor::numParams && ids.contains("mix_snare_mute") && ids.contains("mix_hihat_level")
                  && ids.contains("crash2_tune") && ids.contains("masterMute") && ids.contains("kitVolume"),
              "drums mixer: every strip's controls are parameters, each with its own name");

        auto& snareMute = drums.getParam(djr::DrumsProcessor::mixParam(dr::snareChannel, djr::DrumsProcessor::mixMute));
        auto& snareFader = drums.getParam(djr::DrumsProcessor::mixParam(dr::snareChannel, djr::DrumsProcessor::mixLevel));
        snareMute.setValueNotifyingHost(1.0f);
        snareFader.setValueNotifyingHost(snareFader.convertTo0to1(-9.0f));
        check(drums.getSettings().channels[dr::snareChannel].mute && std::abs(drums.getSettings().channels[dr::snareChannel].levelDb + 9.0f) < 0.06f,
              "drums mixer: the strip's parameters reach the sound");

        drums.loadKit(2);
        check(drums.getSettings().channels[dr::snareChannel].mute && ! drums.isKitModified(),
              "drums mixer: loading a kit leaves the mixer as it is, and the mixer does not count as changing the kit");

        juce::MemoryBlock saved;
        drums.setPanelScale(1.25f);
        drums.getStateInformation(saved);
        djr::DrumsProcessor reopened;
        reopened.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        check(reopened.getSettings().channels[dr::snareChannel].mute && std::abs(reopened.getPanelScale() - 1.25f) < 1.0e-4f,
              "drums mixer: a project keeps its mixer and the panel's size");
    }

    // --- DJR Drums: strikes on the panel reach the piano roll's track ------
    {
        djr::Mixer liveMixer;
        auto* drumsTrack = liveMixer.addTrack(std::make_unique<djr::MidiTrack>("Drums"));
        auto* bassTrack = liveMixer.addTrack(std::make_unique<djr::MidiTrack>("Bass"));
        auto owned = std::make_unique<djr::DrumsProcessor>();
        auto* kit = owned.get();
        drumsTrack->setInstrument(std::move(owned));
        // A new mixer comes with tracks of its own: go by where these landed.
        const auto drumsIndex = liveMixer.indexOf(drumsTrack);
        const auto bassIndex = liveMixer.indexOf(bassTrack);
        for (int i = 0; i < liveMixer.getNumTracks(); ++i)
            liveMixer.getTrack(i)->setRecordArmed(false);

        liveMixer.setLiveMidiTarget(drumsIndex);
        check(liveMixer.liveTrackFor(*kit) == drumsIndex,
              "live drums: a kit loaded as the track's instrument is found on its track when that track is selected");
        liveMixer.setLiveMidiTarget(bassIndex);
        check(liveMixer.liveTrackFor(*kit) == -1,
              "live drums: with another track selected the kit's strikes do not go to it");
        bassTrack->setRecordArmed(true);
        liveMixer.setLiveMidiTarget(drumsIndex);
        check(liveMixer.liveTrackFor(*kit) == -1,
              "live drums: with another track armed, selecting the drums is not enough");
        drumsTrack->setRecordArmed(true);
        check(liveMixer.liveTrackFor(*kit) == drumsIndex, "live drums: an armed drums track takes the strikes");

        djr::DrumsProcessor elsewhere;
        check(liveMixer.liveTrackFor(elsewhere) == -1, "live drums: a kit on no track is on none");
    }

    // --- DJR Drums: the panel ----------------------------------------------
    {
        using Editor = djr::DrumsEditor;
        namespace dr = djr::drums;
        const auto image = Editor::kitImageArea({ 12.0f, 106.0f, 724.0f, 400.0f });

        check(std::abs(image.getHeight() - 400.0f) < 0.01f && std::abs(image.getCentreX() - 374.0f) < 0.01f
                  && std::abs(image.getWidth() / image.getHeight() - 1000.0f / 620.0f) < 1.0e-3f,
              "drums panel: the kit picture fills the stage's height, in the middle, at its own shape");

        bool everyPieceAnswers = true;
        juce::String wrong;
        juce::Array<int> voices;

        for (int piece = 0; piece < Editor::numPieces; ++piece)
        {
            const auto& p = Editor::getPieces()[static_cast<size_t>(piece)];

            for (auto voice : p.voices)
                voices.addIfNotAlreadyThere(voice);

            if (p.width > 0.0f && Editor::pieceAt(image, Editor::pieceBounds(image, piece).getCentre()) != piece)
            {
                everyPieceAnswers = false;
                wrong << p.name << " ";
            }
        }

        check(everyPieceAnswers, "drums panel: clicking the middle of each drum and cymbal in the picture picks it " + wrong);
        check(voices.size() == dr::numVoices, "drums panel: between the drums and their articulations, every voice can be played");
        check(Editor::pieceAt(image, image.getTopLeft() + juce::Point<float>(4.0f, 4.0f)) == -1
                  && Editor::pieceAt(image, { image.getX() + image.getWidth() * 0.5f, image.getY() + image.getHeight() * 0.05f }) == -1,
              "drums panel: the space between them picks nothing");
        check(Editor::pieceForVoice(dr::rim) == Editor::snarePiece && Editor::pieceForVoice(dr::openHat) == Editor::hatPiece
                  && Editor::pieceForVoice(dr::crash2) == Editor::crash2Piece && Editor::getPieces()[Editor::clapPiece].width == 0.0f,
              "drums panel: the rim is the snare's, the open hat the hat's; the clap is on the Pads page only");

        {
            const juce::String keys = "QWEASDZXC";
            const std::array<int, 9> keyVoices { dr::crash, dr::crash2, dr::ride, dr::tomHigh, dr::tomMid, dr::tomLow, dr::kick, dr::snare, dr::closedHat };
            const dr::InputMap fresh;
            bool everyKey = true;

            for (int i = 0; i < keys.length(); ++i)
                everyKey = everyKey && fresh.voiceForKey(keys[i]) == keyVoices[static_cast<size_t>(i)]
                           && fresh.voiceForKey(juce::CharacterFunctions::toLowerCase(keys[i])) == keyVoices[static_cast<size_t>(i)];

            check(everyKey && fresh.voiceForKey('P') == -1 && fresh.getPad(dr::kick) == dr::InputMap::noPad && fresh.isDefault(),
                  "drum keys: by default Q W E / A S D / Z X C play the design's drums, and no pad is set");
        }

        // --- DJR Drums: keys and pads of the user's own -------------------
        {
            dr::InputMap map;
            check(map.setKey(dr::kick, 'p') && map.getKey(dr::kick) == 'P' && map.voiceForKey('p') == dr::kick && map.voiceForKey('Z') == -1,
                  "drum keys: a drum takes a new key, either case, and lets the old one go");
            check(map.setKey(dr::clap, 'P') && map.getKey(dr::kick) == dr::InputMap::noKey && map.voiceForKey('P') == dr::clap,
                  "drum keys: a key given to another drum is taken from the first - one key, one drum");
            check(! map.setKey(dr::kick, juce::KeyPress::escapeKey) && ! map.setKey(dr::kick, juce::KeyPress::backspaceKey)
                      && map.setKey(dr::kick, '1') && map.voiceForKey('1') == dr::kick,
                  "drum keys: Escape and Backspace are kept for the panel; a number key will do");

            const auto pad = dr::InputMap::padSource(10, 44);
            check(pad == 9 * 128 + 44 && dr::InputMap::padSource(0, 44) == dr::InputMap::noPad && dr::InputMap::padSource(10, 128) == dr::InputMap::noPad
                      && dr::InputMap::padName(pad) == juce::String::fromUTF8("Ch 10 \xc2\xb7 G#1"),
                  "drum pads: a pad is its channel and note, named as the piano roll names notes");

            check(! map.learnFrom(pad) && map.voiceForPad(pad) == -1, "drum pads: a pad struck while nothing is learning changes nothing");
            map.startLearning(dr::kick);
            check(map.getLearningVoice() == dr::kick && map.learnFrom(pad) && map.getPad(dr::kick) == pad && map.getLearningVoice() == -1,
                  "drum pads: learning, the next pad struck becomes the drum's, and learning ends");
            map.startLearning(dr::snare);
            map.learnFrom(pad);
            check(map.getPad(dr::snare) == pad && map.getPad(dr::kick) == dr::InputMap::noPad,
                  "drum pads: a pad learned for another drum is taken from the first");

            const auto file = juce::File::createTempFile("drums-input-check.json");
            const auto versionBefore = map.getVersion();
            map.setPad(dr::crash2, dr::InputMap::padSource(1, 49));
            check(map.getVersion() != versionBefore && map.save(file), "drum pads: a change is counted, and the map is written");

            dr::InputMap loaded;
            check(loaded.load(file) && loaded.getKey(dr::clap) == 'P' && loaded.getKey(dr::kick) == '1' && loaded.getPad(dr::snare) == pad
                      && loaded.getPad(dr::crash2) == dr::InputMap::padSource(1, 49) && loaded.getKey(dr::snare) == 'X' && ! loaded.isDefault(),
                  "drum keys: keys and pads come back as they were saved");

            loaded.fromVar(juce::JSON::parse(R"({"kick":{"key":81},"crash":{"channel":99,"note":3}})"));
            check(loaded.getKey(dr::kick) == 'Q' && loaded.getKey(dr::crash) == dr::InputMap::noKey && loaded.getPad(dr::crash) == dr::InputMap::noPad
                      && loaded.getKey(dr::snare) == 'X',
                  "drum keys: a hand-edited file with a key twice keeps it once, and a bad pad is dropped");

            loaded.resetToDefaults();
            check(loaded.isDefault(), "drum keys: reset puts back Q W E / A S D / Z X C and clears the pads");
            file.deleteFile();
        }

        // --- DJR Drums: pads remapped before they are heard and recorded --
        {
            juce::AudioDeviceManager devices;
            djr::Transport padTransport;
            djr::MidiEngine midi(devices, padTransport);
            std::array<int, djr::MidiEngine::numNoteSources> table;
            table.fill(-1);
            table[static_cast<size_t>(dr::InputMap::padSource(10, 44))] = dr::noteForVoice(dr::kick);
            midi.setHardwareNoteMap(table);
            midi.setRecordingArmed(true);

            const auto before = midi.getHardwareNoteCount();
            padTransport.setPositionBeats(1.0);
            midi.receiveHardwareMessage(juce::MidiMessage::noteOn(10, 44, 0.9f));
            padTransport.setPositionBeats(1.25);
            midi.receiveHardwareMessage(juce::MidiMessage::noteOff(10, 44));
            midi.receiveHardwareMessage(juce::MidiMessage::noteOn(1, 44, 0.9f));
            midi.receiveHardwareMessage(juce::MidiMessage::noteOff(1, 44));
            const auto recorded = midi.takeRecordedNotes();

            check(recorded.size() == 2 && recorded[0].pitch == dr::noteForVoice(dr::kick) && recorded[1].pitch == 44,
                  "drum pads: a mapped pad is recorded as the drum it plays; the same note on another channel stays itself");
            check(midi.getHardwareNoteCount() == before + 2 && midi.getLastHardwareSource() == dr::InputMap::padSource(1, 44),
                  "drum pads: what the controller sent is kept as it sent it, for learning");

            midi.clearHardwareNoteMap();
            midi.receiveHardwareMessage(juce::MidiMessage::noteOn(10, 44, 0.9f));
            midi.receiveHardwareMessage(juce::MidiMessage::noteOff(10, 44));
            const auto cleared = midi.takeRecordedNotes();
            check(cleared.size() == 1 && cleared[0].pitch == 44, "drum pads: with the map cleared a pad is its own note again");
        }

        const juce::Rectangle<float> padArea(12.0f, 106.0f, 724.0f, 400.0f);
        bool everyPad = true;
        juce::Array<int> padVoices;

        for (int cell = 0; cell < Editor::padColumns * Editor::padRows; ++cell)
        {
            const auto voice = Editor::getPadOrder()[static_cast<size_t>(cell)];
            everyPad = everyPad && Editor::padVoiceAt(padArea, Editor::padBounds(padArea, cell).getCentre()) == voice;

            if (voice >= 0)
                padVoices.addIfNotAlreadyThere(voice);
        }

        check(everyPad && padVoices.size() == dr::numVoices, "drums panel: each pad strikes its own voice, and every voice has one");
        check(Editor::padVoiceAt(padArea, { Editor::padBounds(padArea, 0).getRight() + 5.0f, Editor::padBounds(padArea, 0).getCentreY() }) == -1,
              "drums panel: the gap between pads strikes nothing");

        check(juce::approximatelyEqual(Editor::fitScale(2000), 1.0f) && Editor::fitScale(724) < 0.85f
                  && Editor::designHeight * Editor::fitScale(724) + 100 <= 724 && Editor::fitScale(300) == 0.75f,
              "drums panel: it opens whole on a laptop's screen, at full size where there is room");

        check(djr::PluginKeyboard::ownPanelHasKeys(true, false) && ! djr::PluginKeyboard::ownPanelHasKeys(false, false)
                  && ! djr::PluginKeyboard::ownPanelHasKeys(true, true),
              "drums panel: with the keyboard button on, the panel has the keys while it has the focus and no text box does");

        djr::DrumsProcessor drums;
        drums.prepareToPlay(48000.0, 512);
        juce::AudioBuffer<float> out(2, 512);
        juce::MidiBuffer none;
        drums.hitPad(dr::snare, 0.9f);
        drums.processBlock(out, none);
        check(out.getMagnitude(0, 0, 512) > 0.02f && drums.getHitCount(dr::snare) == 1
                  && std::abs(drums.getLastHitVelocity(dr::snare) - 0.9f) < 0.01f,
              "drums panel: a pad struck on the panel sounds and lights up");

        juce::MidiBuffer song;
        song.addEvent(juce::MidiMessage::noteOn(10, 42, 0.5f), 100);
        drums.processBlock(out, song);
        drums.processBlock(out, none);
        check(drums.getHitCount(dr::closedHat) == 1 && drums.getHitCount(dr::snare) == 1,
              "drums panel: a note from the song lights its pad too, once");

        {
            djr::DrumsProcessor routed;
            std::vector<std::pair<int, float>> sent;
            routed.onPanelStrike = [&] (int voice, float velocity) { sent.emplace_back(voice, velocity); };
            routed.prepareToPlay(48000.0, 512);
            routed.strikeFromPanel(dr::kick, 0.7f);
            routed.processBlock(out, none);
            check(sent.size() == 1 && sent[0].first == dr::kick && std::abs(sent[0].second - 0.7f) < 1.0e-6f && routed.getHitCount(dr::kick) == 0,
                  "drums panel: with the app listening, a strike on the panel goes to it, to be played as a key would");
        }

        std::unique_ptr<juce::AudioProcessorEditor> panel(drums.createEditorIfNeeded());
        auto* editor = dynamic_cast<Editor*>(panel.get());
        check(editor != nullptr && editor->getView() == Editor::View::kit && editor->getSelectedVoice() == dr::snare
                  && editor->getWidth() == juce::roundToInt(Editor::designWidth * editor->getScale()),
              "drums panel: it opens on the kit, on the snare, at a size that fits");

        if (editor != nullptr)
        {
            editor->selectVoice(dr::openHat);
            editor->strikePiece(Editor::hatPiece, 0.8f);
            drums.processBlock(out, none);
            check(editor->getSelectedVoice() == dr::openHat && drums.getHitCount(dr::openHat) == 1 && drums.getHitCount(dr::closedHat) == 1,
                  "drums panel: the hi-hat set to Open plays the open hat");

            editor->showView(Editor::View::pads);
            editor->selectVoice(dr::clap);
            check(editor->getView() == Editor::View::pads && editor->getSelectedVoice() == dr::clap,
                  "drums panel: it switches to the pads and to a voice that is only there");

            editor->setScale(1.25f);
            check(editor->getWidth() == juce::roundToInt(Editor::designWidth * 1.25f) && editor->getHeight() == juce::roundToInt(Editor::designHeight * 1.25f),
                  "drums panel: it can be drawn larger, as a whole");

            const auto before = drums.getHitCount(dr::kick);
            check(! editor->keyPressed(juce::KeyPress('z')) && (drums.processBlock(out, none), drums.getHitCount(dr::kick) == before),
                  "drums panel: without the keyboard button the keys are left to the rest of the app");

            {
                auto& shared = dr::InputMap::shared();
                shared.resetToDefaults();
                editor->listenForKey(dr::kick);
                check(editor->getKeyListenVoice() == dr::kick && editor->keyPressed(juce::KeyPress('m'))
                          && shared.getKey(dr::kick) == 'M' && editor->getKeyListenVoice() == -1 && editor->keyPlaying(dr::kick) == 'M',
                      "drums panel: Set, then a key - the kick is played by it from then on");

                editor->listenForKey(dr::kick);
                editor->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
                check(shared.getKey(dr::kick) == 'M' && editor->getKeyListenVoice() == -1, "drums panel: Escape gives up and keeps the key");

                editor->listenForKey(dr::kick);
                editor->keyPressed(juce::KeyPress(juce::KeyPress::backspaceKey));
                check(shared.getKey(dr::kick) == dr::InputMap::noKey && editor->keyPlaying(dr::kick) == 0,
                      "drums panel: Backspace takes the drum's key away");

                editor->selectVoice(dr::rim);
                check(editor->voicePlayedFor(dr::snare) == dr::rim && editor->keyPlaying(dr::rim) == 'X' && editor->keyPlaying(dr::snare) == 0,
                      "drums panel: the snare's key plays the sidestick once that is picked, and says so");

                shared.setKey(dr::rim, 'V');
                check(editor->voicePlayedFor(dr::rim) == dr::rim && editor->keyPlaying(dr::rim) == 'V',
                      "drums panel: a key of the sidestick's own plays it whatever is picked");
                shared.resetToDefaults();
            }
            drums.editorBeingDeleted(editor);
        }
    }

    // --- DJR Synth: parameters ----------------------------------------------
    {
        using namespace djr::synth;

        juce::StringArray ids;
        auto roundTrips = true;
        auto defaultsInRange = true;

        for (int i = 0; i < numParams; ++i)
        {
            const auto& info = getParamInfo(i);
            ids.addIfNotAlreadyThere(info.id);
            defaultsInRange = defaultsInRange && info.defaultValue >= info.minimum && info.defaultValue <= info.maximum;

            for (const auto position : { 0.0f, 0.2f, 0.5f, 0.8f, 1.0f })
            {
                const auto value = fromNormalised(i, position);
                roundTrips = roundTrips && std::abs(fromNormalised(i, toNormalised(i, value)) - value)
                                               <= 0.001f * (info.maximum - info.minimum);
            }
        }

        check(ids.size() == numParams, "synth: every parameter has an id of its own");
        check(defaultsInRange, "synth: every default is inside its range");
        check(roundTrips, "synth: a value survives the trip to a knob position and back");
        check(std::abs(fromNormalised(filterCutoff, 0.5f) - 800.0f) < 1.0f,
              "synth: the middle of the cutoff knob is the middle to the ear, not of the range");
        // Automation lanes are saved by number, so these two may never move.
        check(osc1Wave == 0 && filterCutoff == 18 && masterVolume == 51,
              "synth: parameters keep the numbers projects have been saved with");

        Parameter cutoff(filterCutoff);
        check(std::abs(fromNormalised(filterCutoff, cutoff.getValueForText("1.5 kHz")) - 1500.0f) < 2.0f,
              "synth: a typed value is read with its unit");
        Parameter wave(osc1Wave);
        check(wave.getNumSteps() == 4 && wave.getAllValueStrings().size() == 4, "synth: a choice offers its names");
        cutoff.set(std::numeric_limits<float>::quiet_NaN());
        check(std::isfinite(cutoff.get()), "synth: a value that is not a number is refused");
    }

    // --- DJR Synth: the engine ----------------------------------------------
    {
        using namespace djr::synth;

        constexpr auto rate = 48000.0;
        using Events = std::vector<std::pair<int, juce::MidiMessage>>;
        const auto on = [] (int note, int velocity = 100)
        {
            return juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(velocity));
        };
        const auto off = [] (int note) { return juce::MidiMessage::noteOff(1, note); };

        // Left channel of `length` samples, with the events at their own times.
        const auto renderWith = [] (SynthEngine& engine, const Values& values, const Events& events, int length, int block)
        {
            std::vector<float> output;
            juce::AudioBuffer<float> buffer(2, block);

            for (int start = 0; start < length; start += block)
            {
                juce::MidiBuffer midi;

                for (const auto& [time, message] : events)
                    if (time >= start && time < start + block)
                        midi.addEvent(message, time - start);

                engine.process(buffer, midi, values);
                output.insert(output.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + block);
            }

            return output;
        };

        const auto render = [&] (const Values& values, const Events& events, int length, int block = 256)
        {
            SynthEngine engine;
            engine.prepare(rate);
            return renderWith(engine, values, events, length, block);
        };

        const auto peakOf = [] (const std::vector<float>& audio, size_t from, size_t to)
        {
            auto peak = 0.0f;
            for (auto i = from; i < juce::jmin(to, audio.size()); ++i)
                peak = juce::jmax(peak, std::abs(audio[i]));
            return peak;
        };

        const auto rmsOf = [] (const std::vector<float>& audio, size_t from, size_t to)
        {
            auto sum = 0.0;
            for (auto i = from; i < to; ++i)
                sum += static_cast<double>(audio[i]) * audio[i];
            return std::sqrt(sum / static_cast<double>(to - from));
        };

        /** How much of one frequency there is, as an amplitude. */
        const auto amplitudeAt = [] (const std::vector<float>& audio, size_t from, size_t length, double frequency)
        {
            auto real = 0.0, imaginary = 0.0;
            for (size_t i = 0; i < length; ++i)
            {
                const auto window = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * static_cast<double>(i)
                                                         / static_cast<double>(length));
                const auto angle = juce::MathConstants<double>::twoPi * frequency * static_cast<double>(i) / 48000.0;
                real += window * audio[from + i] * std::cos(angle);
                imaginary += window * audio[from + i] * std::sin(angle);
            }
            return 4.0 * std::sqrt(real * real + imaginary * imaginary) / static_cast<double>(length);
        };

        // One plain oscillator, everything else out of the way.
        auto plain = getDefaultValues();
        plain[osc1Wave] = static_cast<float>(Wave::sine);
        plain[osc2Level] = 0.0f;
        plain[filterCutoff] = 20000.0f;
        plain[filterResonance] = 0.0f;
        plain[filterKeyTrack] = 0.0f;
        plain[drift] = 0.0f;
        plain[ampAttack] = 1.0f;
        plain[ampSustain] = 1.0f;
        plain[ampRelease] = 20.0f;

        check(peakOf(render(plain, {}, 4096), 0, 4096) <= 0.0f, "synth: no notes, no sound");

        const auto a4 = render(plain, { { 0, on(69) } }, 24576);
        check(amplitudeAt(a4, 8192, 16384, 440.0) > 0.05 && amplitudeAt(a4, 8192, 16384, 466.16) < 0.001,
              "synth: A4 sounds at 440 Hz and nowhere near the next note up");

        auto octaveUp = plain;
        octaveUp[osc1Octave] = 1.0f;
        octaveUp[osc1Semi] = -12.0f;
        check(amplitudeAt(render(octaveUp, { { 0, on(69) } }, 24576), 8192, 16384, 440.0) > 0.05,
              "synth: an octave up and twelve semitones down is where it started");

        const auto soft = render(plain, { { 0, on(69, 30) } }, 8192);
        const auto hard = render(plain, { { 0, on(69, 120) } }, 8192);
        check(rmsOf(hard, 2048, 8192) > 1.8 * rmsOf(soft, 2048, 8192), "synth: a harder hit is louder");
        auto noVelocity = plain;
        noVelocity[velocityAmount] = 0.0f;
        check(std::abs(rmsOf(render(noVelocity, { { 0, on(69, 30) } }, 8192), 2048, 8192)
                       - rmsOf(render(noVelocity, { { 0, on(69, 120) } }, 8192), 2048, 8192)) < 1.0e-4,
              "synth: with velocity turned down every hit is the same");

        // The sample the note is written on, not the block it is in.
        const auto late = render(plain, { { 1103, on(69) } }, 2048, 1024);
        check(peakOf(late, 0, 1103) <= 0.0f && peakOf(late, 1103, 1200) > 0.0f,
              "synth: a note starts on its own sample, not at the top of the block");

        const auto release = render(plain, { { 0, on(69) }, { 4800, off(69) } }, 24000);
        check(peakOf(release, 3000, 4800) > 0.05f && peakOf(release, 12000, 24000) < 1.0e-4f,
              "synth: a note let go dies away");

        // Aliasing: a bright saw high up, everything that is not a harmonic.
        for (const auto wave : { Wave::saw, Wave::pulse, Wave::triangle })
        {
            auto bright = plain;
            bright[osc1Wave] = static_cast<float>(wave);
            constexpr auto note = 100;
            const auto fundamental = 440.0 * std::pow(2.0, (note - 69) / 12.0);
            const auto audio = render(bright, { { 0, on(note) } }, 16384);
            const auto reference = amplitudeAt(audio, 8192, 8192, fundamental);
            auto worst = 0.0;

            for (auto frequency = 100.0; frequency < 12000.0; frequency += 5.8)
            {
                const auto harmonic = frequency / fundamental;

                if (std::abs(harmonic - std::round(harmonic)) * fundamental > 40.0)
                    worst = juce::jmax(worst, amplitudeAt(audio, 8192, 8192, frequency));
            }

            const auto db = juce::Decibels::gainToDecibels(worst / reference);
            std::cout << "DIAG synth aliasing, wave " << static_cast<int>(wave) << ": " << db << " dB\n";
            check(db < -38.0, "synth: what a high, bright note folds back stays far below it");
        }

        // Filter ---------------------------------------------------------------
        auto saw = plain;
        saw[osc1Wave] = static_cast<float>(Wave::saw);
        auto dark = saw;
        dark[filterCutoff] = 300.0f;
        const auto brightness = [&] (const Values& values)
        {
            const auto audio = render(values, { { 0, on(57) } }, 16384);
            return amplitudeAt(audio, 8192, 8192, 220.0 * 12.0);
        };
        check(brightness(dark) < 0.01 * brightness(saw), "synth: closing the filter takes the top away");

        auto enveloped = dark;
        enveloped[filterEnvAmount] = 0.8f;
        enveloped[modSustain] = 1.0f;
        check(brightness(enveloped) > 10.0 * brightness(dark), "synth: the filter envelope opens it");

        auto tamed = true;

        for (const auto kind : { FilterKind::low24, FilterKind::low12, FilterKind::band, FilterKind::high })
        {
            auto extreme = saw;
            extreme[filterType] = static_cast<float>(kind);
            extreme[filterResonance] = 1.0f;
            extreme[filterDrive] = 1.0f;
            extreme[filterCutoff] = 500.0f;
            extreme[lfo1Shape] = static_cast<float>(LfoShape::random);
            extreme[lfo1Rate] = 20.0f;
            extreme[lfo1Amount] = 1.0f;
            extreme[lfo1Target] = static_cast<float>(LfoTarget::cutoff);
            extreme[unisonVoices] = 7.0f;
            extreme[masterVolume] = 12.0f;

            for (const auto sample : render(extreme, { { 0, on(36, 127) }, { 0, on(48, 127) }, { 0, on(60, 127) } }, 48000))
                tamed = tamed && std::isfinite(sample) && std::abs(sample) <= 1.0f;
        }

        check(tamed, "synth: the wildest filter settings stay finite and inside full scale");

        // Voices -----------------------------------------------------------------
        const auto voicesAfter = [&] (const Values& values, const Events& events, int length)
        {
            SynthEngine engine;
            engine.prepare(rate);
            renderWith(engine, values, events, length, 256);
            return engine.getNumActiveVoices();
        };

        check(voicesAfter(plain, { { 0, on(60) }, { 0, on(64) }, { 0, on(67) } }, 2048) == 3,
              "synth: a chord is as many voices as it has notes");

        Events cluster;
        for (int i = 0; i < 24; ++i)
            cluster.push_back({ i * 10, on(40 + i) });
        check(voicesAfter(plain, cluster, 2048) == SynthEngine::maxVoices,
              "synth: more notes than voices takes over the oldest, never more than there are");

        auto monoValues = plain;
        monoValues[voiceMode] = static_cast<float>(VoiceMode::mono);
        check(voicesAfter(monoValues, { { 0, on(60) }, { 500, on(64) } }, 2048) == 1, "synth: mono plays one note at a time");

        const auto fallback = render(monoValues, { { 0, on(57) }, { 2000, on(69) }, { 6000, off(69) } }, 32768);
        check(amplitudeAt(fallback, 16384, 8192, 220.0) > 0.05 && amplitudeAt(fallback, 16384, 8192, 440.0) < 0.01,
              "synth: mono falls back to the key still held");

        auto gliding = monoValues;
        gliding[glideTime] = 1000.0f;
        const auto glide = render(gliding, { { 0, on(57) }, { 4800, on(69) } }, 96000);
        check(amplitudeAt(glide, 80000, 8192, 440.0) > 0.05 && amplitudeAt(glide, 8000, 4096, 440.0) < 0.02,
              "synth: glide takes its time to arrive, and does arrive");

        check(voicesAfter(plain, { { 0, juce::MidiMessage::controllerEvent(1, 64, 127) }, { 10, on(60) }, { 500, off(60) } }, 24000) == 1,
              "synth: the pedal holds a note its key has left");
        check(voicesAfter(plain, { { 0, juce::MidiMessage::controllerEvent(1, 64, 127) }, { 10, on(60) }, { 500, off(60) },
                                   { 1000, juce::MidiMessage::controllerEvent(1, 64, 0) } }, 24000) == 0,
              "synth: and lets it go when it comes up");
        check(voicesAfter(plain, { { 0, on(60) }, { 500, juce::MidiMessage::allNotesOff(1) } }, 24000) == 0,
              "synth: a stop lets everything go");

        const auto bent = render(plain, { { 0, juce::MidiMessage::pitchWheel(1, 16383) }, { 0, on(67) } }, 32768);
        check(amplitudeAt(bent, 16384, 8192, 440.0) > 0.05, "synth: the wheel bends by the range it is set to");

        // A note taken over mid-flight must not jump.
        auto steal = plain;
        // A quarter of a cycle off a zero crossing, where a jump would show.
        const auto retrigger = render(steal, { { 0, on(57) }, { 6055, on(57) } }, 12000);
        auto largestStep = 0.0f;
        for (size_t i = 6040; i < 6200; ++i)
            largestStep = juce::jmax(largestStep, std::abs(retrigger[i] - retrigger[i - 1]));
        check(largestStep < 0.02f, "synth: the same key again does not click");

        // Repeatability ------------------------------------------------------------
        auto busy = saw;
        busy[unisonVoices] = 5.0f;
        busy[drift] = 1.0f;
        busy[noiseLevel] = 0.3f;
        busy[lfo1Shape] = static_cast<float>(LfoShape::random);
        busy[lfo1Amount] = 0.5f;
        busy[chorusMix] = busy[delayMix] = busy[reverbMix] = 0.4f;
        const Events phrase { { 0, on(48) }, { 3000, on(55) }, { 9000, off(48) }, { 12000, off(55) } };
        SynthEngine repeated;
        repeated.prepare(rate);
        const auto firstPass = renderWith(repeated, busy, phrase, 48000, 256);
        repeated.reset();
        const auto secondPass = renderWith(repeated, busy, phrase, 48000, 256);
        check(firstPass == secondPass, "synth: two renders of the same part are the same, sample for sample");

        auto echo = plain;
        echo[delayMix] = 0.8f;
        echo[delayTime] = 250.0f;
        echo[delayFeedback] = 0.5f;
        echo[ampRelease] = 5.0f;
        const auto echoed = render(echo, { { 0, on(69) }, { 960, off(69) } }, 48000);
        check(peakOf(echoed, 4800, 11000) < 0.001f && peakOf(echoed, 11500, 14000) > 0.01f,
              "synth: the delay repeats what was played, when it says it will");

        // Other sample rates are the same instrument.
        auto everyRate = true;

        for (const auto other : { 22050.0, 44100.0, 96000.0, 192000.0 })
        {
            SynthEngine engine;
            engine.prepare(other);
            for (const auto sample : renderWith(engine, busy, phrase, 24000, 333))
                everyRate = everyRate && std::isfinite(sample) && std::abs(sample) <= 1.0f;
        }

        check(everyRate, "synth: runs at every sample rate, in blocks of any length");
    }

    // --- DJR Synth: the plugin ------------------------------------------------
    {
        using namespace djr::synth;

        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("djr_synth_presets_test");
        folder.deleteRecursively();

        djr::SynthProcessor synth;
        synth.setPresetFolder(folder);
        synth.setPlayConfigDetails(0, 2, 48000.0, 256);
        synth.prepareToPlay(48000.0, 256);

        check(djr::SynthProcessor::matches(djr::SynthProcessor::getDescription())
                  && djr::SynthProcessor::getDescription().isInstrument,
              "synth: is an instrument, and knows its own description");
        check(! djr::MidiSamplerProcessor::matches(djr::SynthProcessor::getDescription()),
              "synth: is not mistaken for the sampler");
        check(synth.getParameters().size() == numParams, "synth: every control can be automated");

        juce::AudioBuffer<float> buffer(2, 256);
        const auto runBlocks = [&] (int count, juce::MidiBuffer midi = {})
        {
            auto peak = 0.0f;
            for (int i = 0; i < count; ++i)
            {
                synth.processBlock(buffer, midi);
                midi.clear();
                peak = juce::jmax(peak, buffer.getMagnitude(0, 256));
            }
            return peak;
        };

        // Every sound in the box -----------------------------------------------
        juce::StringArray names;
        auto audible = true, inRange = true;

        for (int i = 0; i < static_cast<int>(synth.getPresets().size()); ++i)
        {
            synth.loadPreset(i);
            synth.reset();
            names.addIfNotAlreadyThere(synth.getPresetName());

            juce::MidiBuffer chord;
            for (const auto note : { 48, 60, 64, 67 })
                chord.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(110)), 0);

            const auto peak = runBlocks(300, chord);
            audible = audible && peak > 0.05f;
            inRange = inRange && peak <= 1.0f;

            if (peak <= 0.05f || peak > 1.0f)
                std::cout << "DIAG synth preset " << synth.getPresetName() << " peaks at " << peak << "\n";
        }

        check(names.size() == static_cast<int>(synth.getPresets().size()) && names.size() >= 20,
              "synth: the factory sounds all have names of their own");
        check(audible, "synth: every factory sound can be heard");
        check(inRange, "synth: no factory sound goes past full scale");

        synth.loadPreset(0);
        synth.stepPreset(-1);
        check(synth.getCurrentPreset() == static_cast<int>(synth.getPresets().size()) - 1,
              "synth: stepping back from the first preset goes round to the last");
        synth.stepPreset(1);
        check(synth.getCurrentPreset() == 0, "synth: and forward again to the first");

        // Saving ----------------------------------------------------------------
        check(! synth.isPresetModified(), "synth: a preset just loaded is not marked as changed");
        synth.getParam(filterCutoff).setValueNotifyingHost(0.31f);
        check(synth.isPresetModified(), "synth: a moved knob marks it");

        const auto factoryCount = synth.getPresets().size();
        const auto saved = synth.getValues();
        check(synth.savePreset("My Sound") && synth.getPresets().size() == factoryCount + 1
                  && synth.getPresetName() == "My Sound" && ! synth.isPresetModified(),
              "synth: a saved sound joins the list and becomes the current one");
        check(! synth.savePreset("   ") && ! synth.savePreset("..") && synth.getPresets().size() == factoryCount + 1,
              "synth: a name that cannot be a file is refused");
        synth.loadPreset(4);
        check(! synth.savePreset("my sound"), "synth: saving over a different preset of the same name is refused");
        for (int i = 0; i < static_cast<int>(synth.getPresets().size()); ++i)
            if (synth.getPresets()[static_cast<size_t>(i)].name == "My Sound")
                synth.loadPreset(i);
        check(synth.savePreset("My Sound") && synth.getPresets().size() == factoryCount + 1,
              "synth: saving the loaded one again updates it in place");
        synth.savePreset("../../escape");
        check(! folder.getParentDirectory().getParentDirectory().getChildFile("escape.djrsynth").exists()
                  && folder.findChildFiles(juce::File::findFiles, false).size() <= 2,
              "synth: a name with a path in it stays in the preset folder");

        synth.loadPreset(3);
        for (int i = 0; i < static_cast<int>(synth.getPresets().size()); ++i)
            if (synth.getPresets()[static_cast<size_t>(i)].name == "My Sound")
                synth.loadPreset(i);
        check(synth.getValues() == saved, "synth: a saved sound comes back exactly");

        folder.getChildFile("broken.djrsynth").replaceWithText("not a preset <<<");
        check(loadUserPresets(folder).size() <= 2, "synth: a broken preset file is left out, not fatal");
        check(! synth.deletePreset(0) && synth.getPresets().size() >= factoryCount, "synth: a factory sound cannot be deleted");

        // Project state ------------------------------------------------------------
        juce::MemoryBlock state;
        synth.getParam(osc1Wave).setValueNotifyingHost(1.0f);
        const auto before = synth.getValues();
        synth.getStateInformation(state);

        djr::SynthProcessor reopened;
        reopened.setPresetFolder(folder);
        reopened.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        check(reopened.getValues() == before, "synth: a project brings the sound back exactly");
        check(reopened.getPresetName() == "My Sound" && reopened.isPresetModified(),
              "synth: and still says which preset it came from, and that it was changed");

        reopened.setStateInformation("garbage", 7);
        check(reopened.getValues() == before, "synth: state that is not the synth's is ignored");

        juce::XmlElement partial("Values");
        auto* unknown = partial.createNewChildElement("Param");
        unknown->setAttribute("id", "from.the.future");
        unknown->setAttribute("value", 1.0);
        auto* wild = partial.createNewChildElement("Param");
        wild->setAttribute("id", "filter.cutoff");
        wild->setAttribute("value", 1.0e12);
        const auto recovered = valuesFromXml(partial);
        check(juce::exactlyEqual(recovered[filterCutoff], getParamInfo(filterCutoff).maximum)
                  && juce::exactlyEqual(recovered[ampAttack], getParamInfo(ampAttack).defaultValue),
              "synth: an unknown parameter is skipped, a wild value clamped, a missing one left at its default");

        // Panel keyboard -------------------------------------------------------------
        synth.loadPreset(0);
        synth.reset();
        runBlocks(2);
        synth.pressKey(60, 0.8f);
        synth.releaseKey(60);       // both before the audio thread next looks
        runBlocks(1);
        check(synth.isNoteHeld(60), "synth: a click on a key too quick to span a block still plays it");
        runBlocks(1);
        check(! synth.isNoteHeld(60), "synth: and then lets it go");
        check(runBlocks(1) > 0.0f, "synth: having made a sound");

        // Automation arrives on the audio thread, through the host's index.
        synth.getParameters()[filterCutoff]->setValue(0.0f);
        check(synth.getParam(filterCutoff).get() <= 20.5f, "synth: automation reaches the parameter it names");

        // The panel ------------------------------------------------------------------
        {
            const std::unique_ptr<juce::AudioProcessorEditor> editor(synth.createEditorIfNeeded());
            check(dynamic_cast<djr::SynthEditor*>(editor.get()) != nullptr && editor->getWidth() > 0, "synth: opens its own panel");

            auto inside = true;
            std::function<void(juce::Component&)> walk = [&] (juce::Component& parent)
            {
                for (auto* child : parent.getChildren())
                {
                    if (child->isVisible())
                        inside = inside && ! child->getBounds().isEmpty()
                                        && parent.getLocalBounds().contains(child->getBounds());
                    walk(*child);
                }
            };
            walk(*editor);
            check(inside, "synth: every control on the panel has a place, inside what holds it");

            std::vector<juce::Slider*> dials;
            std::function<void(juce::Component&)> collect = [&] (juce::Component& parent)
            {
                for (auto* child : parent.getChildren())
                {
                    if (auto* slider = dynamic_cast<juce::Slider*>(child))
                        dials.push_back(slider);
                    collect(*child);
                }
            };
            collect(*editor);

            // Turned all the way up one by one: each must move exactly one
            // parameter, and between them every one that is not a choice.
            auto choices = 0;
            for (int i = 0; i < numParams; ++i)
                choices += getParamInfo(i).unit == ParamInfo::Unit::choice ? 1 : 0;

            std::set<int> reached;
            auto oneEach = true;

            for (auto* dial : dials)
            {
                const auto was = synth.getValues();
                dial->setValue(dial->getValue() > 0.5 ? 0.0 : 1.0, juce::sendNotificationSync);
                const auto now = synth.getValues();
                auto moved = 0;

                for (int i = 0; i < numParams; ++i)
                    if (! juce::exactlyEqual(was[static_cast<size_t>(i)], now[static_cast<size_t>(i)]))
                    {
                        ++moved;
                        reached.insert(i);
                    }

                oneEach = oneEach && moved == 1;
            }

            check(oneEach, "synth: every knob moves one parameter and only that one");
            check(static_cast<int>(reached.size()) == numParams - choices,
                  "synth: every parameter with a range has a knob on the panel");

            synth.loadPreset(5);
            dynamic_cast<djr::SynthEditor*>(editor.get())->refreshControls();
            auto follows = true;
            for (size_t i = 0; i < dials.size(); ++i)
                follows = follows && dials[i]->getValue() >= 0.0;
            check(follows && std::any_of(dials.begin(), dials.end(), [&] (juce::Slider* dial)
                  { return std::abs(dial->getValue() - synth.getParam(filterCutoff).getValue()) < 1.0e-4; }),
                  "synth: loading a preset moves the knobs");
        }

        folder.deleteRecursively();
    }

    // --- PluginDialogGuard: a plugin's modal dialog is not left behind -----
    // While such a dialog is open the message thread is inside it, so a dialog
    // that ends up behind the plugin window looks like the whole app hanging
    // (synthv1's Load and Save preset).
    {
        using Window = djr::PluginDialogGuard::Window;
        const Window studio { 1, true, false };
        const Window plugin { 2, true, false };
        const Window dialog { 3, true, true };
        const Window question { 4, true, true };
        const Window browser { 5, false, false };
        const auto raise = [] (std::vector<Window> windows, std::uint32_t active)
        {
            return djr::PluginDialogGuard::dialogToRaise(windows, active);
        };

        check(raise({ studio, plugin, dialog }, plugin.id) == dialog.id,
              "plugin dialog: clicking the plugin window brings its dialog back");
        check(raise({ studio, plugin, dialog }, studio.id) == dialog.id,
              "plugin dialog: so does clicking the studio window");
        check(raise({ studio, plugin, dialog }, dialog.id) == 0,
              "plugin dialog: a dialog in front is left alone");
        check(raise({ studio, plugin, dialog, question }, plugin.id) == question.id,
              "plugin dialog: the newest dialog is the one waiting for an answer");
        check(raise({ studio, plugin, dialog, question }, dialog.id) == 0,
              "plugin dialog: two dialogs do not fight over the focus");
        check(raise({ studio, plugin, dialog, browser }, browser.id) == 0,
              "plugin dialog: another application keeps the focus it was given");
        check(raise({ studio, plugin }, plugin.id) == 0,
              "plugin dialog: with no dialog open, nothing is raised");
    }

    // --- An LV2 plugin made again at a new rate is made after the old one goes
    // JUCE makes a fresh instance on every prepareToPlay. It used to make the new
    // one first: synthv1 and its siblings keep their settings behind one pointer
    // each instance sets and each clears, so the survivor was left without them,
    // and its Open and Save buttons did nothing at all.
    {
        juce::LV2PluginFormat format;
        format.searchPathsForPlugins(juce::FileSearchPath(DJR_TEST_LV2_DIR), true, false);
        juce::OwnedArray<juce::PluginDescription> found;
        format.findAllTypesForFile(found, "https://djr-studio.invalid/test/instance-order");
        check(found.size() == 1, "lv2 instance order: the test plugin is found");

        auto* library = dlopen(DJR_TEST_LV2_DIR "/instance_order.lv2/instance_order.so", RTLD_NOW | RTLD_NOLOAD);
        juce::String error;
        auto plugin = found.isEmpty() ? nullptr : format.createInstanceFromDescription(*found[0], 44100.0, 512, error);
        library = library != nullptr ? library : dlopen(DJR_TEST_LV2_DIR "/instance_order.lv2/instance_order.so", RTLD_NOW | RTLD_NOLOAD);
        check(plugin != nullptr && library != nullptr, "lv2 instance order: the test plugin is made (" + error + ")");

        if (plugin != nullptr && library != nullptr)
        {
            using Count = int (*)();
            const auto count = [library] (const char* name) { return reinterpret_cast<Count>(dlsym(library, name))(); };
            reinterpret_cast<void (*)()>(dlsym(library, "instance_order_reset"))();

            plugin->prepareToPlay(48000.0, 256);
            check(count("instance_order_created") == 1, "lv2 instance order: preparing makes the plugin again");
            check(count("instance_order_most_alive") == 1, "lv2 instance order: the old instance goes before the new one comes");
            check(count("instance_order_alive") == 1, "lv2 instance order: and one is left");

            plugin->prepareToPlay(44100.0, 128);
            check(count("instance_order_most_alive") == 1 && count("instance_order_alive") == 1,
                  "lv2 instance order: every time");

            plugin.reset();
            check(count("instance_order_alive") == 0, "lv2 instance order: and none once it is deleted");
        }
    }

    // --- Lv2UiLibraryPinning: pins a bundle's libraries once, idempotently -
    // A synthetic bundle, not a real installed plugin: a real LV2 plugin
    // (AVLdrumkits, used to diagnose the bug this exists for) is a
    // local-machine convenience, not something CI has installed. This test
    // builds its own tiny bundle out of files guaranteed to exist wherever
    // this test binary itself can build and link: a real ELF shared library
    // (this test target already links libasound, so it is on disk wherever
    // this binary is) copied in as the "plugin's" own .so, under a
    // manifest.ttl this test writes declaring a made-up URI - through a
    // @prefix shorthand, not spelled out in full, because that is how a
    // real manifest.ttl is conventionally written (AVLdrumkits' own
    // included) and a first cut of this matched only the spelled-out form:
    // it silently found nothing for every real-world plugin it was ever
    // actually asked about, discovered only once the field report showed
    // this fix had not actually stopped the hang it was meant to.
    {
        const auto tempRoot = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("djr_lv2_pinning_test");
        tempRoot.deleteRecursively();
        const auto bundle = tempRoot.getChildFile("fake.lv2");
        bundle.createDirectory();

        const juce::String fakeUri = "http://example.invalid/fake#plugin";
        bundle.getChildFile("manifest.ttl").replaceWithText(
            "@prefix fake: <http://example.invalid/fake#> .\n\n"
            "fake:plugin\n    a <http://lv2plug.in/ns/lv2core#Plugin> .\n");

        juce::File realLibrary("/usr/lib/x86_64-linux-gnu/libasound.so");

        if (! realLibrary.existsAsFile())
            realLibrary = juce::File("/usr/lib/libasound.so");

        check(realLibrary.existsAsFile(), "a real shared library is available to build the synthetic bundle from");
        realLibrary.copyFileTo(bundle.getChildFile("fake_plugin.so"));

        juce::FileSearchPath searchPaths;
        searchPaths.add(tempRoot);

        juce::PluginDescription fakePlugin;
        fakePlugin.pluginFormatName = "LV2";
        fakePlugin.fileOrIdentifier = fakeUri;

        const auto pinnedBefore = djr::Lv2UiLibraryPinning::getPinnedCount();
        djr::Lv2UiLibraryPinning::pinLibrariesFor(fakePlugin, searchPaths);
        const auto afterFirst = djr::Lv2UiLibraryPinning::getPinnedCount();

        std::cout << "DIAG Lv2UiLibraryPinning pinned count before/after: " << pinnedBefore << "/" << afterFirst << "\n";
        check(afterFirst == pinnedBefore + 1, "pinning a plugin's bundle pins its one real shared library");
        check(djr::Lv2UiLibraryPinning::isPinned(bundle.getChildFile("fake_plugin.so")),
              "the specific library this bundle owns is the one reported pinned");

        djr::Lv2UiLibraryPinning::pinLibrariesFor(fakePlugin, searchPaths);
        check(djr::Lv2UiLibraryPinning::getPinnedCount() == afterFirst,
              "pinning the same plugin again does not pin its library a second time");

        juce::PluginDescription notLv2;
        notLv2.pluginFormatName = "VST3";
        notLv2.fileOrIdentifier = fakeUri;
        djr::Lv2UiLibraryPinning::pinLibrariesFor(notLv2, searchPaths);
        check(djr::Lv2UiLibraryPinning::getPinnedCount() == afterFirst, "a non-LV2 description is a no-op");

        tempRoot.deleteRecursively();
    }

    // --- PluginScanner: LADSPA gets the same "extra Linux locations" -------
    // treatment as VST3/LV2 - neither of these is one of JUCE's own
    // defaults (LADSPAPluginFormat::getDefaultLocationsToSearch() only
    // covers /usr/lib/ladspa, /usr/local/lib/ladspa and ~/.ladspa), but real
    // plugins live there: Debian/Ubuntu's multiarch package directory, and
    // the private copy LMMS bundles for its own effects - see
    // getExtraPathsFor().
    {
        const auto ladspaPaths = djr::PluginScanner::getExtraPathsFor("LADSPA");

        juce::StringArray asStrings;
        for (int i = 0; i < ladspaPaths.getNumPaths(); ++i)
            asStrings.add(ladspaPaths[i].getFullPathName());

        check(asStrings.contains("/usr/lib/x86_64-linux-gnu/ladspa"),
              "LADSPA extra paths include Debian/Ubuntu's multiarch package directory");
        check(asStrings.contains("/usr/lib/x86_64-linux-gnu/lmms/ladspa"),
              "LADSPA extra paths include the private copy LMMS bundles for its own effects");
    }

    // --- PluginShell: the detach-window preference is per-plugin and -------
    // persisted - a real file on disk (see Settings), not just in-memory for
    // this run, so the choice survives closing and reopening the plugin.
    // "DJR_TEST_FORMAT" is not a real plugin format DJR_Studio ever scans,
    // so this can never collide with - or leave behind - a real preference
    // of the user's own.
    {
        juce::PluginDescription pluginA;
        pluginA.pluginFormatName = "DJR_TEST_FORMAT";
        pluginA.fileOrIdentifier = "test://pluginA";

        juce::PluginDescription pluginB;
        pluginB.pluginFormatName = "DJR_TEST_FORMAT";
        pluginB.fileOrIdentifier = "test://pluginB";

        check(! djr::PluginShell::prefersDetachedWindow(pluginA),
              "a plugin defaults to embedded, not detached");

        djr::PluginShell::setPrefersDetachedWindow(pluginA, true);
        check(djr::PluginShell::prefersDetachedWindow(pluginA),
              "setting the preference is read back");
        check(! djr::PluginShell::prefersDetachedWindow(pluginB),
              "a different plugin's preference is untouched");

        djr::PluginShell::setPrefersDetachedWindow(pluginA, false);
        check(! djr::PluginShell::prefersDetachedWindow(pluginA),
              "clearing the preference is read back too");

        // The keyboard toggle is remembered the same way, on its own.
        check(! djr::PluginShell::prefersKeyboard(pluginA), "a plugin is not given the keyboard until asked to");
        djr::PluginShell::setPrefersKeyboard(pluginA, true);
        check(djr::PluginShell::prefersKeyboard(pluginA) && ! djr::PluginShell::prefersKeyboard(pluginB),
              "giving one plugin the keyboard leaves the others alone");
        check(! djr::PluginShell::prefersDetachedWindow(pluginA), "and does not detach its window");
        djr::PluginShell::setPrefersKeyboard(pluginA, false);
        check(! djr::PluginShell::prefersKeyboard(pluginA), "taking it back is remembered too");

        using Keys = djr::PluginKeyboard;
        check(Keys::nextStep(true, false, false) == Keys::Step::giveToPlugin, "plugin keyboard: handed over when its window has the focus");
        check(Keys::nextStep(true, true, false) == Keys::Step::pluginHasIt, "plugin keyboard: left with the plugin once it has it");
        check(Keys::nextStep(true, false, true) == Keys::Step::nothing, "plugin keyboard: a text box of ours keeps it");
        check(Keys::nextStep(false, false, false) == Keys::Step::nothing, "plugin keyboard: other windows keep theirs");
        check(! Keys::isInUse(), "plugin keyboard: nobody has it to begin with");

        // Leaves nothing behind in the user's real settings file.
        djr::PluginShell::setPrefersKeyboard(pluginB, false);
        djr::PluginShell::setPrefersDetachedWindow(pluginB, false);
    }
    // --- ExternalAppBridge::parseJackLspOutput: real `jack_lsp -pt` text ----
    // captured on a live Ubuntu Studio machine with Rakarrack, Hydrogen and
    // Guitarix actually running - not a hand-written fixture shaped to fit
    // whatever the parser happens to expect (see the LADSPA manifest lesson
    // above: a fixture authored by the same hand that wrote the parser is
    // liable to match it by construction, proving nothing about real data).
    // Includes a port name with its own embedded colons and spaces
    // (Midi-Bridge's), the shape that would break a parser that spilt port
    // names on the first colon instead of taking the whole line.
    {
        const juce::String sample =
            "rakarrack:out_1\n"
            "\tproperties: output,\n"
            "\t32 bit float mono audio\n"
            "rakarrack:out_2\n"
            "\tproperties: output,\n"
            "\t32 bit float mono audio\n"
            "Hydrogen:out_L\n"
            "\tproperties: output,\n"
            "\t32 bit float mono audio\n"
            "gx_head_amp:out_0\n"
            "\tproperties: output,\n"
            "\t32 bit float mono audio\n"
            "gx_head_fx:out_0\n"
            "\tproperties: output,\n"
            "\t32 bit float mono audio\n"
            "gx_head_fx:out_1\n"
            "\tproperties: output,\n"
            "\t32 bit float mono audio\n"
            "rakarrack:in_1\n"
            "\tproperties: input,\n"
            "\t32 bit float mono audio\n"
            "gx_head_amp:in_0\n"
            "\tproperties: input,\n"
            "\t32 bit float mono audio\n"
            "Midi-Bridge:Midi Through:(capture_0) Midi Through Port-0\n"
            "\tproperties: output,physical,terminal,\n"
            "\t8 bit raw midi\n"
            "rakarrack:MC out\n"
            "\tproperties: output,\n"
            "\t8 bit raw midi\n"
            "gx_head_amp:midi_in_1\n"
            "\tproperties: input,\n"
            "\t8 bit raw midi\n";

        const auto ports = djr::ExternalAppBridge::parseJackLspOutput(sample);
        std::cout << "DIAG parseJackLspOutput ports found: " << static_cast<int>(ports.size()) << "\n";

        const auto find = [&ports] (const juce::String& name) -> const djr::ExternalAppBridge::JackPortInfo*
        {
            for (const auto& port : ports)
                if (port.name == name)
                    return &port;

            return nullptr;
        };

        check(ports.size() == 11, "every port line in the sample is parsed, none dropped or merged");

        const auto* rakarrackOut1 = find("rakarrack:out_1");
        check(rakarrackOut1 != nullptr && rakarrackOut1->isOutput && rakarrackOut1->isAudio,
              "an audio output port reads as output and audio");

        const auto* gxFxOut1 = find("gx_head_fx:out_1");
        check(gxFxOut1 != nullptr && gxFxOut1->isOutput && gxFxOut1->isAudio,
              "a later client's audio output is still found after several earlier ones");

        const auto* rakarrackIn1 = find("rakarrack:in_1");
        check(rakarrackIn1 != nullptr && ! rakarrackIn1->isOutput,
              "an audio input port does not read as output");

        const auto* rakarrackMidiOut = find("rakarrack:MC out");
        check(rakarrackMidiOut != nullptr && rakarrackMidiOut->isOutput && ! rakarrackMidiOut->isAudio,
              "a MIDI output port reads as output but not audio - what keeps it out of an audio-only connect");

        const auto* midiBridgePort = find("Midi-Bridge:Midi Through:(capture_0) Midi Through Port-0");
        check(midiBridgePort != nullptr && midiBridgePort->isOutput && ! midiBridgePort->isAudio,
              "a port name with its own colons and spaces is kept whole, not split on the first colon");
    }

    // --- UiScale::chooseAutoFactor / resolveFactor: real monitor geometry ---
    // Sizes and DPIs are what xrandr reports for common panels (DPI from the
    // EDID millimetres, the way JUCE's Linux Displays computes it). The point
    // of Auto is the 1440p/4K case, where the desktop reports scale 1 and the
    // app used to come up at its 1080p size; just as important is that it
    // leaves ordinary 1080p screens and small laptops alone.
    {
        const auto screen = [] (int width, int height, double dpi, double platform = 1.0)
        {
            djr::UiScale::Metrics metrics;
            metrics.physicalTotalArea = { 0, 0, width, height };
            metrics.physicalUserArea = metrics.physicalTotalArea;
            metrics.dpi = dpi;
            metrics.platformScale = platform;
            return metrics;
        };

        const auto near = [] (double a, double b) { return std::abs(a - b) < 1.0e-9; };
        using djr::UiScale::chooseAutoFactor;
        using djr::UiScale::resolveFactor;
        using djr::UiScale::fits;

        check(near(chooseAutoFactor(screen(1920, 1080, 92.0)), 1.0), "auto: 24\" 1080p monitor stays at 100%");
        check(near(chooseAutoFactor(screen(1920, 1080, 141.0)), 1.0),
              "auto: 15.6\" 1080p laptop stays at 100% - its high DPI does not cramp the layout");
        check(near(chooseAutoFactor(screen(1366, 768, 125.0)), 1.0), "auto: 1366x768 laptop stays at 100%, never below");
        check(near(chooseAutoFactor(screen(2560, 1440, 109.0)), 1.0), "auto: 27\" 1440p monitor stays at 100%");
        check(near(chooseAutoFactor(screen(2560, 1440, 210.0)), 1.25), "auto: 14\" 1440p laptop goes to 125%");
        check(near(chooseAutoFactor(screen(3840, 2160, 163.0)), 1.5), "auto: 27\" 4K monitor goes to 150%");
        check(near(chooseAutoFactor(screen(3840, 2160, 183.0)), 1.75), "auto: 24\" 4K monitor goes to 175%");
        check(near(chooseAutoFactor(screen(3840, 2160, 137.0)), 1.25), "auto: 32\" 4K monitor goes to 125%");
        check(near(chooseAutoFactor(screen(5120, 2880, 218.0)), 2.25), "auto: 27\" 5K monitor goes to 225%");
        check(near(chooseAutoFactor(screen(3840, 2160, 0.0)), 2.0),
              "auto: 4K with no usable DPI (TV/projector EDID) falls back to resolution, 200%");
        check(near(chooseAutoFactor(screen(3840, 2160, 163.0, 2.0)), 1.0),
              "auto: a desktop already at 200% is not scaled a second time on top");
        check(near(chooseAutoFactor(screen(3840, 2160, 0.0, 1.5)), 1.25),
              "auto: on top of a desktop at 150%, only the remainder is added");

        const auto laptop = screen(1366, 768, 125.0);
        check(near(resolveFactor(djr::UiScale::autoChoice, laptop), 1.0), "resolve: Auto choice goes through chooseAutoFactor");
        check(near(resolveFactor(75, laptop), 0.75), "resolve: a choice below 100% is taken as is");
        check(near(resolveFactor(250, laptop), 768.0 / 720.0),
              "resolve: 250% saved on a big screen is lowered to what the layout still fits on a laptop");
        check(near(resolveFactor(200, screen(3840, 2160, 163.0)), 2.0), "resolve: 200% on 4K is honoured exactly");
        check(fits(75, laptop) && fits(100, laptop), "fits: 75% and 100% always fit");
        check(! fits(125, laptop), "fits: 125% does not fit a 1366x768 screen - the layout ran off its edges there");
        check(fits(150, screen(1920, 1080, 92.0)) && ! fits(175, screen(1920, 1080, 92.0)),
              "fits: a 1080p screen takes up to 150%, not 175%");
        check(fits(250, screen(3840, 2160, 163.0)), "fits: 250% fits on 4K");
    }

    // --- Saved panel layouts: read back from the project, fitted to the window ---
    // Found on a 1366x768 screen: the panels stopped at ~1225 px with an empty
    // strip on the right. Opening a project applied a layout captured while
    // the window was still at its 90% startup size (Project::fromVar never
    // read the saved one), and an applied layout froze the panels at that size
    // for good - a maximise afterwards no longer reached them.
    {
        djr::Project saved;
        saved.panelLayout = juce::JSON::parse(R"([{"id":"playlist","x":4,"y":8,"width":300,"height":200,"open":true,"rolledUp":false,"maximised":false}])");
        djr::Project reopened;
        reopened.fromVar(saved.toVar());
        check(reopened.panelLayout.isArray() && reopened.panelLayout.size() == 1,
              "layout: a project's saved panel layout is read back when it is opened");
        reopened.reset();
        check(reopened.panelLayout.isVoid() || reopened.panelLayout.size() == 0,
              "layout: a reset project carries no panel layout over from the last one");
    }

    {
        juce::Component leftContent, rightContent;
        djr::PanelHost host;
        host.addPanel("left", "Left", djr::Icon::grid, leftContent);
        host.addPanel("right", "Right", djr::Icon::grid, rightContent);
        host.setLayoutBuilder([] (djr::PanelHost& h, juce::Rectangle<int> area)
        {
            h.findPanel("left")->setRestoredBounds(area.removeFromLeft(area.getWidth() * 2 / 3));
            h.findPanel("right")->setRestoredBounds(area);
        });

        auto* left = host.findPanel("left");
        auto* right = host.findPanel("right");

        host.setSize(1016, 608);
        const auto layoutAtStartupSize = host.getLayoutState();

        host.setSize(1153, 625);
        check(right->getRight() == 1153, "layout: the default tiling follows the window");

        host.applyLayoutState(layoutAtStartupSize);
        std::cout << "DIAG applied layout right edge " << right->getRight() << " bottom " << right->getBottom() << "\n";
        check(right->getRight() == 1153 && right->getBottom() == 625,
              "layout: a layout saved at another window size is fitted to this one");

        host.setSize(1366, 700);
        std::cout << "DIAG after grow right edge " << right->getRight() << " bottom " << right->getBottom() << "\n";
        check(right->getRight() == 1366 && right->getBottom() == 700,
              "layout: an applied layout keeps filling the window when it is maximised");
        check(left->getRight() == right->getX(),
              "layout: panels that touched still touch after scaling");

        // A project saved before the host size was stored: only the panels'
        // own extent says what window they were made for.
        auto oldFormat = juce::JSON::parse(R"([{"id":"left","x":0,"y":0,"width":677,"height":608,"open":true,"rolledUp":false,"maximised":false},{"id":"right","x":677,"y":0,"width":339,"height":608,"open":true,"rolledUp":false,"maximised":false}])");
        host.applyLayoutState(oldFormat);
        check(right->getRight() == 1366 && right->getBottom() == 700,
              "layout: an older project's layout is fitted too, from its panels' extent");
    }

    // --- F9 on a mixer hidden behind another panel brings it forward --------
    {
        juce::Component editorContent, mixerContent;
        djr::PanelHost host;
        host.setTidyOnOpenClose(false);
        host.addPanel("mixer", "Mixer", djr::Icon::grid, mixerContent);
        host.addPanel("editor", "Editor", djr::Icon::grid, editorContent);
        host.setSize(1000, 600);

        auto* mixer = host.findPanel("mixer");
        auto* editor = host.findPanel("editor");
        mixer->setBounds(600, 300, 400, 300);
        editor->setBounds(0, 300, 1000, 300);
        editor->toFront(false);

        check(host.isPanelCovered("mixer") && ! host.isPanelCovered("editor"),
              "panels: one under another is covered, the one on top is not");

        host.showOrHidePanel("mixer");
        check(host.isPanelOpen("mixer") && ! host.isPanelCovered("mixer"),
              "panels: F9 on a covered mixer brings it forward rather than closing it");

        host.showOrHidePanel("mixer");
        check(! host.isPanelOpen("mixer"), "panels: F9 on a mixer on top closes it");

        host.showOrHidePanel("mixer");
        check(host.isPanelOpen("mixer") && ! host.isPanelCovered("mixer"),
              "panels: F9 on a closed mixer opens it, on top");
    }

    // --- Plugin panels: DJR's own plugins open inside the app's window -------
    {
        juce::Component playlistContent;
        djr::PanelHost host;
        host.addPanel("playlist", "Playlist", djr::Icon::grid, playlistContent);
        host.setLayoutBuilder([] (djr::PanelHost& h, juce::Rectangle<int> area)
        {
            h.findPanel("playlist")->setRestoredBounds(area);
        });
        host.setSize(1300, 700);
        const auto layoutBefore = juce::JSON::toString(host.getLayoutState());
        const auto childrenBefore = host.getNumChildComponents();

        djr::AudioEditorProcessor editor;
        editor.prepareToPlay(48000.0, 64);
        check(djr::PluginPanel::opensInApp(&editor) && djr::PluginPanel::opensInApp(nullptr),
              "plugin panels: DJR's own plugins and an empty channel open inside the app");

        {
            djr::PluginPanel panel(&editor, nullptr, host);
            auto& window = panel.getPanel();
            panel.present();

            check(window.getParentComponent() == &host && window.isVisible() && ! host.getPanelIds().contains("DJR Audio Editor"),
                  "plugin panels: shown in the workspace, not added to its panels");
            check(window.getContentBounds().getWidth() == panel.getShell().getWidth()
                      && host.getLocalBounds().contains(window.getBounds()),
                  "plugin panels: the shell fills the panel, and the panel is inside the workspace");
            check(juce::JSON::toString(host.getLayoutState()) == layoutBefore,
                  "plugin panels: not part of the layout a project saves");

            host.setSize(700, 400);
            check(host.getLocalBounds().contains(window.getBounds().withSize(window.getWidth() / 2, 20)),
                  "plugin panels: kept on screen when the window gets smaller");

            auto closed = false;
            panel.onClose = [&closed] (djr::PluginPanel&) { closed = true; };
            window.onCloseRequested();
            check(closed && ! window.isVisible(), "plugin panels: the X hides it and tells the owner");
        }

        check(host.getNumChildComponents() == childrenBefore && host.getNumFloatingPanels() == 0,
              "plugin panels: closed, the panel and its GUI are gone from the workspace");
    }

    // --- Slip: the offset inside a clip moves by grid steps ------------------
    {
        // Snap 1/4 beat: a 4.85 beat drag leftwards lands on 4.75, not 4.85.
        check(djr::slipOffsetBeats(0.0, -4.85, 0.25) == 4.75, "slip: the offset lands on the grid");
        check(djr::slipOffsetBeats(2.0, 0.6, 1.0) == 1.0, "slip: dragged right, earlier material comes in a whole step");
        check(djr::slipOffsetBeats(2.0, 0.4, 1.0) == 2.0, "slip: under half a step, it stays where it was");
        check(djr::slipOffsetBeats(1.0, 3.0, 1.0) == 0.0, "slip: never before the start of the source");
        check(std::abs(djr::slipOffsetBeats(0.0, -4.85, 0.0) - 4.85) < 1.0e-9, "slip: with the snap off it goes anywhere");
    }

    // --- Panels: tidied when one opens or closes, pulled onto edges ---------
    {
        juce::Component aContent, bContent, cContent;
        djr::PanelHost host;
        host.addPanel("a", "A", djr::Icon::grid, aContent);
        host.addPanel("b", "B", djr::Icon::grid, bContent);
        host.addPanel("c", "C", djr::Icon::grid, cContent);
        // Open panels side by side, as the studio's own builder does by rows.
        host.setLayoutBuilder([] (djr::PanelHost& h, juce::Rectangle<int> area)
        {
            juce::StringArray openIds;
            for (const auto* id : { "a", "b", "c" })
                if (h.isPanelOpen(id))
                    openIds.add(id);

            const auto each = openIds.isEmpty() ? 0 : area.getWidth() / openIds.size();
            for (const auto& id : openIds)
                h.findPanel(id)->setRestoredBounds(area.removeFromLeft(each));
        });
        host.setSize(900, 600);
        host.resetLayout();

        auto* a = host.findPanel("a");
        auto* b = host.findPanel("b");
        auto* c = host.findPanel("c");
        check(a->getWidth() == 300 && b->getX() == 300 && c->getRight() == 900, "tidy: three open panels side by side");

        host.setPanelOpen("b", false);
        check(a->getWidth() == 450 && c->getX() == 450 && c->getRight() == 900,
              "tidy: closing a panel gives its room to the others");

        host.setPanelOpen("b", true);
        check(a->getWidth() == 300 && b->getBounds() == juce::Rectangle<int>(300, 0, 300, 600) && c->getX() == 600,
              "tidy: opening it again makes room for it");

        // Dragged near the corner, it lands in it; far from any edge it stays put.
        using Edges = djr::PanelWindow::SnapEdges;
        const Edges moving { true, true, true, true, true };
        check(host.snapPanelBounds(*b, { 8, 6, 250, 300 }, moving) == juce::Rectangle<int>(0, 0, 250, 300),
              "magnet: a panel dragged within reach of the workspace's corner snaps into it");
        check(host.snapPanelBounds(*b, { 150, 150, 300, 300 }, moving) == juce::Rectangle<int>(150, 150, 300, 300),
              "magnet: out of reach of every edge, nothing moves");

        // Resized towards a neighbour: its edge stops a gap away from it.
        Edges rightEdge;
        rightEdge.right = true;
        check(host.snapPanelBounds(*b, { 300, 0, 292, 600 }, rightEdge).getRight() == c->getX() - djr::Metrics::gap,
              "magnet: a resized edge stops a gap short of the panel next to it");
        check(host.snapPanelBounds(*b, { 300, 0, 200, 600 }, rightEdge).getRight() == 500,
              "magnet: and is left alone well short of it");

        // Reach: 15 px off the corner is close enough to feel the pull.
        check(host.snapPanelBounds(*b, { 15, 14, 250, 300 }, moving).getPosition() == juce::Point<int>(0, 0),
              "magnet: 15 px from the corner still snaps into it");

        // Only panels that face it pull: c's left edge is a line, but not for a
        // panel dragged well under c's bottom.
        {
            juce::Component tallContent;
            djr::PanelHost tall;
            auto& top = tall.addPanel("top", "Top", djr::Icon::grid, tallContent);
            juce::Component otherContent;
            auto& moved = tall.addPanel("moved", "Moved", djr::Icon::grid, otherContent);
            tall.setSize(1000, 1000);
            top.setBounds(400, 0, 200, 200);
            check(tall.snapPanelBounds(moved, { 405, 700, 150, 150 }, moving).getX() == 405,
                  "magnet: a panel far under another is not pulled onto its edge");
            check(tall.snapPanelBounds(moved, { 405, 210, 150, 150 }, moving).getX() == 400,
                  "magnet: right under it, the edges line up");

            juce::Array<djr::PanelHost::SnapGuide> guides;
            tall.snapPanelBounds(moved, { 405, 210, 150, 150 }, moving, &guides);
            check(guides.size() == 2 && guides[0].vertical && guides[0].position == 400
                      && guides[0].span == juce::Range<int>(0, 200 + djr::Metrics::gap + 150)
                      && ! guides[1].vertical && guides[1].position == 200 + djr::Metrics::gap,
                  "magnet: the edges that pulled are reported as guide lines");
        }

        // A twitch during a click must not drag the panel onto a magnet - the
        // second click of a double click then missed the title bar.
        {
            juce::Component clickContent;
            djr::PanelHost clickHost;
            auto& clicked = clickHost.addPanel("p", "P", djr::Icon::grid, clickContent);
            clickHost.setSize(800, 600);
            clicked.setRestoredBounds({ 6, 6, 300, 200 });

            const auto mouse = [&] (juce::Point<int> at, bool dragged)
            {
                return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(),
                                        juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1.0f, 0, 0, 0, 0,
                                        &clicked, &clicked, juce::Time::getCurrentTime(), juce::Point<float>(60.0f, 10.0f),
                                        juce::Time::getCurrentTime(), 1, dragged);
            };
            clicked.mouseDown(mouse({ 60, 10 }, false));
            clicked.mouseDrag(mouse({ 61, 10 }, false));
            check(clicked.getPosition() == juce::Point<int>(6, 6), "panel: a 1 px twitch on the title bar moves nothing");
            clicked.mouseDrag(mouse({ 70, 10 }, true));
            check(clicked.getPosition() == juce::Point<int>(0, 0), "panel: a real drag moves it, onto the magnet");
            clicked.mouseUp(mouse({ 70, 10 }, true));

            juce::Component* border = nullptr;
            for (auto* child : clicked.getChildren())
                if (dynamic_cast<juce::ResizableBorderComponent*>(child) != nullptr)
                    border = child;
            check(border != nullptr, "panel: has a resize border");
            if (border != nullptr)
            {
                border->mouseDoubleClick(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), { 100.0f, 2.0f },
                                                          juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1.0f, 0, 0, 0, 0,
                                                          border, border, juce::Time::getCurrentTime(), { 100.0f, 2.0f },
                                                          juce::Time::getCurrentTime(), 2, false));
                check(clicked.isMaximised(), "panel: a double click on the title bar's top edge still maximises");
            }
        }

        host.setTidyOnOpenClose(false);
        a->setRestoredBounds({ 40, 40, 200, 200 });
        host.setPanelOpen("c", false);
        check(a->getBounds() == juce::Rectangle<int>(40, 40, 200, 200), "tidy: switched off, closing a panel moves nothing");
    }

    // The insert chain used to be a panel of its own under the plugins; it is
    // a column of the mixer now, and must not leave a hole behind.
    {
        const auto heightOf = [] (const juce::var& layout)
        {
            return static_cast<int>(djr::PanelLayoutMigration::findEntry(layout, "plugins")->getProperty("height"));
        };
        const auto migrate = [] (const juce::String& inserts, const juce::String& plugins)
        {
            const auto layout = juce::JSON::parse("[{\"id\":\"plugins\"," + plugins + "},{\"id\":\"inserts\"," + inserts + "}]");
            auto migrated = djr::PanelLayoutMigration::giveRoomTo(layout, "inserts", "plugins");
            return std::make_pair(layout, migrated);
        };

        const juce::String plugins(R"("x":865,"y":0,"width":288,"height":205,"open":true)");
        const auto stacked = migrate(R"("x":865,"y":208,"width":288,"height":134,"open":true)", plugins);
        check(heightOf(stacked.second) == 342, "layout: the plugins take the room the insert chain had under them");
        check(heightOf(stacked.first) == 205, "layout: the project's own layout is left as it was read");

        check(heightOf(migrate(R"("x":500,"y":400,"width":288,"height":134,"open":true)", plugins).second) == 205,
              "layout: an insert chain floating elsewhere leaves no hole to fill");
        check(heightOf(migrate(R"("x":865,"y":208,"width":288,"height":134,"open":false)", plugins).second) == 205,
              "layout: nor does one that was closed");
        check(heightOf(migrate(R"("x":865,"y":208,"width":288,"height":134,"open":true,"inMixer":true)", plugins).second) == 205,
              "layout: nor one saved as the mixer's column");

        const auto empty = djr::PanelLayoutMigration::giveRoomTo(juce::var(), "inserts", "plugins");
        check(empty.isVoid(), "layout: a project with no layout stays without one");
    }

    // --- A panel buried under another skips its animation repaints ----------
    // The mixer's meters, the playlist's playhead and the master readout ask
    // "is anything above me covering me completely?" before repainting. Under
    // a maximised playlist they used to repaint 24-30 times a second anyway,
    // making JUCE redraw the playlist over them each time - enough to back the
    // message thread up until the mouse lagged behind the pointer.
    {
        juce::Component leftContent, rightContent;
        djr::PanelHost host;
        host.addPanel("left", "Left", djr::Icon::grid, leftContent);
        host.addPanel("right", "Right", djr::Icon::grid, rightContent);
        host.setSize(1000, 600);

        auto* left = host.findPanel("left");
        auto* right = host.findPanel("right");
        left->setRestoredBounds({ 0, 0, 600, 600 });
        right->setRestoredBounds({ 600, 0, 400, 600 });

        check(! djr::isCoveredByPanelAbove(rightContent) && ! djr::isCoveredByPanelAbove(leftContent),
              "covered: side-by-side panels are neither of them covered");

        left->setMaximised(true);
        check(djr::isCoveredByPanelAbove(rightContent),
              "covered: a panel under a maximised one counts as covered");
        check(! djr::isCoveredByPanelAbove(leftContent),
              "covered: the maximised panel itself is not covered");

        left->setMaximised(false);
        check(! djr::isCoveredByPanelAbove(rightContent),
              "covered: restoring the maximised panel uncovers the one beneath");

        // Overlapping only partly is not covered: part of it is on screen.
        right->setRestoredBounds({ 500, 0, 400, 600 });
        left->toFront(false);
        check(! djr::isCoveredByPanelAbove(rightContent),
              "covered: a panel only partly overlapped still repaints");

        host.setPanelOpen("left", false);
        left->setMaximised(true);
        check(! djr::isCoveredByPanelAbove(rightContent),
              "covered: a closed panel covers nothing");

        juce::Component loose;
        check(! djr::isCoveredByPanelAbove(loose), "covered: a component in no panel is never covered");
    }

    // --- Tooltips hang just under the pointer -------------------------------
    // JUCE's default put them 24 px to the right, sized with a font the tip
    // is not drawn in: on screen it read as belonging to the next button.
    {
        djr::DJRLookAndFeel lnf;
        const juce::Rectangle<int> parent(0, 0, 1366, 708);
        const juce::Point<int> pointer(333, 100);
        const auto tip = lnf.getTooltipBounds("Mute - silence a clip", pointer, parent);

        check(tip.getY() > pointer.y && tip.getY() - pointer.y <= 24,
              "tooltip: sits just below the pointer, not beside it");
        check(std::abs(tip.getX() - pointer.x) <= 8,
              "tooltip: starts under the pointer's tip rather than 24 px to its right");
        check(tip.getWidth() < 150,
              "tooltip: is sized to its text, not wider");

        const auto nearCorner = lnf.getTooltipBounds("Mute - silence a clip", { 1360, 700 }, parent);
        check(parent.contains(nearCorner) && nearCorner.getBottom() <= 700,
              "tooltip: near the bottom-right corner it flips above and stays on screen");
    }

    // --- A device block bigger than the mixer was prepared for is split -----
    // JUCE's JACK device keeps running when the server's period grows (another
    // client, or this app putting back the size it found after lowering it for
    // low latency), so the callback can be handed 1024 frames with everything
    // prepared for 256. Rendered whole, that reallocates on the audio thread
    // and gives plugins blocks past their maximum.
    {
        constexpr int frames = 1000;
        std::vector<float> in0(frames), in1(frames), out0(frames, 1.0f), out1(frames, 1.0f);

        for (int i = 0; i < frames; ++i)
            in0[(size_t) i] = static_cast<float>(i);

        const float* ins[] = { in0.data(), in1.data() };
        float* outs[] = { out0.data(), out1.data() };

        std::vector<int> sizes;
        auto contiguous = true;
        auto expectedOffset = 0;

        djr::renderInBlocksOf(256, ins, 2, outs, 2, frames,
                              [&] (const float* const* i, int numIns, float* const* o, int numOuts, int count)
                              {
                                  sizes.push_back(count);
                                  contiguous = contiguous && numIns == 2 && numOuts == 2
                                               && i[0] == in0.data() + expectedOffset
                                               && o[1] == out1.data() + expectedOffset
                                               && static_cast<int>(i[0][0]) == expectedOffset;
                                  expectedOffset += count;
                              });

        check(sizes == std::vector<int> { 256, 256, 256, 232 },
              "blocks: a 1000-frame block is rendered as 256+256+256+232 for a 256-frame mixer");
        check(contiguous && expectedOffset == frames,
              "blocks: each piece's channel pointers start where the previous piece ended");

        auto calls = 0;
        auto samePointers = false;
        djr::renderInBlocksOf(1024, ins, 2, outs, 2, frames,
                              [&] (const float* const* i, int, float* const* o, int, int count)
                              {
                                  ++calls;
                                  samePointers = i == ins && o == outs && count == frames;
                              });
        check(calls == 1 && samePointers, "blocks: a block that fits is passed through untouched, in one call");

        // More output channels than a piece carries: the extra ones are
        // silenced rather than left holding whatever the driver had there.
        std::vector<std::vector<float>> many(66, std::vector<float>(frames, 1.0f));
        std::vector<float*> manyOuts;

        for (auto& channel : many)
            manyOuts.push_back(channel.data());

        auto widest = 0;
        djr::renderInBlocksOf(256, ins, 0, manyOuts.data(), 66, frames,
                              [&] (const float* const*, int, float* const*, int numOuts, int) { widest = juce::jmax(widest, numOuts); });
        check(widest == 64 && many[65][999] == 0.0f && many[64][0] == 0.0f && many[63][0] == 1.0f,
              "blocks: output channels past 64 are cleared, the rest left to the renderer");
    }

    // --- A device that reports a block size of 0 does not freeze the app -----
    // PipeWire's JACK layer does until its driver has run. JUCE then split every
    // block into pieces of nothing, forever, holding the lock that closing the
    // device waits for. Unguarded, this block would never return.
    {
        struct SizelessDevice final : juce::AudioIODevice
        {
            SizelessDevice() : AudioIODevice("sizeless", "JACK") {}
            juce::StringArray getOutputChannelNames() override { return { "L", "R" }; }
            juce::StringArray getInputChannelNames() override { return {}; }
            juce::Array<double> getAvailableSampleRates() override { return { 48000.0 }; }
            juce::Array<int> getAvailableBufferSizes() override { return { reportedSize }; }
            int getDefaultBufferSize() override { return reportedSize; }
            juce::String open(const juce::BigInteger&, const juce::BigInteger&, double, int) override { opened = true; return {}; }
            void close() override { stop(); opened = false; }
            bool isOpen() override { return opened; }
            void start(juce::AudioIODeviceCallback* c) override { if (c != nullptr) c->audioDeviceAboutToStart(this); callback = c; }
            void stop() override { if (auto* old = std::exchange(callback, nullptr)) old->audioDeviceStopped(); }
            bool isPlaying() override { return callback != nullptr; }
            juce::String getLastError() override { return {}; }
            int getCurrentBufferSizeSamples() override { return reportedSize; }
            double getCurrentSampleRate() override { return 48000.0; }
            int getCurrentBitDepth() override { return 32; }
            juce::BigInteger getActiveOutputChannels() const override { juce::BigInteger b; b.setRange(0, 2, true); return b; }
            juce::BigInteger getActiveInputChannels() const override { return {}; }
            int getOutputLatencyInSamples() override { return 0; }
            int getInputLatencyInSamples() override { return 0; }

            juce::AudioIODeviceCallback* callback = nullptr;
            int reportedSize = 0;
            bool opened = false;
        };

        struct SizelessType final : juce::AudioIODeviceType
        {
            explicit SizelessType(SizelessDevice*& madeToUse) : AudioIODeviceType("JACK"), made(madeToUse) {}
            void scanForDevices() override {}
            juce::StringArray getDeviceNames(bool) const override { return { "sizeless" }; }
            int getDefaultDeviceIndex(bool) const override { return 0; }
            int getIndexOfDevice(juce::AudioIODevice* d, bool) const override { return d == made && d != nullptr ? 0 : -1; }
            bool hasSeparateInputsAndOutputs() const override { return false; }
            juce::AudioIODevice* createDevice(const juce::String&, const juce::String&) override { return made = new SizelessDevice(); }
            SizelessDevice*& made;
        };

        struct Counter final : juce::AudioIODeviceCallback
        {
            void audioDeviceIOCallbackWithContext(const float* const*, int, float* const*, int, int n,
                                                  const juce::AudioIODeviceCallbackContext&) override
            {
                largest = juce::jmax(largest, n);
                samples += n;
            }
            void audioDeviceAboutToStart(juce::AudioIODevice* d) override { size = d->getCurrentBufferSizeSamples(); }
            void audioDeviceStopped() override { stopped = true; }
            int samples = 0, largest = 0, size = -1;
            bool stopped = false;
        };

        SizelessDevice* device = nullptr;
        juce::AudioDeviceManager manager;
        auto type = djr::BlockSizeGuard::wrap(std::make_unique<SizelessType>(device));
        auto* guardedType = type.get();
        manager.addAudioDeviceType(std::move(type));
        manager.initialise(0, 2, nullptr, true);
        Counter counter;
        manager.addAudioCallback(&counter);

        check(device != nullptr && device->callback != nullptr, "block size 0: the guarded device opens and starts");

        if (device != nullptr && device->callback != nullptr)
        {
            check(counter.size == djr::BlockSizeGuard::fallbackBlockSize, "block size 0: callbacks are told a usable size");
            check(guardedType->getIndexOfDevice(manager.getCurrentAudioDevice(), false) == 0,
                  "block size 0: the type still recognises its guarded device");

            std::vector<float> left(3000), right(3000);
            float* outs[] = { left.data(), right.data() };
            device->callback->audioDeviceIOCallbackWithContext(nullptr, 0, outs, 2, 256, {});
            check(counter.samples == 256 && counter.largest == 256, "block size 0: a block is rendered once, whole");

            device->callback->audioDeviceIOCallbackWithContext(nullptr, 0, outs, 2, 3000, {});
            check(counter.samples == 3256 && counter.largest == djr::BlockSizeGuard::fallbackBlockSize,
                  "block size 0: a larger block than prepared for is split and finished");

            device->reportedSize = 128;
            check(manager.getCurrentAudioDevice()->getCurrentBufferSizeSamples() == 128,
                  "block size 0: a size the device does know is passed on unchanged");

            manager.closeAudioDevice();
            check(counter.stopped, "block size 0: closing the device comes back");
        }

        manager.removeAudioCallback(&counter);
    }

    // --- Which JACK client the app opens on ----------------------------------
    // JUCE offers every client with any port at all, so PipeWire's MIDI bridge
    // could be picked as the output (silence), the first sound card replaced
    // the one that was chosen, and one plugged back in stayed unconnected.
    {
        namespace Jack = djr::JackDevices;
        using Action = Jack::Recovery::Action;

        const std::vector<Jack::Client> outputs { { "Dummy", false }, { "V8-Bluetooth", true }, { "mvsiicon B1 usb audio", true } };
        const juce::StringArray listed { "Midi-Bridge", "Dummy", "BLE MIDI 1", "V8-Bluetooth", "mvsiicon B1 usb audio" };

        const auto offered = Jack::withAudio(listed, outputs);
        check(! offered.contains("Midi-Bridge") && ! offered.contains("BLE MIDI 1"),
              "jack devices: a client with only MIDI ports is not offered");
        check(offered == juce::StringArray({ "V8-Bluetooth", "mvsiicon B1 usb audio", "Dummy" }),
              "jack devices: hardware is offered before virtual sinks");
        check(Jack::clientOfPort("Midi-Bridge:Midi Through: Port-0 (playback)") == "Midi-Bridge",
              "jack devices: a colon in the port name is not part of the client");

        check(Jack::choose("mvsiicon B1 usb audio", outputs) == "mvsiicon B1 usb audio",
              "jack devices: the chosen card is kept over the first one found");
        check(Jack::choose("Dummy", outputs) == "Dummy", "jack devices: a chosen virtual sink is kept too");
        check(Jack::choose("Midi-Bridge", outputs) == "V8-Bluetooth", "jack devices: a client without audio is replaced by hardware");
        check(Jack::choose("unplugged", outputs) == "V8-Bluetooth", "jack devices: a missing card falls back to hardware");
        check(Jack::choose("unplugged", { { "Dummy", false } }).isEmpty(), "jack devices: no hardware, nothing to choose");

        check(Jack::toOffer(listed, outputs) == offered, "jack devices: with audio clients, only those are listed");
        check(Jack::toOffer({ "Midi-Bridge" }, {}) == juce::StringArray("Midi-Bridge"),
              "jack devices: with none the list is not emptied, which would leave JACK for ALSA");

        check(Jack::betterStandIn("Midi-Bridge", "unplugged", outputs) == "V8-Bluetooth",
              "jack devices: a silent stand-in gives way to hardware that is plugged in");
        check(Jack::betterStandIn("Dummy", "unplugged", outputs) == "V8-Bluetooth", "jack devices: and so does a virtual sink");
        check(Jack::betterStandIn("V8-Bluetooth", "unplugged", outputs).isEmpty(), "jack devices: one sound card does not give way to another");
        check(Jack::betterStandIn("unplugged", "unplugged", outputs).isEmpty(),
              "jack devices: a chosen card unplugged while open is waited for");
        check(Jack::betterStandIn("Dummy", "unplugged", { { "Dummy", false } }).isEmpty(), "jack devices: no hardware, no better stand-in");

        Jack::Recovery replugged;
        check(replugged.step(false) == Action::wait && replugged.step(false) == Action::wait,
              "jack devices: waits while the card is gone");
        check(replugged.step(true) == Action::reopen, "jack devices: a card plugged back in is reopened");
        check(replugged.step(true) == Action::finished, "jack devices: and only once");

        Jack::Recovery byHand;
        check(byHand.step(true) == Action::finished, "jack devices: disconnecting by hand in a patchbay is left alone");

        Jack::Recovery startedWithout;
        startedWithout.startedWithout();
        check(startedWithout.step(true) == Action::reopen, "jack devices: a card that turns up after the start is opened");

        Jack::Choice choice;
        choice.set("mvsiicon B1 usb audio");
        choice.openedInstead("V8-Bluetooth");
        choice.nowOpen("V8-Bluetooth");
        check(choice.get() == "mvsiicon B1 usb audio",
              "jack devices: a stand-in is not taken for the choice, however often it is reported");
        choice.nowOpen("Dummy");
        check(choice.get() == "Dummy", "jack devices: picking something else is");
        choice.openedInstead("Dummy");
        choice.nowOpen("V8-Bluetooth");
        check(choice.get() == "V8-Bluetooth", "jack devices: and so is picking again after the choice was opened");

        choice.nowOpen({});
        check(choice.isNone() && choice.isMade(), "jack devices: picking no device at all is a choice");

        Jack::Choice none;
        none.openedInstead("V8-Bluetooth");
        none.nowOpen("V8-Bluetooth");
        check(! none.isNone() && none.get() == "V8-Bluetooth", "jack devices: with nothing chosen yet, what was opened becomes the choice");

        // Through the device type JUCE sees: names, index and default agree.
        struct ListType final : juce::AudioIODeviceType
        {
            ListType() : AudioIODeviceType("JACK") {}
            void scanForDevices() override {}
            juce::StringArray getDeviceNames(bool) const override { return { "Midi-Bridge", "card" }; }
            int getDefaultDeviceIndex(bool) const override { return 0; }
            int getIndexOfDevice(juce::AudioIODevice*, bool) const override { return 1; }
            bool hasSeparateInputsAndOutputs() const override { return true; }
            juce::AudioIODevice* createDevice(const juce::String&, const juce::String&) override { return nullptr; }
        };

        auto filtered = djr::BlockSizeGuard::wrap(std::make_unique<ListType>(), [] (bool, const juce::StringArray& names)
        {
            return Jack::withAudio(names, { { "card", true } });
        });

        filtered->scanForDevices();
        check(filtered->getDeviceNames(false) == juce::StringArray("card"), "jack devices: the device list is filtered");
        check(filtered->getIndexOfDevice(nullptr, false) == 0, "jack devices: the open device's index is its place in the filtered list");
    }

    // --- Trim and phase invert, the channel's input stage ----------------------
    {
        constexpr int block = 256;
        djr::Track track("input", djr::TrackKind::audio);
        track.prepare(48000.0, block);
        track.setInputMonitoring(true);

        // A steady sine at the input, a whole number of cycles a block so
        // every block starts where the last one did.
        juce::AudioBuffer<float> input(2, block);
        for (int i = 0; i < block; ++i)
            for (int channel = 0; channel < 2; ++channel)
                input.setSample(channel, i, 0.25f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * 4.0 * i / block)));

        juce::AudioBuffer<float> out(2, block);
        juce::MidiBuffer midi;
        djr::TrackPlaybackContext context;
        context.sampleRate = 48000.0;
        context.inputBuffer = &input;

        const auto run = [&] (int blocks)
        {
            for (int b = 0; b < blocks; ++b)
                track.processAudio(out, midi, context);
            juce::AudioBuffer<float> copy(out);
            return copy;
        };

        const auto plain = run(3);
        const auto plainPeak = plain.getMagnitude(0, 0, block);

        track.setTrimDb(6.0f);
        const auto boosted = run(3).getMagnitude(0, 0, block);
        track.setTrimDb(-24.0f);
        const auto cut = run(3).getMagnitude(0, 0, block);
        check(plainPeak > 0.01f && std::abs(boosted / plainPeak - juce::Decibels::decibelsToGain(6.0f)) < 0.01f
                  && std::abs(cut / plainPeak - juce::Decibels::decibelsToGain(-24.0f)) < 0.001f,
              "trim: +6 dB and -24 dB scale the channel by exactly that (got x" + juce::String(boosted / plainPeak, 3)
                  + ", x" + juce::String(cut / plainPeak, 4) + ")");

        track.setTrimDb(100.0f);
        const auto high = track.getTrimDb();
        track.setTrimDb(-100.0f);
        check(high == djr::Track::maxTrimDb && track.getTrimDb() == djr::Track::minTrimDb,
              "trim: held to its range of -24 to +24 dB");

        track.setTrimDb(0.0f);
        run(3);

        // The block the polarity flips in glides through silence: it starts
        // where the signal was, not upside down already - that jump is a click.
        track.setPhaseInverted(true);
        const auto flipping = run(1);
        const auto inverted = run(2);
        auto cancels = 0.0f;
        for (int i = 0; i < block; ++i)
            cancels = juce::jmax(cancels, std::abs(inverted.getSample(0, i) + plain.getSample(0, i)));
        check(cancels < 1.0e-4f, "phase invert: the channel comes out upside down, cancelling the plain signal exactly");
        auto offRamp = 0.0f;
        for (int i = 0; i < block; ++i)
            offRamp = juce::jmax(offRamp, std::abs(flipping.getSample(0, i) - plain.getSample(0, i) * (1.0f - 2.0f * i / block)));
        check(offRamp < 1.0e-4f, "phase invert: switching it fades from + to - across the block instead of jumping (no click)");

        track.setPhaseInverted(false);
        run(2);
        check(! track.isPhaseInverted() && std::abs(run(1).getSample(0, 10) - plain.getSample(0, 10)) < 1.0e-4f,
              "phase invert: switched off, the channel is back as it was");

        // Saved with the project and read back; an untouched track writes neither.
        djr::Project saved;
        djr::ProjectTrackState trimmed, untouched;
        trimmed.name = "trimmed";
        trimmed.trimDb = -3.5f;
        trimmed.phaseInverted = true;
        untouched.name = "untouched";
        saved.tracks.add(trimmed);
        saved.tracks.add(untouched);

        const auto json = juce::JSON::toString(saved.toVar());
        djr::Project read;
        read.fromVar(juce::JSON::parse(json));
        check(read.tracks.size() == 2 && std::abs(read.tracks[0].trimDb + 3.5f) < 1.0e-6f && read.tracks[0].phaseInverted
                  && read.tracks[1].trimDb == 0.0f && ! read.tracks[1].phaseInverted,
              "trim and phase: written into the project and read back");
        check(json.indexOf("trimDb") == json.lastIndexOf("trimDb") && json.indexOf("phaseInverted") == json.lastIndexOf("phaseInverted"),
              "trim and phase: a track left alone does not write them");

        using Strip = djr::MixerChannelStrip;
        check(Strip::trimAfterDrag(0.0f, 30, false) > 2.9f && Strip::trimAfterDrag(0.0f, -30, false) < -2.9f
                  && std::abs(Strip::trimAfterDrag(0.0f, 40, true) - 1.0f) < 1.0e-5f
                  && Strip::trimAfterDrag(20.0f, 1000, false) == djr::Track::maxTrimDb,
              "trim row: a tenth of a dB a pixel, a fortieth with Shift, held to the range");
        check(std::abs(Strip::trimAfterWheel(0.0f, 0.1f) - 0.5f) < 1.0e-6f && Strip::trimAfterWheel(0.0f, -0.1f) < 0.0f,
              "trim row: one wheel notch is half a dB");

    }

    // --- Channel compressor --------------------------------------------------
    {
        using Comp = djr::ChannelCompressor;
        constexpr double rate = 48000.0;
        constexpr int block = 480;

        Comp::Settings basic;
        basic.enabled = true;
        basic.thresholdDb = -18.0f;
        basic.ratio = 4.0f;
        check(Comp::staticReductionDb(basic, -30.0f) == 0.0f
                  && std::abs(Comp::staticReductionDb(basic, -6.0f) - 9.0f) < 1.0e-4f
                  && std::abs(Comp::staticReductionDb(basic, -18.0f) - 0.5625f) < 1.0e-4f,
              "compressor curve: nothing below the knee, (in - threshold)(1 - 1/ratio) above, a soft bend at the threshold");
        check(std::abs(Comp::staticReductionDb(basic, -15.0f + 1.0e-3f) - Comp::staticReductionDb(basic, -15.0f - 1.0e-3f)) < 1.0e-2f
                  && Comp::staticReductionDb(basic, -21.0f) == 0.0f,
              "compressor curve: the knee joins both straight parts without a step");

        // A steady level, the same on both channels: DC is the one signal a
        // peak detector reads exactly, so the arithmetic can be checked to
        // a hundredth of a dB.
        const auto steady = [] (float left, float right)
        {
            juce::AudioBuffer<float> buffer(2, block);
            for (int i = 0; i < block; ++i)
            {
                buffer.setSample(0, i, left);
                buffer.setSample(1, i, right);
            }
            return buffer;
        };
        const auto runFor = [&] (Comp& comp, float left, float right, int blocks)
        {
            auto buffer = steady(left, right);
            for (int b = 0; b < blocks; ++b)
            {
                buffer = steady(left, right);
                comp.process(buffer);
            }
            return buffer;
        };
        const auto toDb = [] (float gain) { return juce::Decibels::gainToDecibels(std::abs(gain), -200.0f); };

        Comp untouched;
        untouched.prepare(rate);
        const auto passed = runFor(untouched, 0.5f, -0.25f, 3);
        check(! untouched.getSettings().enabled && passed.getSample(0, 7) == 0.5f && passed.getSample(1, 99) == -0.25f
                  && untouched.getGainReductionDb() == 0.0f,
              "compressor: off on a new channel, passing the audio through untouched");

        Comp comp;
        comp.prepare(rate);
        auto fast = basic;
        fast.attackMs = 1.0f;
        fast.releaseMs = 50.0f;
        comp.setSettings(fast);
        const auto settled = runFor(comp, 0.5f, 0.5f, 50);
        const auto expectedDb = toDb(0.5f) - Comp::staticReductionDb(fast, toDb(0.5f));
        check(std::abs(toDb(settled.getSample(0, block - 1)) - expectedDb) < 0.01f
                  && std::abs(comp.getGainReductionDb() - Comp::staticReductionDb(fast, toDb(0.5f))) < 0.01f,
              "compressor: a steady -6 dB through -18 dB at 4:1 settles at -15 dB, and the meter reads 9 dB (got "
                  + juce::String(toDb(settled.getSample(0, block - 1)), 2) + " dB)");

        auto louder = fast;
        louder.makeupDb = 6.0f;
        comp.setSettings(louder);
        const auto madeUp = runFor(comp, 0.5f, 0.5f, 20);
        check(std::abs(toDb(madeUp.getSample(0, block - 1)) - (expectedDb + 6.0f)) < 0.01f,
              "compressor: make-up gain lifts the result by exactly that");

        comp.setSettings(fast);
        runFor(comp, 0.5f, 0.05f, 50);
        const auto linked = runFor(comp, 0.5f, 0.05f, 1);
        check(std::abs(linked.getSample(0, 100) / 0.5f - linked.getSample(1, 100) / 0.05f) < 1.0e-5f
                  && linked.getSample(0, 100) < 0.4f,
              "compressor: one gain for both sides, set by the louder - the stereo image stays where it was");

        // Attack: from quiet straight to loud, the reduction covers about
        // 1 - 1/e of the way in one attack time.
        Comp timed;
        timed.prepare(rate);
        auto tenMs = basic;
        tenMs.attackMs = 10.0f;
        timed.setSettings(tenMs);
        runFor(timed, 0.01f, 0.01f, 10);
        const auto onset = runFor(timed, 0.5f, 0.5f, 1);   // 480 samples = 10 ms
        const auto finalDb = Comp::staticReductionDb(tenMs, toDb(0.5f));
        const auto reached = (toDb(0.5f) - toDb(onset.getSample(0, block - 1))) / finalDb;
        check(reached > 0.55f && reached < 0.70f && onset.getSample(0, 0) > 0.49f,
              "compressor: the attack takes about its time to pull the level down, not one sample (reached "
                  + juce::String(juce::roundToInt(reached * 100.0f)) + "% at 10 ms)");

        // Switched off mid-compression: the gain glides back rather than
        // jumping up to unity on the next sample, then the channel is left alone.
        comp.setSettings(fast);
        runFor(comp, 0.5f, 0.5f, 50);
        auto off = fast;
        off.enabled = false;
        comp.setSettings(off);
        const auto letting = runFor(comp, 0.5f, 0.5f, 1);
        check(letting.getSample(0, 0) < 0.25f && letting.getSample(0, block - 1) > letting.getSample(0, 0),
              "compressor: switched off, the level glides back up instead of jumping (no click)");
        const auto after = runFor(comp, 0.5f, 0.5f, 30);
        check(after.getSample(0, 3) == 0.5f && comp.getGainReductionDb() == 0.0f,
              "compressor: and once back at unity the channel passes untouched");

        // Saved and read back; a compressor nobody touched is not written.
        Comp saved;
        auto custom = basic;
        custom.ratio = 2.5f;
        custom.attackMs = 3.0f;
        custom.releaseMs = 400.0f;
        custom.makeupDb = 4.0f;
        saved.setSettings(custom);
        Comp read;
        read.fromVar(juce::JSON::parse(juce::JSON::toString(saved.toVar())));
        Comp blank;
        blank.fromVar({});
        check(read.getSettings() == saved.getSettings() && Comp().toVarIfTouched().isVoid()
                  && ! saved.toVarIfTouched().isVoid() && blank.getSettings() == Comp::Settings {},
              "compressor: settings round-trip, untouched writes nothing, and nothing reads back as off");

        auto wild = custom;
        wild.thresholdDb = 10.0f;
        wild.ratio = 0.5f;
        wild.attackMs = 0.0f;
        wild.releaseMs = 99999.0f;
        wild.makeupDb = -5.0f;
        saved.setSettings(wild);
        const auto held = saved.getSettings();
        check(held.thresholdDb == Comp::maxThresholdDb && held.ratio == Comp::minRatio && held.attackMs == Comp::minAttackMs
                  && held.releaseMs == Comp::maxReleaseMs && held.makeupDb == Comp::minMakeupDb,
              "compressor: every value is held to its range");

        // On a track: after the EQ, before the fader.
        djr::Track track("comp", djr::TrackKind::audio);
        constexpr int trackBlock = 256;
        track.prepare(rate, trackBlock);
        track.setInputMonitoring(true);
        juce::AudioBuffer<float> input(2, trackBlock);
        for (int i = 0; i < trackBlock; ++i)
            for (int channel = 0; channel < 2; ++channel)
                input.setSample(channel, i, 0.5f);
        juce::AudioBuffer<float> out(2, trackBlock);
        juce::MidiBuffer midi;
        djr::TrackPlaybackContext context;
        context.sampleRate = rate;
        context.inputBuffer = &input;
        for (int b = 0; b < 4; ++b)
            track.processAudio(out, midi, context);
        const auto plainLevel = out.getSample(0, trackBlock - 1);
        track.getChannelCompressor().setSettings(fast);
        for (int b = 0; b < 100; ++b)
            track.processAudio(out, midi, context);
        const auto squashedDb = toDb(out.getSample(0, trackBlock - 1)) - toDb(plainLevel);
        check(plainLevel > 0.1f && std::abs(squashedDb + Comp::staticReductionDb(fast, toDb(0.5f))) < 0.05f,
              "compressor: switched on on a track, it turns the channel down by what its curve says (got "
                  + juce::String(squashedDb, 2) + " dB)");

        djr::Mixer compMixer;
        compMixer.prepare(rate, trackBlock);
        compMixer.getTrack(0)->getChannelCompressor().setSettings(custom);
        const auto copyIndex = compMixer.duplicateTrack(0, "copy");
        check(copyIndex >= 0 && compMixer.getTrack(copyIndex)->getChannelCompressor().getSettings() == custom,
              "compressor: a duplicated track brings its compressor");

        djr::Project project;
        djr::ProjectTrackState squashed, plain;
        squashed.name = "squashed";
        squashed.channelCompressor = saved.toVar();
        plain.name = "plain";
        project.tracks.add(squashed);
        project.tracks.add(plain);
        project.masterCompressor = saved.toVar();
        const auto json = juce::JSON::toString(project.toVar());
        djr::Project reopened;
        reopened.fromVar(juce::JSON::parse(json));
        Comp fromFile;
        fromFile.fromVar(reopened.tracks[0].channelCompressor);
        Comp masterFromFile;
        masterFromFile.fromVar(reopened.masterCompressor);
        check(fromFile.getSettings() == saved.getSettings() && masterFromFile.getSettings() == saved.getSettings()
                  && reopened.tracks[1].channelCompressor.isVoid()
                  && json.indexOf("channelCompressor") == json.lastIndexOf("channelCompressor"),
              "compressor: a track's and the master's are saved with the project; an untouched track writes none");

        using Editor = djr::ChannelCompressorEditor;
        check(Editor::describeRatio(4.0) == "4:1" && Editor::describeRatio(2.5) == "2.5:1" && Editor::describeRatio(20.0) == "20:1",
              "compressor editor: ratios read as 4:1, 2.5:1, 20:1");

        // The editor's live dot: what came in, measured before the gain is
        // turned down, held as a peak until read, and only while needed.
        {
            Comp metered;
            metered.prepare(rate);
            runFor(metered, 0.5f, 0.5f, 2);
            check(metered.takeInputPeakDb() <= -119.0f,
                  "compressor input level: off and unwatched, nothing is measured (the channel still costs nothing)");

            metered.setMetering(true);
            runFor(metered, 0.5f, 0.25f, 2);
            const auto watchedOff = metered.takeInputPeakDb();
            const auto afterRead = metered.takeInputPeakDb();
            check(std::abs(watchedOff - toDb(0.5f)) < 0.01f && afterRead <= -119.0f,
                  "compressor input level: off but with the editor open, the louder side is measured, and reading starts it over");

            metered.setSettings(fast);
            runFor(metered, 0.5f, 0.5f, 20);
            runFor(metered, 0.01f, 0.01f, 1);
            check(std::abs(metered.takeInputPeakDb() - toDb(0.5f)) < 0.01f,
                  "compressor input level: on, it is the level coming in (not the compressed result), held through a quieter block");
            metered.setMetering(false);
        }

        {
            using Editor = djr::ChannelCompressorEditor;
            const juce::Rectangle<float> graph(0.0f, 0.0f, 120.0f, 120.0f);
            const auto below = Editor::curvePoint(graph, basic, -30.0f);
            const auto above = Editor::curvePoint(graph, basic, -6.0f);
            auto lifted = basic;
            lifted.makeupDb = 6.0f;
            const auto liftedAbove = Editor::curvePoint(graph, lifted, -6.0f);
            check(std::abs(below.x - 60.0f) < 1.0e-3f && std::abs(below.y - 60.0f) < 1.0e-3f
                      && std::abs(above.x - 108.0f) < 1.0e-3f && std::abs(above.y - 120.0f * (1.0f - 45.0f / 60.0f)) < 1.0e-3f
                      && std::abs((above.y - liftedAbove.y) - 12.0f) < 1.0e-3f,
                  "compressor editor: the dot sits on the diagonal below the threshold, on the bent curve above it, and rises with make-up");
        }
    }

    // --- Send controls on the mixer strip ------------------------------------
    // Sends used to be thin bars that only appeared once assigned from a menu,
    // set by where on the bar you clicked. They are rows now, dragged
    // relatively, scrolled in half-dB steps, and drawn filled to their level.
    {
        using Strip = djr::MixerChannelStrip;

        check(std::abs(Strip::sendLevelAfterDrag(1.0f, 0, false) - 1.0f) < 1.0e-6f,
              "sends: a press without movement leaves the level alone");
        check(Strip::sendLevelAfterDrag(1.0f, 30, false) > 1.0f && Strip::sendLevelAfterDrag(1.0f, -30, false) < 1.0f,
              "sends: dragging right/up raises, left/down lowers");
        check(Strip::sendLevelAfterDrag(0.0f, 150, false) == Strip::maxSendLevel
                  && Strip::sendLevelAfterDrag(1.0f, -1000, false) == 0.0f,
              "sends: 150 px covers silence to full, and the level stays in range");

        const auto coarse = Strip::sendLevelAfterDrag(1.0f, 20, false) - 1.0f;
        const auto fine = Strip::sendLevelAfterDrag(1.0f, 20, true) - 1.0f;
        check(std::abs(coarse - 4.0f * fine) < 1.0e-5f, "sends: Shift makes the drag four times finer");

        const auto upOneNotch = juce::Decibels::gainToDecibels(Strip::sendLevelAfterWheel(1.0f, 0.1f));
        check(std::abs(upOneNotch - 0.5f) < 0.01f, "sends: one wheel notch is half a dB");
        check(Strip::sendLevelAfterWheel(0.0f, 0.1f) > 0.0f, "sends: scrolling up from -inf brings the send in");
        check(Strip::sendLevelAfterWheel(juce::Decibels::decibelsToGain(-59.8f), -0.1f) == 0.0f,
              "sends: scrolling down past -60 dB silences it rather than creeping towards zero");
        check(Strip::sendLevelAfterWheel(Strip::maxSendLevel, 0.1f) <= Strip::maxSendLevel,
              "sends: scrolling up stops at the maximum");

        check(std::abs(Strip::sendFillRatio(Strip::maxSendLevel) - 1.0f) < 1.0e-6f
                  && Strip::sendFillRatio(0.0f) == 0.0f
                  && std::abs(Strip::sendFillRatio(1.0f) - 1.0f / Strip::maxSendLevel) < 1.0e-6f,
              "sends: the row fills in proportion to the level, 0 dB at two thirds");
    }

    // --- The grid lines across the mixer meters ----------------------------
    // Worked out from the meter's own mapping rather than copied numbers, so
    // the -12 line is where the bar stands when the signal peaks at -12 dBFS.
    {
        using Strip = djr::MixerChannelStrip;
        const auto marks = Strip::meterScaleMarks();
        const auto floorDb = djr::Theme::meterPositionToDecibels(0.0f);

        check(! marks.empty() && marks.front() == 0.0f && std::abs(marks.back() - floorDb) < 1.0e-4f,
              "meter scale: runs from 0 dB down to the meter's own floor");

        auto evenSteps = true;
        for (size_t i = 1; i < marks.size(); ++i)
            evenSteps = evenSteps && std::abs(marks[i - 1] - marks[i] - Strip::meterScaleStepDb) < 1.0e-4f;
        check(evenSteps, "meter scale: one mark every step, nothing skipped");

        const auto height = 200.0f;
        auto onTheBar = true;
        for (const auto db : marks)
        {
            const auto barTop = (1.0f - djr::Theme::meterPosition(juce::Decibels::decibelsToGain(db))) * height;
            onTheBar = onTheBar && std::abs(Strip::meterScaleY(db, height) - barTop) < 0.01f;
        }
        check(onTheBar, "meter scale: each mark sits where the bar stands at that level");
        check(std::abs(Strip::meterScaleY(0.0f, height)) < 0.01f
                  && std::abs(Strip::meterScaleY(floorDb, height) - height) < 0.01f,
              "meter scale: 0 dB at the top, the floor at the bottom");
    }

    // --- The fader's dB taper ---------------------------------------------
    // The fader used to move straight in gain, so 0 dB sat at two thirds and
    // everything below -20 was squeezed into the bottom few pixels. Now it
    // moves in dB, with 0 dB at three quarters and the same +3.5 dB top.
    {
        using Strip = djr::MixerChannelStrip;
        const auto near = [] (float a, float b, float tolerance) { return std::abs(a - b) < tolerance; };

        check(near(Strip::gainToFaderPosition(1.0f), 0.75f, 1.0e-4f), "fader taper: 0 dB sits at three quarters");
        check(near(Strip::gainToFaderPosition(juce::Decibels::decibelsToGain(-12.0f)), 0.5f, 1.0e-4f),
              "fader taper: -12 dB sits half way");
        check(near(Strip::faderPositionToGain(1.0f), 1.5f, 1.0e-4f) && Strip::gainToFaderPosition(1.5f) > 0.999f,
              "fader taper: the top is still +3.5 dB (gain 1.5)");
        check(Strip::faderPositionToGain(0.0f) <= 0.0f && Strip::gainToFaderPosition(0.0f) <= 0.0f,
              "fader taper: the bottom is silence");
        check(Strip::gainToFaderPosition(2.0f) <= 1.0f, "fader taper: a gain above the top pins the fader at the top");

        auto roundTrips = true, rising = true;
        auto previous = -1.0f;
        for (int i = 0; i <= 200; ++i)
        {
            const auto position = static_cast<float>(i) / 200.0f;
            const auto gain = Strip::faderPositionToGain(position);
            roundTrips = roundTrips && near(Strip::gainToFaderPosition(gain), position, 1.0e-4f);
            rising = rising && gain > previous;
            previous = gain;
        }
        check(roundTrips, "fader taper: position to gain and back lands where it started");
        check(rising, "fader taper: higher on the fader is always louder");

        auto marksInOrder = true;
        const auto marks = Strip::faderScaleMarks();
        for (size_t i = 1; i < marks.size(); ++i)
            marksInOrder = marksInOrder
                        && Strip::gainToFaderPosition(juce::Decibels::decibelsToGain(marks[i]))
                               < Strip::gainToFaderPosition(juce::Decibels::decibelsToGain(marks[i - 1]));
        check(! marks.empty() && marksInOrder, "fader taper: every line mark has its own place, top to bottom");

        // New channels start at unity, and a reset brings them back there.
        djr::MasterBus freshMaster;
        check(near(djr::Track::defaultVolume, 1.0f, 1.0e-6f) && near(djr::MasterBus::defaultGain, 1.0f, 1.0e-6f),
              "fader default: tracks and master start at 0 dB");
        check(near(freshMaster.getGain(), 1.0f, 1.0e-6f), "fader default: a new master bus sits at 0 dB");
        check(near(Strip::gainToFaderPosition(djr::Track::defaultVolume), 0.75f, 1.0e-4f),
              "fader default: a new channel's fader sits on the 0 dB line");
    }

    // --- Master channel in the project file ------------------------------------
    // The master fader was never written, so it came back at 0 dB after a
    // reopen and leaked from one project into the next within a session.
    {
        const auto near = [] (float x, float y, float tolerance) { return std::abs(x - y) < tolerance; };

        djr::Project saved;
        saved.masterGain = 0.42f;

        djr::Project reopened;
        reopened.fromVar(juce::JSON::parse(juce::JSON::toString(saved.toVar())));
        check(near(reopened.masterGain, 0.42f, 1.0e-5f), "master: the fader survives save and reopen");

        // An older file says nothing about the master: unity, and not whatever
        // the project open before it had.
        auto legacy = saved.toVar();
        legacy.getDynamicObject()->removeProperty("masterGain");
        reopened.fromVar(legacy);
        check(near(reopened.masterGain, 1.0f, 1.0e-6f), "master: a file without the fader opens at 0 dB");

        saved.reset();
        check(near(saved.masterGain, 1.0f, 1.0e-6f), "master: a new project starts at 0 dB");
    }

    // --- MIDI files -----------------------------------------------------------
    {
        namespace io = djr::MidiFileIO;
        const auto near = [] (double a, double b, double tolerance) { return std::abs(a - b) < tolerance; };

        const auto note = [] (int pitch, double start, double length, float velocity = 0.8f, bool muted = false)
        {
            djr::MidiNote n;
            n.pitch = pitch;
            n.startBeat = start;
            n.lengthBeats = length;
            n.velocity = velocity;
            n.muted = muted;
            return n;
        };

        const auto roundTrip = [] (const juce::MidiFile& file, io::Contents& contents, juce::String& error)
        {
            juce::MemoryOutputStream output;
            file.writeTo(output, 1);
            juce::MemoryInputStream input(output.getData(), output.getDataSize(), false);
            return io::read(input, contents, error);
        };

        io::Part bass;
        bass.name = "Bass";
        bass.channel = 1;
        bass.notes.add(note(36, 0.0, 0.5, 1.0f));
        bass.notes.add(note(43, 1.5, 0.25, 0.5f));
        bass.notes.add(note(48, 2.0, 1.0, 0.8f, true));     // muted: never sounds

        io::Part drums;
        drums.name = "Beat";
        drums.channel = 10;
        drums.notes.add(note(38, 1.0, 0.25));
        drums.notes.add(note(36, 0.0, 0.25));

        io::Contents read;
        juce::String error;
        const auto ok = roundTrip(io::build({ bass, drums }, 98.0, 6, 8), read, error);

        check(ok && read.parts.size() == 2, "midi file: two parts written, two read back");

        if (ok && read.parts.size() == 2)
        {
            const auto& b = read.parts.getReference(0);
            const auto& d = read.parts.getReference(1);

            check(b.name == "Bass" && b.channel == 1 && d.name == "Beat" && d.channel == 10 && d.isDrums(),
                  "midi file: each part keeps its name and channel");
            check(b.notes.size() == 2, "midi file: a muted note is left out of the file");
            check(b.notes.size() == 2
                      && b.notes[0].pitch == 36 && near(b.notes[0].startBeat, 0.0, 1.0e-6) && near(b.notes[0].lengthBeats, 0.5, 1.0e-6)
                      && b.notes[1].pitch == 43 && near(b.notes[1].startBeat, 1.5, 1.0e-6) && near(b.notes[1].lengthBeats, 0.25, 1.0e-6),
                  "midi file: pitch, start and length come back in beats");
            check(b.notes.size() == 2 && near(b.notes[0].velocity, 1.0, 1.0e-6) && near(b.notes[1].velocity, 0.5, 1.0 / 127.0),
                  "midi file: velocity comes back to within one MIDI step");
            check(d.notes.size() == 2 && d.notes[0].pitch == 36 && d.notes[1].pitch == 38,
                  "midi file: notes are read back in time order");
        }

        check(near(read.tempoBpm, 98.0, 0.01) && read.numerator == 6 && read.denominator == 8,
              "midi file: tempo and time signature survive");

        // Back to back on one pitch: the first one's note-off shares a tick
        // with the second's note-on, and must not cut it off.
        {
            io::Part repeated;
            repeated.channel = 2;
            repeated.notes.add(note(60, 0.0, 1.0));
            repeated.notes.add(note(60, 1.0, 1.0));

            io::Contents back;
            juce::String e;
            const auto fine = roundTrip(io::build({ repeated }, 120.0, 4, 4), back, e);

            check(fine && back.parts.size() == 1 && back.parts[0].notes.size() == 2
                      && near(back.parts[0].notes[0].lengthBeats, 1.0, 1.0e-6)
                      && near(back.parts[0].notes[1].lengthBeats, 1.0, 1.0e-6),
                  "midi file: two notes back to back on one pitch both keep their length");
            check(fine && back.parts.size() == 1 && back.parts[0].name == "MIDI 1",
                  "midi file: an unnamed part is given a name");
        }

        // A type 0 file: one track, two channels, and a note-off written the
        // other common way - a note-on at velocity 0.
        {
            juce::MidiFile file;
            file.setTicksPerQuarterNote(480);
            juce::MidiMessageSequence song;
            song.addEvent(juce::MidiMessage::textMetaEvent(3, "Song"), 0.0);
            song.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0.0);
            song.addEvent(juce::MidiMessage::noteOn(10, 36, static_cast<juce::uint8>(100)), 0.0);
            song.addEvent(juce::MidiMessage::noteOn(10, 36, static_cast<juce::uint8>(0)), 120.0);
            song.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(0)), 960.0);
            file.addTrack(song);

            io::Contents back;
            juce::String e;
            const auto fine = roundTrip(file, back, e);

            check(fine && back.parts.size() == 2
                      && back.parts[0].name == "Song (ch 1)" && back.parts[1].name == "Song (ch 10)"
                      && back.parts[1].isDrums(),
                  "midi file: a track playing two channels becomes two parts");
            check(fine && back.parts.size() == 2
                      && near(back.parts[0].notes[0].lengthBeats, 2.0, 1.0e-6)
                      && near(back.parts[1].notes[0].lengthBeats, 0.25, 1.0e-6),
                  "midi file: a note-on at velocity 0 ends the note");
            check(back.tempoBpm == 0.0 && back.numerator == 0, "midi file: no tempo in the file reads as none");
        }

        {
            const char junk[] = "this is not a midi file at all";
            juce::MemoryInputStream input(junk, sizeof(junk), false);
            io::Contents back;
            juce::String e;
            check(! io::read(input, back, e) && e.isNotEmpty(), "midi file: anything else is refused with a reason");
        }

        {
            io::Contents back;
            juce::String e;
            check(! roundTrip(io::build({}, 120.0, 4, 4), back, e) && e.isNotEmpty(),
                  "midi file: a file without notes is refused with a reason");
        }

        {
            juce::MidiFile file;
            file.setSmpteTimeFormat(25, 40);
            juce::MidiMessageSequence sequence;
            sequence.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0.0);
            sequence.addEvent(juce::MidiMessage::noteOff(1, 60), 100.0);
            file.addTrack(sequence);

            io::Contents back;
            juce::String e;
            check(! roundTrip(file, back, e) && e.containsIgnoreCase("SMPTE"), "midi file: SMPTE timing is refused with a reason");
        }

        {
            const auto target = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                    .getNonexistentChildFile("djr-midi-test", ".mid");
            juce::String e;
            const auto written = io::write(target, { bass }, 140.0, 4, 4, e);

            io::Contents back;
            const auto readBack = written && io::read(target, back, e);
            check(readBack && back.parts.size() == 1 && back.parts[0].notes.size() == 2 && near(back.tempoBpm, 140.0, 0.01),
                  "midi file: written to disk and read back");
            target.deleteFile();
        }

        // Song mode: each placement plays its slice of the pattern, cut at its
        // edges - the export has to lay the notes out the same way.
        {
            juce::Array<djr::MidiNote> pattern;
            pattern.add(note(60, 0.0, 1.0));          // ends where the slice starts
            pattern.add(note(62, 2.0, 2.0));          // straddles the slice's end
            pattern.add(note(64, 1.5, 0.5, 0.8f, true));
            pattern.add(note(65, 3.5, 0.5));          // after the slice

            djr::PatternPlacement trimmed;
            trimmed.patternIndex = 0;
            trimmed.startBeat = 8.0;
            trimmed.sourceOffsetBeats = 1.0;
            trimmed.lengthBeats = 2.0;

            djr::PatternPlacement whole;
            whole.patternIndex = 0;
            whole.startBeat = 16.0;
            whole.lengthBeats = 4.0;

            auto silent = whole;
            silent.startBeat = 32.0;
            silent.muted = true;

            const auto laidOut = io::flattenPlacements({ whole, trimmed, silent },
                                                       [&] (int index) { return index == 0 ? pattern : juce::Array<djr::MidiNote>(); });

            check(laidOut.size() == 4, "midi export: placements lay out their notes; muted notes and placements stay out");
            check(laidOut.size() == 4 && laidOut[0].pitch == 62
                      && near(laidOut[0].startBeat, 9.0, 1.0e-9) && near(laidOut[0].lengthBeats, 1.0, 1.0e-9),
                  "midi export: a trimmed placement starts its notes at its left edge and cuts them at its right");
            check(laidOut.size() == 4 && laidOut[1].pitch == 60 && near(laidOut[1].startBeat, 16.0, 1.0e-9)
                      && laidOut[3].pitch == 65 && near(laidOut[3].startBeat, 19.5, 1.0e-9),
                  "midi export: notes come out in time order along the song");
        }
    }

    // --- Master limiter and EQ -------------------------------------------------
    {
        const auto ceiling = juce::Decibels::decibelsToGain(djr::MasterBus::limiterCeilingDb);

        const auto loudBlock = [] (float level)
        {
            juce::AudioBuffer<float> buffer(2, 512);
            for (int i = 0; i < 512; ++i)
            {
                const auto value = level * std::sin(static_cast<float>(i) * 0.05f);
                buffer.setSample(0, i, value);
                buffer.setSample(1, i, -value);
            }
            return buffer;
        };

        djr::MasterBus off;
        off.prepare(sampleRate);
        auto unlimited = loudBlock(2.0f);
        off.process(unlimited);
        check(unlimited.getMagnitude(0, 512) > 1.9f && juce::exactlyEqual(off.getLimiterReductionDb(), 0.0f),
              "master limiter: off, a hot mix goes out as it is");

        djr::MasterBus bus;
        bus.prepare(sampleRate);
        bus.setLimiterEnabled(true);
        auto limited = loudBlock(2.0f);
        bus.process(limited);
        check(limited.getMagnitude(0, 0, 512) <= ceiling + 1.0e-6f && limited.getMagnitude(1, 0, 512) <= ceiling + 1.0e-6f,
              "master limiter: on, nothing passes the ceiling");
        check(bus.getLimiterReductionDb() < -5.0f, "master limiter: and it says how far it turned the mix down");
        check(bus.getPeakLevel() <= ceiling + 1.0e-6f, "master limiter: the meter reads what leaves");

        // It comes back up smoothly, not at once: the next quiet block starts turned down.
        auto after = loudBlock(0.5f);
        const auto expected = after.getSample(0, 40);
        bus.process(after);
        check(std::abs(after.getSample(0, 40)) < std::abs(expected) - 1.0e-4f, "master limiter: it releases over time");

        djr::MasterBus settled;
        settled.prepare(sampleRate);
        settled.setLimiterEnabled(true);
        auto quiet = loudBlock(0.5f);
        const auto untouched = loudBlock(0.5f);
        settled.process(quiet);
        auto same = true;
        for (int i = 0; i < 512; ++i)
            same = same && juce::exactlyEqual(quiet.getSample(0, i), untouched.getSample(0, i));
        check(same && juce::exactlyEqual(settled.getLimiterReductionDb(), 0.0f),
              "master limiter: a mix under the ceiling is left exactly alone");

        auto stem = loudBlock(2.0f);
        settled.process(stem, false);
        check(stem.getMagnitude(0, 512) > 1.9f, "master limiter: a stem render goes past it");

        // In the mixer: the EQ after the master's inserts, the limiter after
        // its fader; a stem skips both, as it skips the inserts.
        const auto render = [&] (int isolated, const std::function<void(djr::Mixer&)>& setUp)
        {
            djr::Mixer session;

            if (auto* bass = dynamic_cast<djr::MidiTrack*>(session.getTrack(1)))
                bass->setClipNotes(makeFourBarChord());

            session.prepare(sampleRate, blockSize, 2);
            setUp(session);
            session.setIsolatedTrack(isolated);
            session.getMasterBus().resetGainRamp();

            juce::AudioBuffer<float> all(2, blockSize * 8), block(2, blockSize);

            for (int i = 0; i < 8; ++i)
            {
                djr::TrackPlaybackContext context;
                context.sampleRate = sampleRate;
                context.tempoBpm = tempoBpm;
                context.startBeat = i * (blockSize / sampleRate) * (tempoBpm / 60.0);
                context.endBeat = (i + 1) * (blockSize / sampleRate) * (tempoBpm / 60.0);
                context.isPlaying = true;
                session.process(block, context);

                for (int channel = 0; channel < 2; ++channel)
                    all.copyFrom(channel, i * blockSize, block, channel, 0, blockSize);
            }

            return all;
        };

        const auto sameAudio = [] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
        {
            for (int channel = 0; channel < 2; ++channel)
                for (int i = 0; i < a.getNumSamples(); ++i)
                    if (std::abs(a.getSample(channel, i) - b.getSample(channel, i)) > 1.0e-6f)
                        return false;
            return true;
        };

        const auto boostEq = [] (djr::Mixer& m)
        {
            djr::ChannelEq::Settings boosted;
            boosted.lowDb = 12.0f;
            boosted.highDb = 12.0f;
            m.getMasterTrack().getChannelEq().setSettings(boosted);
        };

        const auto dry = render(-1, [] (djr::Mixer&) {});
        const auto eqd = render(-1, boostEq);
        check(! isSilent(dry.getMagnitude(0, dry.getNumSamples())) && ! sameAudio(dry, eqd),
              "master eq: the whole mix goes through it");

        // The test mix doubled twice and the fader at +6 dB: well over 0 dB.
        const auto hot = [] (djr::Mixer& m)
        {
            for (int i = 0; i < 3; ++i)
                m.getMasterTrack().addPlugin(std::make_unique<FakeDoublingPluginInstance>());

            m.getMasterBus().setGain(2.0f);
        };
        const auto hotLimited = [&] (djr::Mixer& m) { hot(m); m.getMasterBus().setLimiterEnabled(true); };
        const auto hotMix = render(-1, hot);
        const auto limitedMix = render(-1, hotLimited);
        check(hotMix.getMagnitude(0, hotMix.getNumSamples()) > 1.0f
                  && limitedMix.getMagnitude(0, limitedMix.getNumSamples()) <= ceiling + 1.0e-6f,
              "master limiter: the mixer's output is held under the ceiling");

        check(sameAudio(render(1, [] (djr::Mixer&) {}), render(1, [&] (djr::Mixer& m) { boostEq(m); m.getMasterBus().setLimiterEnabled(true); })),
              "master eq and limiter: a stem goes past both");

        // In the project: on for a new one, off for a file from before.
        djr::Project fresh;
        check(fresh.masterLimiter, "master limiter: a new project has it on");

        djr::Project saved;
        saved.masterLimiter = false;
        djr::ChannelEq eq;
        eq.setSettings([] { djr::ChannelEq::Settings settings; settings.midDb = -4.5f; settings.midHz = 2500.0f; return settings; }());
        saved.masterEq = eq.toVar();

        djr::Project reopened;
        reopened.fromVar(juce::JSON::parse(juce::JSON::toString(saved.toVar())));
        djr::ChannelEq reopenedEq;
        reopenedEq.fromVar(reopened.masterEq);
        check(! reopened.masterLimiter && std::abs(reopenedEq.getSettings().midDb + 4.5f) < 1.0e-4f
                  && std::abs(reopenedEq.getSettings().midHz - 2500.0f) < 0.5f,
              "master limiter and eq: both survive save and reopen");

        auto legacy = fresh.toVar();
        legacy.getDynamicObject()->removeProperty("masterLimiter");
        legacy.getDynamicObject()->removeProperty("masterEq");
        reopened.fromVar(legacy);
        reopenedEq.fromVar(reopened.masterEq);
        check(! reopened.masterLimiter && reopenedEq.getSettings().isNeutral(),
              "master limiter and eq: a file from before opens with neither, sounding as it did");
    }

    // --- Master insert effects --------------------------------------------------
    {
        djr::Project saved;
        auto* plugin = new juce::DynamicObject();
        plugin->setProperty("name", "Limiter");
        saved.masterPlugins.add(juce::var(plugin));

        djr::Project reopened;
        reopened.fromVar(juce::JSON::parse(juce::JSON::toString(saved.toVar())));
        check(reopened.masterPlugins.size() == 1
                  && reopened.masterPlugins[0].getProperty("name", {}).toString() == "Limiter",
              "master fx: the inserts survive save and reopen");

        reopened.fromVar(djr::Project().toVar());
        check(reopened.masterPlugins.isEmpty(), "master fx: the next project does not inherit them");

        djr::Mixer mixer;
        mixer.prepare(sampleRate, blockSize);
        auto& master = mixer.getMasterTrack();

        check(mixer.indexOf(&master) == -1 && mixer.getNumTracks() == 6,
              "master fx: the master's insert track is in no track list");
        check(mixer.getTrackOrMaster(djr::Mixer::masterTrackIndex) == &master
                  && mixer.getTrackOrMaster(1) == mixer.getTrack(1)
                  && mixer.getTrackOrMaster(-1) == nullptr
                  && mixer.getTrack(djr::Mixer::masterTrackIndex) == nullptr,
              "master fx: only the master index reaches it");

        // A fresh mixer for every render: the preview voices keep ringing from
        // one to the next otherwise, and two renders of the same mix differ.
        const auto render = [&] (int channels, const std::function<void(djr::Mixer&)>& setUp)
        {
            djr::Mixer session;

            if (auto* bass = dynamic_cast<djr::MidiTrack*>(session.getTrack(1)))
                bass->setClipNotes(makeFourBarChord());

            session.prepare(sampleRate, blockSize, channels);
            setUp(session);
            session.getMasterBus().resetGainRamp();

            juce::AudioBuffer<float> all(channels, blockSize * 8), block(channels, blockSize);

            for (int i = 0; i < 8; ++i)
            {
                djr::TrackPlaybackContext context;
                context.sampleRate = sampleRate;
                context.tempoBpm = tempoBpm;
                context.startBeat = i * (blockSize / sampleRate) * (tempoBpm / 60.0);
                context.endBeat = (i + 1) * (blockSize / sampleRate) * (tempoBpm / 60.0);
                context.isPlaying = true;
                session.process(block, context);

                for (int channel = 0; channel < channels; ++channel)
                    all.copyFrom(channel, i * blockSize, block, channel, 0, blockSize);
            }

            return std::make_pair(std::move(all), session.getMasterBus().getPeakLevel());
        };

        const auto isScaled = [] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, float scale)
        {
            for (int channel = 0; channel < 2; ++channel)
                for (int i = 0; i < a.getNumSamples(); ++i)
                    if (std::abs(a.getSample(channel, i) * scale - b.getSample(channel, i)) > 1.0e-5f)
                        return false;

            return true;
        };

        const auto addDoubler = [] (djr::Mixer& m) { m.getMasterTrack().addPlugin(std::make_unique<FakeDoublingPluginInstance>()); };

        const auto dry = render(2, [] (djr::Mixer&) {}).first;
        check(! isSilent(dry.getMagnitude(0, dry.getNumSamples())), "master fx: the dry mix is not silent");
        check(isScaled(dry, render(2, [] (djr::Mixer&) {}).first, 1.0f), "master fx: two dry renders are the same");
        check(isScaled(dry, render(2, addDoubler).first, 2.0f), "master fx: an insert is heard on the whole mix");

        // Half the gain after twice the level: back to the dry mix, and the
        // meter is on the far side of both.
        const auto faded = render(2, [&] (djr::Mixer& m) { addDoubler(m); m.getMasterBus().setGain(0.5f); });
        check(isScaled(dry, faded.first, 1.0f), "master fx: the fader still applies with an insert loaded");
        check(std::abs(faded.second - faded.first.getMagnitude(7 * blockSize, blockSize)) < 1.0e-5f,
              "master fx: the meter reads what leaves, inserts included");

        // A stereo insert on a device with more outputs works on the main pair;
        // folding four outputs into two would change the level.
        const auto dryWide = render(4, [] (djr::Mixer&) {}).first;
        check(isScaled(dryWide, render(4, addDoubler).first, 2.0f),
              "master fx: the main pair is processed the same on a wider device");

        check(isScaled(dry, render(2, [&] (djr::Mixer& m)
                                   {
                                       addDoubler(m);
                                       m.getMasterTrack().setPluginBypassed(0, true);
                                   }).first, 1.0f),
              "master fx: a bypassed insert leaves the mix alone");
        check(isScaled(dry, render(2, [&] (djr::Mixer& m) { addDoubler(m); m.getMasterTrack().clearPlugins(); }).first, 1.0f),
              "master fx: removing the insert gives the dry mix back");
        check(isScaled(dry, render(2, [&] (djr::Mixer& m) { addDoubler(m); m.setIsolatedTrack(1); }).first, 1.0f),
              "master fx: a stem is rendered without the master's inserts");

        addDoubler(mixer);
        mixer.refreshLatencyCompensation();
        const auto before = mixer.getReportedLatencySamples();
        master.getPlugin(0)->setLatencySamples(256);
        mixer.refreshLatencyCompensation();
        check(mixer.getReportedLatencySamples() == before + 256,
              "master fx: an insert's latency is part of what the mix reports");
        check(mixer.getLatencyCompensationSamples(1) == 0,
              "master fx: and holds back no track, as it delays them all alike");
    }

    // --- Auto-save and unsaved changes ------------------------------------------
    {
        using namespace djr::AutoSave;

        Situation ready;
        ready.hasFile = true;
        ready.settled = true;
        check(decide(ready) == Verdict::save, "auto-save: a saved project that is fully loaded is saved");

        const auto with = [&ready] (const std::function<void(Situation&)>& change)
        {
            auto situation = ready;
            change(situation);
            return decide(situation);
        };

        check(decide(Situation {}) == Verdict::wait, "auto-save: a project never saved has nowhere to go yet");
        check(with([] (Situation& s) { s.hasFile = false; s.fileExists = false; }) == Verdict::wait,
              "auto-save: and that is not reported as a missing file");
        check(with([] (Situation& s) { s.enabled = false; }) == Verdict::wait, "auto-save: off means off");
        check(with([] (Situation& s) { s.settled = false; }) == Verdict::wait,
              "auto-save: a project still loading never overwrites its own file");
        check(with([] (Situation& s) { s.busy = true; }) == Verdict::wait, "auto-save: not while recording or in a dialog");
        check(with([] (Situation& s) { s.fileExists = false; }) == Verdict::fileMissing,
              "auto-save: a deleted file is not quietly made again");
        check(with([] (Situation& s) { s.fileChangedOnDisk = true; }) == Verdict::fileChangedOnDisk,
              "auto-save: a file somebody else wrote is not overwritten");

        djr::Project project;
        djr::ProjectTrackState track;
        track.volume = 1.0f;
        project.tracks.add(track);
        const auto hash = project.getContentHash();

        check(djr::Project(project).getContentHash() == hash, "unsaved changes: the same project compares equal");

        const auto changes = [&project, hash] (const std::function<void(djr::Project&)>& edit)
        {
            auto edited = project;
            edit(edited);
            return edited.getContentHash() != hash;
        };

        check(changes([] (djr::Project& p) { p.tracks.getReference(0).volume = 0.9f; }),
              "unsaved changes: a moved fader counts");
        check(changes([] (djr::Project& p) { p.masterGain = 0.9f; }), "unsaved changes: so does the master's");
        check(changes([] (djr::Project& p) { p.masterPlugins.add("x"); }), "unsaved changes: and an insert on it");
        check(changes([] (djr::Project& p) { p.tempo = 121.0; }), "unsaved changes: and the tempo");
        check(! changes([] (djr::Project& p) { p.panelLayout = "moved"; }),
              "unsaved changes: moving a panel is not an edit");
        check(! changes([] (djr::Project& p) { p.sampleRate = 48000.0; }),
              "unsaved changes: nor is another audio device");

        project.panelLayout = "layout";
        project.getContentHash();
        check(project.toVar().hasProperty("panelLayout") && project.toVar().hasProperty("sampleRate"),
              "unsaved changes: comparing leaves the project itself alone");
    }

    // --- Preferences that are kept ----------------------------------------------
    {
        djr::UserPreferences chosen;
        chosen.theme = djr::ThemeVariant::iceGrey;
        chosen.tooltips = false;
        chosen.autoScroll = false;
        chosen.autoOpenEditor = false;
        chosen.scaleChoice = 75;
        chosen.indonesian = true;
        chosen.typingKeyboard = false;
        chosen.simpleKeymap = true;
        chosen.typingOctave = 6;

        check(djr::UserPreferences::fromValues(chosen.toValues()) == chosen, "preferences: every choice survives a restart");
        check(djr::UserPreferences::fromValues({}) == djr::UserPreferences(), "preferences: a first run gets the defaults");

        for (const auto theme : { djr::ThemeVariant::neonDark, djr::ThemeVariant::amberStudio, djr::ThemeVariant::iceGrey })
        {
            djr::UserPreferences themed;
            themed.theme = theme;
            check(djr::UserPreferences::fromValues(themed.toValues()).theme == theme,
                  "preferences: theme " + djr::Theme::getVariantName(theme) + " is kept");
        }

        // Each field on its own has to count as a change, or Save would stay
        // dark for it.
        const auto differs = [] (const std::function<void(djr::UserPreferences&)>& edit)
        {
            djr::UserPreferences edited;
            edit(edited);
            return edited != djr::UserPreferences();
        };
        check(differs([] (djr::UserPreferences& p) { p.theme = djr::ThemeVariant::amberStudio; })
                  && differs([] (djr::UserPreferences& p) { p.tooltips = false; })
                  && differs([] (djr::UserPreferences& p) { p.autoScroll = false; })
                  && differs([] (djr::UserPreferences& p) { p.autoOpenEditor = false; })
                  && differs([] (djr::UserPreferences& p) { p.scaleChoice = 75; })
                  && differs([] (djr::UserPreferences& p) { p.indonesian = true; })
                  && differs([] (djr::UserPreferences& p) { p.typingKeyboard = false; })
                  && differs([] (djr::UserPreferences& p) { p.simpleKeymap = true; })
                  && differs([] (djr::UserPreferences& p) { p.typingOctave = 5; }),
              "preferences: every one of them counts as a change to save");

        juce::StringPairArray damaged;
        damaged.set("theme", "plaid");
        damaged.set("tooltips", "maybe");
        damaged.set("uiScale", "9000");
        damaged.set("typingOctave", "high");
        check(djr::UserPreferences::fromValues(damaged) == djr::UserPreferences(),
              "preferences: values that make no sense read as the defaults");
        damaged.set("typingOctave", "40");
        check(djr::UserPreferences::fromValues(damaged).typingOctave == 8, "preferences: an octave out of range is brought into it");

        // Through a real file and back, the way a restart does it - in a home of
        // its own, and only once it is certain that is where it would go: these
        // are somebody's actual settings otherwise.
        {
            const auto home = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("djr_engine_test_preferences");
            home.deleteRecursively();
            home.createDirectory();

            const char* realHome = std::getenv("HOME");
            const std::string homeBefore = realHome != nullptr ? realHome : "";
            setenv("HOME", home.getFullPathName().toRawUTF8(), 1);

            if (juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).isAChildOf(home))
            {
                check(djr::UserPreferences::load() == djr::UserPreferences(), "preferences: no file yet reads as the defaults");
                djr::Settings::set("exportFormat", "flac");
                chosen.save();
                check(djr::UserPreferences::load() == chosen, "preferences: what was saved to the file is what is read back");
                check(djr::Settings::get("exportFormat") == "flac", "preferences: saving them leaves the other settings alone");
            }
            else
            {
                check(false, "preferences: the test could not get a home of its own");
            }

            setenv("HOME", homeBefore.c_str(), 1);
            home.deleteRecursively();
        }

        // The two that were kept already have to go on meaning the same thing.
        juce::StringPairArray existing;
        existing.set("uiScale", "auto");
        existing.set("language", "id");
        const auto fromExisting = djr::UserPreferences::fromValues(existing);
        check(fromExisting.indonesian && fromExisting.scaleChoice == djr::UiScale::autoChoice,
              "preferences: a settings file from before reads the same");
    }

    // --- Sessions on disk --------------------------------------------------------
    {
        namespace Sessions = djr::Sessions;

        const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                              .getChildFile("djr_engine_test_sessions");
        root.deleteRecursively();
        root.createDirectory();

        check(Sessions::cleanName("  My Song  ") == "My Song", "sessions: a name loses the space around it");
        check(Sessions::cleanName("Song.djrs") == "Song", "sessions: and an extension typed along with it");
        check(Sessions::cleanName("../../etc").containsNonWhitespaceChars()
                  && ! Sessions::cleanName("../../etc").containsAnyOf("/\\")
                  && ! Sessions::cleanName("../../etc").startsWith("."),
              "sessions: a name never leads out of the folder it was meant for");
        check(Sessions::cleanName("..").isEmpty() && Sessions::cleanName("/").isEmpty() && Sessions::cleanName(" ").isEmpty(),
              "sessions: what leaves nothing to call a folder is no name");
        check(Sessions::cleanName(juce::String::repeatedString("x", 5000)).length() <= 200,
              "sessions: a name fits in a file name");

        const auto file = Sessions::fileFor(root, "Song");
        check(file == root.getChildFile("Song").getChildFile("Song.djrs"), "sessions: each has a folder of its own");
        check(Sessions::findProblem(root, "Song").isEmpty(), "sessions: a free name is fine");
        check(Sessions::findProblem(root, "").isNotEmpty(), "sessions: no name is not");
        check(Sessions::findProblem(root.getChildFile("not/made/yet"), "Song").isEmpty(),
              "sessions: nor does the location have to exist yet");
        check(! root.getChildFile("not").exists(), "sessions: and asking does not make it");

        check(Sessions::createFolders(file).wasOk() && file.getSiblingFile("Recordings").isDirectory()
                  && file.getSiblingFile("Samples").isDirectory() && file.getSiblingFile("Renders").isDirectory(),
              "sessions: the folder comes with a place for each kind of file");
        check(Sessions::findProblem(root, "Song").isNotEmpty(), "sessions: a folder that is there is never moved into");

        check(Sessions::suggestName(root) == "New Session", "sessions: the first name to offer");
        root.getChildFile("New Session").createDirectory();
        check(Sessions::suggestName(root) == "New Session 2", "sessions: and the next once that is taken");

        check(Sessions::getMediaFolder(file, "Recordings") == file.getSiblingFile("Recordings"),
              "sessions: takes go into the session");
        check(Sessions::getMediaFolder(root.getChildFile("loose.djrs"), "Recordings")
                  == djr::FileUtils::getDefaultProjectRoot().getChildFile("Recordings"),
              "sessions: a project from before keeps the shared folder");
        check(! Sessions::hasOwnFolder({}), "sessions: nothing open has no folder");

        // The file, with settings of its own, through the disk and back.
        djr::UserPreferences look;
        look.theme = djr::ThemeVariant::amberStudio;
        look.typingOctave = 6;
        auto values = look.toValues();
        values.set("countInBars", "2");

        djr::Project project;
        djr::ProjectTrackState track;
        track.name = "Lead";
        project.tracks.add(track);
        project.tempo = 97.5;
        const auto hash = project.getContentHash();
        project.settings = Sessions::settingsToVar(values);
        check(project.getContentHash() == hash, "sessions: a setting is not an unsaved edit");
        file.replaceWithText(juce::JSON::toString(project.toVar(), true));

        check(Sessions::readSettings(file) == values, "sessions: the settings come back from the file");
        check(djr::UserPreferences::fromValues(Sessions::readSettings(file)) == look, "sessions: theme and all");

        djr::Project reopened;
        reopened.fromVar(juce::JSON::parse(file));
        check(Sessions::settingsFromVar(reopened.settings) == values, "sessions: and with the project they belong to");
        reopened.reset();
        check(reopened.settings.isVoid(), "sessions: one session's settings never reach the next");

        const auto summary = Sessions::readSummary(file);
        check(summary.readable && summary.name == "Song" && summary.numTracks == 1 && std::abs(summary.tempo - 97.5) < 1e-9,
              "sessions: the list can say what is in one");
        root.getChildFile("broken.djrs").replaceWithText("{ not json");
        check(! Sessions::readSummary(root.getChildFile("broken.djrs")).readable, "sessions: a damaged file is known for one");
        root.getChildFile("other.djrs").replaceWithText("{}");
        check(! Sessions::readSummary(root.getChildFile("other.djrs")).readable, "sessions: so is a file of something else");

        // Keeping the settings keeps nothing but the settings.
        look.theme = djr::ThemeVariant::iceGrey;
        const auto before = juce::JSON::parse(file);
        check(Sessions::updateSettings(file, Sessions::settingsToVar(look.toValues()), "layout").wasOk(),
              "sessions: settings can be kept by themselves");
        check(djr::UserPreferences::fromValues(Sessions::readSettings(file)) == look, "sessions: the new ones are in the file");
        djr::Project patched;
        patched.fromVar(juce::JSON::parse(file));
        check(patched.getContentHash() == hash && patched.panelLayout == juce::var("layout"),
              "sessions: and the music in it is as it was");

        file.setLastModificationTime(juce::Time(2020, 0, 1, 0, 0));
        const auto stamp = file.getLastModificationTime();
        Sessions::updateSettings(file, Sessions::settingsToVar(look.toValues()), "layout");
        check(file.getLastModificationTime() == stamp, "sessions: a file that says the same already is left alone");

        const auto broken = root.getChildFile("broken.djrs");
        check(Sessions::updateSettings(broken, Sessions::settingsToVar(values), {}).failed()
                  && broken.loadFileAsString() == "{ not json",
              "sessions: a file that cannot be read is not written over");

        // The list.
        juce::StringArray recent { "/a", "/b", "/c" };
        check(Sessions::withRecent(recent, "/c") == juce::StringArray({ "/c", "/a", "/b" }),
              "sessions: opening one again moves it up instead of listing it twice");
        for (int i = 0; i < 100; ++i)
            recent = Sessions::withRecent(recent, "/s" + juce::String(i));
        check(recent.size() <= 20 && recent[0] == "/s99", "sessions: the list does not grow for ever");

        const auto found = Sessions::findSessions({ file.getFullPathName(), root.getChildFile("gone.djrs").getFullPathName(),
                                                    "not/absolute.djrs" }, root);
        check(found.size() == 3 && found.front().file == file,
              "sessions: the recent ones first, then the rest of the folder, none twice and none that is gone");

        root.deleteRecursively();
    }

    // --- Renaming a track in place ----------------------------------------------
    {
        djr::TrackNameEditor editor;
        juce::StringArray names;
        const auto begin = [&] (const juce::String& name)
        {
            names.clear();
            editor.begin(name, [&names] (const juce::String& newName) { names.add(newName); });
        };
        const auto type = [&editor] (const juce::String& text)
        {
            editor.getTextEditor().setText(text, juce::dontSendNotification);
        };

        check(! editor.isEditing() && ! editor.isVisible(), "rename: idle until asked");

        begin("Drums");
        check(editor.isEditing() && editor.isVisible() && editor.getTextEditor().getText() == "Drums",
              "rename: starts from the track's name");
        type("Kick");
        editor.finish(true);
        check(names == juce::StringArray { "Kick" } && ! editor.isVisible(), "rename: the tick keeps the new name");

        editor.finish(true);
        check(names.size() == 1, "rename: an edit that is over reports nothing more");

        begin("Drums");
        type("Kick");
        editor.finish(false);
        check(names.isEmpty() && ! editor.isVisible(), "rename: the cross throws it away");

        begin("Drums");
        type("   ");
        editor.finish(true);
        check(names.isEmpty(), "rename: a track is never left without a name");

        begin("Drums");
        type("  Drums ");
        editor.finish(true);
        check(names.isEmpty(), "rename: the same name is no change, so no undo step");

        begin("Drums");
        type("  Kick ");
        editor.finish(true);
        check(names == juce::StringArray { "Kick" }, "rename: stray spaces are trimmed");

        begin("Drums");
        type("Kick");
        juce::StringArray second;
        editor.begin("Bass", [&second] (const juce::String& newName) { second.add(newName); });
        check(names == juce::StringArray { "Kick" } && editor.getTextEditor().getText() == "Bass",
              "rename: starting on another track keeps the first one's name");
        type("Sub");
        editor.finish(true);
        check(second == juce::StringArray { "Sub" } && names.size() == 1, "rename: and the second goes to its own track");
    }

    // --- Insert slots on the mixer strip -------------------------------------
    // Each insert gets a row, "+ FX" always comes last, and a chain longer
    // than the strip can show folds into "... N more" instead of squeezing
    // the fader out.
    {
        using Strip = djr::MixerChannelStrip;
        const auto add = Strip::addInsertRow;
        const auto more = Strip::moreInsertsRow;

        check(Strip::insertRowsFor(0) == std::vector<int> { add },
              "inserts: an empty chain shows only + FX");
        check(Strip::insertRowsFor(2) == std::vector<int> { 0, 1, add },
              "inserts: each insert gets a row, in chain order, before + FX");
        check(Strip::insertRowsFor(Strip::maxVisibleInserts) == std::vector<int> { 0, 1, 2, 3, add },
              "inserts: a chain that fits is shown whole");
        check(Strip::insertRowsFor(Strip::maxVisibleInserts + 3) == std::vector<int> { 0, 1, 2, more, add },
              "inserts: a longer chain shows the first three and folds the rest into one row");
        check(Strip::insertRowsFor(-1) == std::vector<int> { add },
              "inserts: a nonsense count is treated as empty");
    }

    // --- Channel EQ -----------------------------------------------------------
    // Three bands after the inserts. Flat or off it must not touch a single
    // sample; turned up, the sound has to do what the curve says it does.
    {
        constexpr double rate = 48000.0;

        const auto sineGainDb = [] (djr::ChannelEq& eq, double hz)
        {
            constexpr int length = 48000;
            juce::AudioBuffer<float> buffer(2, length);

            for (int i = 0; i < length; ++i)
            {
                const auto value = 0.25f * static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * hz * i / rate));
                buffer.setSample(0, i, value);
                buffer.setSample(1, i, value);
            }

            const auto before = buffer.getRMSLevel(0, length / 2, length / 2);

            for (int start = 0; start < length; start += 512)
            {
                juce::AudioBuffer<float> block(buffer.getArrayOfWritePointers(), 2, start, juce::jmin(512, length - start));
                eq.process(block);
            }

            // The second half only: the filters have long settled by then.
            const auto after = buffer.getRMSLevel(0, length / 2, length / 2);
            return juce::Decibels::gainToDecibels(after / before);
        };

        {
            djr::ChannelEq eq;
            eq.prepare(rate);
            check(eq.getSettings().isNeutral() && eq.getSettings().enabled,
                  "eq: a new channel EQ is on and flat");

            juce::AudioBuffer<float> buffer(2, 256);
            juce::Random random(7);

            for (int channel = 0; channel < 2; ++channel)
                for (int i = 0; i < 256; ++i)
                    buffer.setSample(channel, i, random.nextFloat() * 2.0f - 1.0f);

            juce::AudioBuffer<float> original;
            original.makeCopyOf(buffer);
            eq.process(buffer);

            auto identical = true;
            for (int channel = 0; channel < 2; ++channel)
                for (int i = 0; i < 256; ++i)
                    identical = identical && buffer.getSample(channel, i) == original.getSample(channel, i);

            check(identical, "eq: flat, the EQ leaves every sample exactly as it was");

            auto boosted = eq.getSettings();
            boosted.lowDb = 12.0f;
            boosted.enabled = false;
            eq.setSettings(boosted);
            eq.process(buffer);

            identical = true;
            for (int channel = 0; channel < 2; ++channel)
                for (int i = 0; i < 256; ++i)
                    identical = identical && buffer.getSample(channel, i) == original.getSample(channel, i);

            check(identical, "eq: switched off, a boosted EQ still passes the signal untouched");
        }

        djr::ChannelEq::Settings low;
        low.lowDb = 6.0f;
        check(std::abs(djr::ChannelEq::magnitudeDb(low, rate, 30.0) - 6.0f) < 0.5f
                  && std::abs(djr::ChannelEq::magnitudeDb(low, rate, 10000.0)) < 0.2f,
              "eq: the low shelf lifts the bass by its gain and leaves the treble alone");

        djr::ChannelEq::Settings high;
        high.highDb = -6.0f;
        check(std::abs(djr::ChannelEq::magnitudeDb(high, rate, 18000.0) + 6.0f) < 1.0f
                  && std::abs(djr::ChannelEq::magnitudeDb(high, rate, 100.0)) < 0.2f,
              "eq: the high shelf cuts the treble and leaves the bass alone");

        djr::ChannelEq::Settings mid;
        mid.midDb = 9.0f;
        mid.midHz = 2000.0f;
        check(std::abs(djr::ChannelEq::magnitudeDb(mid, rate, 2000.0) - 9.0f) < 0.05f
                  && djr::ChannelEq::magnitudeDb(mid, rate, 100.0) < 1.0f
                  && djr::ChannelEq::magnitudeDb(mid, rate, 18000.0) < 1.5f,
              "eq: the mid bell peaks at its frequency by its gain, and falls away either side");

        {
            djr::ChannelEq eq;
            eq.prepare(rate);
            djr::ChannelEq::Settings settings;
            settings.midDb = 6.0f;
            settings.midHz = 1000.0f;
            eq.setSettings(settings);
            const auto measured = sineGainDb(eq, 1000.0);
            check(std::abs(measured - 6.0f) < 0.2f,
                  "eq: a 1 kHz tone through +6 dB at 1 kHz really comes out 6 dB louder");

            settings.midDb = 0.0f;
            settings.lowDb = -12.0f;
            eq.setSettings(settings);
            const auto lowCut = sineGainDb(eq, 40.0);
            check(lowCut < -10.0f && lowCut > -12.5f,
                  "eq: a change made while running reaches the audio on the next block");
        }

        {
            djr::ChannelEq eq;
            djr::ChannelEq::Settings wild;
            wild.lowDb = 40.0f;
            wild.highDb = -99.0f;
            wild.midHz = 5.0f;
            eq.setSettings(wild);
            const auto stored = eq.getSettings();
            check(stored.lowDb == djr::ChannelEq::maxGainDb && stored.highDb == djr::ChannelEq::minGainDb
                      && stored.midHz == djr::ChannelEq::minMidHz,
                  "eq: out-of-range settings are clamped, not stored as given");
        }

        {
            djr::ChannelEq saved;
            djr::ChannelEq::Settings settings;
            settings.enabled = false;
            settings.lowDb = 3.5f;
            settings.midDb = -4.0f;
            settings.midHz = 2500.0f;
            settings.highDb = 1.5f;
            saved.setSettings(settings);

            djr::ChannelEq restored;
            restored.fromVar(juce::JSON::parse(juce::JSON::toString(saved.toVar())));
            check(restored.getSettings() == settings, "eq: settings survive a save and reload");

            djr::ChannelEq fromOld;
            fromOld.setSettings(settings);
            fromOld.fromVar(juce::var());
            check(fromOld.getSettings() == djr::ChannelEq::Settings {},
                  "eq: a project saved before the EQ existed opens flat and on");
        }

        {
            djr::Project project;
            djr::ProjectTrackState track;
            djr::ChannelEq eq;
            djr::ChannelEq::Settings settings;
            settings.highDb = -3.0f;
            eq.setSettings(settings);
            track.channelEq = eq.toVar();
            project.tracks.add(track);

            djr::Project reopened;
            reopened.fromVar(project.toVar());
            djr::ChannelEq back;
            back.fromVar(reopened.tracks.isEmpty() ? juce::var() : reopened.tracks[0].channelEq);
            check(back.getSettings() == settings, "eq: the project file carries each track's EQ");
        }
    }

    drumsInputFile.deleteFile();

    std::cout << (failures == 0 ? "\nAll engine tests passed\n"
                                : "\n" + std::to_string(failures) + " engine test(s) failed\n");
    return failures == 0 ? 0 : 1;
}
