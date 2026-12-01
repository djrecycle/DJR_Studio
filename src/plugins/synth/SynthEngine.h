#pragma once

#include "SynthParameters.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <atomic>
#include <vector>

namespace djr::synth
{

/** The sound of DJR Synth: voices, filter, modulation and effects.

    Knows nothing about plugins or windows - values and MIDI in, stereo out -
    so all of it can be checked offline. Nothing allocates or locks after
    prepare().

    Control signals (pitch, cutoff, LFOs, smoothed knobs) move every
    `controlInterval` samples and are ramped or smoothed in between; audio is
    per sample. MIDI lands on its own sample, not on the block it arrived in.
*/
class SynthEngine
{
public:
    static constexpr int maxVoices = 16;
    static constexpr int maxUnison = 7;
    static constexpr int controlInterval = 16;

    SynthEngine();

    void prepare(double sampleRate);
    /** Silence, and every random sequence back to its start: two renders of the
        same song come out identical.
    */
    void reset();

    void process(juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, const Values& values);

    int getNumActiveVoices() const noexcept;
    /** Where an LFO stands, -1 to 1, for the panel to show it moving. */
    float getLfoValue(int index) const noexcept;

private:
    /** Small, fast and seedable, so a render can be repeated exactly. */
    struct Random
    {
        juce::uint32 state = 1;

        float nextFloat() noexcept
        {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return static_cast<float>(state) * (1.0f / 4294967296.0f);
        }

        float nextBipolar() noexcept { return nextFloat() * 2.0f - 1.0f; }
    };

    /** An analogue-shaped ADSR: every stage runs at an exponential towards a
        target, from wherever the last one left off.
    */
    struct Envelope
    {
        enum class Stage { idle, attack, decay, release };

        Stage stage = Stage::idle;
        float level = 0.0f;

        void start() noexcept { stage = Stage::attack; }
        void release() noexcept { if (stage != Stage::idle) stage = Stage::release; }
        void kill() noexcept { stage = Stage::idle; level = 0.0f; }
    };

    /** The four stages as per-step coefficients, worked out once per control
        step rather than once per voice.
    */
    struct EnvelopeRates
    {
        float attack = 1.0f, decay = 1.0f, sustain = 1.0f, release = 1.0f;
    };

    struct FilterState
    {
        float a = 0.0f, b = 0.0f;
    };

    struct Voice
    {
        int note = -1;
        bool keyDown = false;
        /** The key came up with the pedal down: it ends when the pedal does. */
        bool heldByPedal = false;
        float velocity = 0.0f;
        juce::uint32 startedAt = 0;

        float currentNote = 60.0f;
        float glideStep = 0.0f;

        std::array<float, maxUnison> phase1 {}, phase2 {};
        float subPhase = 0.0f;

        Envelope amp, mod;
        std::array<std::array<FilterState, 2>, 2> filter {};
        float filterG = -1.0f;

        float driftValue = 0.0f, driftTarget = 0.0f;
        int driftCountdown = 0;

        bool isActive() const noexcept { return amp.stage != Envelope::Stage::idle; }
    };

    void handleMidi(const juce::MidiMessage& message);
    void noteOn(int note, float velocity);
    void noteOff(int note);
    void startVoice(Voice& voice, int note, float velocity, bool retrigger, bool glide);
    Voice& findVoiceFor(int note);
    void setPedal(bool isDown);

    /** Everything from one MIDI event to the next. */
    void render(float* left, float* right, int numSamples);
    /** Moves the smoothed values, LFOs and shared modulation on by one step. */
    void updateControls();
    void renderVoice(Voice& voice, float* left, float* right, int numSamples);
    void updateLfo(int index);
    /** Returns the loudest sample it made, before the master volume. */
    float processEffects(float* left, float* right, int numSamples);

    static float stepEnvelope(Envelope& envelope, const EnvelopeRates& rates) noexcept;
    EnvelopeRates ratesFor(int attackParam, double stepRate) const noexcept;

    double sampleRate = 44100.0;
    Values target {}, smooth {};
    bool snapValues = true;
    float smoothing = 1.0f;
    int controlCountdown = 0;

    std::array<Voice, maxVoices> voices;
    juce::uint32 noteCounter = 0;
    Random random;

    /** Keys down, oldest first, for mono to fall back to. */
    std::array<int, 128> heldNotes {};
    std::array<float, 128> heldVelocities {};
    int numHeld = 0;
    float lastNote = -1.0f;
    bool pedalDown = false;
    float bend = 0.0f, modWheel = 0.0f, smoothBend = 0.0f;

    // Worked out per control step, shared by every voice.
    EnvelopeRates ampRates, modRates;
    std::array<float, maxUnison> unisonRatio {}, unisonLeft {}, unisonRight {};
    int numUnison = 1;
    float sharedPitch = 0.0f, sharedCutoff = 0.0f, sharedWidth = 0.0f;
    float sharedGain = 1.0f, previousGain = 1.0f, sharedPan = 0.0f, previousPan = 0.0f;
    float wheelPhase = 0.0f, wowPhase = 0.0f;

    struct Lfo
    {
        float phase = 0.0f;
        float held = 0.0f;
        std::atomic<float> value { 0.0f };
    };

    std::array<Lfo, 2> lfos;

    // Effects --------------------------------------------------------------
    std::vector<float> chorusLeft, chorusRight, delayLeft, delayRight;
    int chorusPosition = 0, delayPosition = 0;
    float chorusPhase = 0.0f, delaySamples = 0.0f;
    float delayDampLeft = 0.0f, delayDampRight = 0.0f;
    juce::Reverb reverb;
    bool reverbRunning = false;
    float masterGain = 1.0f;
    /** How long the voices and the effects have both been quiet. */
    int silentSamples = 0;

    JUCE_DECLARE_NON_COPYABLE(SynthEngine)
};

} // namespace djr::synth
