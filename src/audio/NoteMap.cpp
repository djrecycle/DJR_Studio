#include "NoteMap.h"

#include <juce_events/juce_events.h>

namespace djr
{

juce::String NoteDetections::getName(NoteDetection detection)
{
    switch (detection)
    {
        case NoteDetection::melodic:           return TRANS("Melodic");
        case NoteDetection::percussivePitched: return TRANS("Percussive pitched");
        case NoteDetection::percussive:        return TRANS("Percussive");
        case NoteDetection::universal:         return TRANS("Universal");
    }

    return {};
}

juce::String NoteDetections::toId(NoteDetection detection)
{
    switch (detection)
    {
        case NoteDetection::melodic:           return "melodic";
        case NoteDetection::percussivePitched: return "percussivePitched";
        case NoteDetection::percussive:        return "percussive";
        case NoteDetection::universal:         return "universal";
    }

    return {};
}

NoteDetection NoteDetections::fromId(const juce::String& id, NoteDetection fallback)
{
    for (const auto detection : { NoteDetection::melodic, NoteDetection::percussivePitched,
                                  NoteDetection::percussive, NoteDetection::universal })
        if (toId(detection) == id)
            return detection;

    return fallback;
}

bool NoteDetections::isAvailable(NoteDetection detection)
{
    return detection == NoteDetection::melodic || detection == NoteDetection::percussive;
}

int NoteMap::noteAt(double sample) const
{
    for (size_t i = 0; i < notes.size(); ++i)
        if (sample >= notes[i].start && sample < notes[i].end())
            return static_cast<int>(i);

    return -1;
}

namespace
{
    /** The hits of a drum part: each from where it strikes until it has died
        away, or the next one strikes. */
    void findHits(NoteMap& map, const juce::AudioBuffer<float>& audio)
    {
        const auto& track = map.track;
        const auto frames = track.size();

        if (frames <= 0 || track.loudest <= 1.0e-5f)
            return;

        auto onsets = AudioAnalysis::detectSlices(audio, audio.getNumSamples(), map.sampleRate, 0.5);
        const auto frameOf = [&] (double sample)
        {
            return juce::jlimit(0, frames, juce::roundToInt((sample - track.firstFrameSamples) / track.frameSamples));
        };

        // The slicer leaves the start out, as a slice always begins there;
        // a hit on the very first sample is still a hit.
        if (onsets.empty() || frameOf(onsets.front()) > 0)
        {
            auto opening = 0.0f;

            for (int f = 0; f < juce::jmin(frames, 5); ++f)
                opening = juce::jmax(opening, track.level[static_cast<size_t>(f)]);

            if (opening > 0.1f * track.loudest)
                onsets.insert(onsets.begin(), 0.0);
        }

        for (size_t i = 0; i < onsets.size(); ++i)
        {
            const auto from = frameOf(onsets[i]);
            const auto to = i + 1 < onsets.size() ? frameOf(onsets[i + 1]) : frames;

            if (to - from < 3)
                continue;

            auto peak = 0.0f;
            auto peakFrame = from;

            for (int f = from; f < juce::jmin(to, from + 10); ++f)
            {
                if (track.level[static_cast<size_t>(f)] > peak)
                {
                    peak = track.level[static_cast<size_t>(f)];
                    peakFrame = f;
                }
            }

            // Its tail ends where it first falls to a tenth of its peak, 20 dB:
            // a hit followed by silence should not run on to the next one. The
            // first fall, not the last frame above it - a frame listens ahead,
            // and the frames just before the next hit already hear it.
            auto last = to;

            for (int f = peakFrame; f < to; ++f)
            {
                if (track.level[static_cast<size_t>(f)] < 0.1f * peak)
                {
                    last = f;
                    break;
                }
            }

            NoteMap::Note note;
            note.firstFrame = from;
            note.numFrames = juce::jmax(3, last - from);
            note.start = map.timeOfFrame(from);
            note.length = note.numFrames * track.frameSamples;
            note.pitch = -1.0f;
            note.level = juce::jlimit(0.0f, 1.0f, peak / track.loudest);
            map.notes.push_back(note);
        }
    }
}

std::unique_ptr<NoteMap> analyseNotes(const juce::AudioBuffer<float>& audio, int first, int length, double sampleRate,
                                      NoteDetection detection, const AudioAnalysis::Progress& progress)
{
    first = juce::jlimit(0, audio.getNumSamples(), first);
    length = juce::jlimit(0, audio.getNumSamples() - first, length);

    if (sampleRate <= 0.0 || length <= 0 || audio.getNumChannels() <= 0)
        return nullptr;

    // The part to read, as a buffer of its own that points into the audio
    // rather than copying it: a song is tens of megabytes.
    std::vector<float*> channels;

    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        channels.push_back(const_cast<float*>(audio.getReadPointer(channel, first)));

    const juce::AudioBuffer<float> part(channels.data(), static_cast<int>(channels.size()), length);

    auto map = std::make_unique<NoteMap>();
    map->detection = detection;
    map->sampleRate = sampleRate;
    map->firstSample = first;
    map->numSamples = length;

    const auto melodic = detection != NoteDetection::percussive;
    // Following the pitch is nearly all the work; the key is a little more.
    const auto share = melodic ? 0.92 : 0.5;
    map->track = AudioAnalysis::trackPitch(part, length, sampleRate,
                                           [&] (double done) { return ! progress || progress(done * share); }, melodic);

    if (map->track.size() == 0)
        return nullptr;

    if (melodic)
    {
        for (const auto& span : AudioAnalysis::segmentNotes(map->track))
        {
            NoteMap::Note note;
            note.firstFrame = span.firstFrame;
            note.numFrames = span.numFrames;
            note.start = map->timeOfFrame(span.firstFrame);
            note.length = span.numFrames * map->track.frameSamples;
            note.pitch = span.pitch;
            note.level = juce::jlimit(0.0f, 1.0f, span.peakLevel / map->track.loudest);
            map->notes.push_back(note);
        }

        if (progress && ! progress(share))
            return nullptr;

        map->key = AudioAnalysis::detectKey(part, length, sampleRate);
    }
    else
    {
        findHits(*map, part);
    }

    if (progress && ! progress(1.0))
        return nullptr;

    return map;
}

//==============================================================================
NoteAnalysisJob::NoteAnalysisJob(std::shared_ptr<const juce::AudioBuffer<float>> audioToRead, int firstSample, int numSamples,
                                 double rate, NoteDetection howToRead, Done onDone)
    : juce::Thread("DJR note analysis"),
      audio(std::move(audioToRead)),
      first(firstSample),
      length(numSamples),
      sampleRate(rate),
      detection(howToRead),
      handover(std::make_shared<Handover>())
{
    handover->done = std::move(onDone);
}

NoteAnalysisJob::~NoteAnalysisJob()
{
    {
        const std::scoped_lock hold(handover->lock);
        handover->done = nullptr;
    }

    cancelled = true;
    stopThread(10000);
}

void NoteAnalysisJob::start()
{
    startThread(juce::Thread::Priority::low);
}

void NoteAnalysisJob::cancel()
{
    cancelled = true;
}

void NoteAnalysisJob::run()
{
    std::unique_ptr<NoteMap> map;

    if (audio != nullptr)
        map = analyseNotes(*audio, first, length, sampleRate, detection, [this] (double done)
        {
            progress = done;
            return ! cancelled.load() && ! threadShouldExit();
        });

    if (cancelled.load())
        map.reset();

    // A shared_ptr, not the map itself: what callAsync carries has to be
    // copyable.
    std::shared_ptr<NoteMap> result(map.release());
    auto target = handover;

    juce::MessageManager::callAsync([target, result]
    {
        Done done;

        {
            const std::scoped_lock hold(target->lock);
            done = target->done;
        }

        if (done)
            done(result != nullptr ? std::make_unique<NoteMap>(*result) : nullptr);
    });
}

} // namespace djr
