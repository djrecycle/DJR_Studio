#include "SynthEngine.h"

#include <algorithm>
#include <cmath>

namespace djr::synth
{

namespace
{
    /** What one full-velocity voice peaks at: room for a chord of them. */
    constexpr float voiceGain = 0.24f;
    /** Sub voices pan evenly, and detune not quite evenly: an even spread beats
        in step and sounds like one slow phaser.
    */
    constexpr float detuneShape[] = { 0.0f, 1.0f, -0.94f, 0.61f, -0.57f, 0.27f, -0.33f };

    constexpr float attackTarget = 1.25f;
    constexpr float idleLevel = 0.0001f;

    float semitonesToRatio(float semitones) noexcept
    {
        return std::exp2(semitones * (1.0f / 12.0f));
    }

    float noteToHertz(float note) noexcept
    {
        return 440.0f * semitonesToRatio(note - 69.0f);
    }

    /** sin(2 pi phase) for a phase of 0 to 1, close enough that the error sits
        below -100 dB, and several times cheaper than the library's.
    */
    float fastSine(float phase) noexcept
    {
        auto x = phase - 0.5f;

        if (x > 0.25f)
            x = 0.5f - x;
        else if (x < -0.25f)
            x = -0.5f - x;

        const auto y = x * juce::MathConstants<float>::twoPi;
        const auto y2 = y * y;
        return -y * (1.0f + y2 * (-1.0f / 6.0f + y2 * (1.0f / 120.0f
                        + y2 * (-1.0f / 5040.0f + y2 * (1.0f / 362880.0f)))));
    }

    /** What is added either side of a jump so it lands between samples instead
        of on one: the step's own aliasing, subtracted.
    */
    float polyBlep(float phase, float step) noexcept
    {
        if (phase < step)
        {
            const auto t = phase / step;
            return t + t - t * t - 1.0f;
        }

        if (phase > 1.0f - step)
        {
            const auto t = (phase - 1.0f) / step;
            return t * t + t + t + 1.0f;
        }

        return 0.0f;
    }

    /** The same for a corner, which is a jump in slope. */
    float polyBlamp(float phase, float step) noexcept
    {
        if (phase < step)
        {
            const auto t = phase / step - 1.0f;
            return -t * t * t * (1.0f / 3.0f);
        }

        if (phase > 1.0f - step)
        {
            const auto t = (phase - 1.0f) / step + 1.0f;
            return t * t * t * (1.0f / 3.0f);
        }

        return 0.0f;
    }

    float wrap(float phase) noexcept
    {
        return phase >= 1.0f ? phase - 1.0f : phase;
    }

    float sampleWave(Wave wave, float phase, float step, float width) noexcept
    {
        switch (wave)
        {
            case Wave::sine:
                return fastSine(phase);

            case Wave::triangle:
                return 4.0f * std::abs(phase - 0.5f) - 1.0f
                     + 4.0f * step * (polyBlamp(wrap(phase + 0.5f), step) - polyBlamp(phase, step));

            case Wave::saw:
                return 2.0f * phase - 1.0f - polyBlep(phase, step);

            case Wave::pulse:
            default:
                // Less its own average: a thin pulse would otherwise lean the
                // whole signal to one side and thump as the width moves.
                return (phase < width ? 1.0f : -1.0f) + polyBlep(phase, step)
                     - polyBlep(wrap(phase + 1.0f - width), step) - (2.0f * width - 1.0f);
        }
    }

    /** Adds one oscillator - every unison copy of it - to the two sides. */
    template <size_t maxCopies>
    void addOscillator(Wave wave, std::array<float, maxCopies>& phases, int copies,
                       const std::array<float, maxCopies>& ratios,
                       const std::array<float, maxCopies>& gainsLeft,
                       const std::array<float, maxCopies>& gainsRight,
                       float baseStep, float width, float level,
                       float* left, float* right, int numSamples) noexcept
    {
        for (int copy = 0; copy < copies; ++copy)
        {
            const auto index = static_cast<size_t>(copy);
            const auto step = juce::jlimit(0.0f, 0.45f, baseStep * ratios[index]);
            const auto gainLeft = level * gainsLeft[index];
            const auto gainRight = level * gainsRight[index];
            auto phase = phases[index];

            const auto run = [&] (auto kind)
            {
                for (int i = 0; i < numSamples; ++i)
                {
                    const auto value = sampleWave(decltype(kind)::value, phase, step, width);
                    left[i] += value * gainLeft;
                    right[i] += value * gainRight;
                    phase = wrap(phase + step);
                }
            };

            // The wave is picked once per run, not once per sample.
            switch (wave)
            {
                case Wave::sine:     run(std::integral_constant<Wave, Wave::sine>()); break;
                case Wave::triangle: run(std::integral_constant<Wave, Wave::triangle>()); break;
                case Wave::saw:      run(std::integral_constant<Wave, Wave::saw>()); break;
                case Wave::pulse:    run(std::integral_constant<Wave, Wave::pulse>()); break;
            }

            phases[index] = phase;
        }
    }

    /** A cheap tanh: the same curve to within what a distortion can show. */
    float softSaturate(float x) noexcept
    {
        x = juce::jlimit(-3.0f, 3.0f, x);
        return x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
    }

    /** Leaves an ordinary signal alone and rounds off what would clip. */
    float softLimit(float x) noexcept
    {
        constexpr float knee = 0.8f;
        const auto magnitude = std::abs(x);

        if (magnitude <= knee)
            return x;

        return std::copysign(knee + (1.0f - knee) * softSaturate((magnitude - knee) / (1.0f - knee)), x);
    }

    float readDelay(const std::vector<float>& line, int writePosition, float delay) noexcept
    {
        const auto size = static_cast<int>(line.size());
        const auto whole = static_cast<int>(delay);
        const auto fraction = delay - static_cast<float>(whole);
        auto newer = writePosition - whole;

        if (newer < 0)
            newer += size;

        const auto older = newer == 0 ? size - 1 : newer - 1;
        return line[static_cast<size_t>(newer)]
             + fraction * (line[static_cast<size_t>(older)] - line[static_cast<size_t>(newer)]);
    }
}

//==============================================================================
SynthEngine::SynthEngine()
{
    target = getDefaultValues();
    smooth = target;
    prepare(44100.0);
}

void SynthEngine::prepare(double newSampleRate)
{
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;

    // A knob's move is spread over about 8 ms: below that it zips.
    smoothing = 1.0f - static_cast<float>(std::exp(-controlInterval / (0.008 * sampleRate)));

    const auto lineFor = [this] (double seconds) { return static_cast<size_t>(seconds * sampleRate) + 8; };
    chorusLeft.assign(lineFor(0.05), 0.0f);
    chorusRight.assign(chorusLeft.size(), 0.0f);
    delayLeft.assign(lineFor(1.6), 0.0f);
    delayRight.assign(delayLeft.size(), 0.0f);
    reset();
}

void SynthEngine::reset()
{
    for (auto& voice : voices)
        voice = Voice();

    random.state = 0x2545F491u;
    noteCounter = 0;
    numHeld = 0;
    lastNote = -1.0f;
    pedalDown = false;
    bend = modWheel = smoothBend = 0.0f;
    wheelPhase = wowPhase = 0.0f;

    for (auto& lfo : lfos)
    {
        lfo.phase = 0.0f;
        lfo.held = random.nextBipolar();
        lfo.value.store(0.0f, std::memory_order_relaxed);
    }

    for (auto* line : { &chorusLeft, &chorusRight, &delayLeft, &delayRight })
        std::fill(line->begin(), line->end(), 0.0f);

    chorusPosition = delayPosition = 0;
    chorusPhase = 0.0f;
    delayDampLeft = delayDampRight = 0.0f;
    // Its own reset leaves the levels wherever they were still gliding to, which
    // the next render would start from. Setting the rate is what settles them.
    reverb.setParameters(juce::Reverb::Parameters());
    reverb.setSampleRate(sampleRate);
    reverb.reset();
    reverbRunning = false;
    snapValues = true;
    controlCountdown = 0;
    silentSamples = 0;
}

int SynthEngine::getNumActiveVoices() const noexcept
{
    return static_cast<int>(std::count_if(voices.begin(), voices.end(),
                                          [] (const Voice& voice) { return voice.isActive(); }));
}

float SynthEngine::getLfoValue(int index) const noexcept
{
    return lfos[static_cast<size_t>(juce::jlimit(0, 1, index))].value.load(std::memory_order_relaxed);
}

//==============================================================================
void SynthEngine::process(juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, const Values& values)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();
    target = values;

    if (buffer.getNumChannels() < 2)
        return;

    auto* left = buffer.getWritePointer(0);
    auto* right = buffer.getWritePointer(1);
    const auto numSamples = buffer.getNumSamples();
    auto position = 0;

    for (const auto metadata : midi)
    {
        const auto at = juce::jlimit(position, numSamples, metadata.samplePosition);

        render(left + position, right + position, at - position);
        position = at;
        handleMidi(metadata.getMessage());
    }

    render(left + position, right + position, numSamples - position);

    for (int channel = 2; channel < buffer.getNumChannels(); ++channel)
        buffer.clear(channel, 0, numSamples);
}

void SynthEngine::handleMidi(const juce::MidiMessage& message)
{
    if (message.isNoteOn())
        noteOn(message.getNoteNumber(), message.getFloatVelocity());
    else if (message.isNoteOff())
        noteOff(message.getNoteNumber());
    else if (message.isPitchWheel())
        bend = static_cast<float>(message.getPitchWheelValue() - 8192) / 8192.0f;
    else if (message.isControllerOfType(1))
        modWheel = static_cast<float>(message.getControllerValue()) / 127.0f;
    else if (message.isSustainPedalOn() || message.isSustainPedalOff())
        setPedal(message.isSustainPedalOn());
    else if (message.isAllSoundOff())
    {
        for (auto& voice : voices)
            voice.amp.kill();

        numHeld = 0;
    }
    else if (message.isAllNotesOff())
    {
        numHeld = 0;
        setPedal(false);

        for (auto& voice : voices)
        {
            voice.keyDown = false;
            voice.amp.release();
            voice.mod.release();
        }
    }
}

void SynthEngine::noteOn(int note, float velocity)
{
    const auto mode = static_cast<VoiceMode>(juce::roundToInt(target[voiceMode]));
    const auto hadKeys = numHeld > 0;

    // Moved to the end of the list, so the last key pressed is the last one in.
    for (int i = 0; i < numHeld; ++i)
    {
        if (heldNotes[static_cast<size_t>(i)] != note)
            continue;

        for (int j = i; j < numHeld - 1; ++j)
            heldNotes[static_cast<size_t>(j)] = heldNotes[static_cast<size_t>(j + 1)];

        --numHeld;
        break;
    }

    if (numHeld < static_cast<int>(heldNotes.size()))
        heldNotes[static_cast<size_t>(numHeld++)] = note;

    heldVelocities[static_cast<size_t>(note)] = velocity;

    if (mode == VoiceMode::poly)
    {
        startVoice(findVoiceFor(note), note, velocity, true, true);
        return;
    }

    // One voice does all the playing; any still ringing from a poly sound let go.
    for (size_t i = 1; i < voices.size(); ++i)
    {
        voices[i].keyDown = false;
        voices[i].heldByPedal = false;
        voices[i].amp.release();
        voices[i].mod.release();
    }

    auto& voice = voices[0];
    const auto tied = mode == VoiceMode::legato && hadKeys && voice.isActive() && voice.keyDown;
    startVoice(voice, note, velocity, ! tied, mode == VoiceMode::mono || tied);
}

void SynthEngine::noteOff(int note)
{
    for (int i = 0; i < numHeld; ++i)
    {
        if (heldNotes[static_cast<size_t>(i)] != note)
            continue;

        for (int j = i; j < numHeld - 1; ++j)
            heldNotes[static_cast<size_t>(j)] = heldNotes[static_cast<size_t>(j + 1)];

        --numHeld;
        break;
    }

    const auto mode = static_cast<VoiceMode>(juce::roundToInt(target[voiceMode]));

    if (mode != VoiceMode::poly && voices[0].note == note && voices[0].keyDown && numHeld > 0)
    {
        // Back to the key still down under it, without a new attack: that is
        // what makes a trill on one held note.
        const auto fallback = heldNotes[static_cast<size_t>(numHeld - 1)];
        startVoice(voices[0], fallback, heldVelocities[static_cast<size_t>(fallback)], false, true);
        return;
    }

    for (auto& voice : voices)
    {
        if (voice.note != note || ! voice.keyDown)
            continue;

        voice.keyDown = false;

        if (pedalDown)
        {
            voice.heldByPedal = true;
            continue;
        }

        voice.amp.release();
        voice.mod.release();
    }
}

void SynthEngine::setPedal(bool isDown)
{
    pedalDown = isDown;

    if (isDown)
        return;

    for (auto& voice : voices)
    {
        if (! voice.heldByPedal)
            continue;

        voice.heldByPedal = false;
        voice.amp.release();
        voice.mod.release();
    }
}

SynthEngine::Voice& SynthEngine::findVoiceFor(int note)
{
    // The same key again takes its own voice back rather than piling up.
    for (auto& voice : voices)
        if (voice.isActive() && voice.note == note)
            return voice;

    for (auto& voice : voices)
        if (! voice.isActive())
            return voice;

    // All busy: one already let go, the quietest of them, before any that is
    // still held; failing that, the oldest.
    Voice* best = nullptr;

    for (auto& voice : voices)
        if (! voice.keyDown && ! voice.heldByPedal && (best == nullptr || voice.amp.level < best->amp.level))
            best = &voice;

    if (best != nullptr)
        return *best;

    best = &voices[0];

    for (auto& voice : voices)
        if (voice.startedAt < best->startedAt)
            best = &voice;

    return *best;
}

void SynthEngine::startVoice(Voice& voice, int note, float velocity, bool retrigger, bool glide)
{
    const auto wasActive = voice.isActive();
    const auto glideSamples = target[glideTime] * 0.001f * static_cast<float>(sampleRate);
    // Mono bends from wherever its one voice has got to; poly from the last key.
    const auto poly = juce::roundToInt(target[voiceMode]) == static_cast<int>(VoiceMode::poly);
    const auto from = wasActive && ! poly ? voice.currentNote : lastNote;

    if (glide && glideSamples >= 1.0f && from >= 0.0f)
    {
        voice.currentNote = from;
        voice.glideStep = (static_cast<float>(note) - from) / glideSamples * static_cast<float>(controlInterval);
    }
    else
    {
        voice.currentNote = static_cast<float>(note);
        voice.glideStep = 0.0f;
    }

    // A voice taken over while sounding keeps its phases and filter: starting
    // those afresh under an envelope that is not at zero is a click.
    if (! wasActive)
    {
        const auto copies = juce::roundToInt(target[unisonVoices]);

        for (size_t i = 0; i < voice.phase1.size(); ++i)
        {
            voice.phase1[i] = copies > 1 ? random.nextFloat() : 0.5f;
            voice.phase2[i] = copies > 1 ? random.nextFloat() : 0.5f;
        }

        // Where the oscillators start, or a sub under a sine an octave down
        // would begin opposite it and cancel instead of adding.
        voice.subPhase = 0.5f;
        voice.filter = {};
        voice.filterG = -1.0f;
        voice.amp.level = 0.0f;
        voice.mod.level = 0.0f;
        voice.driftValue = random.nextBipolar();
        voice.driftTarget = random.nextBipolar();
        voice.driftCountdown = 0;
    }

    voice.note = note;
    voice.keyDown = true;
    voice.heldByPedal = false;
    voice.startedAt = ++noteCounter;

    if (retrigger || ! wasActive)
    {
        voice.velocity = velocity;
        voice.amp.start();
        voice.mod.start();
    }

    lastNote = static_cast<float>(note);
}

//==============================================================================
void SynthEngine::render(float* left, float* right, int numSamples)
{
    while (numSamples > 0)
    {
        if (controlCountdown <= 0)
        {
            updateControls();
            controlCountdown = controlInterval;
        }

        const auto run = juce::jmin(numSamples, controlCountdown);
        auto anyVoice = false;

        for (auto& voice : voices)
        {
            if (! voice.isActive())
                continue;

            renderVoice(voice, left, right, run);
            anyVoice = true;
        }

        // The effects ring on after the voices stop, until nothing has come
        // out of them for longer than the longest delay; then they cost nothing.
        if (anyVoice)
            silentSamples = 0;

        if (silentSamples < static_cast<int>(sampleRate * 2.0))
        {
            const auto peak = processEffects(left, right, run);
            silentSamples = peak > 0.00003f || anyVoice ? 0 : silentSamples + run;
        }

        left += run;
        right += run;
        numSamples -= run;
        controlCountdown -= run;
    }
}

float SynthEngine::stepEnvelope(Envelope& envelope, const EnvelopeRates& rates) noexcept
{
    switch (envelope.stage)
    {
        case Envelope::Stage::attack:
            envelope.level += (attackTarget - envelope.level) * rates.attack;

            if (envelope.level >= 1.0f)
            {
                envelope.level = 1.0f;
                envelope.stage = Envelope::Stage::decay;
            }

            break;

        case Envelope::Stage::decay:
            envelope.level += (rates.sustain - envelope.level) * rates.decay;
            break;

        case Envelope::Stage::release:
            envelope.level -= envelope.level * rates.release;

            if (envelope.level < idleLevel)
                envelope.kill();

            break;

        case Envelope::Stage::idle:
            break;
    }

    return envelope.level;
}

SynthEngine::EnvelopeRates SynthEngine::ratesFor(int attackParam, double stepRate) const noexcept
{
    const auto first = static_cast<size_t>(attackParam);

    // `times` is how many time constants fit in the stage: the attack stops
    // part way to its target, decay and release fall by 60 dB.
    const auto rate = [stepRate] (float milliseconds, double times)
    {
        return static_cast<float>(1.0 - std::exp(-times / juce::jmax(1.0, milliseconds * 0.001 * stepRate)));
    };

    return { rate(smooth[first], std::log(attackTarget / (attackTarget - 1.0f))),
             rate(smooth[first + 1], std::log(1000.0)),
             smooth[first + 2],
             rate(smooth[first + 3], std::log(1000.0)) };
}

void SynthEngine::updateLfo(int index)
{
    auto& lfo = lfos[static_cast<size_t>(index)];
    const auto base = static_cast<size_t>(index == 0 ? lfo1Shape : lfo2Shape);
    const auto shape = static_cast<LfoShape>(juce::roundToInt(target[base]));

    lfo.phase += smooth[base + 1] * static_cast<float>(controlInterval / sampleRate);

    if (lfo.phase >= 1.0f)
    {
        lfo.phase -= std::floor(lfo.phase);
        lfo.held = random.nextBipolar();
    }

    auto value = 0.0f;

    switch (shape)
    {
        case LfoShape::sine:     value = fastSine(lfo.phase); break;
        case LfoShape::triangle: value = 1.0f - 4.0f * std::abs(wrap(lfo.phase + 0.25f) - 0.5f); break;
        case LfoShape::saw:      value = 2.0f * lfo.phase - 1.0f; break;
        case LfoShape::square:   value = lfo.phase < 0.5f ? 1.0f : -1.0f; break;
        case LfoShape::random:   value = lfo.held; break;
    }

    // Rounded a little: a square or a held step straight to the volume clicks.
    const auto previous = lfo.value.load(std::memory_order_relaxed);
    const auto softened = previous + (value - previous) * 0.35f;
    lfo.value.store(shape == LfoShape::sine || shape == LfoShape::triangle ? value : softened,
                    std::memory_order_relaxed);
}

void SynthEngine::updateControls()
{
    const auto snapping = snapValues;

    for (size_t i = 0; i < smooth.size(); ++i)
    {
        if (snapping || getParamInfo(static_cast<int>(i)).stepped)
            smooth[i] = target[i];
        else
            smooth[i] += (target[i] - smooth[i]) * smoothing;
    }

    const auto stepRate = sampleRate / controlInterval;
    ampRates = ratesFor(ampAttack, sampleRate);
    modRates = ratesFor(modAttack, stepRate);

    // Unison: equal power whatever the count, the copies panned in pairs.
    numUnison = juce::jlimit(1, maxUnison, juce::roundToInt(target[unisonVoices]));
    const auto copyGain = 1.0f / std::sqrt(static_cast<float>(numUnison));

    for (int i = 0; i < numUnison; ++i)
    {
        const auto index = static_cast<size_t>(i);
        // Two copies sit either side of the note rather than one on it.
        const auto shape = numUnison == 2 ? (i == 0 ? 0.5f : -0.5f) : detuneShape[i];
        const auto pan = juce::jlimit(-1.0f, 1.0f, (numUnison == 2 ? shape * 2.0f : shape) * smooth[unisonSpread]);
        unisonRatio[index] = semitonesToRatio(shape * smooth[unisonDetune] * 0.01f);
        unisonLeft[index] = copyGain * std::sqrt(0.5f * (1.0f - pan)) * juce::MathConstants<float>::sqrt2;
        unisonRight[index] = copyGain * std::sqrt(0.5f * (1.0f + pan)) * juce::MathConstants<float>::sqrt2;
    }

    // Modulation ------------------------------------------------------------
    const auto stepSeconds = static_cast<float>(1.0 / stepRate);
    wheelPhase = wrap(wheelPhase + 5.5f * stepSeconds);
    wowPhase = wrap(wowPhase + 0.63f * stepSeconds);
    smoothBend += (bend - smoothBend) * smoothing;

    sharedPitch = smoothBend * target[bendRange]
                + 0.5f * modWheel * fastSine(wheelPhase)
                + 0.06f * smooth[drift] * smooth[drift] * fastSine(wowPhase);
    sharedCutoff = 0.0f;
    sharedWidth = 0.0f;
    previousGain = sharedGain;
    previousPan = sharedPan;
    sharedGain = 1.0f;
    sharedPan = 0.0f;

    for (int i = 0; i < 2; ++i)
    {
        updateLfo(i);

        const auto base = static_cast<size_t>(i == 0 ? lfo1Shape : lfo2Shape);
        const auto amount = smooth[base + 2];
        const auto value = lfos[static_cast<size_t>(i)].value.load(std::memory_order_relaxed);

        switch (static_cast<LfoTarget>(juce::roundToInt(target[base + 3])))
        {
            // Squared, so the first half of the knob is all vibrato.
            case LfoTarget::pitch:  sharedPitch += 12.0f * amount * std::abs(amount) * value; break;
            case LfoTarget::cutoff: sharedCutoff += 4.0f * amount * value; break;
            case LfoTarget::width:  sharedWidth += 0.45f * amount * value; break;
            case LfoTarget::volume: sharedGain *= 1.0f - std::abs(amount) * (0.5f + 0.5f * (amount < 0.0f ? -value : value)); break;
            case LfoTarget::pan:    sharedPan = juce::jlimit(-1.0f, 1.0f, sharedPan + amount * value); break;
        }
    }

    if (snapping)
    {
        previousGain = sharedGain;
        previousPan = sharedPan;
        delaySamples = smooth[delayTime] * 0.001f * static_cast<float>(sampleRate);
        masterGain = juce::Decibels::decibelsToGain(smooth[masterVolume], -48.0f);
    }

    // Per voice, whatever only has to move at this rate ----------------------
    for (auto& voice : voices)
    {
        if (! voice.isActive())
            continue;

        stepEnvelope(voice.mod, modRates);

        if (! juce::exactlyEqual(voice.glideStep, 0.0f))
        {
            const auto goal = static_cast<float>(voice.note);
            voice.currentNote += voice.glideStep;

            if ((voice.glideStep > 0.0f) == (voice.currentNote >= goal))
            {
                voice.currentNote = goal;
                voice.glideStep = 0.0f;
            }
        }

        if (--voice.driftCountdown <= 0)
        {
            voice.driftTarget = random.nextBipolar();
            voice.driftCountdown = static_cast<int>(stepRate * (0.15 + 0.35 * random.nextFloat()));
        }

        voice.driftValue += (voice.driftTarget - voice.driftValue) * juce::jmin(1.0f, 4.0f * stepSeconds);
    }

    if (smooth[reverbMix] > 0.0005f)
    {
        juce::Reverb::Parameters settings;
        settings.roomSize = 0.35f + 0.63f * smooth[reverbSize];
        settings.damping = 0.45f;
        settings.wetLevel = smooth[reverbMix] * 0.5f;
        settings.dryLevel = 0.5f;       // juce::Reverb doubles it
        settings.width = 1.0f;
        reverb.setParameters(settings);

        if (! reverbRunning)
            reverb.reset();

        reverbRunning = true;
    }
    else
    {
        reverbRunning = false;
    }

    snapValues = false;
}

void SynthEngine::renderVoice(Voice& voice, float* left, float* right, int numSamples)
{
    float sideLeft[controlInterval] = {};
    float sideRight[controlInterval] = {};

    const auto driftPitch = voice.driftValue * smooth[drift] * 0.22f;
    const auto pitch = voice.currentNote + sharedPitch + driftPitch;
    const auto perSample = 1.0f / static_cast<float>(sampleRate);

    const auto oscillator = [&] (size_t base, std::array<float, maxUnison>& phases)
    {
        const auto level = smooth[base + 5];

        if (level <= 0.0001f)
            return;

        const auto note = pitch + 12.0f * smooth[base + 1] + smooth[base + 2] + 0.01f * smooth[base + 3];
        const auto width = juce::jlimit(0.04f, 0.96f, smooth[base + 4] + sharedWidth);
        addOscillator<maxUnison>(static_cast<Wave>(juce::roundToInt(target[base])), phases, numUnison,
                                 unisonRatio, unisonLeft, unisonRight,
                                 noteToHertz(note) * perSample, width, level,
                                 sideLeft, sideRight, numSamples);
    };

    oscillator(osc1Wave, voice.phase1);
    oscillator(osc2Wave, voice.phase2);

    if (smooth[subLevel] > 0.0001f)
    {
        const auto step = juce::jmin(0.45f, noteToHertz(pitch - 12.0f) * perSample);

        for (int i = 0; i < numSamples; ++i)
        {
            const auto value = fastSine(voice.subPhase) * smooth[subLevel];
            sideLeft[i] += value;
            sideRight[i] += value;
            voice.subPhase = wrap(voice.subPhase + step);
        }
    }

    if (smooth[noiseLevel] > 0.0001f)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            sideLeft[i] += random.nextBipolar() * smooth[noiseLevel] * 0.7f;
            sideRight[i] += random.nextBipolar() * smooth[noiseLevel] * 0.7f;
        }
    }

    // Filter -----------------------------------------------------------------
    const auto kind = static_cast<FilterKind>(juce::roundToInt(target[filterType]));
    const auto octaves = sharedCutoff
                       + 6.0f * smooth[filterEnvAmount] * voice.mod.level
                       + smooth[filterKeyTrack] * (voice.currentNote - 60.0f) * (1.0f / 12.0f)
                       + 0.15f * smooth[drift] * voice.driftValue;
    const auto cutoff = juce::jlimit(16.0f, static_cast<float>(sampleRate) * 0.45f,
                                     smooth[filterCutoff] * std::exp2(octaves));
    const auto goalG = std::tan(juce::MathConstants<float>::pi * cutoff * perSample);

    if (voice.filterG < 0.0f)
        voice.filterG = goalG;

    auto g = voice.filterG;
    const auto stepG = (goalG - g) / static_cast<float>(numSamples);
    voice.filterG = goalG;

    // Two second-order stages make the 24 dB slope, tuned as one Butterworth
    // when the resonance is down; the second alone carries the peak.
    const auto resonance = smooth[filterResonance];
    const auto peakK = std::pow(0.04f, resonance);
    const auto k1 = kind == FilterKind::low24 ? 1.848f : 1.414f * peakK;
    const auto k2 = 0.765f * peakK;
    const auto driveGain = 1.0f + 7.0f * smooth[filterDrive] * smooth[filterDrive];
    const auto driveMakeup = 1.0f / std::sqrt(driveGain);
    // A resonant peak is louder than the note: hand some of that back.
    const auto inputGain = 1.0f - 0.45f * resonance;
    const auto driven = smooth[filterDrive] > 0.0005f;

    const auto stage = [] (FilterState& s, float input, float gain, float k, float& low, float& band)
    {
        const auto a1 = 1.0f / (1.0f + gain * (gain + k));
        const auto a2 = gain * a1;
        const auto v3 = input - s.b;
        band = a1 * s.a + a2 * v3;
        low = s.b + a2 * s.a + gain * a2 * v3;
        s.a = 2.0f * band - s.a;
        s.b = 2.0f * low - s.b;
    };

    const auto gainFrom = previousGain, gainStep = (sharedGain - previousGain) / controlInterval;
    const auto panFrom = previousPan, panStep = (sharedPan - previousPan) / controlInterval;
    const auto offset = controlInterval - controlCountdown;
    const auto velocity = 1.0f - smooth[velocityAmount] * (1.0f - voice.velocity * voice.velocity);

    for (int i = 0; i < numSamples; ++i)
    {
        g += stepG;

        float sides[2] = { sideLeft[i] * inputGain, sideRight[i] * inputGain };

        for (size_t channel = 0; channel < 2; ++channel)
        {
            auto input = sides[channel];

            if (driven)
                input = softSaturate(input * driveGain) * driveMakeup;

            auto& states = voice.filter[channel];
            float low = 0.0f, band = 0.0f;
            stage(states[0], input, g, k1, low, band);

            switch (kind)
            {
                case FilterKind::low24:
                {
                    float low2 = 0.0f, band2 = 0.0f;
                    stage(states[1], low, g, k2, low2, band2);
                    sides[channel] = low2;
                    break;
                }

                case FilterKind::low12: sides[channel] = low; break;
                case FilterKind::band:  sides[channel] = band * k1; break;
                case FilterKind::high:  sides[channel] = input - k1 * band - low; break;
            }
        }

        const auto along = static_cast<float>(offset + i);
        const auto pan = panFrom + panStep * along;
        const auto level = stepEnvelope(voice.amp, ampRates) * velocity * voiceGain * (gainFrom + gainStep * along);
        left[i] += sides[0] * level * juce::jmin(1.0f, 1.0f - pan);
        right[i] += sides[1] * level * juce::jmin(1.0f, 1.0f + pan);
    }
}

float SynthEngine::processEffects(float* left, float* right, int numSamples)
{
    // Chorus: two taps a quarter turn apart, one to each side ---------------
    const auto chorusAmount = smooth[chorusMix];
    const auto chorusStep = smooth[chorusRate] / static_cast<float>(sampleRate);
    const auto chorusSize = static_cast<int>(chorusLeft.size());
    const auto chorusCentre = 0.012f * static_cast<float>(sampleRate);
    const auto chorusDepth = 0.005f * static_cast<float>(sampleRate);

    for (int i = 0; i < numSamples; ++i)
    {
        chorusLeft[static_cast<size_t>(chorusPosition)] = left[i];
        chorusRight[static_cast<size_t>(chorusPosition)] = right[i];

        if (chorusAmount > 0.0005f)
        {
            const auto wetLeft = readDelay(chorusLeft, chorusPosition, chorusCentre + chorusDepth * fastSine(chorusPhase));
            const auto wetRight = readDelay(chorusRight, chorusPosition,
                                            chorusCentre + chorusDepth * fastSine(wrap(chorusPhase + 0.25f)));
            const auto dry = 1.0f - 0.35f * chorusAmount;
            left[i] = left[i] * dry + wetLeft * chorusAmount * 0.7f;
            right[i] = right[i] * dry + wetRight * chorusAmount * 0.7f;
        }

        chorusPhase = wrap(chorusPhase + chorusStep);
        chorusPosition = chorusPosition + 1 == chorusSize ? 0 : chorusPosition + 1;
    }

    // Delay: each side feeds the other, darker every time round -------------
    const auto delayAmount = smooth[delayMix];
    const auto feedback = smooth[delayFeedback];
    const auto delaySize = static_cast<int>(delayLeft.size());
    const auto delayGoal = juce::jlimit(1.0f, static_cast<float>(delaySize - 4),
                                        smooth[delayTime] * 0.001f * static_cast<float>(sampleRate));
    // Slid to rather than jumped to, which bends the repeats like a tape.
    const auto slide = static_cast<float>(1.0 - std::exp(-1.0 / (0.12 * sampleRate)));
    const auto damping = static_cast<float>(1.0 - std::exp(-juce::MathConstants<double>::twoPi * 4500.0 / sampleRate));
    const auto delaying = delayAmount > 0.0005f;

    for (int i = 0; i < numSamples; ++i)
    {
        delaySamples += (delayGoal - delaySamples) * slide;

        const auto wetLeft = readDelay(delayLeft, delayPosition, delaySamples);
        const auto wetRight = readDelay(delayRight, delayPosition, delaySamples);
        delayDampLeft += (wetLeft - delayDampLeft) * damping;
        delayDampRight += (wetRight - delayDampRight) * damping;

        // Nothing goes in while it is off, so turning it up later does not
        // bring back something played a minute ago.
        const auto mono = delaying ? 0.5f * (left[i] + right[i]) : 0.0f;
        delayLeft[static_cast<size_t>(delayPosition)] = mono + delayDampRight * feedback;
        delayRight[static_cast<size_t>(delayPosition)] = delayDampLeft * feedback;

        left[i] += delayDampLeft * delayAmount;
        right[i] += delayDampRight * delayAmount;
        delayPosition = delayPosition + 1 == delaySize ? 0 : delayPosition + 1;
    }

    if (reverbRunning)
        reverb.processStereo(left, right, numSamples);

    const auto gainGoal = smooth[masterVolume] <= -47.9f
        ? 0.0f : juce::Decibels::decibelsToGain(smooth[masterVolume], -48.0f);
    const auto gainStep = (gainGoal - masterGain) / static_cast<float>(juce::jmax(1, numSamples));

    auto peak = 0.0f;

    for (int i = 0; i < numSamples; ++i)
    {
        // Before the volume: a tail under a fader that is down is still a tail.
        peak = juce::jmax(peak, std::abs(left[i]), std::abs(right[i]));
        masterGain += gainStep;
        left[i] = softLimit(left[i] * masterGain);
        right[i] = softLimit(right[i] * masterGain);
    }

    masterGain = gainGoal;
    return peak;
}

} // namespace djr::synth
