#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

namespace djr
{

/** Hands the keyboard to a plugin's embedded window, when asked to.

    JUCE keeps the X input focus on a window of its own and passes keys on only
    to plugins that speak XEmbed. A Qt plugin does not, so nothing could be
    typed into it - a preset's name, for one, without which synthv1 never
    enables its Save button. Giving it the focus for good is no answer either:
    the typing keyboard and the transport keys live on this side.
*/
class PluginKeyboard final : private juce::Timer
{
public:
    /** `editorToUse` is asked for the plugin's editor every time, as it can be
        replaced, or be without a window while another page is showing.
    */
    explicit PluginKeyboard(std::function<juce::Component*()> editorToUse);
    ~PluginKeyboard() override;

    void setEnabled(bool shouldBeEnabled);
    bool isEnabled() const noexcept { return isTimerRunning(); }

    /** True while some plugin has the keys: what is typed is not a tune. */
    static bool isInUse() noexcept;

    enum class Step { nothing, giveToPlugin, pluginHasIt };

    /** What to do about where the focus is: in the window the plugin is in, or
        in the plugin itself. A text box of ours in that window keeps it.
    */
    static Step nextStep(bool inWindow, bool inPlugin, bool typingHere) noexcept;

    /** For a panel this app draws itself (DJR Drums'): whether it has the
        keys, given whether it has the focus and a text box of ours does.
    */
    static bool ownPanelHasKeys(bool panelFocused, bool typingHere) noexcept;

private:
    void timerCallback() override;
    void setInUse(bool nowInUse);

    struct Connection;
    std::function<juce::Component*()> getEditor;
    std::unique_ptr<Connection> connection;
    bool inUse = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginKeyboard)
};

} // namespace djr
