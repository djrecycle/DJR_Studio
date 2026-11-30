#include "DJRStudioApplication.h"

#include "BinaryData.h"
#include "Localisation.h"
#include "MainWindow.h"
#include "UiScale.h"
#include "UserPreferences.h"
#include "utils/Logger.h"

#include <cstdlib>

namespace djr
{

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
    juce::ignoreUnused(commandLine);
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

    // Before the splash and the window, so both open at their final size
    // instead of appearing small and then jumping.
    const auto scaleChoice = UiScale::loadSavedChoice();
    const auto scaleFactor = UiScale::apply(scaleChoice);
    Logger::write("Interface scale: " + juce::String(juce::roundToInt(scaleFactor * 100.0)) + "%"
                  + (scaleChoice == UiScale::autoChoice ? " (auto)" : ""));

    // The colours too: set after the window is up, the app would open in the
    // default theme and then change under the user.
    Theme::setVariant(UserPreferences::load().theme);

    // Up first, before anything that takes real time to build - plugin
    // scanning and MainComponent's own panel tree included - the way a DAW's
    // splash covers its own startup rather than leaving a blank screen.
    splashScreen = new juce::SplashScreen(
        getApplicationName(),
        juce::ImageCache::getFromMemory(BinaryData::splash_png, BinaryData::splash_pngSize),
        false);

    // Before the window exists. The panels are members of MainComponent, so
    // their constructors - which is where chip labels and placeholders are set
    // - run before MainComponent's own constructor body ever would.
    Localisation::setLanguage(Localisation::loadSavedChoice());

    mainWindow = std::make_unique<MainWindow>(getApplicationName());

    // Measured from the splash's own construction, not from here - so a slow
    // first-run plugin scan doesn't linger any longer than it already did,
    // and a fast startup still shows the logo long enough to register.
    splashScreen->deleteAfterDelay(juce::RelativeTime::seconds(1.2), true);
}

void DJRStudioApplication::shutdown()
{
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
