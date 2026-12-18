#include "AudioEditorProcessor.h"

#include <algorithm>
#include <iterator>
#include <set>

#include "app/UserPreferences.h"

#include "ui/SampleEditorView.h"

namespace djr
{

namespace
{
    /** The editor's own frame. A plugin GUI is handed to the shell as an
        AudioProcessorEditor, so the sample editor needs one wrapped around it;
        it holds no state of its own beyond the view it fills.
    */
    class AudioEditorGui final : public juce::AudioProcessorEditor,
                              private juce::Timer
    {
    public:
        explicit AudioEditorGui(AudioEditorProcessor& owner)
            : juce::AudioProcessorEditor(owner), processor(owner)
        {
            // A function rather than a pointer, for the same reason the panel
            // uses one: what is being edited is replaced rather than mutated,
            // and a pointer taken once would outlive it.
            view.setClipSource([this] { return processor.getEditedClip(); }, "DJR Audio Editor");
            view.setEmptyMessage(TRANS("Press Record, then play: what passes through this insert lands here."));
            // A take, a clear and a load are each a step back, like an edit.
            view.setCaptureCallbacks([this]
                                     {
                                         if (! processor.isCapturing())
                                             processor.pushUndo(TRANS("Record"));

                                         processor.toggleCapture();
                                         view.refresh();
                                     },
                                     [this]
                                     {
                                         processor.stopPlayback();
                                         processor.pushUndo(TRANS("Clear"));
                                         processor.clearCapture();
                                         view.refresh();
                                     });

            view.setCaptureOptionsCallback([this] (int when, bool append, double seconds)
                                           {
                                               processor.setCaptureOptions(static_cast<SampleCapture::Trigger>(when), append);
                                               processor.setCaptureSeconds(seconds);
                                           });

            view.setPlaybackCallbacks([this] (int first, int end, bool loop) { processor.startPlayback(first, end, loop); },
                                      [this] { processor.stopPlayback(); },
                                      [this] { return processor.getPlaybackPosition(); });

            view.setUndoCallbacks([this] { if (processor.undo()) afterUndo(TRANS("Undone: ") + processor.getRedoName()); },
                                  [this] { if (processor.redo()) afterUndo(TRANS("Redone: ") + processor.getUndoName()); },
                                  [this] { return processor.canUndo() && ! processor.isCapturing(); },
                                  [this] { return processor.canRedo() && ! processor.isCapturing(); });

            // What the detectors found survives this window, and the project.
            if (auto saved = processor.getCurrentMarks())
                view.importMarks(*saved);

            processor.setMarksProvider([this] { return view.exportMarks(); });
            processor.setMarksConsumer([this] (const juce::XmlElement& marks) { view.importMarks(marks); });

            // The note edits live in the plugin: closing this window, or
            // saving the project, keeps them.
            view.setNoteSession(processor.getNoteSession());
            view.setNoteTempoSource([this] { return processor.getHostTempo(); });

            view.setBeforeEditCallback([this] (const juce::String& name) { processor.pushUndo(name); });

            // A capture has no file behind it, so an export starts wherever the
            // machine keeps music rather than beside a source that is not there.
            view.setExportContext(&processor.getAudioFormats(),
                                  juce::File::getSpecialLocation(juce::File::userMusicDirectory));
            view.setExportCallback([this] (const juce::File& file, const juce::String& error)
            {
                view.setNotice(file != juce::File() ? TRANS("Exported: ") + file.getFileName()
                                                    : error);
            });

            view.setLoadCallback([this] { chooseFileToLoad(); });

            // An edit rewrites the clip; the plugin copies the result back over
            // the audio the clip was built from, so a later recording appends
            // to what is on screen.
            view.setEditCallback([this] (const juce::String& name)
            {
                // An empty name is applyEdit()'s way of saying the edit had
                // nothing to do - Normalize on audio already at full scale,
                // say. Committing it anyway would copy the untouched region
                // straight back over itself and still mark the capture as
                // needing to be written again, for no actual change.
                if (name.isEmpty())
                    return;

                processor.commitClipEdits();
                refreshFromProcessor();
            });

            if (processor.canSendToPlaylist())
                view.setSendCallback([this] { processor.sendToPlaylist(); });

            if (processor.canSendRegions())
                view.setSendRegionsCallback([this] (bool toSampler) { processor.sendRegions(toSampler); });

            if (processor.canSendNotes())
                view.setNotesCallback([this] (const std::vector<AudioAnalysis::Note>& notes, double rate, const juce::String& name)
                                      { processor.sendNotes(notes, rate, name); });

            view.setDropAtCallback([this] (juce::Point<int> screenPosition)
            {
                processor.dropOnPlaylistAt(screenPosition);
            });
            // What arrives while recording, what goes out otherwise.
            view.setLevelCallback([this] { return processor.takeLevels(processor.isCapturing()); });
            view.setTitleCallback([this] (const juce::String& name) { processor.setEditedName(name); });
            view.setFileDropCallback([this] (const juce::File& file) { loadFile(file); });

            if (processor.getTempoCallback())
                view.setTempoCallback([this] (double bpm) { processor.getTempoCallback()(bpm); });

            addAndMakeVisible(view);
            // The design's size: its toolbar, strip and bars, with room for
            // the waveform between them.
            setSize(1000, 576);
            followTooltipPreference();

            // Ten a second is enough to read a timer by and slow enough that
            // the redraw is free; the clip behind it is rebuilt on its own,
            // slower schedule.
            startTimerHz(10);
            refreshFromProcessor();
        }

        void resized() override
        {
            view.setBounds(getLocalBounds());
        }

    private:
        void chooseFileToLoad()
        {
            fileChooser = std::make_unique<juce::FileChooser>(
                TRANS("Open an audio file"),
                juce::File::getSpecialLocation(juce::File::userMusicDirectory),
                "*.wav;*.aiff;*.aif;*.flac;*.ogg;*.mp3");

            fileChooser->launchAsync(juce::FileBrowserComponent::openMode
                                         | juce::FileBrowserComponent::canSelectFiles,
                [this] (const juce::FileChooser& chooser)
                {
                    const auto file = chooser.getResult();

                    if (file == juce::File())
                        return;

                    loadFile(file);
                });
        }

        void loadFile(const juce::File& file)
        {
            processor.stopPlayback();
            processor.pushUndo(TRANS("Load"));
            const auto error = processor.loadFile(file);
            view.setNotice(error.isEmpty() ? TRANS("Loaded: ") + file.getFileName() : error);
            refreshFromProcessor();
        }

        void timerCallback() override
        {
            followTooltipPreference();
            refreshFromProcessor();
        }

        void afterUndo(const juce::String& message)
        {
            refreshFromProcessor();
            view.refresh();
            view.setNotice(message);
        }

        void refreshFromProcessor()
        {
            view.setCaptureState(processor.isCapturing(),
                                 processor.getCapturedSeconds(),
                                 processor.getDroppedSamples(),
                                 processor.hasReachedCaptureLimit(),
                                 processor.isWaitingForTrigger());

            // Only when the clip behind the view has actually been replaced:
            // repainting a waveform that has not changed is work the message
            // thread is doing instead of the capture's own draining.
            view.setTitle(processor.getEditedName());
            view.setIdleSampleRate(processor.getSampleRate());

            if (const auto version = processor.getCaptureVersion(); version != seenVersion)
            {
                seenVersion = version;
                view.refresh();

                // Follows the capture while it grows, and once more on the
                // rebuild that lands after it stops, so the end of the take is
                // on screen. After that the zoom is the reader's.
                if (processor.isCapturing() || wasCapturing || ! sawClip)
                    view.zoomToWholeSample();

                sawClip = processor.getEditedClip() != nullptr;
            }

            wasCapturing = processor.isCapturing();
        }

        ~AudioEditorGui() override
        {
            processor.storeMarks(view.exportMarks());
            processor.setMarksProvider({});
            processor.setMarksConsumer({});
        }

        AudioEditorProcessor& processor;
        SampleEditorView view;
        /** This window's own: the app's only shows tips in the app's window.
            Made and dropped as the app's tooltip preference says. */
        std::unique_ptr<juce::TooltipWindow> tooltips;

        void followTooltipPreference()
        {
            if (Tooltips::areOn() == (tooltips != nullptr))
                return;

            if (Tooltips::areOn())
            {
                // Not opaque: JUCE makes it so, and its rounded corners would
                // leave the pixels past them unpainted.
                tooltips = std::make_unique<juce::TooltipWindow>(this, 600);
                tooltips->setOpaque(false);
            }
            else
            {
                tooltips = nullptr;
            }
        }
        /** Kept alive while it is on screen; the chooser runs asynchronously. */
        std::unique_ptr<juce::FileChooser> fileChooser;
        int seenVersion = -1;
        bool sawClip = false;
        bool wasCapturing = false;
    };
}

const char* const AudioEditorProcessor::identifier = "djr:builtin:audio-editor";

juce::PluginDescription AudioEditorProcessor::getDescription()
{
    juce::PluginDescription description;
    description.name = "DJR Audio Editor";
    description.descriptiveName = "Sample editor and recorder";
    description.pluginFormatName = "DJR";
    description.category = "Built-in";
    description.manufacturerName = "DJR Studio";
    description.version = "1.0";
    description.fileOrIdentifier = identifier;
    description.isInstrument = false;
    description.numInputChannels = 2;
    description.numOutputChannels = 2;
    // Fixed, because it is written into every project that loads the plugin.
    description.uniqueId = 0x444A5245; // 'DJRE'
    description.deprecatedUid = description.uniqueId;
    return description;
}

bool AudioEditorProcessor::matches(const juce::PluginDescription& description)
{
    return description.fileOrIdentifier == identifier;
}

AudioEditorProcessor::AudioEditorProcessor()
    : juce::AudioPluginInstance(BusesProperties()
                                    .withInput("Input", juce::AudioChannelSet::stereo(), true)
                                    .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    audioFormats.registerBasicFormats();
}

juce::AudioFormatManager& AudioEditorProcessor::getAudioFormats() noexcept
{
    return audioFormats;
}

AudioClip* AudioEditorProcessor::getEditedClip() const noexcept
{
    return capturedClip.get();
}

void AudioEditorProcessor::toggleCapture()
{
    if (capture.isCapturing())
    {
        capture.stop();
        // Drained and rebuilt straight away rather than at the next tick: the
        // last blocks are still in the ring, and a stop that visibly loses the
        // end of the take is the one thing a recorder may not do.
        capture.drain();
        rebuildClip();
        stopTimer();
        return;
    }

    // Replacing: what is on screen goes, as Clear would have it. The view
    // keeps the step before this one for undo.
    if (! captureAppends)
        clearCapture();

    // The audio on screen lives in the clip between takes; a take continues
    // it, so it goes back into the store first.
    if (capturedClip != nullptr && capture.getNumCapturedSamples() == 0)
    {
        int first = 0;
        int length = 0;
        capturedClip->getPlayedRegion(first, length);
        juce::AudioBuffer<float> onScreen;

        if (length > 0 && capturedClip->copySamples(first, length, onScreen))
            capture.adopt(onScreen, length, capturedClip->getClipSampleRate());
    }

    capture.start(captureTrigger);
    editedName = TRANS("Capture");
    // A new take is a new file: overwriting the one the last save wrote would
    // rewrite audio a clip on the timeline may already be playing.
    savedAudioFileName = {};
    startTimer(50);
}

void AudioEditorProcessor::setCaptureOptions(SampleCapture::Trigger trigger, bool appendToExisting) noexcept
{
    captureTrigger = trigger;
    captureAppends = appendToExisting;
}

bool AudioEditorProcessor::isWaitingForTrigger() const noexcept
{
    return capture.isWaiting();
}

void AudioEditorProcessor::setTransport(const Transport* newTransport) noexcept
{
    transport.store(newTransport, std::memory_order_release);
}

double AudioEditorProcessor::getHostTempo() const noexcept
{
    const auto* current = transport.load(std::memory_order_acquire);
    return current != nullptr && current->getTempoBpm() > 0.0 ? current->getTempoBpm() : 120.0;
}

void AudioEditorProcessor::setMarksProvider(std::function<std::unique_ptr<juce::XmlElement>()> provider)
{
    marksProvider = std::move(provider);
}

void AudioEditorProcessor::storeMarks(std::unique_ptr<juce::XmlElement> newMarks)
{
    marks = std::move(newMarks);
    marksFor = capturedClip != nullptr ? capturedClip->getSharedSamples() : nullptr;
}

AudioClip::Marks AudioEditorProcessor::getMarksForFile()
{
    AudioClip::Marks result;

    if (marksProvider != nullptr)
        storeMarks(marksProvider());

    const auto saved = getCurrentMarks();

    if (saved == nullptr || capturedClip == nullptr)
        return result;

    // The file starts where the played region does, not at the clip's first
    // sample, and anything outside it was not written.
    int first = 0;
    int length = 0;
    capturedClip->getPlayedRegion(first, length);
    const auto rate = capturedClip->getClipSampleRate();

    if (rate <= 0.0 || length <= 0)
        return result;

    const auto inFile = [&] (double samples) { return samples >= first && samples < first + length; };

    for (const auto& token : juce::StringArray::fromTokens(saved->getStringAttribute("beats"), " ", {}))
        if (const auto beat = token.getDoubleValue(); inFile(beat))
            result.beatSeconds.push_back((beat - first) / rate);

    for (const auto* child : saved->getChildWithTagNameIterator("Chord"))
    {
        const auto start = child->getDoubleAttribute("start");

        if (inFile(start))
            result.chords.push_back({ (start - first) / rate, child->getDoubleAttribute("length") / rate,
                                      child->getStringAttribute("name") });
    }

    return result;
}

void AudioEditorProcessor::setMarksFromClip(const AudioClip::Marks& clipMarks, double offsetSamples)
{
    if (clipMarks.isEmpty() || capturedClip == nullptr)
        return;

    const auto rate = capturedClip->getClipSampleRate();
    const auto total = static_cast<double>(capturedClip->getNumSourceSamples());

    if (rate <= 0.0 || total <= 0.0)
        return;

    const auto inside = [total] (double samples) { return samples >= 0.0 && samples < total; };
    auto xml = std::make_unique<juce::XmlElement>("Marks");
    juce::StringArray beats;

    for (const auto seconds : clipMarks.beatSeconds)
        if (const auto samples = seconds * rate - offsetSamples; inside(samples))
            beats.add(juce::String(samples, 1));

    if (! beats.isEmpty())
        xml->setAttribute("beats", beats.joinIntoString(" "));

    for (const auto& chord : clipMarks.chords)
    {
        const auto start = chord.startSeconds * rate - offsetSamples;

        if (! inside(start))
            continue;

        auto* child = xml->createNewChildElement("Chord");
        child->setAttribute("start", start);
        child->setAttribute("length", chord.lengthSeconds * rate);
        child->setAttribute("name", chord.name);
    }

    if (xml->getNumAttributes() == 0 && xml->getNumChildElements() == 0)
        return;

    storeMarks(std::make_unique<juce::XmlElement>(*xml));

    // A window that is already open starts out empty for this audio.
    if (marksConsumer != nullptr)
        marksConsumer(*xml);
}

std::unique_ptr<juce::XmlElement> AudioEditorProcessor::getCurrentMarks() const
{
    if (marks == nullptr || capturedClip == nullptr)
        return nullptr;

    const std::weak_ptr<const juce::AudioBuffer<float>> now = capturedClip->getSharedSamples();

    if (marksFor.owner_before(now) || now.owner_before(marksFor))
        return nullptr;

    return std::make_unique<juce::XmlElement>(*marks);
}

void AudioEditorProcessor::clearCapture()
{
    capture.clear();
    capturedClip.reset();
    editedName = {};
    savedAudioFileName = {};
    audioNeedsWriting = false;
    ++captureVersion;
    stopTimer();
}

bool AudioEditorProcessor::isCapturing() const noexcept
{
    return capture.isCapturing();
}

double AudioEditorProcessor::getCapturedSeconds() const noexcept
{
    return capture.getCapturedSeconds();
}

int AudioEditorProcessor::getDroppedSamples() const noexcept
{
    return capture.getDroppedSamples();
}

bool AudioEditorProcessor::hasReachedCaptureLimit() const noexcept
{
    return capture.hasReachedLimit();
}

int AudioEditorProcessor::getCaptureVersion() const noexcept
{
    return captureVersion;
}

int AudioEditorProcessor::getRebuildIntervalMs() const noexcept
{
    return capture.getCapturedSeconds() < 10.0 ? 250 : 1000;
}

void AudioEditorProcessor::rebuildClip()
{
    const auto name = editedName.isNotEmpty() ? editedName : TRANS("Capture");

    // While a take grows the store keeps growing too, so the clip is a copy of
    // it so far. Once it has stopped the audio moves over instead: two copies
    // of a four-minute file is 80 MB more than this editor needs.
    if (capture.isCapturing())
    {
        installClip(AudioClip::createFromBuffer(name, capture.getAudio(), capture.getNumCapturedSamples(),
                                                capture.getSampleRate()));
        return;
    }

    const auto rate = capture.getSampleRate();
    installClip(AudioClip::createFromSharedBuffer(name,
                                                  std::make_shared<const juce::AudioBuffer<float>>(capture.releaseAudio()),
                                                  rate));
}

void AudioEditorProcessor::installClip(std::unique_ptr<AudioClip> clip)
{
    capturedClip = std::move(clip);

    // Other audio now - a take, a load, an undo past the edits: the notes
    // read from the old audio say nothing about it.
    if (noteSession->isActive() && (capturedClip == nullptr || ! noteSession->belongsTo(capturedClip->getSharedSamples())))
        noteSession->clear();

    lastRebuildMs = juce::Time::getMillisecondCounter();
    audioNeedsWriting = true;
    ++captureVersion;
}

void AudioEditorProcessor::timerCallback()
{
    const auto arrived = capture.drain();

    // The capture can stop itself at the limit; the timer has to stop with it,
    // or it keeps draining a ring nothing is filling.
    if (! capture.isCapturing())
    {
        if (arrived > 0 || capturedClip == nullptr)
            rebuildClip();

        stopTimer();
        return;
    }

    if (arrived <= 0)
        return;

    if (juce::Time::getMillisecondCounter() - lastRebuildMs >= static_cast<juce::uint32>(getRebuildIntervalMs()))
        rebuildClip();
}

void AudioEditorProcessor::fillInPluginDescription(juce::PluginDescription& description) const
{
    description = getDescription();
}

const juce::String AudioEditorProcessor::getName() const
{
    return "DJR Audio Editor";
}

void AudioEditorProcessor::prepareToPlay(double sampleRate, int)
{
    hostSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;

    // Sizing the ring allocates, which is why it happens here rather than in
    // processBlock. Nothing else is touched: this runs on the host's audio
    // side, and the captured audio and the clip built from it belong to the
    // message thread alone.
    capture.prepareRing(sampleRate, 2);
}

void AudioEditorProcessor::releaseResources()
{
    capture.stop();
}

void AudioEditorProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    // Straight through. An insert that is only watching has no business
    // changing what it watches, and the channels past the ones we declared are
    // the host's, not ours - so nothing is cleared either.
    const auto* host = transport.load(std::memory_order_acquire);
    capture.captureBlock(buffer, host != nullptr && host->isPlaying());
    notePeaks(buffer, peakLeft[0], peakRight[0]);

    // Added after the capture has had its look, so a take never records the
    // editor's own playback of the last one.
    renderPlayback(buffer);
    notePeaks(buffer, peakLeft[1], peakRight[1]);
}

void AudioEditorProcessor::notePeaks(const juce::AudioBuffer<float>& buffer, std::atomic<float>& left,
                                     std::atomic<float>& right) noexcept
{
    const auto channels = buffer.getNumChannels();

    if (channels <= 0)
        return;

    const auto l = buffer.getMagnitude(0, 0, buffer.getNumSamples());
    const auto r = channels > 1 ? buffer.getMagnitude(1, 0, buffer.getNumSamples()) : l;

    // The loudest since the editor last looked, so a short peak between two
    // of its reads still shows.
    if (l > left.load(std::memory_order_relaxed))
        left.store(l, std::memory_order_relaxed);

    if (r > right.load(std::memory_order_relaxed))
        right.store(r, std::memory_order_relaxed);
}

std::pair<float, float> AudioEditorProcessor::takeLevels(bool input) noexcept
{
    const auto index = input ? 0 : 1;
    return { peakLeft[index].exchange(0.0f), peakRight[index].exchange(0.0f) };
}

void AudioEditorProcessor::setEditedName(const juce::String& name)
{
    // Kept in the plugin's state, so it is saved with the project.
    editedName = name.trim();
}

void AudioEditorProcessor::renderPlayback(juce::AudioBuffer<float>& buffer)
{
    const juce::SpinLock::ScopedTryLockType lock(playLock);

    if (! lock.isLocked() || ! playActive || playAudio == nullptr)
        return;

    const auto& audio = *playAudio;
    const auto sourceChannels = audio.getNumChannels();
    const auto outChannels = juce::jmin(2, buffer.getNumChannels());
    const auto last = juce::jmin(playEnd, audio.getNumSamples()) - 1;

    if (sourceChannels <= 0 || last <= playFirst)
    {
        playActive = false;
        shownPlayPosition.store(-1.0);
        return;
    }

    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        if (playPosition >= playEnd)
        {
            if (! playLoop)
            {
                playActive = false;
                shownPlayPosition.store(-1.0);
                return;
            }

            playPosition = playFirst + std::fmod(playPosition - playEnd, static_cast<double>(playEnd - playFirst));
        }

        const auto index = static_cast<int>(playPosition);
        const auto fraction = static_cast<float>(playPosition - index);
        const auto next = juce::jmin(index + 1, last);

        for (int channel = 0; channel < outChannels; ++channel)
        {
            const auto* source = audio.getReadPointer(juce::jmin(channel, sourceChannels - 1));
            const auto value = source[index] + (source[next] - source[index]) * fraction;
            buffer.addSample(channel, i, value);
        }

        playPosition += playStep;
    }

    shownPlayPosition.store(playPosition);
}

void AudioEditorProcessor::startPlayback(int firstSample, int endSample, bool loop)
{
    auto audio = capturedClip != nullptr ? capturedClip->getSharedSamples() : nullptr;

    if (audio == nullptr)
        return;

    firstSample = juce::jlimit(0, audio->getNumSamples(), firstSample);
    endSample = juce::jlimit(firstSample, audio->getNumSamples(), endSample);

    if (endSample - firstSample < 2)
        return;

    // The old buffer is let go of here, on this thread, once the audio thread
    // can no longer be looking at it.
    std::shared_ptr<const juce::AudioBuffer<float>> previous;

    {
        const juce::SpinLock::ScopedLockType lock(playLock);
        previous = std::move(playAudio);
        playAudio = std::move(audio);
        playFirst = firstSample;
        playEnd = endSample;
        playPosition = firstSample;
        playStep = capturedClip->getClipSampleRate() / hostSampleRate;
        playLoop = loop;
        playActive = true;
    }

    shownPlayPosition.store(firstSample);
}

void AudioEditorProcessor::stopPlayback()
{
    std::shared_ptr<const juce::AudioBuffer<float>> previous;

    {
        const juce::SpinLock::ScopedLockType lock(playLock);
        previous = std::move(playAudio);
        playActive = false;
    }

    shownPlayPosition.store(-1.0);
}

bool AudioEditorProcessor::isPlayingBack() const noexcept
{
    return shownPlayPosition.load() >= 0.0;
}

double AudioEditorProcessor::getPlaybackPosition() const noexcept
{
    return shownPlayPosition.load();
}

size_t AudioEditorProcessor::UndoStep::bytes() const noexcept
{
    return audio != nullptr ? static_cast<size_t>(audio->getNumChannels()) * static_cast<size_t>(audio->getNumSamples()) * sizeof(float)
                            : 0u;
}

AudioEditorProcessor::UndoStep AudioEditorProcessor::currentStep(const juce::String& name) const
{
    UndoStep step;
    step.name = name;
    step.editedName = editedName;

    if (capturedClip != nullptr)
    {
        int first = 0;
        int length = 0;
        capturedClip->getPlayedRegion(first, length);
        step.sampleRate = capturedClip->getClipSampleRate();

        // The clip's own buffer when it plays all of it, which is the usual
        // case: a clip's buffer is never written to, so sharing it is safe and
        // costs nothing until an edit replaces it.
        auto shared = capturedClip->getSharedSamples();

        if (shared != nullptr && first == 0 && length == shared->getNumSamples())
        {
            step.audio = std::move(shared);
        }
        else
        {
            juce::AudioBuffer<float> audio;

            if (length > 0 && capturedClip->copySamples(first, length, audio))
                step.audio = std::make_shared<const juce::AudioBuffer<float>>(std::move(audio));
        }
    }

    return step;
}

void AudioEditorProcessor::compact(UndoStep& below, const UndoStep& above)
{
    if (above.audio == nullptr || above.partial)
        return;

    if (below.audio != nullptr && ! below.partial && below.audio != above.audio
        && below.audio->getNumChannels() == above.audio->getNumChannels()
        && juce::approximatelyEqual(below.sampleRate, above.sampleRate))
    {
        const auto& older = *below.audio;
        const auto& newer = *above.audio;
        const auto channels = older.getNumChannels();
        const auto shorter = juce::jmin(older.getNumSamples(), newer.getNumSamples());

        // Per channel, the shortest run counts: a sample is shared only
        // when every channel has it.
        int start = shorter;

        for (int channel = 0; channel < channels; ++channel)
        {
            const auto* a = older.getReadPointer(channel);
            const auto* b = newer.getReadPointer(channel);
            start = juce::jmin(start, static_cast<int>(std::mismatch(a, a + start, b).first - a));
        }

        int end = shorter - start;

        for (int channel = 0; channel < channels; ++channel)
        {
            const std::reverse_iterator<const float*> a(older.getReadPointer(channel) + older.getNumSamples());
            const std::reverse_iterator<const float*> b(newer.getReadPointer(channel) + newer.getNumSamples());
            end = juce::jmin(end, static_cast<int>(std::mismatch(a, a + end, b).first - a));
        }

        const auto changed = older.getNumSamples() - start - end;

        // Worth it only when something is shared; a step that changed
        // everything stays whole.
        if (start + end > 0)
        {
            auto part = std::make_shared<juce::AudioBuffer<float>>(channels, changed);

            for (int channel = 0; channel < channels; ++channel)
                if (changed > 0)
                    part->copyFrom(channel, 0, older, channel, start, changed);

            below.audio = std::move(part);
            below.partial = true;
            below.keptStart = start;
            below.keptEnd = end;
            below.baseLength = newer.getNumSamples();
        }
    }
}

void AudioEditorProcessor::pushStep(std::vector<UndoStep>& stack, UndoStep step)
{
    // The step under the new one is only ever brought back right after the
    // new one has been - so the new one's audio is exactly what it will be
    // rebuilt from, and all it needs to keep is what differs.
    if (! stack.empty())
        compact(stack.back(), step);

    stack.push_back(std::move(step));
}

std::shared_ptr<const juce::AudioBuffer<float>> AudioEditorProcessor::wholeAudio(const UndoStep& step, const UndoStep& above)
{
    if (! step.partial)
        return step.audio;

    if (step.audio == nullptr || above.audio == nullptr || above.partial
        || above.audio->getNumSamples() != step.baseLength
        || above.audio->getNumChannels() != step.audio->getNumChannels())
        return nullptr;

    const auto& base = *above.audio;
    const auto& part = *step.audio;
    const auto channels = part.getNumChannels();
    const auto changed = part.getNumSamples();
    auto whole = std::make_shared<juce::AudioBuffer<float>>(channels, step.keptStart + changed + step.keptEnd);

    for (int channel = 0; channel < channels; ++channel)
    {
        whole->copyFrom(channel, 0, base, channel, 0, step.keptStart);

        if (changed > 0)
            whole->copyFrom(channel, step.keptStart, part, channel, 0, changed);

        whole->copyFrom(channel, step.keptStart + changed, base, channel, base.getNumSamples() - step.keptEnd, step.keptEnd);
    }

    return whole;
}

void AudioEditorProcessor::restoreStep(const UndoStep& step)
{
    stopPlayback();

    if (step.audio == nullptr)
    {
        clearCapture();
        return;
    }

    editedName = step.editedName;
    // Straight into a clip, sharing the step's buffer: the store is only for
    // a take, which fills it again when it starts.
    capture.clear();
    // A new file for it, as for a new take: one on the timeline may still be
    // playing the file the last save wrote.
    savedAudioFileName = {};
    stopTimer();
    installClip(AudioClip::createFromSharedBuffer(editedName.isNotEmpty() ? editedName : TRANS("Capture"),
                                                  step.audio, step.sampleRate));
}

void AudioEditorProcessor::pushUndo(const juce::String& name)
{
    pushStep(undoSteps, currentStep(name));
    redoSteps.clear();

    // Within the budget, oldest first - but the step just taken always stays.
    // The oldest is a difference from the one above it, which does not need it.
    size_t total = 0;

    for (const auto& step : undoSteps)
        total += step.bytes();

    while (undoSteps.size() > 1 && total > maxUndoBytes)
    {
        total -= undoSteps.front().bytes();
        undoSteps.erase(undoSteps.begin());
    }
}

juce::String AudioEditorProcessor::getUndoName() const
{
    return undoSteps.empty() ? juce::String() : undoSteps.back().name;
}

juce::String AudioEditorProcessor::getRedoName() const
{
    return redoSteps.empty() ? juce::String() : redoSteps.back().name;
}

bool AudioEditorProcessor::stepAcross(std::vector<UndoStep>& from, std::vector<UndoStep>& to)
{
    if (from.empty() || capture.isCapturing())
        return false;

    auto now = currentStep(from.back().name);
    auto step = from.back();

    // A partial step is the difference from the audio as it is now.
    if (step.partial)
    {
        auto whole = wholeAudio(step, now);

        if (whole == nullptr)
        {
            // Not the audio it was taken against, which should not happen:
            // refused rather than rebuilt into something that never existed.
            jassertfalse;
            return false;
        }

        step.audio = std::move(whole);
        step.partial = false;
    }

    from.pop_back();
    pushStep(to, std::move(now));
    restoreStep(step);
    return true;
}

bool AudioEditorProcessor::undo()
{
    return stepAcross(undoSteps, redoSteps);
}

bool AudioEditorProcessor::redo()
{
    return stepAcross(redoSteps, undoSteps);
}

size_t AudioEditorProcessor::getHeldAudioBytes() const
{
    std::set<const void*> counted;
    size_t total = 0;

    auto add = [&] (const juce::AudioBuffer<float>* buffer)
    {
        if (buffer != nullptr && counted.insert(buffer).second)
            total += static_cast<size_t>(buffer->getNumChannels()) * static_cast<size_t>(buffer->getNumSamples()) * sizeof(float);
    };

    if (capturedClip != nullptr)
        add(capturedClip->getSharedSamples().get());

    add(&capture.getAudio());

    for (const auto* stack : { &undoSteps, &redoSteps })
        for (const auto& step : *stack)
            add(step.audio.get());

    return total;
}

double AudioEditorProcessor::getTailLengthSeconds() const
{
    return 0.0;
}

bool AudioEditorProcessor::acceptsMidi() const
{
    return false;
}

bool AudioEditorProcessor::producesMidi() const
{
    return false;
}

juce::AudioProcessorEditor* AudioEditorProcessor::createEditor()
{
    return new AudioEditorGui(*this);
}

bool AudioEditorProcessor::hasEditor() const
{
    return true;
}

int AudioEditorProcessor::getNumPrograms()
{
    return 1;
}

int AudioEditorProcessor::getCurrentProgram()
{
    return 0;
}

void AudioEditorProcessor::setCurrentProgram(int)
{
}

const juce::String AudioEditorProcessor::getProgramName(int)
{
    return {};
}

void AudioEditorProcessor::changeProgramName(int, const juce::String&)
{
}

juce::String AudioEditorProcessor::getEditedName() const
{
    return editedName;
}

void AudioEditorProcessor::setWorkingFolder(const juce::File& folder)
{
    workingFolder = folder;
}

juce::File AudioEditorProcessor::getWorkingFolder() const
{
    // The project's Samples folder when the host has said where that is. A
    // plugin with no host to ask still has to put a file somewhere, and the
    // music folder is the one place every machine has.
    if (workingFolder != juce::File() && workingFolder.createDirectory())
        return workingFolder;

    return juce::File::getSpecialLocation(juce::File::userMusicDirectory);
}

juce::String AudioEditorProcessor::loadFile(const juce::File& file)
{
    if (! file.existsAsFile())
        return TRANS("File not found: ") + file.getFileName();

    std::unique_ptr<juce::AudioFormatReader> reader(audioFormats.createReaderFor(file));

    if (reader == nullptr)
        return TRANS("Unsupported format: ") + file.getFileName();

    if (reader->lengthInSamples <= 0)
        return TRANS("Empty file: ") + file.getFileName();

    // Read at the file's own rate and length: what is loaded is the file, and
    // resampling it here would edit something the file never contained.
    const auto numChannels = juce::jlimit(1, 2, static_cast<int>(reader->numChannels));
    const auto numSamples = static_cast<int>(juce::jmin(reader->lengthInSamples,
                                                        static_cast<juce::int64>(std::numeric_limits<int>::max())));

    juce::AudioBuffer<float> loaded(numChannels, numSamples);

    if (! reader->read(&loaded, 0, numSamples, 0, true, true))
        return TRANS("Could not read ") + file.getFileName();

    adoptAudio(loaded, numSamples, reader->sampleRate, file.getFileNameWithoutExtension());
    return {};
}

void AudioEditorProcessor::adoptAudio(const juce::AudioBuffer<float>& source,
                                      int numSamples,
                                      double sourceSampleRate,
                                      const juce::String& name)
{
    stopTimer();
    capture.adopt(source, numSamples, sourceSampleRate);
    editedName = name;
    // The file's own name goes with it: a save writes a new file rather than
    // overwriting the capture a previous edit left behind.
    savedAudioFileName = {};
    rebuildClip();
}

void AudioEditorProcessor::commitClipEdits()
{
    // The clip is the one copy of the audio between takes - a take puts it
    // back in the store when it starts - so there is nothing to copy back.
    // Only a store that somehow still holds audio is let go of: it would be
    // the version from before the edit.
    if (capturedClip == nullptr || capture.isCapturing())
        return;

    if (capture.getNumCapturedSamples() > 0)
        capture.releaseAudio();

    // The step this edit made is undone from the audio as it is now, so it can
    // shrink to what the edit changed straight away, rather than holding the
    // whole of the audio from before until the next edit comes along.
    if (! undoSteps.empty())
        compact(undoSteps.back(), currentStep({}));

    audioNeedsWriting = true;
}

void AudioEditorProcessor::setSendToPlaylistCallback(std::function<void(const juce::File&, const juce::String&)> callback)
{
    sendToPlaylistCallback = std::move(callback);
}

bool AudioEditorProcessor::canSendToPlaylist() const noexcept
{
    return sendToPlaylistCallback != nullptr;
}

juce::String AudioEditorProcessor::writeEditedAudioTo(const juce::File& file)
{
    // Written from the clip rather than from the capture buffer: the clip is
    // what the edits changed and what the window is showing, and a file that
    // does not match the picture it came from is one nobody can reason about.
    auto* clip = capturedClip.get();

    if (clip == nullptr)
        return TRANS("There is nothing to write yet.");

    juce::String error;
    const auto written = clip->exportPlayedRegion(file, audioFormats, error);

    if (written == juce::File())
        return error.isNotEmpty() ? error : TRANS("Writing the audio failed.");

    return {};
}

void AudioEditorProcessor::setSendRegionsCallback(std::function<void(const std::vector<RegionFile>&, bool, const juce::String&)> callback)
{
    sendRegionsCallback = std::move(callback);
}

void AudioEditorProcessor::sendRegions(bool toSampler)
{
    if (sendRegionsCallback == nullptr)
        return;

    if (capturedClip == nullptr || capture.isCapturing())
    {
        sendRegionsCallback({}, toSampler, TRANS("There is nothing to send yet."));
        return;
    }

    // Asked of the window, which is where the regions live.
    if (marksProvider != nullptr)
        storeMarks(marksProvider());

    const auto saved = getCurrentMarks();
    const auto rate = capturedClip->getClipSampleRate();
    std::vector<RegionFile> files;
    juce::String error;

    if (saved != nullptr && rate > 0.0)
    {
        const auto base = editedName.isNotEmpty() ? juce::File::createLegalFileName(editedName) : juce::String("capture");
        auto firstStart = -1.0;
        auto number = 0;

        for (const auto* child : saved->getChildWithTagNameIterator("Region"))
        {
            const auto start = juce::roundToInt(child->getDoubleAttribute("start"));
            const auto length = juce::roundToInt(child->getDoubleAttribute("end")) - start;
            juce::AudioBuffer<float> piece;

            if (length <= 0 || ! capturedClip->copySamples(start, length, piece))
                continue;

            if (firstStart < 0.0)
                firstStart = start;

            const auto name = child->getStringAttribute("name").isNotEmpty() ? child->getStringAttribute("name")
                                                                             : "Region " + juce::String(++number);
            const auto file = getWorkingFolder().getChildFile(base + " - " + juce::File::createLegalFileName(name) + ".wav")
                                  .getNonexistentSibling();
            error = SampleTools::writeAudioFile(piece, rate, file, audioFormats, 24);

            if (error.isNotEmpty())
                break;

            files.push_back({ file, (start - firstStart) / rate, name });
        }
    }

    if (error.isEmpty() && files.empty())
        error = TRANS("Mark some regions first: select a stretch and press M, or use Slice.");

    sendRegionsCallback(error.isEmpty() ? files : std::vector<RegionFile>(), toSampler, error);
}

void AudioEditorProcessor::sendToPlaylist()
{
    if (sendToPlaylistCallback == nullptr)
        return;

    if (capturedClip == nullptr)
    {
        sendToPlaylistCallback({}, TRANS("There is nothing to send yet."));
        return;
    }

    const auto base = editedName.isNotEmpty() ? juce::File::createLegalFileName(editedName)
                                              : juce::String("capture");

    // A new file each time rather than one that is overwritten: a clip already
    // on the timeline plays from its file, and rewriting that under it would
    // change a take the user did not touch.
    const auto file = getWorkingFolder().getChildFile(base + ".wav").getNonexistentSibling();
    const auto error = writeEditedAudioTo(file);

    sendToPlaylistCallback(error.isEmpty() ? file : juce::File(), error);
}

juce::File AudioEditorProcessor::writeToNewFile()
{
    if (capturedClip == nullptr)
        return {};

    const auto base = editedName.isNotEmpty() ? juce::File::createLegalFileName(editedName)
                                              : juce::String("capture");
    const auto file = getWorkingFolder().getChildFile(base + ".wav").getNonexistentSibling();

    return writeEditedAudioTo(file).isEmpty() ? file : juce::File();
}

void AudioEditorProcessor::setDropAtCallback(std::function<void(juce::Point<int>, const std::function<juce::File()>&)> callback)
{
    dropAtCallback = std::move(callback);
}

void AudioEditorProcessor::dropOnPlaylistAt(juce::Point<int> screenPosition)
{
    if (dropAtCallback == nullptr)
        return;

    dropAtCallback(screenPosition, [this] { return writeToNewFile(); });
}

bool AudioEditorProcessor::hasEditableNotes() const
{
    return capturedClip != nullptr && noteSession->belongsTo(capturedClip->getSharedSamples()) && noteSession->hasEdits();
}

void AudioEditorProcessor::applyNoteEdits()
{
    noteSession->clear();
    noteOriginalWritten.reset();
}

void AudioEditorProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    juce::XmlElement state("DJRAudioEditor");
    state.setAttribute("noteKeep", NoteSession::choiceToId(noteSession->keepChoice));

    // The audio itself goes beside the project rather than into it: two
    // minutes of stereo is 42 MB, and base64 inside a project file would make
    // reopening it slow in a way nobody could explain from the outside.
    if (capturedClip != nullptr)
    {
        if (savedAudioFileName.isEmpty())
            savedAudioFileName = "editor-" + juce::Uuid().toDashedString().substring(0, 8) + ".wav";

        const auto file = getWorkingFolder().getChildFile(savedAudioFileName);

        // Rewritten only when it would say something different, or when the
        // file it used to say it with has gone.
        const auto written = audioNeedsWriting || ! file.existsAsFile()
                                 ? writeEditedAudioTo(file).isEmpty()
                                 : true;

        if (written)
        {
            audioNeedsWriting = false;
            state.setAttribute("audioFile", savedAudioFileName);
            state.setAttribute("audioPath", file.getFullPathName());
            state.setAttribute("name", editedName);
        }
    }

    // Note edits kept editable: the audio as it was sung goes beside the
    // project too, as FLAC - half the size, every sample kept - and only when
    // it is not there already.
    if (state.hasAttribute("audioFile") && hasEditableNotes())
    {
        if (noteOriginalFileName.isEmpty())
            noteOriginalFileName = savedAudioFileName.upToLastOccurrenceOf(".", false, false) + "-sung.flac";

        const auto file = getWorkingFolder().getChildFile(noteOriginalFileName);
        auto written = noteOriginalWritten.lock() == noteSession->original && file.existsAsFile();

        if (! written)
        {
            written = SampleTools::writeAudioFile(*noteSession->original, noteSession->sampleRate, file, audioFormats, 24).isEmpty();

            if (written)
                noteOriginalWritten = noteSession->original;
        }

        if (written)
        {
            auto session = noteSession->toXml();
            session->setAttribute("audioFile", noteOriginalFileName);
            session->setAttribute("audioPath", file.getFullPathName());
            state.addChildElement(session.release());
        }
    }

    if (marksProvider != nullptr)
        storeMarks(marksProvider());

    if (auto current = getCurrentMarks())
        state.addChildElement(current.release());

    copyXmlToBinary(state, destination);
}

void AudioEditorProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    auto state = getXmlFromBinary(data, sizeInBytes);

    if (state == nullptr || ! state->hasTagName("DJRAudioEditor"))
        return;

    noteSession->keepChoice = NoteSession::choiceFromId(state->getStringAttribute("noteKeep"));
    const auto name = state->getStringAttribute("audioFile");

    if (name.isEmpty())
        return;

    // The folder first, the recorded path second: a project moved to another
    // machine keeps its Samples folder and loses its absolute paths.
    auto file = getWorkingFolder().getChildFile(name);

    if (! file.existsAsFile())
        file = juce::File(state->getStringAttribute("audioPath"));

    if (! file.existsAsFile())
        return;

    if (loadFile(file).isEmpty())
    {
        // It came out of that file, so writing it back on the next save would
        // only be copying it onto itself.
        savedAudioFileName = name;
        audioNeedsWriting = false;
        editedName = state->getStringAttribute("name").isNotEmpty()
                         ? state->getStringAttribute("name")
                         : file.getFileNameWithoutExtension();

        if (const auto* saved = state->getChildByName("Marks"))
        {
            storeMarks(std::make_unique<juce::XmlElement>(*saved));

            if (marksConsumer != nullptr)
                marksConsumer(*saved);
        }

        if (const auto* saved = state->getChildByName("NoteSession"))
            restoreNoteSession(*saved);
    }
}

void AudioEditorProcessor::restoreNoteSession(const juce::XmlElement& saved)
{
    const auto name = saved.getStringAttribute("audioFile");
    auto file = getWorkingFolder().getChildFile(name);

    if (name.isEmpty() || ! file.existsAsFile())
        file = juce::File(saved.getStringAttribute("audioPath"));

    std::unique_ptr<juce::AudioFormatReader> reader(file.existsAsFile() ? audioFormats.createReaderFor(file) : nullptr);
    const auto clipAudio = capturedClip != nullptr ? capturedClip->getSharedSamples() : nullptr;

    // Only onto the same shape of audio it was edited into: anything else and
    // the notes' places would point at the wrong samples.
    if (reader == nullptr || clipAudio == nullptr || reader->lengthInSamples != clipAudio->getNumSamples()
        || static_cast<int>(reader->numChannels) != clipAudio->getNumChannels())
        return;

    auto audio = std::make_shared<juce::AudioBuffer<float>>(clipAudio->getNumChannels(), clipAudio->getNumSamples());

    if (! reader->read(audio.get(), 0, audio->getNumSamples(), 0, true, true))
        return;

    noteSession->clear();
    noteSession->restoreFromXml(saved);

    if (! noteSession->hasSavedEdits() || noteSession->firstSample + noteSession->numSamples > audio->getNumSamples())
    {
        noteSession->clear();
        return;
    }

    noteSession->original = audio;
    noteSession->sampleRate = reader->sampleRate;
    noteSession->rendered = clipAudio;
    noteOriginalFileName = file.getFileName();
    noteOriginalWritten = noteSession->original;
}

} // namespace djr
