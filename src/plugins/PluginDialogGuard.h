#pragma once

#include <juce_core/juce_core.h>

#include <cstdint>
#include <vector>

namespace djr
{

/** Keeps a plugin's own modal dialog reachable while it is open.

    A Qt plugin (synthv1, drumkv1 and their siblings) opens its "Load preset"
    or "Save preset" dialog from inside JUCE's LV2 idle callback and runs it
    there until the user answers. Until then this app's message thread is not
    running at all - and the plugin, embedded in a window it did not make,
    cannot tell the window manager which window the dialog belongs to. So one
    click on the plugin window or the studio raises that window over the
    dialog: the app no longer answers to anything, and the dialog that would
    set it free is out of sight.

    This watches from a thread and an X connection of its own, since the
    message thread is exactly what is not available, and hands the focus back
    to the dialog whenever another window of this process takes it.
*/
class PluginDialogGuard final : private juce::Thread
{
public:
    PluginDialogGuard();
    ~PluginDialogGuard() override;

    struct Window
    {
        std::uint32_t id = 0;
        /** Belongs to this process. */
        bool ours = false;
        /** Says it is modal, which no JUCE window ever does. */
        bool modal = false;
    };

    /** The dialog to bring to the front, or 0 to leave everything as it is:
        the newest modal window of ours, if one of our other windows is the
        active one. Windows of other applications are none of our business.
        `windows` is in the order they were opened.
    */
    static std::uint32_t dialogToRaise(const std::vector<Window>& windows, std::uint32_t active);

private:
    void run() override;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginDialogGuard)
};

} // namespace djr
