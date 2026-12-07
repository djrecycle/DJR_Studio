#include "DJRLookAndFeel.h"

#include "Icons.h"
#include "Theme.h"

namespace djr
{

namespace
{
    /** Header height of a dialog: the badge and title. Kept within the space
        JUCE's AlertWindow sets aside for its title and the blank line after
        it, so nothing below - fields, buttons - has to move. */
    constexpr int alertHeaderHeight = 54;
    constexpr int alertSidePadding = 20;
    constexpr float alertCornerRadius = 12.0f;

    bool isInAlert(const juce::Component& component)
    {
        return dynamic_cast<juce::AlertWindow*>(component.getParentComponent()) != nullptr;
    }

    bool isDefaultButton(const juce::Button& button)
    {
        return button.isRegisteredForShortcut(juce::KeyPress(juce::KeyPress::returnKey));
    }

    /** Where a dialog opens: the content of the window holding `near`, or of
        the active window of the app. Null when there is no such window. */
    juce::Component* dialogHostFor(juce::Component* near)
    {
        juce::Component* top = near != nullptr ? near->getTopLevelComponent() : nullptr;

        if (top == nullptr || dynamic_cast<juce::AlertWindow*>(top) != nullptr)
        {
            top = nullptr;

            for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
            {
                auto* window = juce::TopLevelWindow::getTopLevelWindow(i);

                if (window == nullptr || dynamic_cast<juce::AlertWindow*>(window) != nullptr || ! window->isShowing())
                    continue;

                if (top == nullptr || window->isActiveWindow())
                    top = window;
            }
        }

        if (top == nullptr || ! top->isShowing())
            return nullptr;

        if (auto* window = dynamic_cast<juce::ResizableWindow*>(top))
            if (auto* content = window->getContentComponent())
                return content;

        return top;
    }

    /** Dims the window behind an open dialog and draws its shadow, rounded as
        it is. Lives as long as the dialog, and goes with it. */
    class DialogBackdrop final : public juce::Component, private juce::ComponentListener, private juce::KeyListener
    {
    public:
        DialogBackdrop(juce::Component& dialogToFollow, juce::Component& hostToFill)
            : dialog(&dialogToFollow), host(&hostToFill)
        {
            setInterceptsMouseClicks(true, false);
            setBounds(host->getLocalBounds());
            host->addChildComponent(this);
            dialog->addComponentListener(this);
            dialog->addKeyListener(this);
            host->addComponentListener(this);
        }

        ~DialogBackdrop() override
        {
            if (dialog != nullptr)
            {
                dialog->removeComponentListener(this);
                dialog->removeKeyListener(this);
            }

            if (host != nullptr)
            {
                host->removeComponentListener(this);
                host->removeChildComponent(this);
            }
        }

        void paint(juce::Graphics& g) override
        {
            g.fillAll(juce::Colours::black.withAlpha(0.32f));

            if (dialog == nullptr)
                return;

            juce::Path shape;
            shape.addRoundedRectangle(dialog->getBounds().toFloat(), alertCornerRadius);
            juce::DropShadow(juce::Colours::black.withAlpha(0.55f), 26, { 0, 8 }).drawForPath(g, shape);
        }

    private:
        juce::Component::SafePointer<juce::Component> dialog, host;

        // Keys stop at the dialog. A window of its own kept them there; inside
        // the app's window a key the dialog has no use for would go on up to
        // the app - Delete taking out a clip behind "Save changes?". The
        // dialog still gets each one first: its buttons' Return and Escape.
        bool keyPressed(const juce::KeyPress& key, juce::Component* component) override
        {
            if (key.isKeyCode(juce::KeyPress::tabKey))
            {
                if (auto* focused = juce::Component::getCurrentlyFocusedComponent())
                    focused->moveKeyboardFocusToSibling(! key.getModifiers().isShiftDown());

                return true;
            }

            if (component != nullptr)
                component->keyPressed(key);

            return true;
        }

        bool keyStateChanged(bool, juce::Component*) override
        {
            return true;
        }

        void componentVisibilityChanged(juce::Component& component) override
        {
            if (&component != dialog.getComponent())
                return;

            // Centred in the window when it opens - JUCE centres it before it
            // has a parent, in desktop terms.
            if (dialog->isVisible())
                dialog->setCentrePosition(host->getLocalBounds().getCentre());

            setVisible(dialog->isVisible());
            toBehind(dialog);
        }

        void componentMovedOrResized(juce::Component& component, bool, bool) override
        {
            if (&component == host.getComponent())
                setBounds(host->getLocalBounds());

            repaint();
        }

        void componentParentHierarchyChanged(juce::Component& component) override
        {
            // Taken out of the window, or put elsewhere: nothing left to dim.
            if (&component == dialog.getComponent() && dialog->getParentComponent() != host.getComponent())
                juce::MessageManager::callAsync([safe = juce::Component::SafePointer<DialogBackdrop>(this)]
                                                {
                                                    delete safe.getComponent();
                                                });
        }

        void componentBeingDeleted(juce::Component&) override
        {
            delete this;
        }
    };

    /** The message alone. AlertWindow keeps it private, but describes itself
        as "<title>. <message>" for screen readers. */
    juce::String alertMessage(const juce::AlertWindow& alert)
    {
        const auto prefix = alert.getName() + ". ";
        const auto description = alert.getDescription();
        return description.startsWith(prefix) ? description.substring(prefix.length()) : juce::String();
    }
}

DJRLookAndFeel::DJRLookAndFeel()
{
    refreshColours();
}

void DJRLookAndFeel::refreshColours()
{
    setColourScheme({ Theme::windowBackground(), Theme::panel(), Theme::panelAlt(),
                      Theme::outlineStrong(), Theme::text(), Theme::accent(),
                      Theme::windowBackground(), Theme::accent(), Theme::text() });

    setColour(juce::ResizableWindow::backgroundColourId, Theme::windowBackground());
    setColour(juce::DocumentWindow::textColourId, Theme::text());

    setColour(juce::PopupMenu::backgroundColourId, Theme::panel());
    setColour(juce::PopupMenu::textColourId, Theme::textSoft());
    setColour(juce::PopupMenu::highlightedBackgroundColourId, Theme::control());
    setColour(juce::PopupMenu::highlightedTextColourId, Theme::text());
    setColour(juce::PopupMenu::headerTextColourId, Theme::accent());

    setColour(juce::TooltipWindow::backgroundColourId, Theme::panelAlt());
    setColour(juce::TooltipWindow::textColourId, Theme::textSoft());
    setColour(juce::TooltipWindow::outlineColourId, Theme::outlineStrong());

    setColour(juce::TextEditor::backgroundColourId, Theme::inset());
    setColour(juce::TextEditor::textColourId, Theme::text());
    setColour(juce::TextEditor::highlightColourId, Theme::accent().withAlpha(0.30f));
    setColour(juce::TextEditor::highlightedTextColourId, Theme::text());
    setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    setColour(juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
    setColour(juce::CaretComponent::caretColourId, Theme::accent());

    setColour(juce::ComboBox::backgroundColourId, Theme::control());
    setColour(juce::ComboBox::textColourId, Theme::text());
    setColour(juce::ComboBox::outlineColourId, Theme::outlineStrong());
    setColour(juce::ComboBox::arrowColourId, Theme::mutedText());
    setColour(juce::ComboBox::buttonColourId, Theme::control());

    setColour(juce::Label::textColourId, Theme::text());

    setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    setColour(juce::ListBox::outlineColourId, juce::Colours::transparentBlack);

    setColour(juce::ScrollBar::backgroundColourId, juce::Colours::transparentBlack);
    setColour(juce::ScrollBar::thumbColourId, Theme::outlineStrong());
    setColour(juce::ScrollBar::trackColourId, juce::Colours::transparentBlack);

    setColour(juce::TextButton::buttonColourId, Theme::control());
    setColour(juce::TextButton::buttonOnColourId, Theme::accent());
    setColour(juce::TextButton::textColourOffId, Theme::text());
    setColour(juce::TextButton::textColourOnId, Theme::windowBackground());

    setColour(juce::Slider::backgroundColourId, Theme::inset());
    setColour(juce::Slider::trackColourId, Theme::accent());
    setColour(juce::Slider::thumbColourId, Theme::text());
    setColour(juce::Slider::rotarySliderFillColourId, Theme::accent());
    setColour(juce::Slider::rotarySliderOutlineColourId, Theme::outlineStrong());
    setColour(juce::Slider::textBoxTextColourId, Theme::text());
    setColour(juce::Slider::textBoxBackgroundColourId, Theme::inset());
    setColour(juce::Slider::textBoxOutlineColourId, Theme::outlineStrong());

    setColour(juce::AlertWindow::backgroundColourId, Theme::panel());
    setColour(juce::AlertWindow::textColourId, Theme::text());
    setColour(juce::AlertWindow::outlineColourId, Theme::outlineStrong());

    setColour(juce::ToggleButton::textColourId, Theme::text());
    setColour(juce::ToggleButton::tickColourId, Theme::accent());
    setColour(juce::ToggleButton::tickDisabledColourId, Theme::outlineStrong());

    setColour(juce::GroupComponent::outlineColourId, Theme::outline());
    setColour(juce::GroupComponent::textColourId, Theme::mutedText());
}

void DJRLookAndFeel::drawStretchableLayoutResizerBar(juce::Graphics& g,
                                                     int w,
                                                     int h,
                                                     bool isVerticalBar,
                                                     bool isMouseOver,
                                                     bool isMouseDragging)
{
    if (! (isMouseOver || isMouseDragging))
        return;

    const auto bounds = juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h));
    const auto grip = isVerticalBar ? bounds.withSizeKeepingCentre(2.0f, bounds.getHeight() * 0.5f)
                                    : bounds.withSizeKeepingCentre(bounds.getWidth() * 0.5f, 2.0f);

    g.setColour(Theme::accent().withAlpha(isMouseDragging ? 0.9f : 0.5f));
    g.fillRoundedRectangle(grip, 1.0f);
}

void DJRLookAndFeel::drawScrollbar(juce::Graphics& g,
                                   juce::ScrollBar& scrollbar,
                                   int x,
                                   int y,
                                   int width,
                                   int height,
                                   bool isScrollbarVertical,
                                   int thumbStartPosition,
                                   int thumbSize,
                                   bool isMouseOver,
                                   bool isMouseDown)
{
    juce::ignoreUnused(scrollbar);

    if (thumbSize <= 0)
        return;

    auto thumb = isScrollbarVertical
        ? juce::Rectangle<int>(x, thumbStartPosition, width, thumbSize).reduced(3, 1)
        : juce::Rectangle<int>(thumbStartPosition, y, thumbSize, height).reduced(1, 3);

    auto colour = Theme::outlineStrong();
    if (isMouseDown)
        colour = Theme::accent().withAlpha(0.8f);
    else if (isMouseOver)
        colour = Theme::outlineStrong().brighter(0.4f);

    g.setColour(colour);
    g.fillRoundedRectangle(thumb.toFloat(), thumb.getWidth() * 0.5f);
}

bool DJRLookAndFeel::areScrollbarButtonsVisible()
{
    return false;
}

int DJRLookAndFeel::getDefaultScrollbarWidth()
{
    return 10;
}

juce::Font DJRLookAndFeel::getPopupMenuFont()
{
    return Theme::ui(13.5f);
}

void DJRLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height)
{
    // Every pixel, corners included. A popup menu is its own desktop window,
    // and JUCE makes it opaque because this background colour is: the corners
    // a rounded fill left out were never painted at all, and showed whatever
    // the X server had there - white or black specks on all four corners.
    const auto bounds = juce::Rectangle<int>(0, 0, width, height);

    g.setColour(Theme::panel());
    g.fillRect(bounds);
    g.setColour(Theme::outlineStrong());
    g.drawRect(bounds, 1);
}

juce::Rectangle<int> DJRLookAndFeel::getTooltipBounds(const juce::String& tipText,
                                                     juce::Point<int> screenPos,
                                                     juce::Rectangle<int> parentArea)
{
    // JUCE's default sits the tip 24 px to the right of the pointer and sizes
    // it with its own font, not the one drawTooltip() uses - so it floated
    // well away from the arrow and was wider than its text. Here it hangs
    // just under the cursor's tip, sized to the text it actually draws.
    const auto font = Theme::ui(12.0f);
    const auto width = juce::jmin(360, Theme::textWidth(font, tipText) + 18);
    const auto height = 22;
    constexpr int cursorHeight = 20;

    auto x = screenPos.x - 4;
    auto y = screenPos.y + cursorHeight;

    if (y + height > parentArea.getBottom())
        y = screenPos.y - height - 4;

    if (x + width > parentArea.getRight())
        x = screenPos.x - width + 4;

    return juce::Rectangle<int>(x, y, width, height).constrainedWithin(parentArea);
}

void DJRLookAndFeel::drawTooltip(juce::Graphics& g, const juce::String& text, int width, int height)
{
    const auto bounds = juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)).reduced(0.5f);

    g.setColour(Theme::panelAlt());
    g.fillRoundedRectangle(bounds, 6.0f);
    g.setColour(Theme::outlineStrong());
    g.drawRoundedRectangle(bounds, 6.0f, 1.0f);

    g.setColour(Theme::textSoft());
    g.setFont(Theme::ui(12.0f));
    g.drawFittedText(text, bounds.toNearestInt().reduced(8, 4), juce::Justification::centred, 2);
}

//==============================================================================
void DJRLookAndFeel::drawAlertBox(juce::Graphics& g, juce::AlertWindow& alert, const juce::Rectangle<int>&,
                                  juce::TextLayout& textLayout)
{
    // Rounded when the window is see-through past its corners (makeRounded);
    // square, every pixel painted, when it is opaque - an opaque window's
    // corners left unpainted show whatever the X server had there.
    const auto bounds = alert.getLocalBounds();
    const auto width = static_cast<float>(bounds.getWidth());
    const auto rounded = ! alert.isOpaque();
    juce::Path shape;

    if (rounded)
    {
        shape.addRoundedRectangle(bounds.toFloat(), alertCornerRadius);
        g.reduceClipRegion(shape);
    }

    g.setColour(Theme::panel());
    g.fillRect(bounds);

    // Header: a badge saying what kind of message this is, and the title.
    const auto header = bounds.withHeight(alertHeaderHeight);
    g.setGradientFill(juce::ColourGradient(Theme::panelHeader(), 0.0f, 0.0f, Theme::panel(), 0.0f,
                                           static_cast<float>(alertHeaderHeight), false));
    g.fillRect(header);

    const auto type = alert.getAlertType();
    const auto tint = type == juce::MessageBoxIconType::WarningIcon ? Theme::amber()
                    : type == juce::MessageBoxIconType::QuestionIcon ? Theme::purple()
                                                                    : Theme::accent();

    // A line of the tint along the top, fading out to the right.
    g.setGradientFill(juce::ColourGradient(tint, 0.0f, 0.0f, tint.withAlpha(0.0f), width, 0.0f, false));
    g.fillRect(0, 0, bounds.getWidth(), 3);

    const auto badge = juce::Rectangle<float>(static_cast<float>(alertSidePadding), 14.0f, 30.0f, 30.0f);
    g.setColour(tint.withAlpha(0.16f));
    g.fillRoundedRectangle(badge, 8.0f);
    g.setColour(tint.withAlpha(0.55f));
    g.drawRoundedRectangle(badge.reduced(0.5f), 8.0f, 1.0f);

    if (type == juce::MessageBoxIconType::NoIcon)
    {
        Icons::drawLogoMark(g, badge.reduced(5.0f), Theme::accent(), Theme::purple());
    }
    else
    {
        g.setColour(tint);
        g.setFont(Theme::ui(17.0f, true));
        g.drawText(type == juce::MessageBoxIconType::WarningIcon ? "!" : type == juce::MessageBoxIconType::InfoIcon ? "i" : "?",
                   badge, juce::Justification::centred, false);
    }

    const auto titleLeft = static_cast<int>(badge.getRight()) + 12;
    g.setColour(Theme::text());
    g.setFont(Theme::ui(15.5f, true));
    g.drawFittedText(alert.getName(),
                     juce::Rectangle<int>(titleLeft, 8, bounds.getWidth() - titleLeft - alertSidePadding, alertHeaderHeight - 10),
                     juce::Justification::centredLeft, 2, 0.9f);

    g.setColour(Theme::divider());
    g.fillRect(0, alertHeaderHeight, bounds.getWidth(), 1);

    // Footer behind the buttons, a shade deeper, so they read as the answer.
    auto buttonTop = bounds.getBottom();
    // Where the message has to have ended: above the footer, and above the
    // first field (whose label sits just over it).
    auto messageLimit = bounds.getBottom() - 8;

    for (auto* child : alert.getChildren())
    {
        if (! child->isVisible())
            continue;

        if (auto* button = dynamic_cast<juce::TextButton*>(child))
            buttonTop = juce::jmin(buttonTop, button->getY());
        else if (dynamic_cast<juce::Label*>(child) == nullptr)   // the screen reader's copy of the text
            messageLimit = juce::jmin(messageLimit, child->getY() - 20);
    }

    if (buttonTop < bounds.getBottom())
    {
        const auto footerTop = buttonTop - 12;
        g.setColour(Theme::panelDeep());
        g.fillRect(0, footerTop, bounds.getWidth(), bounds.getBottom() - footerTop);
        g.setColour(Theme::divider());
        g.fillRect(0, footerTop, bounds.getWidth(), 1);
        messageLimit = juce::jmin(messageLimit, footerTop - 8);
    }

    // The message, left-aligned under the title, softer than it. The box was
    // sized by JUCE's own layout of it, which is not this one: so it is made
    // to fit - closer under the header, then a little smaller - rather than
    // ever running into the buttons.
    const auto messageWidth = width - 2.0f * alertSidePadding;
    const auto layoutMessage = [&] (const juce::String& message, float fontHeight)
    {
        juce::AttributedString text;
        text.append(message, Theme::ui(fontHeight), Theme::textSoft());
        text.setJustification(juce::Justification::topLeft);
        text.setWordWrap(juce::AttributedString::byWord);
        text.setLineSpacing(1.0f);
        juce::TextLayout layout;
        layout.createLayout(text, messageWidth);
        return layout;
    };

    if (const auto message = alertMessage(alert); message.isNotEmpty())
    {
        auto top = static_cast<float>(alertHeaderHeight + 12);
        auto fontHeight = 13.5f;
        auto layout = layoutMessage(message, fontHeight);

        if (top + layout.getHeight() > static_cast<float>(messageLimit))
            top = static_cast<float>(alertHeaderHeight + 7);

        while (top + layout.getHeight() > static_cast<float>(messageLimit) && fontHeight > 11.0f)
        {
            fontHeight -= 0.5f;
            layout = layoutMessage(message, fontHeight);
        }

        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(juce::Rectangle<int>(0, alertHeaderHeight + 1, bounds.getWidth(),
                                                juce::jmax(0, messageLimit + 6 - alertHeaderHeight)));
        layout.draw(g, juce::Rectangle<float>(static_cast<float>(alertSidePadding), top, messageWidth, layout.getHeight()));
    }
    else if (alert.getDescription() != alert.getName())
    {
        // Not the description this was written against: JUCE's own text.
        g.setColour(Theme::text());
        textLayout.draw(g, juce::Rectangle<float>(static_cast<float>(alertSidePadding), static_cast<float>(alertHeaderHeight - 12),
                                                  messageWidth, textLayout.getHeight()));
    }

    // Outline last, over everything.
    g.setColour(Theme::outlineStrong());

    if (rounded)
        g.drawRoundedRectangle(bounds.toFloat().reduced(0.5f), alertCornerRadius - 0.5f, 1.0f);
    else
        g.drawRect(bounds, 1);
}

void DJRLookAndFeel::makeRounded(juce::AlertWindow& alert, juce::Component* near)
{
    auto* host = dialogHostFor(near);

    if (host == nullptr || alert.getParentComponent() != nullptr)
        return;

    // The backdrop first, so the dialog goes in on top of it. Adding the
    // dialog takes it off the desktop; once it has no window of its own it
    // can be see-through, and the backdrop shows past its corners.
    new DialogBackdrop(alert, *host);
    host->addChildComponent(alert);
    alert.setOpaque(false);
    alert.setDropShadowEnabled(false);
}

juce::AlertWindow* DJRLookAndFeel::createAlertWindow(const juce::String& title, const juce::String& message,
                                                     const juce::String& button1, const juce::String& button2,
                                                     const juce::String& button3, juce::MessageBoxIconType iconType,
                                                     int numButtons, juce::Component* associatedComponent)
{
    auto* alert = LookAndFeel_V4::createAlertWindow(title, message, button1, button2, button3, iconType, numButtons,
                                                    associatedComponent);

    if (alert != nullptr)
        makeRounded(*alert, associatedComponent);

    return alert;
}

int DJRLookAndFeel::getAlertWindowButtonHeight()
{
    return 32;
}

juce::Font DJRLookAndFeel::getAlertWindowTitleFont()
{
    // Only measured, never drawn: AlertWindow sizes the box with it, and the
    // title is drawn smaller in the header. The difference is breathing room
    // between the message and the fields and buttons under it.
    return Theme::ui(24.0f, true);
}

juce::Font DJRLookAndFeel::getAlertWindowMessageFont()
{
    // A size up from the 13.5 the message is drawn at: AlertWindow sizes the
    // box by this, and the difference is room to spare. Its text fields use
    // it too, where the larger size reads well.
    return Theme::ui(15.0f);
}

juce::Font DJRLookAndFeel::getAlertWindowFont()
{
    return Theme::ui(12.0f);
}

juce::Array<int> DJRLookAndFeel::getWidthsForTextButtons(juce::AlertWindow&, const juce::Array<juce::TextButton*>& buttons)
{
    juce::Array<int> widths;

    for (auto* button : buttons)
        widths.add(juce::jmax(92, Theme::textWidth(Theme::ui(13.0f, true), button->getButtonText()) + 36));

    return widths;
}

void DJRLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& backgroundColour,
                                          bool highlighted, bool down)
{
    if (! isInAlert(button))
    {
        LookAndFeel_V4::drawButtonBackground(g, button, backgroundColour, highlighted, down);
        return;
    }

    // The footer's colour first: the button is square to JUCE, the corners
    // are drawn here.
    const auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(Theme::panelDeep());
    g.fillRect(button.getLocalBounds());

    if (isDefaultButton(button))
    {
        auto fill = Theme::accent();

        if (down)
            fill = fill.darker(0.2f);
        else if (highlighted)
            fill = fill.brighter(0.15f);

        g.setColour(fill);
        g.fillRoundedRectangle(bounds, 7.0f);
        return;
    }

    g.setColour(down ? Theme::control().darker(0.1f) : highlighted ? Theme::controlHover() : Theme::control());
    g.fillRoundedRectangle(bounds, 7.0f);
    g.setColour(highlighted ? Theme::accent().withAlpha(0.7f) : Theme::outlineStrong());
    g.drawRoundedRectangle(bounds.reduced(0.5f), 7.0f, 1.0f);
}

void DJRLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button, bool highlighted, bool down)
{
    if (! isInAlert(button))
    {
        LookAndFeel_V4::drawButtonText(g, button, highlighted, down);
        return;
    }

    g.setFont(getTextButtonFont(button, button.getHeight()));
    g.setColour(isDefaultButton(button) ? Theme::windowBackground() : Theme::text());
    g.drawFittedText(button.getButtonText(), button.getLocalBounds().reduced(8, 0), juce::Justification::centred, 1);
}

juce::Font DJRLookAndFeel::getTextButtonFont(juce::TextButton& button, int buttonHeight)
{
    if (isInAlert(button))
        return Theme::ui(13.0f, true);

    return LookAndFeel_V4::getTextButtonFont(button, buttonHeight);
}

void DJRLookAndFeel::fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    if (! isInAlert(editor))
    {
        LookAndFeel_V4::fillTextEditorBackground(g, width, height, editor);
        return;
    }

    g.setColour(Theme::panel());
    g.fillRect(0, 0, width, height);
    g.setColour(Theme::inset());
    g.fillRoundedRectangle(juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)), 5.0f);
}

void DJRLookAndFeel::drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    if (! isInAlert(editor))
    {
        LookAndFeel_V4::drawTextEditorOutline(g, width, height, editor);
        return;
    }

    const auto bounds = juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)).reduced(0.5f);
    const auto focused = editor.hasKeyboardFocus(true) && ! editor.isReadOnly();
    g.setColour(focused ? Theme::accent() : Theme::outlineStrong());
    g.drawRoundedRectangle(bounds, 5.0f, focused ? 1.5f : 1.0f);
}

juce::Font DJRLookAndFeel::getComboBoxFont(juce::ComboBox& box)
{
    if (isInAlert(box))
        return Theme::ui(13.0f);

    return LookAndFeel_V4::getComboBoxFont(box);
}

void DJRLookAndFeel::drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown, int buttonX, int buttonY,
                                  int buttonW, int buttonH, juce::ComboBox& box)
{
    if (! isInAlert(box))
    {
        LookAndFeel_V4::drawComboBox(g, width, height, isButtonDown, buttonX, buttonY, buttonW, buttonH, box);
        return;
    }

    const auto bounds = juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)).reduced(0.5f);
    const auto hot = box.isMouseOver(true) || box.hasKeyboardFocus(true);
    g.setColour(Theme::panel());
    g.fillRect(0, 0, width, height);
    g.setColour(hot ? Theme::controlHover() : Theme::control());
    g.fillRoundedRectangle(bounds, 5.0f);
    g.setColour(hot ? Theme::accent().withAlpha(0.7f) : Theme::outlineStrong());
    g.drawRoundedRectangle(bounds, 5.0f, 1.0f);

    g.setColour(Theme::mutedText());
    Icons::draw(g, Icon::chevronDown,
                juce::Rectangle<float>(static_cast<float>(width - 22), 0.0f, 14.0f, static_cast<float>(height)).withSizeKeepingCentre(10.0f, 10.0f),
                1.5f);
}

} // namespace djr
