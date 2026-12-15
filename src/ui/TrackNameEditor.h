#pragma once

#include "Icons.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace djr
{

/** A name being edited where it stands: the text, a tick that keeps it and a
    cross that does not. Enter and Escape do the same from the keyboard.

    Built once and shown over whichever name is being edited, so nothing is
    ever destroyed from inside its own callback.
*/
class TrackNameEditor final : public juce::Component
{
public:
    TrackNameEditor();

    /** Shows itself with `name` selected, ready to be typed over. `onNewName`
        is called at most once, with a name that is not empty and not the one
        it started with - never when the edit is cancelled. With `allowEmpty`
        an empty name is passed on too: for names that have a default to go back to.
    */
    void begin(const juce::String& name, std::function<void(const juce::String& newName)> onNewName,
               bool allowEmpty = false);
    /** Ends the edit, keeping what was typed or not. Does nothing when idle. */
    void finish(bool keep);
    bool isEditing() const noexcept { return editing; }

    juce::TextEditor& getTextEditor() noexcept { return text; }

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class IconButton final : public juce::Button
    {
    public:
        IconButton(const juce::String& tooltip, Icon iconToShow, bool positive);
        void paintButton(juce::Graphics& g, bool highlighted, bool down) override;

    private:
        Icon icon;
        bool isPositive;
    };

    juce::TextEditor text;
    IconButton keepButton;
    IconButton cancelButton;
    juce::String originalName;
    std::function<void(const juce::String&)> callback;
    bool editing = false;
    bool emptyAllowed = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TrackNameEditor)
};

} // namespace djr
