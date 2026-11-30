#pragma once

#include "project/Sessions.h"
#include "ui/DJRLookAndFeel.h"
#include "ui/SessionChooser.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace djr
{

/** The session chooser in a window of its own: before the studio exists, and
    over it when another session is wanted.
*/
class SessionWindow final : public juce::DocumentWindow
{
public:
    /** Called with what was picked, or nullptr when nothing was. The window is
        done by then and may be deleted from in here.
    */
    using Done = std::function<void(const Sessions::Choice*)>;

    /** `over` is what the window belongs to, and blocks; nullptr at startup. */
    SessionWindow(SessionChooser::Page page, juce::Component* over, Done done);
    ~SessionWindow() override;

    void closeButtonPressed() override;

private:
    void finish(const Sessions::Choice* choice);

    DJRLookAndFeel ownLookAndFeel;
    SessionChooser* chooser = nullptr;
    Done onDone;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SessionWindow)
};

} // namespace djr
