#include "MainWindow.h"

#include "UiScale.h"
#include "ui/MainComponent.h"
#include "ui/Theme.h"

#include "BinaryData.h"

namespace djr
{

MainWindow::MainWindow(juce::String name, const UserPreferences& preferences)
    : DocumentWindow(std::move(name),
                     Theme::windowBackground(),
                     DocumentWindow::allButtons,
                     // Not on the desktop yet. Put there now, switching to the
                     // native title bar would raise it, and a black 128 px box
                     // would sit in the screen's corner until the content below
                     // is built and the window gets its real size.
                     false)
{
    setUsingNativeTitleBar(true);
    setResizable(true, true);
    auto* content = new MainComponent(preferences);
    setContentOwned(content, true);
    setResizeLimits(UiScale::minimumWindowWidth, UiScale::minimumWindowHeight, 10000, 10000);

    userArea = juce::Rectangle<int>(1600, 1000);
    if (auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
        userArea = display->userArea;

    // Never open as large as the whole screen. Under XWayland the "user area"
    // is the full screen - the desktop's own panels are not reported - and
    // KWin treats an X11 window exactly that size as legacy fullscreen: no
    // title bar, so no close or minimise buttons, and its top row ends up
    // under the panel. 90% leaves a normal window to restore back to.
    const auto width = juce::jmin(1600, juce::roundToInt(userArea.getWidth() * 0.9));
    const auto height = juce::jmin(1000, juce::roundToInt(userArea.getHeight() * 0.9));
    centreWithSize(width, height);
}

void MainWindow::open(const Sessions::Choice& session)
{
    // Opened before it is shown: the project - its audio read in, its panels
    // laid out - is the slow part of starting, and a window up on screen
    // while it runs is a black one. The loading screen covers this instead.
    if (auto* content = dynamic_cast<MainComponent*>(getContentComponent()))
        content->startSession(session);
}

void MainWindow::show()
{
    if (isOnDesktop())
        return;

    addToDesktop();
    setVisible(true);

    // On a screen no bigger than that default, start maximised instead -
    // asked of the window manager (the native title bar makes setFullScreen
    // send _NET_WM_STATE_MAXIMIZED), which knows where its panels are.
    if (userArea.getWidth() <= 1600 || userArea.getHeight() <= 1000)
        setFullScreen(true);

    // DocumentWindow::setIcon() only feeds JUCE's own title-bar painting,
    // which setUsingNativeTitleBar(true) above disables - the taskbar/
    // window-list icon the OS actually shows is set on the peer itself
    // (X11's _NET_WM_ICON on Linux), which only exists once the window is
    // visible, hence this coming after setVisible() rather than before it.
    if (auto* peer = getPeer())
        peer->setIcon(juce::ImageCache::getFromMemory(BinaryData::djr_studio_png, BinaryData::djr_studio_pngSize));
}

bool MainWindow::isProjectApplied() const
{
    const auto* content = dynamic_cast<const MainComponent*>(getContentComponent());
    return content == nullptr || content->isProjectApplied();
}

bool MainWindow::hasBeenDrawn()
{
    const auto* content = dynamic_cast<const MainComponent*>(getContentComponent());

    if (content == nullptr || ! isOnDesktop())
        return true;

    // The maximise that follows showing is the window manager's to do, and a
    // paint at the first size is followed by a whole new one: drawn only once
    // the size has held and been painted at.
    if (shownSize != getBounds())
    {
        shownSize = getBounds();
        paintsWhenSized = content->getPaintCount();
        return false;
    }

    return content->getPaintCount() > paintsWhenSized;
}

bool MainWindow::isSessionSettled() const
{
    const auto* content = dynamic_cast<const MainComponent*>(getContentComponent());
    return content == nullptr || content->isSessionSettled();
}

MainWindow::~MainWindow() = default;

void MainWindow::closeButtonPressed()
{
    juce::JUCEApplication::getInstance()->systemRequestedQuit();
}

void MainWindow::requestClose(std::function<void()> onClose)
{
    if (auto* content = dynamic_cast<MainComponent*>(getContentComponent()))
        content->requestClose(std::move(onClose));
    else if (onClose)
        onClose();
}

} // namespace djr
