#include "DJRStudioApplication.h"

#include "BinaryData.h"
#include "Localisation.h"
#include "LoadingScreen.h"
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

    // Up first, before anything that takes real time - MainComponent's own
    // panel tree, then the project. Each of those runs on this thread and
    // nothing is drawn while it does, so each waits until the screen has
    // shown what it is about to do: the old splash was built and covered by
    // the work in the same breath, and came up as a black box - followed by
    // a black main window, shown before its project had loaded.
    loadingScreen = std::make_unique<LoadingScreen>();
    loadingScreen->setStatus(TRANS("Preparing the studio..."), 0.15f);

    loadingScreen->afterDrawn([this, preferences, session]
    {
        mainWindow = std::make_unique<MainWindow>(getApplicationName(), preferences);
        loadingScreen->setStatus(session.isNew ? TRANS("Creating the session...")
                                               : TRANS("Opening ") + session.file.getFileNameWithoutExtension() + "...",
                                 0.5f);

        loadingScreen->afterDrawn([this, session]
        {
            mainWindow->open(session);

            // Shown once the project is in it - applied on a later message
            // than the one that read it - and its plugins have arrived: a VST3
            // is built on this thread too, and a window shown while one is
            // sits black until it is done.
            loadingScreen->waitUntil([this] { return mainWindow->isProjectApplied(); }, 15000, 0, [this]
            {
                loadingScreen->setStatus(TRANS("Loading plugins..."), -1.0f);

                loadingScreen->waitUntil([this] { return mainWindow->isSessionSettled(); }, 10000, 0, [this]
                {
                    // Over the whole of where it opens first: its first paint
                    // takes a moment, and the window is black until then. The
                    // screen is drawn at that size before the window comes up
                    // - after, this thread is busy painting the studio.
                    if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
                        loadingScreen->cover(display->userArea.getUnion(mainWindow->getScreenBounds()));

                    loadingScreen->setStatus(TRANS("Loading plugins..."), 1.0f);
                    loadingScreen->afterDrawn([this]
                    {
                        mainWindow->show();
                        loadingScreen->toFront(false);

                        // Kept over it until it has been drawn, and never gone
                        // under the second and a bit a logo needs.
                        loadingScreen->waitUntil([this] { return mainWindow->hasBeenDrawn(); }, 4000, 1200, [this]
                        {
                            juce::MessageManager::callAsync([this] { loadingScreen.reset(); });
                        });
                    });
                });
            });
        });
    });
}

void DJRStudioApplication::shutdown()
{
    loadingScreen.reset();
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
