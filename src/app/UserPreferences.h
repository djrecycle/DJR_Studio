#pragma once

#include "ui/Theme.h"

#include <juce_core/juce_core.h>

namespace djr
{

/** What the Preferences dialog lets the user choose and keep: the look, and how
    the app behaves for them. One value, so that "as saved", "as shown right
    now" and "as it was when the dialog opened" can be compared and put back.

    The audio device, MIDI inputs and plugin folders are not here: those take
    effect by being opened or scanned, and are saved where that happens.
*/
struct UserPreferences
{
    ThemeVariant theme = ThemeVariant::neonDark;
    bool tooltips = true;
    /** The user's own choice for the playlist. The piano roll suspends it
        while it is open; that is not a change of mind and never ends up here.
    */
    bool autoScroll = true;
    bool autoOpenEditor = true;
    /** UiScale::autoChoice or a percentage. */
    int scaleChoice = 0;
    bool indonesian = false;
    bool typingKeyboard = true;
    bool simpleKeymap = false;
    int typingOctave = 4;

    bool operator== (const UserPreferences& other) const noexcept;
    bool operator!= (const UserPreferences& other) const noexcept { return ! (*this == other); }

    /** As the settings file keeps them. */
    juce::StringPairArray toValues() const;
    /** Anything missing or out of range reads as the default. */
    static UserPreferences fromValues(const juce::StringPairArray& values);

    static UserPreferences load();
    void save() const;
    /** As a session keeps them, with anything it does not say taken from what
        the user has saved for the app.
    */
    static UserPreferences forSession(const juce::StringPairArray& sessionSettings);
};

/** Whether the app is showing tooltips now - set by the app as the preference
    changes, read by windows of their own (a built-in plugin's), each of which
    needs its own tooltip window: one only shows tips in the window it is in. */
namespace Tooltips
{
    bool areOn() noexcept;
    void setOn(bool shouldShow) noexcept;
}

} // namespace djr
