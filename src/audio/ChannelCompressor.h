#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>

namespace djr
{

/** The compressor every mixer channel carries, after the channel EQ and
    before the fader - so a pre-fader send hears it too, as on a console with
    dynamics on every channel.

    Feed-forward, stereo-linked: one gain for all channels, taken from the
    loudest of them, so compressing a stereo source never pulls its image to
    one side. A soft knee 6 dB wide, threshold, ratio, attack, release and
    make-up gain - the controls every compressor has, and nothing to learn.

    Off by default. Settings are written from the message thread and read by
    the audio thread through atomics. Switched off it fades its gain back to
    unity over a few milliseconds and then does nothing at all, so a channel
    nobody compresses costs nothing and switching it off does not click.

    The gain computer and level detector follow Giannoulis, Massberg & Reiss,
    "Digital Dynamic Range Compressor Design - A Tutorial and Analysis"
    (JAES 2012): a soft-knee static curve in the log domain, smoothed with a
    branching peak detector.
*/
class ChannelCompressor
{
public:
    static constexpr float minThresholdDb = -60.0f;
    static constexpr float maxThresholdDb = 0.0f;
    static constexpr float defaultThresholdDb = -18.0f;
    static constexpr float minRatio = 1.0f;
    static constexpr float maxRatio = 20.0f;
    static constexpr float defaultRatio = 4.0f;
    static constexpr float minAttackMs = 0.1f;
    static constexpr float maxAttackMs = 100.0f;
    static constexpr float defaultAttackMs = 10.0f;
    static constexpr float minReleaseMs = 10.0f;
    static constexpr float maxReleaseMs = 1000.0f;
    static constexpr float defaultReleaseMs = 120.0f;
    static constexpr float minMakeupDb = 0.0f;
    static constexpr float maxMakeupDb = 24.0f;
    static constexpr float kneeDb = 6.0f;
    /** How quickly switching off fades back to unity, and make-up follows its knob. */
    static constexpr float glideMs = 10.0f;

    struct Settings
    {
        bool enabled = false;
        float thresholdDb = defaultThresholdDb;
        float ratio = defaultRatio;
        float attackMs = defaultAttackMs;
        float releaseMs = defaultReleaseMs;
        float makeupDb = 0.0f;

        bool operator== (const Settings& other) const noexcept;
        bool operator!= (const Settings& other) const noexcept { return ! (*this == other); }
        /** Every value where a new channel has it - on or off aside. */
        bool hasDefaultValues() const noexcept;
    };

    ChannelCompressor() = default;

    /** Message thread. Values are clamped to the ranges above. */
    void setSettings(const Settings& newSettings) noexcept;
    Settings getSettings() const noexcept;

    void prepare(double sampleRate) noexcept;
    /** Audio thread. Forgets the envelope, e.g. after a gap in processing. */
    void reset() noexcept;
    void process(juce::AudioBuffer<float>& buffer) noexcept;

    /** The most the gain was turned down during the last block, in dB (zero or
        more) - for the meter on the strip and in the editor. Any thread.
    */
    float getGainReductionDb() const noexcept;

    /** The loudest level that came in since the last call, in dBFS, and
        starts over - for the dot the editor moves along its curve. Reads the
        floor (-120) when nothing came in. Any thread.

        Measured only while the compressor is on, or while something is
        watching (setMetering): off and unwatched, a channel still costs
        nothing.
    */
    float takeInputPeakDb() noexcept;
    /** The editor says it is open, so the level is measured even while the
        compressor is off - you set the threshold against what is coming in
        before switching it on. */
    void setMetering(bool shouldMeasure) noexcept;

    /** How far the static curve turns a steady `inputDb` down, in dB (zero or
        more): nothing below the knee, (input - threshold)(1 - 1/ratio) above it,
        and a smooth bend between. Make-up gain is not included.
    */
    static float staticReductionDb(const Settings& settings, float inputDb) noexcept;

    juce::var toVar() const;
    /** As toVar(), but void for a compressor nobody touched - off, with every
        value at its default - so a project only stores the ones in use. */
    juce::var toVarIfTouched() const;
    /** Anything missing or not an object reads as the defaults: off. */
    void fromVar(const juce::var& state);

private:
    static Settings clamped(Settings settings) noexcept;
    /** Audio thread: raises the held input peak to `peakDb` if it is louder. */
    void holdInputPeak(float peakDb) noexcept;

    std::atomic<bool> enabled { false };
    std::atomic<float> thresholdDb { defaultThresholdDb };
    std::atomic<float> ratio { defaultRatio };
    std::atomic<float> attackMs { defaultAttackMs };
    std::atomic<float> releaseMs { defaultReleaseMs };
    std::atomic<float> makeupDb { 0.0f };
    std::atomic<float> gainReductionDb { 0.0f };
    std::atomic<float> inputPeakDb { -120.0f };
    std::atomic<int> meteringViews { 0 };

    // Audio thread only from here on.
    double sampleRate = 44100.0;
    /** Gain reduction the detector holds, in dB. */
    float envelopeDb = 0.0f;
    /** Make-up as heard: glides to the knob so turning it does not zip. */
    float makeupNowDb = 0.0f;
    bool wasActive = false;
};

} // namespace djr
