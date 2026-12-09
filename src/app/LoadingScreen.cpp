#include "LoadingScreen.h"

#include "BinaryData.h"
#include "ui/Theme.h"

#include <cmath>

namespace djr
{

LoadingScreen::LoadingScreen()
    : logo(juce::ImageCache::getFromMemory(BinaryData::splash_png, BinaryData::splash_pngSize)),
      createdAt(juce::Time::getMillisecondCounter())
{
    // The strip under the logo in the logo's own navy, so the two read as one.
    background = logo.isValid() ? logo.getPixelAt(4, logo.getHeight() - 4) : juce::Colour(0xff131b2e);

    setOpaque(true);
    setSize(logo.isValid() ? logo.getWidth() : 640, (logo.isValid() ? logo.getHeight() : 400) + stripHeight);
    centreWithSize(getWidth(), getHeight());
    addToDesktop(juce::ComponentPeer::windowHasDropShadow);
    setAlwaysOnTop(true);
    setVisible(true);
    toFront(false);
    startTimerHz(30);
}

LoadingScreen::~LoadingScreen()
{
    stopTimer();
}

void LoadingScreen::setStatus(const juce::String& text, float newProgress)
{
    status = text;
    progress = newProgress;
    repaint();
}

void LoadingScreen::afterDrawn(std::function<void()> step)
{
    pendingStep = std::move(step);
    paintsWhenAsked = paints;
    repaint();
}

void LoadingScreen::waitUntil(std::function<bool()> isReady, int limitMs, int minimumShownMs, std::function<void()> done)
{
    readyCheck = std::move(isReady);
    whenReady = std::move(done);
    waitStarted = juce::Time::getMillisecondCounter();
    waitLimit = static_cast<juce::uint32>(juce::jmax(0, limitMs));
    minimumUntil = createdAt + static_cast<juce::uint32>(juce::jmax(0, minimumShownMs));
}

void LoadingScreen::timerCallback()
{
    if (progress < 0.0f)
    {
        sweep = std::fmod(sweep + 0.025f, 1.0f);
        repaint();
    }

    // Drawn since the step was asked for: what it is about to do is on screen.
    if (pendingStep != nullptr && paints > paintsWhenAsked)
    {
        auto step = std::move(pendingStep);
        pendingStep = nullptr;
        step();
        return;
    }

    if (whenReady != nullptr)
    {
        const auto now = juce::Time::getMillisecondCounter();
        const auto timedOut = now - waitStarted >= waitLimit;

        if ((timedOut || (readyCheck != nullptr && readyCheck())) && now >= minimumUntil)
        {
            auto done = std::move(whenReady);
            whenReady = nullptr;
            readyCheck = nullptr;
            // Last: `done` may well delete this screen.
            done();
        }
    }
}

void LoadingScreen::cover(juce::Rectangle<int> screenArea)
{
    if (! screenArea.isEmpty())
        setBounds(screenArea);
}

void LoadingScreen::paint(juce::Graphics& g)
{
    ++paints;
    g.fillAll(background);

    // The card - the logo and the strip under it - in the middle, however
    // much of the screen this covers.
    const auto cardWidth = logo.isValid() ? logo.getWidth() : 640;
    const auto cardHeight = (logo.isValid() ? logo.getHeight() : 400) + stripHeight;
    auto area = getLocalBounds().withSizeKeepingCentre(cardWidth, cardHeight);
    auto strip = area.removeFromBottom(stripHeight);

    if (logo.isValid())
        g.drawImageAt(logo, area.getX(), area.getY());

    // The bar along the top edge of the strip, the status under it.
    auto track = strip.removeFromTop(3).reduced(28, 0).toFloat();
    g.setColour(juce::Colours::white.withAlpha(0.08f));
    g.fillRoundedRectangle(track, 1.5f);
    g.setColour(Theme::accent());

    if (progress >= 0.0f)
    {
        g.fillRoundedRectangle(track.withWidth(track.getWidth() * juce::jlimit(0.0f, 1.0f, progress)), 1.5f);
    }
    else
    {
        const auto width = track.getWidth() * 0.25f;
        const auto x = track.getX() - width + (track.getWidth() + width) * sweep;
        g.saveState();
        g.reduceClipRegion(track.toNearestInt());
        g.fillRoundedRectangle(track.withX(x).withWidth(width), 1.5f);
        g.restoreState();
    }

    g.setColour(juce::Colours::white.withAlpha(0.72f));
    g.setFont(juce::FontOptions(13.0f));
    g.drawText(status, strip.reduced(28, 0), juce::Justification::centred, true);
}

} // namespace djr
