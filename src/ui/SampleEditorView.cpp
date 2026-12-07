#include "SampleEditorView.h"

#include "audio/AudioAnalysis.h"

#include "Theme.h"

#include <cmath>

namespace djr
{

namespace
{
    /** Two rows of buttons, then a line saying where everything is. */
    constexpr int toolbarRowHeight = 30;
    constexpr int toolbarHeight = 2 * toolbarRowHeight + 2;
    constexpr int infoHeight = 18;
    constexpr int headerHeight = toolbarHeight + infoHeight;
    /** How near a selection's edge a press has to be to take hold of it. */
    constexpr int edgeGrabPixels = 5;
    /** How far either way a zero crossing is looked for. */
    constexpr double zeroCrossingSeconds = 0.004;

    juce::AudioBuffer<float> clipboardAudio;
    double clipboardRate = 0.0;
    constexpr int rulerHeight = 18;
    constexpr int edgePadding = 8;
    /** Below this many pixels per sample the samples are drawn as a line; above
        it there is room to mark each one, which is what "sample level" means.
    */
    constexpr double pixelsPerSampleForDots = 5.0;
    /** How far in the zoom goes: sixty-four pixels for one sample is past any
        useful detail, and it stops the arithmetic running away.
    */
    constexpr double finestSamplesPerPixel = 1.0 / 64.0;
}

SampleEditorView::SampleEditorView()
{
    detectButton.setStyle(PillButton::Style::outline);
    fitButton.setStyle(PillButton::Style::ghost);

    for (auto* button : std::initializer_list<juce::Button*> { &detectButton, &normaliseButton, &reverseButton, &exportButton, &fitButton })
    {
        button->addListener(this);
        addAndMakeVisible(button);
    }

    cutButton.setTooltip(TRANS("Cut - take the selection out and keep it to paste (Ctrl+X)"));
    copyButton.setTooltip(TRANS("Copy - keep the selection to paste (Ctrl+C)"));
    pasteButton.setTooltip(TRANS("Paste - at the cursor, or over the selection (Ctrl+V)"));
    deleteButton.setTooltip(TRANS("Delete - take the selection out, closing the gap (Del)"));
    trimButton.setTooltip(TRANS("Trim - keep only the selection (Ctrl+Del)"));
    silenceButton.setTooltip(TRANS("Silence - make the selection silent, keeping its length (Shift+Del)"));
    insertSilenceButton.setTooltip(TRANS("Insert silence - as long as the selection, or a second at the cursor (Ins)"));
    normaliseButton.setTooltip(TRANS("Normalize - bring the loudest peak of the selection, or of all of it, to full scale"));
    reverseButton.setTooltip(TRANS("Reverse - turn the selection, or all of it, backwards"));
    zoomSelectionButton.setTooltip(TRANS("Zoom to the selection - fit it to the window"));

    for (auto* button : { &cutButton, &copyButton, &pasteButton, &deleteButton, &trimButton, &silenceButton,
                          &insertSilenceButton, &zoomSelectionButton })
    {
        button->addListener(this);
        addAndMakeVisible(button);
    }

    // Shown when the host says what they drive.
    for (auto* button : { &playButton, &loopButton, &stopButton, &undoButton, &redoButton })
    {
        button->addListener(this);
        addChildComponent(button);
    }

    snapButton.addListener(this);
    snapButton.setHighlighted(snapToZero);
    addAndMakeVisible(snapButton);

    // Added as hidden children: whether they belong here is the host's answer,
    // and the panel never asks.
    for (auto* button : { &recordButton, &clearButton, &loadButton, &sendButton })
    {
        button->setStyle(PillButton::Style::outline);
        button->addListener(this);
        addChildComponent(button);
    }

    for (auto* button : { &zoomInButton, &zoomOutButton })
    {
        button->addListener(this);
        addAndMakeVisible(button);
    }

    zoomOutButton.setIconInset(8.0f);

    horizontalBar.onRangeChanged = [this] (double start, double size) { applyViewRange(start, size); };
    addAndMakeVisible(horizontalBar);

    // For the editing keys; a key it has no use for goes on to the host.
    setWantsKeyboardFocus(true);
}

SampleEditorView::~SampleEditorView()
{
    for (auto* button : { &cutButton, &copyButton, &pasteButton, &deleteButton, &trimButton, &silenceButton,
                          &insertSilenceButton, &zoomSelectionButton })
        button->removeListener(this);

    for (auto* button : { &playButton, &loopButton, &stopButton, &undoButton, &redoButton, &snapButton })
        button->removeListener(this);

    for (auto* button : std::initializer_list<juce::Button*> { &detectButton, &normaliseButton, &reverseButton, &exportButton, &fitButton })
        button->removeListener(this);

    for (auto* button : { &recordButton, &clearButton, &loadButton, &sendButton })
        button->removeListener(this);

    for (auto* button : { &zoomInButton, &zoomOutButton })
        button->removeListener(this);
}

void SampleEditorView::setClipSource(std::function<AudioClip*()> source, const juce::String& title)
{
    clipSource = std::move(source);
    clipTitle = title;
    refreshClipPointer();
    zoomToFit();

    // Another clip: nothing of it is selected yet.
    selectionStart = selectionEnd = cursor = 0;
    clampSelection();
    refreshButtons();
    repaint();
}

void SampleEditorView::refreshScrollBar()
{
    const auto total = getTotalSamples();
    const auto area = getWaveformArea();

    if (total <= 0 || area.getWidth() <= 0)
    {
        horizontalBar.setRange(0.0, 1.0);
        return;
    }

    const auto visible = static_cast<double>(area.getWidth()) * samplesPerPixel;

    horizontalBar.setMinimumSize(juce::jlimit(0.000001, 1.0,
                                              area.getWidth() * finestSamplesPerPixel / total));
    horizontalBar.setRange(viewStartSample / total, visible / total);
}

void SampleEditorView::applyViewRange(double start, double size)
{
    const auto total = getTotalSamples();
    const auto area = getWaveformArea();

    if (total <= 0 || area.getWidth() <= 0)
        return;

    samplesPerPixel = juce::jlimit(finestSamplesPerPixel,
                                   getFitSamplesPerPixel(),
                                   size * total / area.getWidth());
    viewStartSample = start * total;
    clampView();
    repaint();
}

void SampleEditorView::zoomToWholeSample()
{
    refreshClipPointer();
    zoomToFit();
    repaint();
}

void SampleEditorView::setCaptureCallbacks(std::function<void()> onToggleCapture,
                                           std::function<void()> onClearCapture)
{
    captureCallback = std::move(onToggleCapture);
    clearCaptureCallback = std::move(onClearCapture);
    captureControlsVisible = captureCallback != nullptr;

    recordButton.setVisible(captureControlsVisible);
    clearButton.setVisible(captureControlsVisible);
    resized();
}

void SampleEditorView::setCaptureState(bool capturing, double seconds, int droppedSamples, bool reachedLimit)
{
    if (capturing == captureActive
        && juce::approximatelyEqual(seconds, captureSeconds)
        && droppedSamples == captureDropped
        && reachedLimit == captureLimitReached)
        return;

    captureActive = capturing;
    captureSeconds = seconds;
    captureDropped = droppedSamples;
    captureLimitReached = reachedLimit;

    // Recording and stopping are the same button, the way the transport's is:
    // one control, and its label says which half you are in.
    recordButton.setButtonText(captureActive ? TRANS("Stop") : TRANS("Record"));
    recordButton.setStyle(captureActive ? PillButton::Style::filled : PillButton::Style::outline);
    recordButton.setFillColour(Theme::pink());
    clearButton.setEnabled(! captureActive);
    resized();
    repaint();
}

juce::String SampleEditorView::getCaptureStatusText() const
{
    if (! captureControlsVisible)
        return {};

    juce::String text;

    if (captureActive)
        text = TRANS("REC") + "  " + juce::String(captureSeconds, 1) + TRANS(" s");
    else if (captureLimitReached)
        text = TRANS("Capture limit reached");

    // A hole in the audio outranks the timer: the reader needs to know the
    // recording is not what passed through, and needs to know it here rather
    // than by noticing a click later.
    if (captureDropped > 0)
        text = (text.isNotEmpty() ? text + "  -  " : juce::String())
             + juce::String(captureDropped) + TRANS(" smp dropped");

    return text;
}

void SampleEditorView::setLoadCallback(std::function<void()> onLoad)
{
    loadCallback = std::move(onLoad);
    loadButton.setVisible(loadCallback != nullptr);
    resized();
}

void SampleEditorView::setSendCallback(std::function<void()> onSend)
{
    sendCallback = std::move(onSend);
    sendButton.setVisible(sendCallback != nullptr);
    resized();
}

void SampleEditorView::setDropAtCallback(std::function<void(juce::Point<int>)> onDropAt)
{
    dropAtCallback = std::move(onDropAt);

    // The view listens on the button rather than the button knowing about
    // drags: a Button that also drags stops behaving like a button.
    if (dropAtCallback != nullptr)
        sendButton.addMouseListener(this, false);
    else
        sendButton.removeMouseListener(this);
}

void SampleEditorView::setTitle(const juce::String& title)
{
    if (title == clipTitle)
        return;

    clipTitle = title;
    repaint();
}

void SampleEditorView::setNotice(const juce::String& text)
{
    notice = text;
    repaint();
}

void SampleEditorView::setEmptyMessage(const juce::String& message)
{
    emptyMessage = message;
    repaint();
}

void SampleEditorView::refreshClipPointer()
{
    clip = clipSource ? clipSource() : nullptr;
}

void SampleEditorView::refresh()
{
    refreshClipPointer();
    clampView();
    clampSelection();
    refreshButtons();
    repaint();
}

void SampleEditorView::setExportContext(juce::AudioFormatManager* formats, juce::File defaultFolder)
{
    exportFormats = formats;
    exportFolder = std::move(defaultFolder);
}

void SampleEditorView::setExportCallback(std::function<void(const juce::File&, const juce::String&)> callback)
{
    exportCallback = std::move(callback);
}

void SampleEditorView::setEditCallback(std::function<void(const juce::String&)> callback)
{
    editCallback = std::move(callback);
}

void SampleEditorView::setBeforeEditCallback(std::function<void(const juce::String&)> callback)
{
    beforeEditCallback = std::move(callback);
}

//==============================================================================
int SampleEditorView::getTotalSamples() const
{
    return clip != nullptr ? clip->getNumSourceSamples() : 0;
}

double SampleEditorView::getFitSamplesPerPixel() const
{
    const auto area = getWaveformArea();
    const auto total = getTotalSamples();

    if (area.getWidth() <= 0 || total <= 0)
        return 1.0;

    return juce::jmax(finestSamplesPerPixel,
                      static_cast<double>(total) / static_cast<double>(area.getWidth()));
}

void SampleEditorView::zoomToFit()
{
    samplesPerPixel = getFitSamplesPerPixel();
    viewStartSample = 0.0;
    clampView();
}

void SampleEditorView::zoomBy(double factor, int anchorX)
{
    const auto area = getWaveformArea();

    if (area.getWidth() <= 0 || getTotalSamples() <= 0)
        return;

    // The sample under the pointer before and after the zoom is the same one,
    // so zooming in on something does not push it off screen.
    const auto anchored = juce::jlimit(area.getX(), area.getRight(), anchorX);
    const auto sampleUnderPointer = sampleAtX(anchored);

    samplesPerPixel = juce::jlimit(finestSamplesPerPixel,
                                   getFitSamplesPerPixel(),
                                   samplesPerPixel * factor);

    viewStartSample = sampleUnderPointer
                    - static_cast<double>(anchored - area.getX()) * samplesPerPixel;

    clampView();
    repaint();
}

void SampleEditorView::scrollBy(int pixels)
{
    viewStartSample += static_cast<double>(pixels) * samplesPerPixel;
    clampView();
    repaint();
}

void SampleEditorView::clampView()
{
    const auto area = getWaveformArea();
    const auto total = getTotalSamples();

    if (total <= 0 || area.getWidth() <= 0)
    {
        viewStartSample = 0.0;
        return;
    }

    samplesPerPixel = juce::jlimit(finestSamplesPerPixel, getFitSamplesPerPixel(), samplesPerPixel);

    const auto visible = static_cast<double>(area.getWidth()) * samplesPerPixel;
    viewStartSample = juce::jlimit(0.0, juce::jmax(0.0, total - visible), viewStartSample);
    refreshScrollBar();
}

double SampleEditorView::sampleAtX(int x) const
{
    const auto area = getWaveformArea();
    return viewStartSample + static_cast<double>(x - area.getX()) * samplesPerPixel;
}

double SampleEditorView::xAtSample(double sample) const
{
    const auto area = getWaveformArea();
    return area.getX() + (sample - viewStartSample) / samplesPerPixel;
}

//==============================================================================
juce::Rectangle<int> SampleEditorView::getWaveformArea() const
{
    // The bar sits below the waveform rather than over it: what it says about
    // the view has to be readable at the same time as the view.
    return getLocalBounds()
        .withTrimmedTop(headerHeight + rulerHeight)
        .withTrimmedBottom(ZoomScrollBar::thickness + 2)
        .reduced(edgePadding, edgePadding);
}

juce::Rectangle<int> SampleEditorView::getChannelLane(int channel, int numChannels) const
{
    const auto area = getWaveformArea();

    if (numChannels <= 1)
        return area;

    // Stereo is drawn as two lanes rather than one merged envelope: at sample
    // level a merged picture would show two channels' points on one line and
    // no way to tell which is which.
    const auto laneHeight = area.getHeight() / numChannels;
    return area.withHeight(laneHeight).translated(0, channel * laneHeight).reduced(0, 2);
}

void SampleEditorView::resized()
{
    refreshClipPointer();

    const auto place = [] (juce::Rectangle<int>& row, juce::Component& c, int width, int gap = 6)
    {
        c.setBounds(row.removeFromLeft(width));
        row.removeFromLeft(gap);
    };
    const auto chip = [] (juce::Rectangle<int>& row, juce::Component& c)
    {
        c.setBounds(row.removeFromLeft(24).withSizeKeepingCentre(22, 22));
        row.removeFromLeft(2);
    };

    // First row: getting audio in and out, hearing it, taking a step back.
    auto top = getLocalBounds().withHeight(toolbarRowHeight).reduced(edgePadding, 4);

    if (captureControlsVisible)
    {
        place(top, recordButton, recordButton.getPreferredWidth());
        place(top, clearButton, clearButton.getPreferredWidth());
    }

    if (loadCallback)
        place(top, loadButton, loadButton.getPreferredWidth());

    if (sendCallback)
        place(top, sendButton, sendButton.getPreferredWidth());

    place(top, exportButton, exportButton.getPreferredWidth(), 12);

    if (playCallback)
    {
        chip(top, playButton);
        chip(top, loopButton);
        chip(top, stopButton);
        top.removeFromLeft(10);
    }

    if (undoCallback)
    {
        chip(top, undoButton);
        chip(top, redoButton);
        top.removeFromLeft(10);
    }

    titleLeft = top.getX();

    // Second row: the edits, then the view.
    auto bottom = getLocalBounds().withY(toolbarRowHeight).withHeight(toolbarRowHeight).reduced(edgePadding, 3);

    const auto tool = [] (juce::Rectangle<int>& row, juce::Component& c)
    {
        c.setBounds(row.removeFromLeft(28).withSizeKeepingCentre(26, 24));
        row.removeFromLeft(3);
    };

    for (auto* button : { &cutButton, &copyButton, &pasteButton, &deleteButton })
        tool(bottom, *button);

    bottom.removeFromLeft(9);

    for (auto* button : { &trimButton, &silenceButton, &insertSilenceButton })
        tool(bottom, *button);

    bottom.removeFromLeft(9);

    for (auto* button : { &normaliseButton, &reverseButton })
        tool(bottom, *button);

    bottom.removeFromLeft(9);
    place(bottom, detectButton, detectButton.getPreferredWidth(), 4);

    fitButton.setBounds(bottom.removeFromRight(fitButton.getPreferredWidth()));
    bottom.removeFromRight(4);
    zoomInButton.setBounds(bottom.removeFromRight(22).withSizeKeepingCentre(20, 20));
    bottom.removeFromRight(2);
    zoomOutButton.setBounds(bottom.removeFromRight(22).withSizeKeepingCentre(20, 20));
    bottom.removeFromRight(4);
    zoomSelectionButton.setBounds(bottom.removeFromRight(24).withSizeKeepingCentre(22, 22));
    bottom.removeFromRight(8);
    snapButton.setBounds(bottom.removeFromRight(24).withSizeKeepingCentre(22, 22));

    horizontalBar.setBounds(getLocalBounds()
                                .removeFromBottom(ZoomScrollBar::thickness + 2)
                                .reduced(edgePadding, 1));

    clampView();
    refreshScrollBar();
}

//==============================================================================
void SampleEditorView::paint(juce::Graphics& g)
{
    refreshClipPointer();

    g.fillAll(Theme::panel());

    auto header = getLocalBounds().withHeight(headerHeight);
    g.setColour(Theme::panelHeader());
    g.fillRect(header);
    g.setColour(Theme::divider());
    g.fillRect(header.withHeight(1).withY(header.getBottom() - 1));

    // Drawn before the clip check: a capture that has not stopped yet has
    // nothing to show but is very much doing something, and a header that
    // says nothing there reads as a plugin that ignored the button.
    // The capture speaks first when it has something to say; a notice about
    // something already finished can wait behind a recording in progress.
    const auto captureStatus = getCaptureStatusText();

    if (const auto headerNote = captureStatus.isNotEmpty() ? captureStatus : notice; headerNote.isNotEmpty())
    {
        const auto statusLeft = titleLeft;
        const auto statusRight = juce::jmax(statusLeft, getWidth() - edgePadding);

        g.setColour(captureStatus.isEmpty() ? Theme::mutedText()
                                            : (captureActive ? Theme::pink() : Theme::amber()));
        g.setFont(Theme::mono(10.0f));
        g.drawText(headerNote,
                   juce::Rectangle<int>(statusLeft, 0, statusRight - statusLeft, toolbarRowHeight),
                   juce::Justification::centredRight, false);
    }

    if (clip == nullptr)
    {
        drawEmptyState(g);
        return;
    }

    // The name in the first row after its buttons, as far as the notice
    // on its right leaves room for.
    g.setColour(Theme::text());
    g.setFont(Theme::ui(11.5f, true));
    const auto titleWidth = juce::jmax(0, juce::jmin(260, getWidth() - edgePadding - titleLeft - 220));
    g.drawText(clipTitle.isNotEmpty() ? clipTitle : clip->getName(),
               juce::Rectangle<int>(titleLeft, 0, titleWidth, toolbarRowHeight), juce::Justification::centredLeft, true);

    drawInfoLine(g, getInfoArea());

    drawRuler(g, getLocalBounds().withTrimmedTop(headerHeight).withHeight(rulerHeight));

    const auto area = getWaveformArea();
    g.setColour(Theme::panelDeep());
    g.fillRoundedRectangle(area.toFloat(), 3.0f);

    // The part the clip plays, which is the part an edit will touch. Drawn
    // before the waveform so the audio itself stays the brightest thing here.
    const auto rate = clip->getClipSampleRate();
    const auto first = clip->getSourceOffsetSeconds() * rate;
    const auto last = first + clip->getPlayLengthSeconds() * rate;
    const auto regionLeft = juce::jmax(static_cast<double>(area.getX()), xAtSample(first));
    const auto regionRight = juce::jmin(static_cast<double>(area.getRight()), xAtSample(last));

    if (regionRight > regionLeft)
    {
        g.setColour(Theme::accent().withAlpha(0.10f));
        g.fillRect(juce::Rectangle<float>(static_cast<float>(regionLeft), static_cast<float>(area.getY()),
                                          static_cast<float>(regionRight - regionLeft),
                                          static_cast<float>(area.getHeight())));

        g.setColour(Theme::accent().withAlpha(0.45f));

        for (const auto edge : { regionLeft, regionRight })
            g.fillRect(juce::Rectangle<float>(static_cast<float>(edge), static_cast<float>(area.getY()),
                                              1.0f, static_cast<float>(area.getHeight())));
    }

    const auto numChannels = juce::jmax(1, clip->getNumSourceChannels());

    for (int channel = 0; channel < numChannels; ++channel)
        drawChannel(g, channel, getChannelLane(channel, numChannels));

    drawSelection(g, area);

    g.setColour(Theme::outline());
    g.drawRoundedRectangle(area.toFloat(), 3.0f, 1.0f);
}

juce::Rectangle<int> SampleEditorView::getInfoArea() const
{
    return getLocalBounds().withY(toolbarHeight).withHeight(infoHeight).reduced(edgePadding, 0);
}

juce::String SampleEditorView::formatPosition(double samples) const
{
    const auto rate = clip != nullptr ? clip->getClipSampleRate() : 0.0;

    if (showSamplesInInfo || rate <= 0.0)
        return juce::String(juce::roundToInt(samples));

    // m:ss.mmm - minutes, seconds, milliseconds, as a recorder counts.
    const auto totalMs = juce::roundToInt(samples / rate * 1000.0);
    return juce::String(totalMs / 60000) + ":" + juce::String((totalMs / 1000) % 60).paddedLeft('0', 2) + "."
         + juce::String(totalMs % 1000).paddedLeft('0', 3);
}

void SampleEditorView::drawInfoLine(juce::Graphics& g, juce::Rectangle<int> area) const
{
    if (clip == nullptr)
        return;

    int first = 0;
    int end = 0;
    getPlayedRegion(first, end);

    const auto rate = clip->getClipSampleRate();
    const auto channels = clip->getNumSourceChannels();
    juce::StringArray parts;
    parts.add(juce::String(juce::roundToInt(rate)) + " Hz");
    parts.add(channels >= 2 ? TRANS("Stereo") : TRANS("Mono"));
    parts.add(TRANS("Length") + " " + formatPosition(end - first));

    if (hasSelection())
        parts.add(TRANS("Selection") + " " + formatPosition(selectionStart - first) + " - " + formatPosition(selectionEnd - first)
                  + "  (" + formatPosition(selectionEnd - selectionStart) + ")");
    else
        parts.add(TRANS("Cursor") + " " + formatPosition(cursor - first));

    parts.add(samplesPerPixel >= 1.0 ? juce::String(juce::roundToInt(samplesPerPixel)) + TRANS(" smp / px")
                                     : juce::String(juce::roundToInt(1.0 / samplesPerPixel)) + TRANS(" px / smp"));

    g.setColour(Theme::faintText());
    g.setFont(Theme::mono(10.0f));
    g.drawText(parts.joinIntoString("   |   "), area, juce::Justification::centredLeft, true);
    g.drawText(showSamplesInInfo ? TRANS("samples") : TRANS("min:sec.ms"), area, juce::Justification::centredRight, false);
}

void SampleEditorView::drawSelection(juce::Graphics& g, juce::Rectangle<int> area) const
{
    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(area);
    const auto top = static_cast<float>(area.getY());
    const auto height = static_cast<float>(area.getHeight());

    if (hasSelection())
    {
        const auto left = static_cast<float>(xAtSample(selectionStart));
        const auto right = static_cast<float>(xAtSample(selectionEnd));
        g.setColour(juce::Colours::white.withAlpha(0.13f));
        g.fillRect(juce::Rectangle<float>(left, top, juce::jmax(1.0f, right - left), height));
        g.setColour(juce::Colours::white.withAlpha(0.7f));
        g.fillRect(juce::Rectangle<float>(left, top, 1.0f, height));
        g.fillRect(juce::Rectangle<float>(right - 1.0f, top, 1.0f, height));
    }
    else
    {
        g.setColour(juce::Colours::white.withAlpha(0.55f));
        g.fillRect(juce::Rectangle<float>(static_cast<float>(xAtSample(cursor)), top, 1.0f, height));
    }

    if (shownPlayhead >= 0.0)
    {
        g.setColour(Theme::amber());
        g.fillRect(juce::Rectangle<float>(static_cast<float>(xAtSample(shownPlayhead)), top, 1.5f, height));
    }
}

void SampleEditorView::drawEmptyState(juce::Graphics& g) const
{
    g.setColour(Theme::mutedText());
    g.setFont(Theme::ui(11.0f));
    g.drawText(emptyMessage,
               getLocalBounds().withTrimmedTop(headerHeight),
               juce::Justification::centred, true);
}

void SampleEditorView::drawRuler(juce::Graphics& g, juce::Rectangle<int> area) const
{
    const auto waveform = getWaveformArea();
    const auto rate = clip != nullptr ? clip->getClipSampleRate() : 0.0;

    if (rate <= 0.0 || waveform.getWidth() <= 0)
        return;

    // Ticks are chosen in whichever unit the zoom has reached: seconds while
    // the whole file is in view, and samples once one is more than a pixel wide.
    const auto secondsPerPixel = samplesPerPixel / rate;
    const auto niceSteps = { 0.001, 0.005, 0.01, 0.05, 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 30.0, 60.0 };
    auto step = 60.0;

    for (const auto candidate : niceSteps)
    {
        if (candidate / secondsPerPixel >= 70.0)
        {
            step = candidate;
            break;
        }
    }

    const auto firstSecond = std::floor((viewStartSample / rate) / step) * step;

    g.setFont(Theme::ui(9.0f));

    for (auto seconds = firstSecond; ; seconds += step)
    {
        const auto x = xAtSample(seconds * rate);

        if (x > waveform.getRight())
            break;

        if (x < waveform.getX())
            continue;

        g.setColour(Theme::divider());
        g.fillRect(juce::Rectangle<float>(static_cast<float>(x),
                                          static_cast<float>(area.getBottom() - 5), 1.0f, 5.0f));

        g.setColour(Theme::faintText());
        g.drawText(step < 1.0 ? juce::String(seconds, 3) : juce::String(seconds, 2),
                   juce::Rectangle<int>(static_cast<int>(x) + 3, area.getY(), 60, area.getHeight()),
                   juce::Justification::centredLeft, false);
    }
}

void SampleEditorView::drawChannel(juce::Graphics& g, int channel, juce::Rectangle<int> lane) const
{
    if (clip == nullptr || lane.getHeight() <= 2)
        return;

    const auto centre = static_cast<float>(lane.getCentreY());
    const auto halfHeight = static_cast<float>(lane.getHeight()) * 0.5f - 1.0f;

    g.setColour(Theme::divider());
    g.fillRect(juce::Rectangle<float>(static_cast<float>(lane.getX()), centre,
                                      static_cast<float>(lane.getWidth()), 1.0f));

    const auto amplitudeToY = [centre, halfHeight] (float value)
    {
        return centre - juce::jlimit(-1.0f, 1.0f, value) * halfHeight;
    };

    g.setColour(Theme::accent());

    if (samplesPerPixel >= 1.0)
    {
        // Zoomed out: one vertical line per pixel between the loudest and the
        // quietest sample it covers, which is the only honest way to draw more
        // samples than there are pixels.
        for (int x = lane.getX(); x < lane.getRight(); ++x)
        {
            const auto firstSample = static_cast<int>(std::floor(sampleAtX(x)));
            const auto count = juce::jmax(1, static_cast<int>(std::ceil(samplesPerPixel)));

            float lowest = 0.0f;
            float highest = 0.0f;

            if (! clip->getSampleRange(channel, firstSample, count, lowest, highest))
                continue;

            g.fillRect(juce::Rectangle<float>(static_cast<float>(x), amplitudeToY(highest),
                                              1.0f,
                                              juce::jmax(1.0f, amplitudeToY(lowest) - amplitudeToY(highest))));
        }

        return;
    }

    // Zoomed in past one sample per pixel: the samples are joined by a line,
    // and once they are far enough apart each one is marked. This is the level
    // the timeline never reaches, and the reason this window exists.
    const auto pixelsPerSample = 1.0 / samplesPerPixel;
    const auto firstSample = juce::jmax(0, static_cast<int>(std::floor(sampleAtX(lane.getX()))) - 1);
    const auto lastSample = juce::jmin(getTotalSamples() - 1,
                                       static_cast<int>(std::ceil(sampleAtX(lane.getRight()))) + 1);

    juce::Path line;
    auto started = false;

    for (int sample = firstSample; sample <= lastSample; ++sample)
    {
        float value = 0.0f;
        float unused = 0.0f;

        if (! clip->getSampleRange(channel, sample, 1, value, unused))
            continue;

        const auto x = static_cast<float>(xAtSample(sample));
        const auto y = amplitudeToY(value);

        if (! started)
        {
            line.startNewSubPath(x, y);
            started = true;
        }
        else
        {
            line.lineTo(x, y);
        }

        if (pixelsPerSample >= pixelsPerSampleForDots)
        {
            g.fillEllipse(x - 2.0f, y - 2.0f, 4.0f, 4.0f);

            // A stem down to the centre line, so a run of samples reads as
            // values rather than as a curve that happens to wobble.
            g.setColour(Theme::accent().withAlpha(0.35f));
            g.fillRect(juce::Rectangle<float>(x - 0.5f, juce::jmin(y, centre), 1.0f, std::abs(y - centre)));
            g.setColour(Theme::accent());
        }
    }

    if (started)
        g.strokePath(line, juce::PathStrokeType(1.2f));
}

//==============================================================================
void SampleEditorView::mouseWheelMove(const juce::MouseEvent& event,
                                      const juce::MouseWheelDetails& wheel)
{
    refreshClipPointer();

    if (clip == nullptr)
        return;

    // Wheel scrolls, Ctrl-wheel zooms - the same pair the playlist uses, so the
    // habit carries over.
    if (event.mods.isCommandDown())
    {
        zoomBy(wheel.deltaY > 0 ? 0.8 : 1.25, event.x);
        return;
    }

    scrollBy(juce::roundToInt(-wheel.deltaY * 160.0f));
}

void SampleEditorView::mouseDown(const juce::MouseEvent& event)
{
    // A press on the send button starts a gesture that is not the waveform's.
    if (event.eventComponent == &sendButton)
    {
        draggingToDrop = false;
        stopTimer();
        return;
    }

    refreshClipPointer();
    dragMode = DragMode::none;

    if (clip == nullptr)
        return;

    grabKeyboardFocus();

    // The info line: a click there switches between time and samples.
    if (getInfoArea().contains(event.getPosition()))
    {
        showSamplesInInfo = ! showSamplesInInfo;
        repaint(getInfoArea());
        return;
    }

    dragStartX = event.x;
    dragStartSample = viewStartSample;

    // The middle button, or Alt, moves the paper under the view, as a drag
    // used to before there was anything to select.
    if (event.mods.isMiddleButtonDown() || event.mods.isAltDown())
    {
        dragMode = DragMode::pan;
        return;
    }

    if (! event.mods.isLeftButtonDown() || ! getWaveformArea().contains(event.getPosition()))
        return;

    const auto at = juce::roundToInt(sampleAtX(event.x));

    // An edge of the selection, taken hold of where it is.
    if (hasSelection() && std::abs(event.x - static_cast<int>(xAtSample(selectionStart))) <= edgeGrabPixels)
    {
        dragMode = DragMode::startEdge;
        dragAnchor = selectionEnd;
        return;
    }

    if (hasSelection() && std::abs(event.x - static_cast<int>(xAtSample(selectionEnd))) <= edgeGrabPixels)
    {
        dragMode = DragMode::endEdge;
        dragAnchor = selectionStart;
        return;
    }

    dragMode = DragMode::select;

    // Shift carries on from the end of the selection, or the cursor, that was.
    if (event.mods.isShiftDown())
    {
        dragAnchor = hasSelection() ? (std::abs(at - selectionStart) > std::abs(at - selectionEnd) ? selectionStart : selectionEnd)
                                    : cursor;
        setSelection(juce::jmin(dragAnchor, at), juce::jmax(dragAnchor, at));
        return;
    }

    dragAnchor = at;
}

void SampleEditorView::mouseDrag(const juce::MouseEvent& event)
{
    if (event.eventComponent == &sendButton)
    {
        handleSendButtonDrag(event);
        return;
    }

    refreshClipPointer();

    if (clip == nullptr)
        return;

    if (dragMode == DragMode::pan)
    {
        viewStartSample = dragStartSample - static_cast<double>(event.x - dragStartX) * samplesPerPixel;
        clampView();
        repaint();
        return;
    }

    if (dragMode == DragMode::none || (dragMode == DragMode::select && event.getDistanceFromDragStart() < 3))
        return;

    const auto at = juce::roundToInt(sampleAtX(event.x));
    setSelection(juce::jmin(dragAnchor, at), juce::jmax(dragAnchor, at));

    // Past the window's edge the view follows.
    const auto area = getWaveformArea();

    if (event.x > area.getRight())
        scrollBy(juce::jmin(40, event.x - area.getRight()));
    else if (event.x < area.getX())
        scrollBy(-juce::jmin(40, area.getX() - event.x));
}

void SampleEditorView::mouseUp(const juce::MouseEvent& event)
{
    if (event.eventComponent == &sendButton)
    {
        finishSendDrag(event.getScreenPosition());
        return;
    }

    // A click, not a drag: the cursor goes there and nothing is selected.
    if (dragMode == DragMode::select && event.getDistanceFromDragStart() < 3 && ! event.mods.isShiftDown())
        setSelection(dragAnchor, dragAnchor);

    dragMode = DragMode::none;
}

void SampleEditorView::mouseDoubleClick(const juce::MouseEvent& event)
{
    if (event.eventComponent == this && getWaveformArea().contains(event.getPosition()))
        perform(Command::selectAll);
}

void SampleEditorView::timerCallback()
{
    if (juce::ModifierKeys::getCurrentModifiersRealtime().isLeftButtonDown())
        return;

    finishSendDrag(juce::Desktop::getMousePosition());
}

void SampleEditorView::handleSendButtonDrag(const juce::MouseEvent& event)
{
    // Far enough that a click made with a shaky hand is still a click.
    if (draggingToDrop || dropAtCallback == nullptr || event.getDistanceFromDragStart() < 8)
        return;

    draggingToDrop = true;
    setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    setNotice(TRANS("Let go over a playlist track"));
    startTimerHz(30);
}

void SampleEditorView::finishSendDrag(juce::Point<int> screenPosition)
{
    if (! draggingToDrop)
        return;

    draggingToDrop = false;
    stopTimer();
    setMouseCursor(juce::MouseCursor::NormalCursor);
    setNotice({});

    if (dropAtCallback != nullptr)
        dropAtCallback(screenPosition);
}

void SampleEditorView::buttonClicked(juce::Button* button)
{
    refreshClipPointer();

    if (button == &recordButton)
    {
        if (captureCallback)
            captureCallback();

        return;
    }

    if (button == &clearButton)
    {
        if (clearCaptureCallback)
            clearCaptureCallback();

        return;
    }

    if (button == &loadButton)
    {
        if (loadCallback)
            loadCallback();

        return;
    }

    if (button == &sendButton)
    {
        if (sendCallback)
            sendCallback();

        return;
    }

    if (button == &playButton)
        perform(shownPlayhead >= 0.0 ? Command::stop : Command::play);
    else if (button == &stopButton)
        perform(Command::stop);
    else if (button == &loopButton)
    {
        loopButton.setHighlighted(! loopButton.isHighlighted());

        // Playing on: start again with the new answer to "and then?".
        if (shownPlayhead >= 0.0)
            perform(Command::play);
    }
    else if (button == &undoButton)
    {
        if (undoCallback)
            undoCallback();
    }
    else if (button == &redoButton)
    {
        if (redoCallback)
            redoCallback();
    }
    else if (button == &snapButton)
        setSnapToZeroCrossings(! snapToZero);
    else if (button == &cutButton)
        perform(Command::cut);
    else if (button == &copyButton)
        perform(Command::copy);
    else if (button == &pasteButton)
        perform(Command::paste);
    else if (button == &deleteButton)
        perform(Command::remove);
    else if (button == &trimButton)
        perform(Command::trim);
    else if (button == &silenceButton)
        perform(Command::silence);
    else if (button == &insertSilenceButton)
        perform(Command::insertSilence);
    else if (button == &zoomSelectionButton)
        perform(Command::zoomToSelection);
    else if (button == &detectButton)
        detectTempoAndPitch();
    else if (button == &normaliseButton)
        perform(Command::normalise);
    else if (button == &reverseButton)
        perform(Command::reverse);
    else if (button == &zoomInButton)
        zoomBy(0.5, getWaveformArea().getCentreX());
    else if (button == &zoomOutButton)
        zoomBy(2.0, getWaveformArea().getCentreX());
    else if (button == &exportButton)
        exportSample();
    else if (button == &fitButton)
        zoomToFit(), repaint();
}

bool SampleEditorView::applyEdit(AudioClip::SampleEdit edit)
{
    if (clip == nullptr)
        return false;

    const auto name = edit == AudioClip::SampleEdit::normalise ? TRANS("Normalize")
                    : edit == AudioClip::SampleEdit::reverse   ? TRANS("Reverse")
                                                               : TRANS("Silence");
    int first = 0;
    int length = 0;
    getEditRange(first, length);

    // Asked before the snapshot: normalising audio that already reaches full
    // scale changes nothing, and an undo step that undoes nothing is worse than
    // no step at all.
    if (! clip->canApplySampleEdit(edit, first, length))
    {
        if (editCallback)
            editCallback({});

        return false;
    }

    // Snapshot first: the edit replaces the clip's audio, and undo restores the
    // clip that still points at the old buffer.
    if (beforeEditCallback)
        beforeEditCallback(name);

    if (stopCallback)
        stopCallback();

    if (! clip->applySampleEdit(edit, first, length))
        return false;

    refreshButtons();
    repaint();

    if (editCallback)
        editCallback(name);

    return true;
}

bool SampleEditorView::applySplice(const juce::String& name, int first, int numToRemove,
                                   const juce::AudioBuffer<float>* insert, int numToInsert)
{
    refreshClipPointer();

    if (clip == nullptr)
        return false;

    int playedFirst = 0;
    int playedEnd = 0;
    getPlayedRegion(playedFirst, playedEnd);
    const auto newLength = playedEnd - playedFirst - numToRemove + numToInsert;

    if (first < playedFirst || first + numToRemove > playedEnd || (numToRemove == 0 && numToInsert <= 0)
        || newLength < static_cast<int>(std::ceil(AudioClip::minimumLengthSeconds * clip->getClipSampleRate())))
    {
        setNotice(newLength <= 0 || numToRemove > 0 ? TRANS("That would leave nothing to play.") : juce::String());
        return false;
    }

    if (beforeEditCallback)
        beforeEditCallback(name);

    if (stopCallback)
        stopCallback();

    if (! clip->spliceSamples(first, numToRemove, insert, numToInsert))
        return false;

    // A clip on the timeline is a file: what the splice made is written out,
    // and the clip pointed at it, so the project opens to the same audio.
    if (bakeFolder != juce::File() && clip->hasOwnAudio() && exportFormats != nullptr)
    {
        const auto file = bakeFolder.getNonexistentChildFile(juce::File::createLegalFileName(clip->getName()) + " edit", ".wav", false);
        juce::AudioBuffer<float> audio;
        juce::String error;

        if (clip->copySamples(0, clip->getNumSourceSamples(), audio) && bakeFolder.createDirectory())
        {
            juce::WavAudioFormat wav;
            file.deleteFile();

            if (auto stream = file.createOutputStream())
            {
                std::unique_ptr<juce::OutputStream> owned(stream.release());
                std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(owned.get(), clip->getClipSampleRate(),
                                                                                  static_cast<unsigned int>(audio.getNumChannels()),
                                                                                  24, {}, 0));

                if (writer != nullptr)
                {
                    owned.release();

                    if (writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()))
                    {
                        writer = nullptr;
                        clip->setSourceFile(file);
                    }
                }
            }
        }

        if (clip->hasOwnAudio())
            setNotice(TRANS("The edit could not be written to ") + bakeFolder.getFullPathName());
    }

    clampView();
    clampSelection();
    refreshButtons();
    repaint();

    if (editCallback)
        editCallback(name);

    return true;
}

void SampleEditorView::getPlayedRegion(int& first, int& end) const
{
    first = end = 0;

    if (clip == nullptr)
        return;

    int length = 0;
    clip->getPlayedRegion(first, length);
    end = first + length;
}

void SampleEditorView::getEditRange(int& first, int& length) const
{
    if (hasSelection())
    {
        first = selectionStart;
        length = selectionEnd - selectionStart;
        return;
    }

    int end = 0;
    getPlayedRegion(first, end);
    length = end - first;
}

void SampleEditorView::clampSelection()
{
    int first = 0;
    int end = 0;
    getPlayedRegion(first, end);
    selectionStart = juce::jlimit(first, end, selectionStart);
    selectionEnd = juce::jlimit(selectionStart, end, selectionEnd);
    cursor = juce::jlimit(first, end, cursor);
}

int SampleEditorView::nearestZeroCrossing(int sample) const
{
    const auto audio = clip != nullptr ? clip->getSharedSamples() : nullptr;

    if (audio == nullptr || audio->getNumSamples() < 2)
        return sample;

    const auto reach = juce::jmax(1, juce::roundToInt(zeroCrossingSeconds * clip->getClipSampleRate()));
    const auto total = audio->getNumSamples();
    const auto valueAt = [&] (int index)
    {
        auto sum = 0.0f;

        for (int channel = 0; channel < audio->getNumChannels(); ++channel)
            sum += audio->getSample(channel, index);

        return sum;
    };

    // Outward from the sample, so the nearest crossing wins; a crossing sits
    // between index - 1 and index, and lands on whichever is nearer zero.
    for (int distance = 0; distance <= reach; ++distance)
    {
        for (const auto index : { sample + distance, sample - distance })
        {
            if (index < 1 || index >= total)
                continue;

            const auto before = valueAt(index - 1);
            const auto after = valueAt(index);

            if (after == 0.0f)
                return index;

            if ((before < 0.0f) != (after < 0.0f))
                return std::abs(before) < std::abs(after) ? index - 1 : index;
        }
    }

    return sample;
}

int SampleEditorView::snapped(int sample) const
{
    int first = 0;
    int end = 0;
    getPlayedRegion(first, end);
    sample = juce::jlimit(first, end, sample);

    // The played region's own ends are where they are.
    if (! snapToZero || sample == first || sample == end)
        return sample;

    return juce::jlimit(first, end, nearestZeroCrossing(sample));
}

void SampleEditorView::setSelection(int start, int end)
{
    refreshClipPointer();
    start = snapped(start);
    end = snapped(juce::jmax(start, end));

    if (end > start)
    {
        selectionStart = start;
        selectionEnd = end;
    }
    else
    {
        selectionStart = selectionEnd = cursor = start;
    }

    clampSelection();
    refreshButtons();
    repaint();
}

void SampleEditorView::setSnapToZeroCrossings(bool shouldSnap)
{
    snapToZero = shouldSnap;
    snapButton.setHighlighted(shouldSnap);
}

void SampleEditorView::setPlaybackCallbacks(std::function<void(int, int, bool)> play, std::function<void()> stop,
                                            std::function<double()> position)
{
    playCallback = std::move(play);
    stopCallback = std::move(stop);
    positionCallback = std::move(position);

    for (auto* button : { &playButton, &loopButton, &stopButton })
        button->setVisible(playCallback != nullptr);

    resized();
}

void SampleEditorView::setUndoCallbacks(std::function<void()> undo, std::function<void()> redo,
                                        std::function<bool()> canUndo, std::function<bool()> canRedo)
{
    undoCallback = std::move(undo);
    redoCallback = std::move(redo);
    canUndoCallback = std::move(canUndo);
    canRedoCallback = std::move(canRedo);
    undoButton.setVisible(undoCallback != nullptr);
    redoButton.setVisible(redoCallback != nullptr);
    refreshButtons();
    resized();
}

void SampleEditorView::setBakeFolder(const juce::File& folder)
{
    bakeFolder = folder;
}

double SampleEditorView::getVisibleLength() const
{
    return static_cast<double>(getWaveformArea().getWidth()) * samplesPerPixel;
}

void SampleEditorView::followPlayhead()
{
    const auto position = positionCallback != nullptr ? positionCallback() : -1.0;

    if (std::abs(position - shownPlayhead) < 0.5)
        return;

    shownPlayhead = position;
    playButton.setIcon(shownPlayhead >= 0.0 ? Icon::pause : Icon::play);

    // A page on at the right edge - or back, when a loop goes round to a
    // start that is off screen - leaving the playhead a little in from the
    // left. Not while the user has hold of the view or a selection's edge.
    if (shownPlayhead >= 0.0 && dragMode == DragMode::none)
    {
        const auto visible = getVisibleLength();
        const auto first = viewStartSample;

        if (visible > 0.0 && (shownPlayhead < first || shownPlayhead >= first + visible * 0.98))
        {
            viewStartSample = shownPlayhead - visible * 0.05;
            clampView();

            if (viewStartSample != first)
            {
                repaint();
                return;
            }
        }
    }

    repaint(getWaveformArea());

    if (shownPlayhead < 0.0)
        playheadTimer.stopTimer();
}

const juce::AudioBuffer<float>& SampleEditorView::getClipboard()
{
    return clipboardAudio;
}

double SampleEditorView::getClipboardSampleRate()
{
    return clipboardRate;
}

bool SampleEditorView::canPerform(Command command) const
{
    if (clip == nullptr)
        return false;

    switch (command)
    {
        case Command::cut:
        case Command::copy:
        case Command::remove:
        case Command::trim:
        case Command::zoomToSelection:
            return hasSelection();
        case Command::paste:
            return clipboardAudio.getNumSamples() > 0 && clipboardRate > 0.0;
        case Command::play:
            return playCallback != nullptr;
        case Command::stop:
            return stopCallback != nullptr;
        case Command::silence:
        case Command::insertSilence:
        case Command::normalise:
        case Command::reverse:
        case Command::selectAll:
            return true;
    }

    return false;
}

bool SampleEditorView::perform(Command command)
{
    refreshClipPointer();

    if (! canPerform(command))
        return false;

    int first = 0;
    int length = 0;
    getEditRange(first, length);

    switch (command)
    {
        case Command::copy:
        case Command::cut:
        {
            juce::AudioBuffer<float> copied;

            if (! clip->copySamples(selectionStart, selectionEnd - selectionStart, copied))
                return false;

            clipboardAudio = std::move(copied);
            clipboardRate = clip->getClipSampleRate();
            refreshButtons();

            if (command == Command::copy)
            {
                setNotice(TRANS("Copied") + " " + formatPosition(selectionEnd - selectionStart));
                return true;
            }

            const auto start = selectionStart;

            if (! applySplice(TRANS("Cut"), selectionStart, selectionEnd - selectionStart, nullptr, 0))
                return false;

            setSelection(start, start);
            return true;
        }

        case Command::remove:
        {
            const auto start = selectionStart;

            if (! applySplice(TRANS("Delete"), selectionStart, selectionEnd - selectionStart, nullptr, 0))
                return false;

            setSelection(start, start);
            return true;
        }

        case Command::trim:
        {
            int playedFirst = 0;
            int playedEnd = 0;
            getPlayedRegion(playedFirst, playedEnd);
            const auto keepStart = selectionStart;
            const auto keepEnd = selectionEnd;

            if (keepStart == playedFirst && keepEnd == playedEnd)
                return false;

            // The end first, so the start's numbers still hold - one step for both.
            juce::AudioBuffer<float> kept;

            if (! clip->copySamples(keepStart, keepEnd - keepStart, kept))
                return false;

            if (! applySplice(TRANS("Trim"), playedFirst, playedEnd - playedFirst, &kept, kept.getNumSamples()))
                return false;

            setSelection(playedFirst, playedFirst + kept.getNumSamples());
            return true;
        }

        case Command::paste:
        {
            // At this clip's rate: a paste from a clip at another one is
            // resampled on the way in, so it plays at the speed it was copied at.
            juce::AudioBuffer<float> audio;
            const auto ratio = clipboardRate / clip->getClipSampleRate();

            if (std::abs(ratio - 1.0) < 1.0e-9)
            {
                audio.makeCopyOf(clipboardAudio);
            }
            else
            {
                const auto outLength = juce::jmax(1, static_cast<int>(clipboardAudio.getNumSamples() / ratio));
                audio.setSize(clipboardAudio.getNumChannels(), outLength);

                for (int channel = 0; channel < audio.getNumChannels(); ++channel)
                {
                    juce::LagrangeInterpolator interpolator;
                    interpolator.process(ratio, clipboardAudio.getReadPointer(channel), audio.getWritePointer(channel), outLength,
                                         clipboardAudio.getNumSamples(), 0);
                }
            }

            const auto at = hasSelection() ? selectionStart : cursor;
            const auto replace = hasSelection() ? selectionEnd - selectionStart : 0;

            if (! applySplice(TRANS("Paste"), at, replace, &audio, audio.getNumSamples()))
                return false;

            setSelection(at, at + audio.getNumSamples());
            return true;
        }

        case Command::silence:
            return applyEdit(AudioClip::SampleEdit::silence);

        case Command::insertSilence:
        {
            const auto at = hasSelection() ? selectionStart : cursor;
            const auto amount = hasSelection() ? selectionEnd - selectionStart : juce::roundToInt(clip->getClipSampleRate());

            if (! applySplice(TRANS("Insert silence"), at, 0, nullptr, amount))
                return false;

            setSelection(at, at + amount);
            return true;
        }

        case Command::normalise:
            return applyEdit(AudioClip::SampleEdit::normalise);

        case Command::reverse:
            return applyEdit(AudioClip::SampleEdit::reverse);

        case Command::selectAll:
        {
            int playedFirst = 0;
            int playedEnd = 0;
            getPlayedRegion(playedFirst, playedEnd);
            selectionStart = playedFirst;
            selectionEnd = playedEnd;
            refreshButtons();
            repaint();
            return true;
        }

        case Command::zoomToSelection:
        {
            const auto area = getWaveformArea();
            const auto span = static_cast<double>(selectionEnd - selectionStart);
            samplesPerPixel = span * 1.1 / juce::jmax(1, area.getWidth());
            viewStartSample = selectionStart - span * 0.05;
            clampView();
            repaint();
            return true;
        }

        case Command::play:
        {
            int playedFirst = 0;
            int playedEnd = 0;
            getPlayedRegion(playedFirst, playedEnd);
            const auto from = hasSelection() ? selectionStart : cursor;
            const auto to = hasSelection() ? selectionEnd : playedEnd;

            if (to - from < 2)
                return false;

            playCallback(from, to, loopButton.isHighlighted());
            shownPlayhead = from;
            playButton.setIcon(Icon::pause);
            playheadTimer.startTimerHz(30);
            return true;
        }

        case Command::stop:
            stopCallback();
            shownPlayhead = -1.0;
            playButton.setIcon(Icon::play);
            repaint(getWaveformArea());
            return true;
    }

    return false;
}

void SampleEditorView::refreshButtons()
{
    const auto has = clip != nullptr;

    for (auto* button : { &cutButton, &copyButton, &deleteButton, &trimButton, &zoomSelectionButton })
        button->setEnabled(has && hasSelection());

    pasteButton.setEnabled(has && clipboardAudio.getNumSamples() > 0);

    for (auto* button : std::initializer_list<juce::Button*> { &silenceButton, &insertSilenceButton, &normaliseButton, &reverseButton, &detectButton, &exportButton })
        button->setEnabled(has);

    for (auto* button : { &playButton, &loopButton, &stopButton })
        button->setEnabled(has);

    undoButton.setEnabled(canUndoCallback != nullptr && canUndoCallback());
    redoButton.setEnabled(canRedoCallback != nullptr && canRedoCallback());
}

bool SampleEditorView::keyPressed(const juce::KeyPress& key)
{
    refreshClipPointer();

    if (clip == nullptr)
        return false;

    const auto mods = key.getModifiers();
    const auto code = key.getKeyCode();
    const auto command = mods.isCommandDown();
    const auto letter = juce::CharacterFunctions::toLowerCase(key.getTextCharacter());

    // Undo and redo only for a host that keeps its own steps; otherwise the
    // keys go on to the app's.
    if (command && (code == 'Z' || letter == 'z') && ! mods.isShiftDown() && undoCallback)
        return undoCallback(), true;

    if (command && (code == 'Y' || letter == 'y' || ((code == 'Z' || letter == 'z') && mods.isShiftDown())) && redoCallback)
        return redoCallback(), true;

    if (command && (code == 'X' || letter == 'x'))
        return perform(Command::cut) || hasSelection();

    if (command && (code == 'C' || letter == 'c'))
        return perform(Command::copy) || hasSelection();

    if (command && (code == 'V' || letter == 'v'))
        return perform(Command::paste) || clipboardAudio.getNumSamples() > 0;

    if (command && (code == 'A' || letter == 'a'))
        return perform(Command::selectAll);

    if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey)
    {
        if (command)
            return perform(Command::trim) || hasSelection();

        if (mods.isShiftDown())
            return perform(Command::silence);

        return perform(Command::remove) || hasSelection();
    }

    if (code == juce::KeyPress::insertKey)
        return perform(Command::insertSilence);

    if (code == juce::KeyPress::spaceKey && playCallback)
        return perform(shownPlayhead >= 0.0 ? Command::stop : Command::play);

    if (code == juce::KeyPress::escapeKey && hasSelection())
    {
        setSelection(selectionStart, selectionStart);
        return true;
    }

    return false;
}

void SampleEditorView::detectTempoAndPitch()
{
    refreshClipPointer();

    if (clip == nullptr)
    {
        setNotice(TRANS("There is nothing to listen to yet."));
        return;
    }

    int first = 0;
    int length = 0;
    clip->getPlayedRegion(first, length);

    juce::AudioBuffer<float> region;

    if (length <= 0 || ! clip->copySamples(first, length, region))
    {
        setNotice(TRANS("That audio could not be read."));
        return;
    }

    const auto rate = clip->getClipSampleRate();
    const auto tempo = AudioAnalysis::detectTempo(region, length, rate);
    const auto pitch = AudioAnalysis::detectPitch(region, length, rate);

    juce::StringArray parts;

    // Written as approximations because that is what they are. A number with no
    // hedge in front of it reads as a measurement.
    if (tempo.bpm > 0.0 && tempo.confidence > 0.15)
        parts.add(juce::String(tempo.bpm, 1) + TRANS(" BPM"));

    if (pitch.midiNote >= 0 && pitch.confidence > 0.3)
    {
        const auto cents = juce::roundToInt(pitch.centsOff);
        parts.add(juce::MidiMessage::getMidiNoteName(pitch.midiNote, true, true, 3)
                      + (std::abs(cents) >= 5 ? " " + juce::String(cents > 0 ? "+" : "") + juce::String(cents) + "c"
                                              : juce::String())
                      + " (" + juce::String(pitch.frequencyHz, 1) + " Hz)");
    }

    setNotice(parts.isEmpty() ? TRANS("No tempo or pitch stood out.")
                              : "~ " + parts.joinIntoString("  -  "));
}

void SampleEditorView::exportSample()
{
    if (clip == nullptr)
        return;

    const auto folder = exportFolder != juce::File()
        ? exportFolder
        : juce::File::getSpecialLocation(juce::File::userMusicDirectory);

    // Named after the clip, with a suffix, because the point of exporting an
    // edited sample is that it is not the file it came from.
    const auto suggested = folder.getChildFile(clip->getName() + "-edit.wav");

    exportChooser = std::make_unique<juce::FileChooser>(TRANS("Export sample"),
                                                        suggested,
                                                        "*.wav;*.aiff;*.aif;*.flac;*.ogg");

    exportChooser->launchAsync(juce::FileBrowserComponent::saveMode
                                   | juce::FileBrowserComponent::canSelectFiles
                                   | juce::FileBrowserComponent::warnAboutOverwriting,
                               [this] (const juce::FileChooser& chooser)
                               {
                                   const auto file = chooser.getResult();

                                   if (file == juce::File())
                                       return;

                                   const auto error = writeSampleTo(file);

                                   // The written file, not the chosen one: an
                                   // extension nothing can write became a wav.
                                   if (exportCallback)
                                       exportCallback(error.isEmpty() ? exportedFile : juce::File(), error);
                               });
}

juce::String SampleEditorView::writeSampleTo(const juce::File& file)
{
    refreshClipPointer();

    if (clip == nullptr)
        return TRANS("There is no sample to export.");

    if (exportFormats == nullptr)
        return TRANS("No audio formats are available to write with.");

    // The clip writes itself: the samples are its own, and the same call is
    // what the engine tests exercise without a window in the way.
    juce::String error;
    const auto written = clip->exportPlayedRegion(file, *exportFormats, error);

    if (written == juce::File())
        return error.isNotEmpty() ? error : TRANS("Writing the sample failed.");

    exportedFile = written;
    return {};
}

} // namespace djr
