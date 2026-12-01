#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <vector>

namespace djr
{

class SynthProcessor;

/** DJR Synth's front panel.

    Drawn in the studio's own language - its surfaces, its channel colours, the
    mixer's tinted cards - but laid out as an instrument: each module has its
    colour and a small screen showing what it is doing, with the signal running
    left to right and a keyboard along the bottom.

    Nothing here holds a value of its own. Every control reads its parameter
    back on one timer, so automation, a preset and a mouse all look the same.
*/
class SynthEditor final : public juce::AudioProcessorEditor,
                          private juce::Timer
{
public:
    explicit SynthEditor(SynthProcessor& processorToEdit);
    ~SynthEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    /** Catches every control up with its parameter. The timer does this while
        the panel is on screen.
    */
    void refreshControls();

    /** Something on the panel that shows a parameter. */
    class Control : public juce::Component
    {
    public:
        virtual void refresh() = 0;
    };

private:
    class PresetBar;
    class Scope;
    class Keys;

    /** One module: a tinted card with its title. */
    struct Module
    {
        juce::String title;
        /** Asked for while painting, so a theme change is picked up. */
        juce::Colour (*colour)();
        juce::Rectangle<int> bounds;
    };

    enum ModuleIndex
    {
        moduleOsc1 = 0, moduleOsc2, moduleUnison, moduleMix, moduleFilter,
        moduleAmp, moduleMod, moduleLfo1, moduleLfo2,
        moduleVoice, moduleChorus, moduleDelay, moduleReverb, moduleMaster, numModules
    };

    void timerCallback() override;

    Control& add(std::unique_ptr<Control> control);
    Control& knob(int parameter, const char* caption, ModuleIndex module);

    SynthProcessor& synthProcessor;
    std::vector<Module> modules;
    std::vector<std::unique_ptr<Control>> controls;

    std::unique_ptr<PresetBar> presetBar;
    std::unique_ptr<Scope> scope;
    std::unique_ptr<Keys> keys;

    /** The controls by module, in the order resized() lays them out. */
    struct OscControls { Control* wave; Control* screen; std::vector<Control*> knobs; };
    struct LfoControls { Control* shape; Control* screen; Control* target; std::vector<Control*> knobs; };

    OscControls osc[2];
    LfoControls lfo[2];
    Control* filterType = nullptr;
    Control* filterScreen = nullptr;
    Control* envelopeScreen[2] {};
    Control* voiceMode = nullptr;
    std::vector<Control*> unisonKnobs, mixKnobs, filterKnobs, envelopeKnobs[2],
                          voiceKnobs, chorusKnobs, delayKnobs, reverbKnobs, masterKnobs;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SynthEditor)
};

} // namespace djr
