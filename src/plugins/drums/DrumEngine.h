#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <atomic>

namespace djr::drums
{

/** The kit's voices. The order is also the order of their parameters, so new
    voices only ever go at the end.
*/
enum Voice
{
    kick = 0, rim, snare, clap, closedHat, openHat,
    tomLow, tomMid, tomHigh, crash, ride, percussion,
    crash2,
    numVoices
};

/** The mixer's channels: one per drum, with the snare's rim, both hats and
    both crashes each sharing their drum's.
*/
enum Channel
{
    kickChannel = 0, snareChannel, hatChannel, tom1Channel, tom2Channel, floorChannel,
    crashChannel, rideChannel, clapChannel, percChannel,
    numChannels
};

int channelForVoice(int voice) noexcept;
/** As the mixer shows it: eight letters at most. */
const char* channelName(int channel) noexcept;
/** Short and stable: what projects store for each channel. */
const char* channelId(int channel) noexcept;

/** The note each voice answers to: General MIDI's drum map, so a pattern drawn
    for any GM kit - or read from a MIDI file - lands on the right sounds.
*/
int noteForVoice(int voice) noexcept;
/** The voice on `note`, or -1. */
int voiceForNote(int note) noexcept;
const char* voiceName(int voice) noexcept;
/** Short and stable: what projects and kit files store for each pad. */
const char* voiceId(int voice) noexcept;

/** How one pad is set: what its knobs say, in their own units. */
struct PadSettings
{
    /** Semitones up or down from the voice's own pitch. */
    float tune = 0.0f;
    /** How long it rings, as a multiple of the voice's own length. */
    float decay = 1.0f;
    /** 0 to 1: darker to brighter, or less to more of the voice's noisy part. */
    float tone = 0.5f;
    float levelDb = 0.0f;
    /** -1 left to 1 right. */
    float pan = 0.0f;
    /** With a sample loaded: 0 the synthesis alone, 1 the sample alone, and
        the two together between. Without one the synthesis plays whatever it says.
    */
    float blend = 1.0f;
};

/** A recording a pad plays on top of, or instead of, its synthesis: read once
    from a file and not changed after, so the audio thread can play it while
    the panel looks at it.
*/
struct Sample
{
    /** One or two channels. */
    juce::AudioBuffer<float> audio;
    double sampleRate = 44100.0;

    double lengthSeconds() const noexcept { return audio.getNumSamples() / juce::jmax(1.0, sampleRate); }
};

/** One strip of the mixer. */
struct ChannelSettings
{
    /** -60 and below is silence. */
    float levelDb = 0.0f;
    /** -1 left to 1 right: the balance of the channel's two sides. */
    float pan = 0.0f;
    bool mute = false;
    bool solo = false;
};

struct Settings
{
    std::array<PadSettings, numVoices> pads {};
    /** -60 and below is silence. */
    float masterDb = 0.0f;
    /** 0: every hit at full strength. 1: a hit as loud as it was played. */
    float velocitySensitivity = 0.8f;

    // The mixer: not part of a kit, so loading one leaves it as it is.
    std::array<ChannelSettings, numChannels> channels {};
    bool masterMute = false;

    /** Each pad's sample, or none. Not owned: whoever fills these keeps them
        alive while process() runs, and calls dropSample() before letting one go.
    */
    std::array<const Sample*, numVoices> samples {};
};

/** The sound of DJR Drums: every voice made in code, nothing recorded.

    Values and MIDI in, stereo out, and nothing allocates or locks after
    prepare(), so all of it can be checked offline. A hit lands on its own
    sample, not on the start of the block it arrived in.
*/
class DrumEngine
{
public:
    static constexpr int maxVoices = 32;

    void prepare(double sampleRate);
    /** Silence, and the noise back to its start: two renders of the same
        pattern come out identical.
    */
    void reset();

    void process(juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, const Settings& settings);

    /** Stops every hit playing `sample`, at once: called before it is freed,
        never while process() runs.
    */
    void dropSample(const Sample* sample) noexcept;

    /** How many hits are still ringing, as of the last block. Any thread. */
    int getNumActiveVoices() const noexcept;

    /** The loudest a channel has been, after its fader, since the last time
        this was asked: what its meter shows. Any thread.
    */
    float takeChannelPeak(int channel) noexcept;
    /** The same for the kit's output, 0 left or 1 right, after the master. */
    float takeOutputPeak(int side) noexcept;

    /** Mixing is done this many samples at a time. */
    static constexpr int chunkSize = 256;

private:
    struct Biquad
    {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        float z1 = 0.0f, z2 = 0.0f;

        void setHighPass(double sampleRate, float frequency, float q) noexcept;
        void setBandPass(double sampleRate, float frequency, float q) noexcept;
        void setLowPass(double sampleRate, float frequency, float q) noexcept;

        float process(float input) noexcept
        {
            const auto output = b0 * input + z1;
            z1 = b1 * input - a1 * output + z2;
            z2 = b2 * input - a2 * output;
            return output;
        }
    };

    struct Slot
    {
        bool active = false;
        int voice = 0, channel = 0;
        int age = 0;
        /** Fixed at the hit, from the pad's knobs and the velocity. */
        float gain = 0.0f, panLeft = 0.0f, panRight = 0.0f;
        float pitch = 1.0f, decay = 1.0f, tone = 0.5f;
        /** Counts down to silence once the voice has been cut off. */
        int fadeLeft = -1, fadeLength = 1;
        double phase = 0.0, phase2 = 0.0;
        std::array<double, 6> metalPhases {};
        Biquad filter, filter2;

        /** How much of each it plays: see PadSettings::blend. */
        float synthShare = 1.0f, sampleShare = 0.0f;
        bool synthRinging = true;
        const Sample* sample = nullptr;
        double samplePosition = 0.0, sampleStep = 1.0;
        /** The sample's own gain - no kit headroom, so it plays as recorded. */
        float sampleGain = 0.0f;
        /** Seconds, or 0 for none: how the decay knob shortens a sample. */
        float sampleFade = 0.0f;
        bool toneFiltered = false;
        Biquad toneLeft, toneRight;
        juce::uint32 noiseState = 1;

        float noise() noexcept
        {
            noiseState ^= noiseState << 13;
            noiseState ^= noiseState >> 17;
            noiseState ^= noiseState << 5;
            return static_cast<float>(noiseState) * (2.0f / 4294967296.0f) - 1.0f;
        }
    };

    void start(int voice, float velocity, const Settings& settings) noexcept;
    void cut(Slot& slot, float milliseconds) noexcept;
    /** One sample of one voice, gain applied but not pan; false once it is over. */
    bool render(Slot& slot, float& left, float& right) noexcept;
    /** The synthesis alone, before any gain: false once it has died away. */
    bool renderSynth(Slot& slot, float& sample) noexcept;
    /** Every ringing voice into its channel's scratch, from `from` to `to` within the chunk. */
    void renderRange(int from, int to) noexcept;

    double sampleRate = 44100.0;
    std::array<Slot, maxVoices> slots {};
    juce::uint32 nextSeed = 1;

    /** Each channel's two sides for the chunk being mixed. */
    std::array<std::array<float, chunkSize>, numChannels * 2> scratch {};
    /** Where each channel's and the master's gain got to, to glide from. */
    std::array<float, numChannels> channelLeft {}, channelRight {};
    float masterGain = 0.0f;
    bool gainsSet = false;

    /** What the panel reads while the audio runs. A copied engine starts
        with its own, empty.
    */
    struct Meters
    {
        std::array<std::atomic<float>, numChannels> channels {};
        std::array<std::atomic<float>, 2> output {};
        std::atomic<int> voices { 0 };

        Meters() = default;
        Meters(const Meters&) noexcept {}
        Meters& operator=(const Meters&) noexcept { return *this; }
    };

    Meters meters;
};

} // namespace djr::drums
