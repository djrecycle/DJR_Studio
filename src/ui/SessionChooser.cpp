#include "SessionChooser.h"

#include "BinaryData.h"
#include "Theme.h"
#include "utils/FileUtils.h"

#include <cmath>

namespace djr
{

namespace
{
    constexpr int padding = 16;
    constexpr int navWidth = 132;
    constexpr int logoHeight = 112;
    constexpr int footerHeight = 56;
    constexpr int titleHeight = 40;
    constexpr int rowHeight = 52;
    constexpr int fieldHeight = 32;

    juce::String describe(const Sessions::Summary& session)
    {
        if (! session.readable)
            return TRANS("This file cannot be opened");

        return juce::String(session.numTracks) + (session.numTracks == 1 ? TRANS(" track") : TRANS(" tracks"))
             + "  -  " + juce::String(juce::roundToInt(session.tempo)) + " BPM  -  "
             + session.file.getParentDirectory().getFullPathName();
    }
}

SessionChooser::NavButton::NavButton(const juce::String& buttonText, Icon iconToShow)
    : juce::Button(buttonText), icon(iconToShow)
{
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
    setWantsKeyboardFocus(false);
    setMouseClickGrabsKeyboardFocus(false);
}

void SessionChooser::NavButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    const auto on = getToggleState();
    auto area = getLocalBounds();

    g.setColour(on ? Theme::accent().withAlpha(0.18f)
                   : highlighted || down ? Theme::controlHover() : Theme::control());
    g.fillRoundedRectangle(area.toFloat(), 8.0f);
    g.setColour(on ? Theme::accent() : Theme::outline());
    g.drawRoundedRectangle(area.toFloat().reduced(0.5f), 8.0f, 1.0f);

    g.setColour(on ? Theme::accent() : Theme::textSoft());
    auto middle = area.withSizeKeepingCentre(area.getWidth(), 46);
    Icons::draw(g, icon, middle.removeFromTop(22).toFloat().withSizeKeepingCentre(20.0f, 20.0f), 1.7f);
    middle.removeFromTop(4);
    g.setColour(on ? Theme::text() : Theme::textSoft());
    g.setFont(Theme::ui(14.0f, true));
    g.drawText(TRANS(getName()), middle, juce::Justification::centred, false);
}

SessionChooser::SessionChooser(const juce::String& leaveText)
    : location(FileUtils::getDefaultProjectRoot()),
      locationButton(TRANS("Browse..."), Icon::folder, PillButton::Style::outline),
      leaveButton(leaveText, std::nullopt, PillButton::Style::outline),
      acceptButton(TRANS("Open"), std::nullopt, PillButton::Style::filled)
{
    recentButton.onClick = [this] { showPage(Page::recent); };
    openButton.onClick = [this] { browseForSession(); };
    newButton.onClick = [this] { showPage(Page::create); };
    locationButton.onClick = [this] { browseForLocation(); };

    leaveButton.onClick = [this]
    {
        if (onLeave)
            onLeave();
    };

    acceptButton.onClick = [this]
    {
        if (page == Page::create)
            create();
        else
            openRow(list.getSelectedRow());
    };

    list.setModel(this);
    list.setRowHeight(rowHeight);
    list.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list.setColour(juce::ListBox::outlineColourId, juce::Colours::transparentBlack);

    nameEditor.setFont(Theme::ui(16.0f));
    nameEditor.setJustification(juce::Justification::centredLeft);
    nameEditor.setSelectAllWhenFocused(true);
    nameEditor.setInputRestrictions(120);
    nameEditor.setColour(juce::TextEditor::backgroundColourId, Theme::inset());
    nameEditor.setColour(juce::TextEditor::textColourId, Theme::text());
    nameEditor.setColour(juce::TextEditor::outlineColourId, Theme::outlineStrong());
    nameEditor.setColour(juce::TextEditor::focusedOutlineColourId, Theme::accent());
    nameEditor.onTextChange = [this] { refresh(); };
    nameEditor.onReturnKey = [this] { create(); };
    nameEditor.onEscapeKey = [this]
    {
        if (onLeave)
            onLeave();
    };

    for (auto* child : std::initializer_list<juce::Component*> { &recentButton, &openButton, &newButton, &list,
                                                                &nameEditor, &locationButton, &leaveButton, &acceptButton })
        addAndMakeVisible(child);

    setWantsKeyboardFocus(true);
    setSize(780, 480);
}

SessionChooser::~SessionChooser()
{
    list.setModel(nullptr);
}

void SessionChooser::begin(Page wanted)
{
    sessions = Sessions::findSessions(Sessions::loadRecent(), FileUtils::getDefaultProjectRoot());
    list.updateContent();
    nameEditor.setText(Sessions::suggestName(location), juce::dontSendNotification);
    showPage(sessions.empty() ? Page::create : wanted);

    if (! sessions.empty())
        list.selectRow(0);
}

void SessionChooser::showPage(Page newPage)
{
    page = newPage;
    message.clear();

    const auto creating = page == Page::create;
    recentButton.setToggleState(! creating, juce::dontSendNotification);
    newButton.setToggleState(creating, juce::dontSendNotification);
    list.setVisible(! creating);
    nameEditor.setVisible(creating);
    locationButton.setVisible(creating);

    refresh();
    resized();
    repaint();

    if (! isShowing())
        return;

    if (creating)
    {
        nameEditor.grabKeyboardFocus();
        nameEditor.selectAll();
    }
    else
    {
        list.grabKeyboardFocus();
    }
}

void SessionChooser::refresh()
{
    if (page == Page::create)
    {
        message = Sessions::findProblem(location, nameEditor.getText());
        acceptButton.setButtonText(TRANS("Create"));
        acceptButton.setEnabled(message.isEmpty());
    }
    else
    {
        const auto row = list.getSelectedRow();
        acceptButton.setButtonText(TRANS("Open"));
        acceptButton.setEnabled(juce::isPositiveAndBelow(row, static_cast<int>(sessions.size()))
                                && sessions[static_cast<size_t>(row)].readable);
    }

    repaint();
}

void SessionChooser::showMessage(const juce::String& text)
{
    message = text;
    repaint();
}

void SessionChooser::browseForSession()
{
    fileChooser = std::make_unique<juce::FileChooser>(TRANS("Open session"), location, "*.djrs");

    fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<SessionChooser>(this)] (const juce::FileChooser& chooser)
        {
            if (safe != nullptr && chooser.getResult() != juce::File())
                safe->open(chooser.getResult());
        });
}

void SessionChooser::browseForLocation()
{
    // Starting in a folder that has not been made yet would start anywhere.
    auto start = location;
    while (! start.isDirectory() && start != start.getParentDirectory())
        start = start.getParentDirectory();

    fileChooser = std::make_unique<juce::FileChooser>(TRANS("Where to keep the session"), start);

    fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safe = juce::Component::SafePointer<SessionChooser>(this)] (const juce::FileChooser& chooser)
        {
            if (safe == nullptr || chooser.getResult() == juce::File())
                return;

            safe->location = chooser.getResult();
            safe->refresh();
        });
}

void SessionChooser::openRow(int row)
{
    if (juce::isPositiveAndBelow(row, static_cast<int>(sessions.size())))
        open(sessions[static_cast<size_t>(row)].file);
}

void SessionChooser::open(const juce::File& file)
{
    // Looked at now rather than trusted from the list: it may have been moved
    // or broken since, and here there is still something else to pick.
    if (! file.existsAsFile())
        showMessage(TRANS("That file is not there any more."));
    else if (! Sessions::readSummary(file).readable)
        showMessage(file.getFileName() + TRANS(" is damaged or is not a DJR_Studio session."));
    else if (onChosen)
        onChosen({ file, false });
}

void SessionChooser::create()
{
    refresh();

    if (! acceptButton.isEnabled())
        return;

    // Only named here. Nothing is made on disk yet: whoever asked may still
    // have to hear what becomes of the session that is open now.
    if (onChosen)
        onChosen({ Sessions::fileFor(location, nameEditor.getText()), true });
}

bool SessionChooser::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey && onLeave)
    {
        onLeave();
        return true;
    }

    return false;
}

juce::Rectangle<int> SessionChooser::getContentArea() const
{
    return getLocalBounds().withTrimmedBottom(footerHeight).reduced(padding)
                           .withTrimmedLeft(navWidth + padding);
}

void SessionChooser::paint(juce::Graphics& g)
{
    g.fillAll(Theme::windowBackground());

    const auto logo = getLocalBounds().reduced(padding).removeFromLeft(navWidth).removeFromTop(logoHeight);
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
    g.drawImage(juce::ImageCache::getFromMemory(BinaryData::djr_studio_png, BinaryData::djr_studio_pngSize),
                logo.reduced(6).toFloat(), juce::RectanglePlacement::centred);

    auto content = getContentArea();
    Theme::drawCard(g, content, Theme::panel(), Theme::outline(), 10.0f);
    content.reduce(padding, 0);

    g.setColour(Theme::text());
    g.setFont(Theme::ui(16.0f, true));
    g.drawText(page == Page::create ? TRANS("New session") : TRANS("Recent sessions"),
               content.removeFromTop(titleHeight), juce::Justification::centredLeft, false);

    if (page == Page::create)
    {
        const auto caption = [&g] (juce::Rectangle<int> field, const juce::String& text)
        {
            g.setColour(Theme::mutedText());
            g.setFont(Theme::ui(13.0f));
            g.drawText(text, field.withHeight(18).translated(0, -20), juce::Justification::centredLeft, false);
        };

        caption(nameEditor.getBounds(), TRANS("Name"));

        const auto field = locationButton.getBounds().withX(content.getX())
                                         .withRight(locationButton.getX() - 8);
        caption(field, TRANS("Location"));
        g.setColour(Theme::inset());
        g.fillRoundedRectangle(field.toFloat(), 4.0f);
        g.setColour(Theme::textSoft());
        g.setFont(Theme::ui(14.0f));
        g.drawText(location.getFullPathName(), field.reduced(8, 0), juce::Justification::centredLeft, true);

        auto note = content.withTop(field.getBottom() + 20);
        const auto name = Sessions::cleanName(nameEditor.getText());

        if (name.isNotEmpty())
        {
            g.setColour(Theme::mutedText());
            g.setFont(Theme::ui(13.0f));
            g.drawFittedText(TRANS("The session gets a folder of its own:") + "\n"
                                 + Sessions::fileFor(location, name).getParentDirectory().getFullPathName(),
                             note.removeFromTop(40), juce::Justification::topLeft, 2);
            note.removeFromTop(10);
        }

        g.setColour(Theme::faintText());
        g.drawFittedText(TRANS("Your work, recordings, settings and theme are all kept in it."),
                         note.removeFromTop(36), juce::Justification::topLeft, 2);
    }
    else if (sessions.empty())
    {
        g.setColour(Theme::faintText());
        g.setFont(Theme::ui(14.0f));
        g.drawText(TRANS("No sessions yet. Make one with New."), content, juce::Justification::centred, false);
    }

    const auto footer = getLocalBounds().removeFromBottom(footerHeight);
    g.setColour(Theme::outline());
    g.fillRect(footer.withHeight(1));

    if (message.isNotEmpty())
    {
        g.setColour(Theme::amber());
        g.setFont(Theme::ui(13.5f));
        g.drawFittedText(message, footer.withTrimmedLeft(padding).withRight(leaveButton.getX() - 12),
                         juce::Justification::centredLeft, 2);
    }
}

void SessionChooser::resized()
{
    auto nav = getLocalBounds().withTrimmedBottom(footerHeight).reduced(padding).removeFromLeft(navWidth);
    nav.removeFromTop(logoHeight + 8);
    const auto height = (nav.getHeight() - 16) / 3;

    for (auto* button : { &recentButton, &openButton, &newButton })
    {
        button->setBounds(nav.removeFromTop(height));
        nav.removeFromTop(8);
    }

    auto content = getContentArea().withTrimmedTop(titleHeight);
    list.setBounds(content.reduced(8, 0).withTrimmedBottom(8));

    content.reduce(padding, 0);
    content.removeFromTop(24);
    nameEditor.setBounds(content.removeFromTop(fieldHeight));
    content.removeFromTop(34);
    locationButton.setBounds(content.removeFromTop(fieldHeight).removeFromRight(locationButton.getPreferredWidth()));

    auto footer = getLocalBounds().removeFromBottom(footerHeight).reduced(padding, 12);
    const auto buttonWidth = juce::jmax(96, leaveButton.getPreferredWidth());
    acceptButton.setBounds(footer.removeFromRight(buttonWidth));
    footer.removeFromRight(8);
    leaveButton.setBounds(footer.removeFromRight(buttonWidth));
}

int SessionChooser::getNumRows()
{
    return static_cast<int>(sessions.size());
}

void SessionChooser::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected)
{
    if (! juce::isPositiveAndBelow(row, static_cast<int>(sessions.size())))
        return;

    const auto& session = sessions[static_cast<size_t>(row)];
    auto area = juce::Rectangle<int>(width, height).reduced(2);

    if (selected)
    {
        g.setColour(Theme::accent().withAlpha(0.16f));
        g.fillRoundedRectangle(area.toFloat(), 6.0f);
        g.setColour(Theme::accent());
        g.drawRoundedRectangle(area.toFloat().reduced(0.5f), 6.0f, 1.0f);
    }

    area.reduce(10, 5);

    const auto when = session.modified.toString(true, true, false, true);
    g.setColour(Theme::faintText());
    g.setFont(Theme::ui(12.5f));
    g.drawText(when, area.removeFromRight(Theme::textWidth(Theme::ui(12.5f), when) + 10),
               juce::Justification::centredRight, false);

    g.setColour(session.readable ? Theme::text() : Theme::faintText());
    g.setFont(Theme::ui(15.0f, true));
    g.drawText(session.name, area.removeFromTop(area.getHeight() / 2), juce::Justification::centredLeft, true);
    g.setColour(Theme::mutedText());
    g.setFont(Theme::ui(12.5f));
    g.drawText(describe(session), area, juce::Justification::centredLeft, true);
}

void SessionChooser::listBoxItemDoubleClicked(int row, const juce::MouseEvent&)
{
    openRow(row);
}

void SessionChooser::returnKeyPressed(int row)
{
    openRow(row);
}

void SessionChooser::selectedRowsChanged(int)
{
    message.clear();
    refresh();
}

} // namespace djr
