#pragma once

#include "UiControls.h"
#include "project/Sessions.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace djr
{

/** Where the app begins: pick a session that exists, or name a new one.

    It only says what was picked; opening or making it is up to whoever is
    asked. The same page serves File > New Session and Open Session later on.
*/
class SessionChooser final : public juce::Component,
                             private juce::ListBoxModel
{
public:
    enum class Page
    {
        recent,
        create
    };

    /** `leaveText` names the way out without picking anything: Quit when there
        is nothing behind it, Cancel when there is.
    */
    explicit SessionChooser(const juce::String& leaveText);
    ~SessionChooser() override;

    /** Reads the list again. Asked for the recent page with nothing to list,
        shows the one for a new session instead.
    */
    void begin(Page wanted);

    std::function<void(const Sessions::Choice&)> onChosen;
    std::function<void()> onLeave;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    class NavButton final : public juce::Button
    {
    public:
        NavButton(const juce::String& buttonText, Icon iconToShow);
        void paintButton(juce::Graphics& g, bool highlighted, bool down) override;

    private:
        Icon icon;
    };

    int getNumRows() override;
    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override;
    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override;
    void returnKeyPressed(int row) override;
    void selectedRowsChanged(int row) override;

    void showPage(Page newPage);
    void browseForSession();
    void browseForLocation();
    void openRow(int row);
    void open(const juce::File& file);
    void create();
    /** What the button does, whether it can, and what stands in the way. */
    void refresh();
    void showMessage(const juce::String& text);
    juce::Rectangle<int> getContentArea() const;

    Page page = Page::recent;
    std::vector<Sessions::Summary> sessions;
    juce::File location;
    juce::String message;

    NavButton recentButton { "Recent", Icon::lines };
    NavButton openButton { "Open", Icon::folder };
    NavButton newButton { "New", Icon::plus };

    juce::ListBox list;
    juce::TextEditor nameEditor;
    PillButton locationButton;
    PillButton leaveButton;
    PillButton acceptButton;
    std::unique_ptr<juce::FileChooser> fileChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SessionChooser)
};

} // namespace djr
