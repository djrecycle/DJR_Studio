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
    /** Builds the studio with `preferences` already in force - not yet on
        screen, and with nothing open: see open(). */
    MainWindow(juce::String name, const UserPreferences& preferences);

    /** Opens `session`, or makes it, without showing the window: shown
        first, it sat black until the project had loaded. */
    void open(const Sessions::Choice& session);
    /** Puts the window on screen, at its size, maximised on a small screen. */
    void show();

    /** The project opened is in the studio, so showing it shows the project. */
    bool isProjectApplied() const;
    /** And all it asked for - its plugins included - has arrived. */
    bool isSessionSettled() const;
    /** Drawn on screen at the size it was shown at - maximised, on a small
        screen - not merely put there. */
    bool hasBeenDrawn();
    ~MainWindow() override;

    void closeButtonPressed() override;

    /** Calls `onClose` once it is fine to close: at once when everything is
        saved, after asking when it is not, never if the user cancels.
    */
    void requestClose(std::function<void()> onClose);

private:
    juce::Rectangle<int> userArea;
    int paintsWhenSized = -1;
    juce::Rectangle<int> shownSize;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainWindow)
};

} // namespace djr
