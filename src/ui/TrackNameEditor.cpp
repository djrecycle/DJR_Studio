#include "TrackNameEditor.h"

#include "Theme.h"

#include <utility>

namespace djr
{

TrackNameEditor::IconButton::IconButton(const juce::String& tooltip, Icon iconToShow, bool positive)
    : juce::Button(tooltip), icon(iconToShow), isPositive(positive)
{
    setTooltip(tooltip);
    setMouseCursor(juce::MouseCursor::PointingHandCursor);

    // Pressing it must not take the keyboard off the text first: losing that
    // ends the edit, before the button has said which way.
    setWantsKeyboardFocus(false);
    setMouseClickGrabsKeyboardFocus(false);
}

void TrackNameEditor::IconButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    const auto tint = isPositive ? Theme::green() : Theme::pink();

    g.setColour(tint.withAlpha(down ? 0.45f : highlighted ? 0.32f : 0.16f));
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 3.0f);
    g.setColour(tint);
    Icons::draw(g, icon, getLocalBounds().toFloat().withSizeKeepingCentre(12.0f, 12.0f), 1.8f);
}

TrackNameEditor::TrackNameEditor()
    : keepButton(TRANS("Save name (Enter)"), Icon::check, true),
      cancelButton(TRANS("Cancel (Esc)"), Icon::close, false)
{
    text.setFont(Theme::ui(14.5f, true));
    text.setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
    text.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    text.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
    text.setJustification(juce::Justification::centredLeft);
    text.setIndents(4, 0);
    text.setInputRestrictions(64);
    text.setSelectAllWhenFocused(true);
    text.onReturnKey = [this] { finish(true); };
    text.onEscapeKey = [this] { finish(false); };

    // Clicking somewhere else in the app keeps the name, the way renaming
    // does everywhere else. Another application coming to the front does not:
    // looking something up is not finishing.
    text.onFocusLost = [this]
    {
        if (juce::Process::isForegroundProcess())
            finish(true);
    };
    addAndMakeVisible(text);

    keepButton.onClick = [this] { finish(true); };
    cancelButton.onClick = [this] { finish(false); };
    addAndMakeVisible(keepButton);
    addAndMakeVisible(cancelButton);
}

void TrackNameEditor::begin(const juce::String& name, std::function<void(const juce::String&)> onNewName,
                            bool allowEmpty)
{
    finish(true);

    emptyAllowed = allowEmpty;
    originalName = name;
    callback = std::move(onNewName);
    editing = true;

    text.setText(name, juce::dontSendNotification);
    setVisible(true);
    toFront(false);

    if (isShowing())
        text.grabKeyboardFocus();

    text.selectAll();
}

void TrackNameEditor::finish(bool keep)
{
    if (! editing)
        return;

    // First: hiding takes the keyboard away from the text, which lands here
    // again, and what the callback does may too.
    editing = false;

    const auto name = text.getText().trim();
    const auto onNewName = std::exchange(callback, nullptr);

    setVisible(false);

    if (keep && (name.isNotEmpty() || emptyAllowed) && name != originalName && onNewName)
        onNewName(name);
}

void TrackNameEditor::paint(juce::Graphics& g)
{
    g.setColour(Theme::inset());
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 4.0f);
    g.setColour(Theme::accent());
    g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 4.0f, 1.0f);
}

void TrackNameEditor::resized()
{
    auto area = getLocalBounds().reduced(3);
    const auto size = juce::jmin(20, area.getHeight());

    cancelButton.setBounds(area.removeFromRight(20).withSizeKeepingCentre(20, size));
    area.removeFromRight(2);
    keepButton.setBounds(area.removeFromRight(20).withSizeKeepingCentre(20, size));
    area.removeFromRight(2);
    text.setBounds(area);
}

} // namespace djr
