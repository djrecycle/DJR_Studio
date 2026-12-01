#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <atomic>
#include <memory>
#include <vector>

namespace djr
{

/** The generator page of a plugin that has no GUI of its own.

    Every automatable parameter gets a control picked by what it is: a knob for
    a range, a switch for an on/off, a list for a set of named choices. Laid
    out as a grid, grouped the way the plugin groups them, that reflows to
    whatever width it is given and scrolls when there is more than fits.

    Stands in for juce::GenericAudioProcessorEditor, which shows the same
    parameters as one long column of plain sliders.
*/
class ParameterPanel final : public juce::Component,
                             private juce::AudioProcessorListener,
                             private juce::Timer
{
public:
    enum class ControlKind { knob, toggle, choice };

    explicit ParameterPanel(juce::AudioProcessor& processor);
    ~ParameterPanel() override;

    static ControlKind controlKindFor(const juce::AudioProcessorParameter& parameter);
    /** Whether the parameter's range runs the same distance either side of
        zero (pan, detune), going by the values the plugin itself prints at the
        two ends. Its knob then fills from the middle instead of the left.
    */
    static bool isBipolar(const juce::AudioProcessorParameter& parameter);
    static int columnsFor(int numControls, int availableWidth) noexcept;

    int getNumControls() const noexcept;
    /** The size that shows the panel without wasting the window - not the size
        it currently has, which follows the window.
    */
    juce::Point<int> getPreferredSize() const noexcept { return preferredSize; }
    /** Reads every parameter back into its control, shown or not. */
    void refreshAll();

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class Cell;
    class Content;

    void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override {}
    void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails& details) override;
    void timerCallback() override;

    juce::AudioProcessor& audioProcessor;
    std::unique_ptr<Content> content;
    juce::Viewport viewport;
    juce::Point<int> preferredSize;
    /** Set from whichever thread the plugin calls back on, read by the timer. */
    std::atomic<bool> infoChanged { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ParameterPanel)
};

} // namespace djr
