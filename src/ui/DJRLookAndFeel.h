#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace djr
{

/** Application-wide look and feel so that JUCE's stock widgets (scrollbars, popup
    menus, tooltips, resizer bars, file choosers) match the DJR_Studio shell.
*/
class DJRLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    DJRLookAndFeel();

    /** Re-applies every colour after a theme variant change. */
    void refreshColours();

    void drawStretchableLayoutResizerBar(juce::Graphics& g,
                                         int w,
                                         int h,
                                         bool isVerticalBar,
                                         bool isMouseOver,
                                         bool isMouseDragging) override;

    void drawScrollbar(juce::Graphics& g,
                       juce::ScrollBar& scrollbar,
                       int x,
                       int y,
                       int width,
                       int height,
                       bool isScrollbarVertical,
                       int thumbStartPosition,
                       int thumbSize,
                       bool isMouseOver,
                       bool isMouseDown) override;

    bool areScrollbarButtonsVisible() override;
    int getDefaultScrollbarWidth() override;

    juce::Font getPopupMenuFont() override;
    void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override;

    void drawTooltip(juce::Graphics& g, const juce::String& text, int width, int height) override;

    // Message boxes and small dialogs (Save changes?, Export, Rename...) -----
    /** Gives a dialog its rounded corners, a soft shadow and a dimmed app
        behind it, by opening it inside the window of `near` (or the active
        one) rather than as a window of its own: the app's JUCE is built
        without see-through desktop windows on Linux, so a desktop window's
        corners can only be square. Call straight after making an
        AlertWindow with new; the ones AlertWindow::showAsync() makes get it
        here already. With no window to open in, it stays as it was. */
    static void makeRounded(juce::AlertWindow& alert, juce::Component* near = nullptr);
    juce::AlertWindow* createAlertWindow(const juce::String& title, const juce::String& message, const juce::String& button1,
                                         const juce::String& button2, const juce::String& button3,
                                         juce::MessageBoxIconType iconType, int numButtons,
                                         juce::Component* associatedComponent) override;
    void drawAlertBox(juce::Graphics& g, juce::AlertWindow& alert, const juce::Rectangle<int>& textArea,
                      juce::TextLayout& textLayout) override;
    int getAlertWindowButtonHeight() override;
    juce::Font getAlertWindowTitleFont() override;
    juce::Font getAlertWindowMessageFont() override;
    juce::Font getAlertWindowFont() override;
    juce::Array<int> getWidthsForTextButtons(juce::AlertWindow& alert, const juce::Array<juce::TextButton*>& buttons) override;

    /** A dialog's buttons: the one Return presses filled with the accent, the
        rest outlined. Buttons anywhere else keep JUCE's look. */
    void drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& backgroundColour,
                              bool highlighted, bool down) override;
    void drawButtonText(juce::Graphics& g, juce::TextButton& button, bool highlighted, bool down) override;
    juce::Font getTextButtonFont(juce::TextButton& button, int buttonHeight) override;

    /** A dialog's text field, rounded, with the accent round it while typing. */
    void fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor) override;
    void drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor) override;
    /** A dialog's drop-down, in the dialog's own type. */
    juce::Font getComboBoxFont(juce::ComboBox& box) override;
    void drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown, int buttonX, int buttonY,
                      int buttonW, int buttonH, juce::ComboBox& box) override;
    juce::Rectangle<int> getTooltipBounds(const juce::String& tipText, juce::Point<int> screenPos,
                                          juce::Rectangle<int> parentArea) override;
};

} // namespace djr
