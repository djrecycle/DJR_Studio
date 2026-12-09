#pragma once

#include "project/Sessions.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_gui_extra/juce_gui_extra.h>

namespace djr
{

class LoadingScreen;
class MainWindow;
class SessionWindow;

class DJRStudioApplication final : public juce::JUCEApplication
{
public:
    DJRStudioApplication();
    ~DJRStudioApplication() override;

    const juce::String getApplicationName() override;
    const juce::String getApplicationVersion() override;
    bool moreThanOneInstanceAllowed() override;

    void initialise(const juce::String& commandLine) override;
    void shutdown() override;
    void systemRequestedQuit() override;
    void anotherInstanceStarted(const juce::String& commandLine) override;

private:
    void showSessionWindow();
    /** Puts the session's own look in force and builds the studio around it. */
    void openStudio(const Sessions::Choice& session);

    /** Up while the studio is being built and its session opened. */
    std::unique_ptr<LoadingScreen> loadingScreen;
    std::unique_ptr<SessionWindow> sessionWindow;
    std::unique_ptr<MainWindow> mainWindow;
};

} // namespace djr
