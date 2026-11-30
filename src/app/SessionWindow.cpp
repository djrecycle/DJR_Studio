#include "SessionWindow.h"

#include "BinaryData.h"
#include "ui/Theme.h"

#include <utility>

namespace djr
{

SessionWindow::SessionWindow(SessionChooser::Page page, juce::Component* over, Done done)
    : DocumentWindow("DJR_Studio - " + TRANS("Sessions"), Theme::windowBackground(),
                     DocumentWindow::closeButton,
                     // As MainWindow: not on the desktop until it has its size.
                     false),
      onDone(std::move(done))
{
    setLookAndFeel(&ownLookAndFeel);
    setUsingNativeTitleBar(true);
    setResizable(false, false);

    chooser = new SessionChooser(over == nullptr ? TRANS("Quit") : TRANS("Cancel"));
    chooser->onChosen = [this] (const Sessions::Choice& choice) { finish(&choice); };
    chooser->onLeave = [this] { finish(nullptr); };
    setContentOwned(chooser, true);

    centreAroundComponent(over, getWidth(), getHeight());
    addToDesktop();
    setVisible(true);

    if (auto* peer = getPeer())
        peer->setIcon(juce::ImageCache::getFromMemory(BinaryData::djr_studio_png, BinaryData::djr_studio_pngSize));

    if (over != nullptr)
        enterModalState(true);

    chooser->begin(page);
    toFront(true);
}

SessionWindow::~SessionWindow()
{
    // The chooser's children still refer to the look until they are gone.
    clearContentComponent();
    setLookAndFeel(nullptr);
}

void SessionWindow::closeButtonPressed()
{
    finish(nullptr);
}

void SessionWindow::finish(const Sessions::Choice* choice)
{
    // A button of the window is usually what is calling, and what comes next
    // deletes the window: not while that button is still on the stack.
    if (onDone == nullptr)
        return;

    const auto picked = choice != nullptr ? *choice : Sessions::Choice();
    setVisible(false);

    if (isCurrentlyModal(false))
        exitModalState(0);

    juce::MessageManager::callAsync([done = std::exchange(onDone, nullptr), picked, chosen = choice != nullptr]
    {
        done(chosen ? &picked : nullptr);
    });
}

} // namespace djr
