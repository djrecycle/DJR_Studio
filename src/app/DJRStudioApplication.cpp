#include "DJRStudioApplication.h"

#include "BinaryData.h"
#include "Localisation.h"
#include "MainWindow.h"
#include "SessionWindow.h"
#include "UiScale.h"
#include "UserPreferences.h"
#include "utils/Logger.h"

#include <cstdlib>

namespace djr
{

namespace
{
    void applyLook(const UserPreferences& preferences)
    {
        UiScale::apply(preferences.scaleChoice);
        Theme::setVariant(preferences.theme);
        Localisation::setLanguage(preferences.indonesian ? Localisation::Language::indonesian
                                                         : Localisation::Language::english);
    }
}

DJRStudioApplication::DJRStudioApplication() = default;
DJRStudioApplication::~DJRStudioApplication() = default;

const juce::String DJRStudioApplication::getApplicationName()
{
    return "DJR_Studio";
}

const juce::String DJRStudioApplication::getApplicationVersion()
{
    // Comes from CMake, which derives it from git; see DJR_VERSION_BASE.
    return DJR_STUDIO_VERSION_STRING;
}

bool DJRStudioApplication::moreThanOneInstanceAllowed()
{
    return true;
}

void DJRStudioApplication::initialise(const juce::String& commandLine)
{
    Logger::write("Starting DJR_Studio " + getApplicationVersion());

    // JUCE assumes there is always at least one screen: SplashScreen,
    // centreWithSize() and the like dereference getPrimaryDisplay() without
    // checking it. When XOpenDisplay fails, JUCE unloads X11 and the display
    // list is empty, so the first window segfaults. The usual way to hit this
    // is a terminal that outlived a KWin restart: it still has the old
    // XAUTHORITY cookie path, which no longer exists, so the X server rejects
    // the connection. Explain that and exit, instead of crashing.
    if (juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() == nullptr)
    {
        const auto env = [](const char* name)
        {
            const auto* value = std::getenv(name);
            return juce::String(value != nullptr ? value : "(not set)");
        };

        Logger::write("Cannot open a window: no X display is reachable (DISPLAY=" + env("DISPLAY")
                      + ", XAUTHORITY=" + env("XAUTHORITY")
                      + "). If the desktop session or compositor restarted after this terminal "
                        "was opened, open a new terminal and launch DJR_Studio from there.");
        setApplicationReturnValue(1);
        quit();
        return;
    }

    // Before any window, so each opens at its final size and in its own
    // colours instead of appearing and then changing under the user.
    const auto preferences = UserPreferences::load();
    applyLook(preferences);
    Logger::write("Interface scale: "
                  + juce::String(juce::roundToInt(juce::Desktop::getInstance().getGlobalScaleFactor() * 100.0f)) + "%"
                  + (preferences.scaleChoice == UiScale::autoChoice ? " (auto)" : ""));

    // A session given on the command line has been chosen already.
    const auto argument = commandLine.trim().unquoted();

    if (argument.isNotEmpty())
    {
        const auto file = juce::File::getCurrentWorkingDirectory().getChildFile(argument);

        if (file.hasFileExtension(".djrs") && Sessions::readSummary(file).readable)
        {
            openStudio({ file, false });
            return;
        }

        Logger::write("Not a session: " + argument);
    }

    showSessionWindow();
}

void DJRStudioApplication::showSessionWindow()
{
    sessionWindow = std::make_unique<SessionWindow>(SessionChooser::Page::recent, nullptr,
        [this] (const Sessions::Choice* choice)
        {
            if (choice == nullptr)
            {
                quit();
                return;
            }

            const auto picked = *choice;
            sessionWindow.reset();
            openStudio(picked);
        });
}

void DJRStudioApplication::openStudio(const Sessions::Choice& session)
{
    // Before the window exists. The panels are members of MainComponent, so
    // their constructors - which is where chip labels and placeholders are set
    // - run before MainComponent's own constructor body ever would.
    const auto preferences = session.isNew ? UserPreferences::load()
                                           : UserPreferences::forSession(Sessions::readSettings(session.file));
    applyLook(preferences);

    // Up first, before anything that takes real time to build - plugin
    // scanning and MainComponent's own panel tree included - the way a DAW's
    // splash covers its own startup rather than leaving a blank screen.
    splashScreen = new juce::SplashScreen(
        getApplicationName(),
        juce::ImageCache::getFromMemory(BinaryData::splash_png, BinaryData::splash_pngSize),
        false);

    mainWindow = std::make_unique<MainWindow>(getApplicationName(), preferences, session);

    // Measured from the splash's own construction, not from here - so a slow
    // first-run plugin scan doesn't linger any longer than it already did,
    // and a fast startup still shows the logo long enough to register.
    splashScreen->deleteAfterDelay(juce::RelativeTime::seconds(1.2), true);
}

void DJRStudioApplication::shutdown()
{
    sessionWindow.reset();
    mainWindow.reset();
    Logger::write("DJR_Studio shutdown complete");
}

void DJRStudioApplication::systemRequestedQuit()
{
    if (mainWindow == nullptr)
    {
        quit();
        return;
    }

    // Unsaved work gets a say first; nothing happens if the answer is Cancel.
    mainWindow->requestClose([] { quit(); });
}

void DJRStudioApplication::anotherInstanceStarted(const juce::String& commandLine)
{
    Logger::write("Another DJR_Studio instance started with command line: " + commandLine);
}

} // namespace djr
