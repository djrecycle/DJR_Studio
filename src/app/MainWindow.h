#pragma once

#include "UserPreferences.h"
#include "project/Sessions.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace djr
{

class MainWindow final : public juce::DocumentWindow
{
public:
    /** Opens `session`, or makes it, with `preferences` already in force. */
    MainWindow(juce::String name, const UserPreferences& preferences, const Sessions::Choice& session);
    ~MainWindow() override;

    void closeButtonPressed() override;

    /** Calls `onClose` once it is fine to close: at once when everything is
        saved, after asking when it is not, never if the user cancels.
    */
    void requestClose(std::function<void()> onClose);

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainWindow)
};

} // namespace djr
