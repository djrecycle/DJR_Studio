#include "DrumEngine.h"

#include <cmath>

namespace djr::drums
{

namespace
{
    constexpr float twoPi = juce::MathConstants<float>::twoPi;

    struct VoiceInfo
    {
        const char* name;
        int note;
    };

    constexpr std::array<VoiceInfo, numVoices> voices { {
        { "Kick", 36 }, { "Rim", 37 }, { "Snare", 38 }, { "Clap", 39 },
        { "Closed Hat", 42 }, { "Open Hat", 46 },
        { "Low Tom", 41 }, { "Mid Tom", 45 }, { "High Tom", 48 },
        { "Crash", 49 }, { "Ride", 51 }, { "Percussion", 56 },
        { "Crash 2", 57 },
    } };

    /** Inharmonic ratios for the cymbal and hat voices: six square waves whose
        partials never line up, so the sum rings like metal rather than a chord.
    */
    constexpr std::array<double, 6> metalRatios { 1.0, 1.3422, 1.2312, 1.6532, 1.9523, 2.1523 };

    float decayEnvelope(float seconds, float timeConstant) noexcept
    {
        return std::exp(-seconds / juce::jmax(0.0005f, timeConstant));
    }

    /** Room for a kick, a snare and a hat struck together: each voice peaks
        around -7 dBFS at full strength, the way the other instruments do.
    */
    constexpr float kitHeadroom = 0.45f;

    float dbToGain(float db) noexcept
    {
        return db <= -40.0f ? 0.0f : std::pow(10.0f, db / 20.0f);
    }

    /** A fader's gain: these go down to -60 dB before they are off. */
    float faderGain(float db) noexcept
    {
        return db <= -59.9f ? 0.0f : std::pow(10.0f, db / 20.0f);
    }

    void raisePeak(std::atomic<float>& peak, float value) noexcept
    {
        if (value > peak.load(std::memory_order_relaxed))
            peak.store(value, std::memory_order_relaxed);
    }

    /** Softly rounds what goes past full scale instead of clipping it. */
    float soften(float sample) noexcept
    {
        return std::tanh(sample);
    }
}

int noteForVoice(int voice) noexcept
{
    return juce::isPositiveAndBelow(voice, static_cast<int>(numVoices)) ? voices[static_cast<size_t>(voice)].note : -1;
}

int voiceForNote(int note) noexcept
{
    for (int voice = 0; voice < numVoices; ++voice)
        if (voices[static_cast<size_t>(voice)].note == note)
            return voice;

    return -1;
}

const char* voiceName(int voice) noexcept
{
    return juce::isPositiveAndBelow(voice, static_cast<int>(numVoices)) ? voices[static_cast<size_t>(voice)].name : "";
}

const char* voiceId(int voice) noexcept
{
    static constexpr std::array<const char*, numVoices> ids {
        "kick", "rim", "snare", "clap", "hatClosed", "hatOpen",
        "tomLow", "tomMid", "tomHigh", "crash", "ride", "perc",
        "crash2"
    };

    return juce::isPositiveAndBelow(voice, static_cast<int>(numVoices)) ? ids[static_cast<size_t>(voice)] : "";
}

int channelForVoice(int voice) noexcept
{
    switch (voice)
    {
        case kick:                  return kickChannel;
        case rim: case snare:       return snareChannel;
        case closedHat: case openHat: return hatChannel;
        case tomHigh:               return tom1Channel;
        case tomMid:                return tom2Channel;
        case tomLow:                return floorChannel;
        case crash: case crash2:    return crashChannel;
        case ride:                  return rideChannel;
        case clap:                  return clapChannel;
        default:                    return percChannel;
    }
}

const char* channelName(int channel) noexcept
{
    static constexpr std::array<const char*, numChannels> names {
        "Kick", "Snare", "Hi-Hat", "Tom 1", "Tom 2", "Floor", "Crash", "Ride", "Clap", "Perc"
    };

    return juce::isPositiveAndBelow(channel, static_cast<int>(numChannels)) ? names[static_cast<size_t>(channel)] : "";
}

const char* channelId(int channel) noexcept
{
    static constexpr std::array<const char*, numChannels> ids {
        "kick", "snare", "hihat", "tom1", "tom2", "floor", "crash", "ride", "clap", "perc"
    };

    return juce::isPositiveAndBelow(channel, static_cast<int>(numChannels)) ? ids[static_cast<size_t>(channel)] : "";
}

//==============================================================================
void DrumEngine::Biquad::setHighPass(double rate, float frequency, float q) noexcept
{
    const auto w = twoPi * juce::jlimit(10.0f, static_cast<float>(rate * 0.45), frequency) / static_cast<float>(rate);
    const auto alpha = std::sin(w) / (2.0f * q), cosw = std::cos(w), a0 = 1.0f + alpha;
    b0 = (1.0f + cosw) * 0.5f / a0; b1 = -(1.0f + cosw) / a0; b2 = b0;
    a1 = -2.0f * cosw / a0; a2 = (1.0f - alpha) / a0;
}

void DrumEngine::Biquad::setBandPass(double rate, float frequency, float q) noexcept
{
    const auto w = twoPi * juce::jlimit(10.0f, static_cast<float>(rate * 0.45), frequency) / static_cast<float>(rate);
    const auto alpha = std::sin(w) / (2.0f * q), cosw = std::cos(w), a0 = 1.0f + alpha;
    b0 = alpha / a0; b1 = 0.0f; b2 = -alpha / a0;
    a1 = -2.0f * cosw / a0; a2 = (1.0f - alpha) / a0;
}

void DrumEngine::Biquad::setLowPass(double rate, float frequency, float q) noexcept
{
    const auto w = twoPi * juce::jlimit(10.0f, static_cast<float>(rate * 0.45), frequency) / static_cast<float>(rate);
    const auto alpha = std::sin(w) / (2.0f * q), cosw = std::cos(w), a0 = 1.0f + alpha;
    b0 = (1.0f - cosw) * 0.5f / a0; b1 = (1.0f - cosw) / a0; b2 = b0;
    a1 = -2.0f * cosw / a0; a2 = (1.0f - alpha) / a0;
}

//==============================================================================
void DrumEngine::prepare(double newSampleRate)
{
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
    reset();
}

void DrumEngine::reset()
{
    for (auto& slot : slots)
        slot = {};

    nextSeed = 1;
    gainsSet = false;
    meters.voices.store(0, std::memory_order_relaxed);
}

int DrumEngine::getNumActiveVoices() const noexcept
{
    return meters.voices.load(std::memory_order_relaxed);
}

float DrumEngine::takeChannelPeak(int channel) noexcept
{
    return juce::isPositiveAndBelow(channel, static_cast<int>(numChannels))
               ? meters.channels[static_cast<size_t>(channel)].exchange(0.0f, std::memory_order_relaxed) : 0.0f;
}

float DrumEngine::takeOutputPeak(int side) noexcept
{
    return meters.output[side > 0 ? 1u : 0u].exchange(0.0f, std::memory_order_relaxed);
}

void DrumEngine::cut(Slot& slot, float milliseconds) noexcept
{
    if (! slot.active || slot.fadeLeft >= 0)
        return;

    slot.fadeLength = juce::jmax(1, static_cast<int>(sampleRate * milliseconds / 1000.0));
    slot.fadeLeft = slot.fadeLength;
}

void DrumEngine::start(int voice, float velocity, const Settings& settings) noexcept
{
    const auto& pad = settings.pads[static_cast<size_t>(voice)];

    // A pad struck again lets go of its last hit quickly rather than stacking
    // on it; a closed hat stops the open one, as the same cymbals would.
    for (auto& slot : slots)
        if (slot.active && (slot.voice == voice || (voice == closedHat && slot.voice == openHat)))
            cut(slot, voice == closedHat && slot.voice == openHat ? 12.0f : 6.0f);

    // A free slot, else the oldest one.
    auto* chosen = &slots[0];

    for (auto& slot : slots)
    {
        if (! slot.active) { chosen = &slot; break; }
        if (slot.age > chosen->age) chosen = &slot;
    }

    auto& slot = *chosen;
    slot = {};
    slot.active = true;
    slot.voice = voice;
    slot.channel = channelForVoice(voice);
    slot.noiseState = (nextSeed++ * 2654435761u) | 1u;

    const auto strength = juce::jlimit(0.0f, 1.0f, velocity);
    const auto sensitivity = juce::jlimit(0.0f, 1.0f, settings.velocitySensitivity);
    const auto velocityGain = (1.0f - sensitivity) + sensitivity * strength * strength;
    const auto panAngle = (juce::jlimit(-1.0f, 1.0f, pad.pan) + 1.0f) * juce::MathConstants<float>::pi * 0.25f;

    slot.gain = kitHeadroom * velocityGain * dbToGain(pad.levelDb);
    slot.sampleGain = velocityGain * dbToGain(pad.levelDb);
    slot.panLeft = std::cos(panAngle) * juce::MathConstants<float>::sqrt2;
    slot.panRight = std::sin(panAngle) * juce::MathConstants<float>::sqrt2;
    slot.pitch = std::pow(2.0f, juce::jlimit(-24.0f, 24.0f, pad.tune) / 12.0f);
    slot.decay = juce::jlimit(0.1f, 8.0f, pad.decay);
    slot.tone = juce::jlimit(0.0f, 1.0f, pad.tone);

    // The filters are set once per hit: nothing moves them while it rings.
    const auto p = slot.pitch, t = slot.tone;

    // A sample alongside, or instead of, the synthesis.
    if (const auto* sample = settings.samples[static_cast<size_t>(voice)];
        sample != nullptr && sample->audio.getNumSamples() > 1 && sample->audio.getNumChannels() > 0)
    {
        const auto blend = juce::jlimit(0.0f, 1.0f, pad.blend);
        slot.synthShare = 1.0f - blend;
        slot.sampleShare = blend;

        if (blend > 0.0f)
        {
            slot.sample = sample;
            slot.sampleStep = sample->sampleRate / sampleRate * static_cast<double>(p);

            // Decay below its middle shortens the sample; above it, the sample
            // plays to its end as recorded.
            if (slot.decay < 0.999f)
                slot.sampleFade = static_cast<float>(sample->lengthSeconds() / static_cast<double>(p)) * 0.25f * slot.decay;

            // Tone: the middle leaves it alone; down darkens, up thins it out.
            if (t < 0.49f)
            {
                const auto cutoff = 20000.0f * std::pow(0.04f, (0.5f - t) * 2.0f);
                slot.toneLeft.setLowPass(sampleRate, cutoff, 0.7f);
                slot.toneRight.setLowPass(sampleRate, cutoff, 0.7f);
                slot.toneFiltered = true;
            }
            else if (t > 0.51f)
            {
                const auto cutoff = 20.0f * std::pow(100.0f, (t - 0.5f) * 2.0f);
                slot.toneLeft.setHighPass(sampleRate, cutoff, 0.7f);
                slot.toneRight.setHighPass(sampleRate, cutoff, 0.7f);
                slot.toneFiltered = true;
            }
        }
    }

    slot.synthRinging = slot.synthShare > 0.0f;

    switch (voice)
    {
        case kick:       slot.filter.setHighPass(sampleRate, 1500.0f, 0.7f); break;
        case rim:        slot.filter.setBandPass(sampleRate, 3400.0f * p, 2.0f); break;
        case snare:      slot.filter.setHighPass(sampleRate, 900.0f + 1800.0f * t, 0.7f);
                         slot.filter2.setLowPass(sampleRate, 6000.0f + 8000.0f * t, 0.7f); break;
        case clap:       slot.filter.setBandPass(sampleRate, (800.0f + 1000.0f * t) * p, 1.6f); break;
        case closedHat:
        case openHat:    slot.filter.setHighPass(sampleRate, 6000.0f + 3500.0f * t, 0.9f);
                         slot.filter2.setBandPass(sampleRate, 9500.0f * p, 0.8f); break;
        case tomLow:
        case tomMid:
        case tomHigh:    slot.filter.setBandPass(sampleRate, 1200.0f * p, 1.0f); break;
        case crash:      slot.filter.setHighPass(sampleRate, 3800.0f + 3000.0f * t, 0.7f); break;
        case crash2:     slot.filter.setHighPass(sampleRate, 3200.0f + 2800.0f * t, 0.7f); break;
        case ride:       slot.filter.setHighPass(sampleRate, 2400.0f + 2400.0f * t, 0.7f); break;
        case percussion: slot.filter.setBandPass(sampleRate, 900.0f * p, 2.5f); break;
        default: break;
    }
}

void DrumEngine::dropSample(const Sample* sample) noexcept
{
    for (auto& slot : slots)
        if (slot.sample == sample)
            slot.sample = nullptr;
}

bool DrumEngine::render(Slot& slot, float& left, float& right) noexcept
{
    left = right = 0.0f;
    bool ringing = false;

    if (slot.synthRinging)
    {
        float synth = 0.0f;
        slot.synthRinging = renderSynth(slot, synth);
        synth *= slot.gain * slot.synthShare;
        left += synth;
        right += synth;
        ringing = slot.synthRinging;
    }

    if (slot.sample != nullptr)
    {
        const auto& audio = slot.sample->audio;
        const auto last = audio.getNumSamples() - 1;

        if (slot.samplePosition >= static_cast<double>(last))
        {
            slot.sample = nullptr;
        }
        else
        {
            const auto index = static_cast<int>(slot.samplePosition);
            const auto fraction = static_cast<float>(slot.samplePosition - index);
            const auto read = [&] (int channel)
            {
                const auto* data = audio.getReadPointer(channel);
                return data[index] + (data[index + 1] - data[index]) * fraction;
            };

            auto l = read(0);
            auto r = audio.getNumChannels() > 1 ? read(1) : l;

            if (slot.toneFiltered)
            {
                l = slot.toneLeft.process(l);
                r = slot.toneRight.process(r);
            }

            auto gain = slot.sampleGain * slot.sampleShare;
            auto over = false;

            if (slot.sampleFade > 0.0f)
            {
                const auto envelope = decayEnvelope(static_cast<float>(slot.age) / static_cast<float>(sampleRate), slot.sampleFade);
                gain *= envelope;
                over = slot.age > 64 && envelope < 3.0e-5f;
            }

            left += l * gain;
            right += r * gain;
            slot.samplePosition += slot.sampleStep;

            if (over)
                slot.sample = nullptr;
            else
                ringing = true;
        }
    }

    if (slot.fadeLeft >= 0)
    {
        const auto fade = static_cast<float>(slot.fadeLeft) / static_cast<float>(slot.fadeLength);
        left *= fade;
        right *= fade;

        if (--slot.fadeLeft < 0)
            return false;
    }

    ++slot.age;
    return ringing;
}

bool DrumEngine::renderSynth(Slot& slot, float& out) noexcept
{
    const auto rate = static_cast<float>(sampleRate);
    const auto seconds = static_cast<float>(slot.age) / rate;
    const auto p = slot.pitch, d = slot.decay, t = slot.tone;

    const auto sine = [&] (double& phase, float frequency)
    {
        phase += frequency / rate;
        phase -= std::floor(phase);
        return std::sin(twoPi * static_cast<float>(phase));
    };

    const auto metal = [&] (float base)
    {
        float sum = 0.0f;

        for (size_t i = 0; i < slot.metalPhases.size(); ++i)
        {
            auto& phase = slot.metalPhases[i];
            phase += base * metalRatios[i] / rate;
            phase -= std::floor(phase);
            sum += phase < 0.5 ? 1.0f : -1.0f;
        }

        return sum * (1.0f / 6.0f);
    };

    float envelope = 0.0f;
    out = 0.0f;

    switch (slot.voice)
    {
        case kick:
        {
            // The pitch falls fast from a thump to the note; the tone knob
            // sharpens the fall and brings up the beater's click.
            const auto drop = decayEnvelope(seconds, 0.045f - 0.025f * t);
            const auto frequency = 50.0f * p * (1.0f + 3.0f * drop);
            envelope = decayEnvelope(seconds, 0.18f * d);
            const auto body = soften(1.8f * sine(slot.phase, frequency) * envelope) * 0.85f;
            const auto click = slot.filter.process(slot.noise()) * decayEnvelope(seconds, 0.0025f) * (0.15f + 0.6f * t);
            out = body + click;
            break;
        }

        case rim:
        {
            envelope = decayEnvelope(seconds, 0.02f * d);
            out = 0.5f * sine(slot.phase, 1650.0f * p) * decayEnvelope(seconds, 0.012f * d)
                + 0.8f * slot.filter.process(slot.noise()) * envelope;
            break;
        }

        case snare:
        {
            const auto bodyEnvelope = decayEnvelope(seconds, 0.07f * d);
            envelope = decayEnvelope(seconds, 0.17f * d);
            const auto body = 0.55f * sine(slot.phase, 185.0f * p) + 0.35f * sine(slot.phase2, 330.0f * p);
            const auto wires = slot.filter2.process(slot.filter.process(slot.noise()));
            const auto mix = 0.35f + 0.5f * t;
            out = body * bodyEnvelope * (1.0f - mix) * 1.4f + wires * envelope * mix * 1.6f;
            envelope = juce::jmax(envelope, bodyEnvelope);
            break;
        }

        case clap:
        {
            // A few hands not quite together, then the room.
            float bursts = 0.0f;

            for (const auto at : { 0.0f, 0.011f, 0.023f })
                if (seconds >= at)
                    bursts += decayEnvelope(seconds - at, 0.006f);

            const auto tail = seconds >= 0.03f ? 0.6f * decayEnvelope(seconds - 0.03f, 0.16f * d) : 0.0f;
            envelope = juce::jmax(bursts, tail);
            out = slot.filter.process(slot.noise()) * (bursts + tail) * 2.2f;
            break;
        }

        case closedHat:
        case openHat:
        {
            envelope = decayEnvelope(seconds, (slot.voice == closedHat ? 0.045f : 0.42f) * d);
            const auto shimmer = metal(330.0f * p) * 0.7f + slot.noise() * (0.15f + 0.3f * t);
            out = slot.filter2.process(slot.filter.process(shimmer)) * envelope * 2.6f;
            break;
        }

        case tomLow:
        case tomMid:
        case tomHigh:
        {
            const auto base = slot.voice == tomLow ? 92.0f : slot.voice == tomMid ? 132.0f : 185.0f;
            envelope = decayEnvelope(seconds, 0.24f * d);
            const auto frequency = base * p * (1.0f + 0.35f * decayEnvelope(seconds, 0.05f));
            const auto skin = slot.filter.process(slot.noise()) * decayEnvelope(seconds, 0.012f) * (0.1f + 0.5f * t);
            out = soften(1.4f * sine(slot.phase, frequency) * envelope) * 0.8f + skin;
            break;
        }

        case crash:
        {
            // A swell that takes a moment to open, then a long wash.
            const auto swell = 1.0f - 0.5f * decayEnvelope(seconds, 0.01f);
            envelope = decayEnvelope(seconds, 1.2f * d) * swell;
            const auto wash = metal(410.0f * p) * 0.55f + slot.noise() * 0.45f;
            out = slot.filter.process(wash) * envelope * 1.7f;
            break;
        }

        case crash2:
        {
            // The bigger crash: lower, slower to open and longer to fade.
            const auto swell = 1.0f - 0.6f * decayEnvelope(seconds, 0.016f);
            envelope = decayEnvelope(seconds, 1.6f * d) * swell;
            const auto wash = metal(355.0f * p) * 0.6f + slot.noise() * 0.4f;
            out = slot.filter.process(wash) * envelope * 1.7f;
            break;
        }

        case ride:
        {
            envelope = decayEnvelope(seconds, 1.6f * d);
            const auto ping = sine(slot.phase, 2600.0f * p) * decayEnvelope(seconds, 0.35f * d) * (0.15f + 0.35f * t);
            const auto wash = slot.filter.process(metal(450.0f * p) * 0.8f + slot.noise() * 0.2f);
            out = (wash * 1.1f + ping) * envelope;
            break;
        }

        case percussion:
        {
            // Two hollow tones a fifth-and-a-bit apart: a cowbell's kind of knock.
            envelope = decayEnvelope(seconds, 0.11f * d) * (0.7f + 0.3f * decayEnvelope(seconds, 0.004f));
            const auto square = [rate] (double& phase, float frequency)
            {
                phase += frequency / rate;
                phase -= std::floor(phase);
                return phase < 0.5 ? 1.0f : -1.0f;
            };
            const auto a = square(slot.phase, 560.0f * p);
            const auto b = square(slot.phase2, 845.0f * p);
            out = slot.filter.process((a + b) * 0.5f) * envelope * 1.1f;
            break;
        }

        default:
            return false;
    }

    // Done once it has fallen below -90 dB, after a moment to get going.
    return ! (slot.age > 64 && envelope < 3.0e-5f);
}

void DrumEngine::renderRange(int from, int to) noexcept
{
    for (auto& slot : slots)
    {
        if (! slot.active)
            continue;

        auto* left = scratch[static_cast<size_t>(slot.channel * 2)].data();
        auto* right = scratch[static_cast<size_t>(slot.channel * 2 + 1)].data();

        for (int i = from; i < to; ++i)
        {
            float l = 0.0f, r = 0.0f;
            const auto ringing = render(slot, l, r);

            left[i] += l * slot.panLeft;
            right[i] += r * slot.panRight;

            if (! ringing)
            {
                slot.active = false;
                break;
            }
        }
    }
}

void DrumEngine::process(juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, const Settings& settings)
{
    const auto numSamples = buffer.getNumSamples();

    if (buffer.getNumChannels() == 0 || numSamples == 0)
        return;

    buffer.clear();
    auto* outLeft = buffer.getWritePointer(0);
    auto* outRight = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;

    // Where the mixer wants each gain this block. A soloed channel silences
    // every channel that is not; mute wins over solo.
    std::array<float, numChannels> wantLeft {}, wantRight {};
    bool anySolo = false;

    for (const auto& channel : settings.channels)
        anySolo = anySolo || channel.solo;

    for (size_t c = 0; c < numChannels; ++c)
    {
        const auto& channel = settings.channels[c];
        const auto open = ! channel.mute && (! anySolo || channel.solo);
        const auto gain = open ? faderGain(channel.levelDb) : 0.0f;
        const auto pan = juce::jlimit(-1.0f, 1.0f, channel.pan);
        wantLeft[c] = gain * (pan > 0.0f ? 1.0f - pan : 1.0f);
        wantRight[c] = gain * (pan < 0.0f ? 1.0f + pan : 1.0f);
    }

    const auto wantMaster = settings.masterMute ? 0.0f : faderGain(settings.masterDb);

    if (! gainsSet)
    {
        channelLeft = wantLeft;
        channelRight = wantRight;
        masterGain = wantMaster;
        gainsSet = true;
    }

    auto event = midi.begin();
    float peakLeft = 0.0f, peakRight = 0.0f;

    for (int chunkStart = 0; chunkStart < numSamples; chunkStart += chunkSize)
    {
        const auto length = juce::jmin(chunkSize, numSamples - chunkStart);
        const auto isLast = chunkStart + length >= numSamples;

        for (auto& side : scratch)
            std::fill(side.begin(), side.begin() + length, 0.0f);

        int position = 0;

        // The last chunk takes whatever is left, even past the block's end.
        for (; event != midi.end() && (isLast || (*event).samplePosition < chunkStart + length); ++event)
        {
            const auto metadata = *event;
            const auto at = juce::jlimit(0, length, metadata.samplePosition - chunkStart);
            renderRange(juce::jmax(position, 0), at);
            position = juce::jmax(position, at);

            const auto message = metadata.getMessage();

            if (message.isNoteOn())
            {
                if (const auto voice = voiceForNote(message.getNoteNumber()); voice >= 0)
                    start(voice, message.getFloatVelocity(), settings);
            }
            else if (message.isAllSoundOff())
            {
                for (auto& slot : slots)
                    cut(slot, 5.0f);
            }
            // Note-offs and all-notes-off are not ours to act on: a hit rings
            // out, as it would on a drum.
        }

        renderRange(position, length);

        // Each channel through its fader into the output, the gains gliding
        // over the chunk so a moved fader or a mute does not click.
        auto* left = outLeft + chunkStart;
        auto* right = outRight != nullptr ? outRight + chunkStart : nullptr;
        const auto step = 1.0f / static_cast<float>(length);

        for (size_t c = 0; c < numChannels; ++c)
        {
            const auto* inLeft = scratch[c * 2].data();
            const auto* inRight = scratch[c * 2 + 1].data();
            const auto fromLeft = channelLeft[c], fromRight = channelRight[c];
            const auto byLeft = (wantLeft[c] - fromLeft) * step, byRight = (wantRight[c] - fromRight) * step;
            float peak = 0.0f;

            for (int i = 0; i < length; ++i)
            {
                const auto l = inLeft[i] * (fromLeft + byLeft * static_cast<float>(i + 1));
                const auto r = inRight[i] * (fromRight + byRight * static_cast<float>(i + 1));
                peak = juce::jmax(peak, std::abs(l), std::abs(r));

                if (right != nullptr)
                {
                    left[i] += l;
                    right[i] += r;
                }
                else
                {
                    left[i] += 0.5f * (l + r);
                }
            }

            channelLeft[c] = wantLeft[c];
            channelRight[c] = wantRight[c];
            raisePeak(meters.channels[c], peak);
        }

        const auto byMaster = (wantMaster - masterGain) * step;

        for (int i = 0; i < length; ++i)
        {
            const auto gain = masterGain + byMaster * static_cast<float>(i + 1);
            left[i] *= gain;
            peakLeft = juce::jmax(peakLeft, std::abs(left[i]));

            if (right != nullptr)
            {
                right[i] *= gain;
                peakRight = juce::jmax(peakRight, std::abs(right[i]));
            }
        }

        masterGain = wantMaster;
    }

    raisePeak(meters.output[0], peakLeft);
    raisePeak(meters.output[1], outRight != nullptr ? peakRight : peakLeft);

    int count = 0;

    for (const auto& slot : slots)
        count += slot.active ? 1 : 0;

    meters.voices.store(count, std::memory_order_relaxed);
}

} // namespace djr::drums
