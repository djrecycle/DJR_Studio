#include "SampleEditorView.h"
#include "DJRLookAndFeel.h"
#include "audio/SampleTools.h"

#include "audio/AudioAnalysis.h"

#include <algorithm>

#include "Theme.h"
#include "recording/SampleCapture.h"

#include <cmath>

namespace djr
{

namespace
{
    namespace Style = EditorStyle;

    // The editor's frame, in the design's pixels.
    /** The toolbar: three rows of 30 px buttons, 10 px in from its edges, and
        its border line. Two held every tool until the tools outgrew the width
        of the window; three keep them all in view. */
    constexpr int toolbarPad = 10;
    constexpr int toolbarSidePad = 14;
    constexpr int rowHeight = 30;
    constexpr int rowGap = 6;
    constexpr int toolbarHeight = toolbarPad + 3 * rowHeight + 2 * rowGap + toolbarPad + 1;
    /** The info strip under it, and its border line. */
    constexpr int infoHeight = 33;
    constexpr int headerHeight = toolbarHeight + infoHeight;
    /** The bar at the bottom: cursor, overview, view controls. */
    constexpr int bottomBarHeight = 43;
    constexpr int overviewWidth = 300;
    /** The column of channel names on the waveform's left, and its right margin. */
    constexpr int labelColumnWidth = 30;
    constexpr int waveRightMargin = 12;
    constexpr int rulerHeight = 22;
    /** Between the two channels' lanes. */
    constexpr int channelGap = 4;

    /** How close to a selection's edge a press takes hold of the edge. */
    constexpr int edgeGrabPixels = 5;
    /** How far an edge looks for a zero crossing to snap to, either way. */
    constexpr double zeroCrossingSeconds = 0.004;

    /** Pixels between two samples before each one gets its own dot. Closer than
        that the dots would merge into a thick line that says nothing more.
    */
    constexpr double pixelsPerSampleForDots = 5.0;
    /** How far in the zoom goes: 64 pixels per sample is far enough to see the
        shape of a click, and past it there is nothing left to see.
    */
    constexpr double finestSamplesPerPixel = 1.0 / 64.0;

    // The clipboard Copy and Cut fill: shared by every editor window, so a
    // piece of one recording can be pasted into another.
    juce::AudioBuffer<float> clipboardAudio;
    double clipboardRate = 0.0;

    /** "48 000": thousands set apart by a thin space, as the design writes them. */
    juce::String grouped(int value)
    {
        auto digits = juce::String(std::abs(value));
        juce::String out;

        for (int i = 0; i < digits.length(); ++i)
        {
            if (i > 0 && (digits.length() - i) % 3 == 0)
                out << juce::String::fromUTF8("\xe2\x80\x89");

            out << digits[i];
        }

        return (value < 0 ? "-" : "") + out;
    }

    const juce::String dot = juce::String::fromUTF8(" \xc2\xb7 ");
    /** How sure the tempo has to be to be shown. */
    constexpr double minimumBeatConfidence = 0.15;
    /** The same for a pitch: a single note scores near 1, and a mix of many
        instruments, which has no one pitch, mostly below this. */
    constexpr double minimumPitchConfidence = 0.75;

    /** A pitch as a tuner says it: the note, then how far off it is and its
        frequency - "A3", "+14 cents - 220.0 Hz". Empty when it is not sure. */
    struct PitchTexts
    {
        juce::String note, detail;
        bool found() const { return note.isNotEmpty(); }
        juce::String joined() const { return found() ? note + " " + detail : juce::String(); }
    };

    PitchTexts pitchTexts(const AudioAnalysis::Pitch& pitch)
    {
        PitchTexts texts;

        if (pitch.midiNote < 0 || pitch.confidence < minimumPitchConfidence)
            return texts;

        const auto cents = juce::roundToInt(pitch.centsOff);
        texts.note = pitch.getName();
        texts.detail = (cents == 0 ? juce::String() : juce::String(cents > 0 ? "+" : "-") + juce::String(std::abs(cents))
                                                       + juce::String::fromUTF8(" \xc2\xa2") + dot)
                     + juce::String(pitch.frequencyHz, 1) + " Hz";
        return texts;
    }
    const juce::String approx = juce::String::fromUTF8("\xe2\x89\x88 ");


    /** A segmented choice: one of a row of labels, the picked one filled. */
    class Segments final : public juce::Component
    {
    public:
        std::function<void(int)> onChange;

        void setOptions(const juce::StringArray& newOptions)
        {
            options = newOptions;
            enabled.clear();

            for (int i = 0; i < options.size(); ++i)
                enabled.add(true);

            selected = juce::jlimit(0, juce::jmax(0, options.size() - 1), selected);
            repaint();
        }

        void setOptionEnabled(int index, bool isEnabled)
        {
            if (juce::isPositiveAndBelow(index, enabled.size()))
                enabled.set(index, isEnabled);

            repaint();
        }

        void setSelected(int index)
        {
            selected = index;
            repaint();
        }

        int getSelected() const noexcept { return selected; }

        int getPreferredWidth() const
        {
            auto width = 0;

            for (const auto& option : options)
                width += labelWidth(option);

            return width + 2;
        }

        void paint(juce::Graphics& g) override
        {
            const auto alpha = isEnabled() ? 1.0f : 0.38f;
            const auto bounds = getLocalBounds().toFloat().reduced(0.5f);
            juce::Path outline;
            outline.addRoundedRectangle(bounds, 6.0f);

            {
                juce::Graphics::ScopedSaveState state(g);
                g.reduceClipRegion(outline);
                auto x = 1;

                for (int i = 0; i < options.size(); ++i)
                {
                    const auto width = labelWidth(options[i]);
                    const auto cell = juce::Rectangle<int>(x, 0, width, getHeight());
                    const auto picked = i == selected;
                    const auto optionAlpha = alpha * (enabled[i] ? 1.0f : 0.38f);

                    g.setColour((picked ? Style::accent() : Style::control()).withMultipliedAlpha(alpha));
                    g.fillRect(cell);

                    if (i > 0)
                    {
                        g.setColour(Style::pillBorder());
                        g.fillRect(cell.withWidth(1));
                    }

                    g.setColour((picked ? Style::root() : Style::soft()).withMultipliedAlpha(optionAlpha));
                    g.setFont(Style::sans(11.0f, 700));
                    g.drawText(options[i], cell, juce::Justification::centred, false);
                    x += width;
                }
            }

            g.setColour(Style::pillBorder().withMultipliedAlpha(alpha));
            g.strokePath(outline, juce::PathStrokeType(1.0f));
        }

        void mouseDown(const juce::MouseEvent& event) override
        {
            auto x = 1;

            for (int i = 0; i < options.size(); ++i)
            {
                const auto width = labelWidth(options[i]);

                if (event.x >= x && event.x < x + width && enabled[i])
                {
                    if (selected != i)
                    {
                        selected = i;
                        repaint();

                        if (onChange)
                            onChange(i);
                    }

                    return;
                }

                x += width;
            }
        }

    private:
        static int labelWidth(const juce::String& text)
        {
            return 20 + juce::roundToInt(juce::GlyphArrangement::getStringWidth(Style::sans(11.0f, 700), text));
        }

        juce::StringArray options;
        juce::Array<bool> enabled;
        int selected = 0;
    };

    /** The design's on/off switch: a 34 by 18 track and its knob. */
    class Switch final : public juce::Button
    {
    public:
        Switch() : juce::Button("switch") { setClickingTogglesState(true); }

        void paintButton(juce::Graphics& g, bool, bool) override
        {
            const auto bounds = getLocalBounds().toFloat().withSizeKeepingCentre(34.0f, 18.0f);
            const auto on = getToggleState();
            g.setColour(on ? Style::accent() : Style::strip());
            g.fillRoundedRectangle(bounds, 9.0f);

            if (! on)
            {
                g.setColour(Style::pillBorder());
                g.drawRoundedRectangle(bounds.reduced(0.5f), 8.5f, 1.0f);
            }

            const auto knob = juce::Rectangle<float>(14.0f, 14.0f)
                                  .withCentre({ on ? bounds.getRight() - 9.0f : bounds.getX() + 9.0f, bounds.getCentreY() });
            g.setColour(on ? Style::root() : Style::label());
            g.fillEllipse(knob);
        }
    };

    void styleField(juce::TextEditor& field, const juce::Font& font)
    {
        field.setFont(font);
        field.setColour(juce::TextEditor::backgroundColourId, Style::field());
        field.setColour(juce::TextEditor::outlineColourId, Style::chipBorder());
        field.setColour(juce::TextEditor::focusedOutlineColourId, Style::accent());
        field.setColour(juce::TextEditor::textColourId, Style::text());
        field.setColour(juce::TextEditor::highlightColourId, Style::accent().withAlpha(0.35f));
        field.setColour(juce::CaretComponent::caretColourId, Style::accent());
        field.setIndents(8, 0);
        field.setJustification(juce::Justification::centredLeft);
    }
}

//==============================================================================
/** What Detect found: tempo and key, as guesses, and what to do with them. */
class SampleEditorView::DetectCard final : public juce::Component
{
public:
    /** The shadow falls outside the card, so the component is this much larger. */
    static constexpr int margin = 24;
    static constexpr int cardWidth = 300;

    explicit DetectCard(SampleEditorView& owner) : view(owner)
    {
        setButton.setBright(true);
        setButton.onClick = [this]
        {
            if (view.tempoCallback && view.detectedBpm > 0.0)
            {
                view.tempoCallback(view.detectedBpm);
                view.setNotice(TRANS("Project tempo set to ") + juce::String(view.detectedBpm, 1) + " BPM");
            }

            view.hideDetectCard();
        };

        copyButton.onClick = [this]
        {
            juce::StringArray parts;

            if (view.detectedTempo.isNotEmpty())
                parts.add(view.detectedTempo);

            if (view.detectedKey.isNotEmpty())
                parts.add(view.detectedKey);

            if (view.detectedPitchNote.isNotEmpty())
                parts.add(view.getDetectedPitchText());

            juce::SystemClipboard::copyTextToClipboard(parts.joinIntoString(", "));
            view.setNotice(TRANS("Copied: ") + parts.joinIntoString(", "));
            view.hideDetectCard();
        };

        addAndMakeVisible(setButton);
        addAndMakeVisible(copyButton);
    }

    void setScope(const juce::String& newScope) { scope = newScope; repaint(); }

    int getCardHeight() const
    {
        const auto rows = static_cast<int>(getFigureRows().size());
        return 12 + 9 + 8 + figureRowHeight * juce::jmax(1, rows) + figureRowGap * juce::jmax(0, rows - 1) + 8 + 50 + 8 + 30 + 12;
    }

    bool hitTest(int x, int y) override { return getCard().contains(x, y); }

    void resized() override
    {
        auto row = getCard().reduced(14, 12).removeFromBottom(30);
        const auto showSet = view.tempoCallback != nullptr && view.detectedBpm > 0.0;
        setButton.setVisible(showSet);

        if (showSet)
        {
            copyButton.setBounds(row.removeFromRight(copyButton.getPreferredWidth()));
            row.removeFromRight(6);
            setButton.setBounds(row);
        }
        else
        {
            copyButton.setBounds(row);
        }
    }

    void paint(juce::Graphics& g) override
    {
        const auto card = getCard().toFloat();
        juce::Path shape;
        shape.addRoundedRectangle(card, 10.0f);
        juce::DropShadow(juce::Colours::black.withAlpha(0.55f), 30, { 0, 14 }).drawForPath(g, shape);

        g.setColour(Style::popover());
        g.fillPath(shape);
        g.setColour(Style::accent());
        g.strokePath(shape, juce::PathStrokeType(1.0f));

        auto area = getCard().reduced(14, 12);
        g.setColour(Style::accent());
        g.setFont(Style::caps());
        g.drawText((TRANS("Detect") + dot + scope).toUpperCase(), area.removeFromTop(9), juce::Justification::centredLeft, false);
        area.removeFromTop(8);

        const auto drawFigure = [&] (juce::Rectangle<int>& row, const Figure& figure)
        {
            auto column = row.removeFromLeft(getFigureWidth(figure));
            row.removeFromLeft(figureGap);
            Style::drawCaption(g, figure.caption, column.removeFromTop(9));
            column.removeFromTop(2);
            g.setColour(Style::text());
            g.setFont(Style::condensed(22.0f));
            g.drawText(figure.value, column.removeFromLeft(getValueWidth(figure) + 1), juce::Justification::centredLeft, false);

            if (figure.unit.isNotEmpty())
            {
                g.setColour(Style::label());
                g.setFont(Style::sans(12.0f));
                g.drawText(figure.unit, column.withTrimmedLeft(4), juce::Justification::centredLeft, false);
            }
        };

        // As many to a row as fit, and the rest on the next.
        const auto rows = getFigureRows();

        for (size_t r = 0; r < rows.size(); ++r)
        {
            auto row = area.removeFromTop(figureRowHeight);

            if (r + 1 < rows.size())
                area.removeFromTop(figureRowGap);

            for (const auto& figure : rows[r])
                drawFigure(row, figure);
        }

        area.removeFromTop(8);
        g.setColour(Style::soft());
        g.setFont(Style::sans(12.0f));
        g.drawFittedText(TRANS("These are guesses from what is on screen. Check by ear before you rely on them."),
                         area.removeFromTop(50), juce::Justification::topLeft, 3, 1.0f);
    }

private:
    juce::Rectangle<int> getCard() const { return getLocalBounds().reduced(margin); }

    static constexpr int figureRowHeight = 38;
    static constexpr int figureRowGap = 8;
    static constexpr int figureGap = 14;

    struct Figure
    {
        juce::String caption, value, unit;
    };

    static int getValueWidth(const Figure& figure)
    {
        return juce::roundToInt(juce::GlyphArrangement::getStringWidth(Style::condensed(22.0f), figure.value));
    }

    static int getFigureWidth(const Figure& figure)
    {
        const auto unitWidth = figure.unit.isEmpty() ? 0
                             : 4 + juce::roundToInt(juce::GlyphArrangement::getStringWidth(Style::sans(12.0f), figure.unit));
        return juce::jmax(Style::captionWidth(figure.caption), getValueWidth(figure) + unitWidth + 2);
    }

    /** What was found, in rows that fit the card: a dash where a number
        should be reads as a number, so nothing is shown for what was not. */
    std::vector<std::vector<Figure>> getFigureRows() const
    {
        std::vector<Figure> found;

        if (view.detectedBpm > 0.0)
            found.push_back({ TRANS("Tempo"), approx + juce::String(view.detectedBpm, 1), "BPM" });

        if (view.detectedKey.isNotEmpty())
            found.push_back({ TRANS("Key"), approx + view.detectedKey, {} });

        if (view.detectedPitchNote.isNotEmpty())
            found.push_back({ TRANS("Pitch"), approx + view.detectedPitchNote, view.detectedPitchDetail });

        std::vector<std::vector<Figure>> rows;
        const auto room = cardWidth - 28;
        auto used = 0;

        for (const auto& figure : found)
        {
            const auto width = getFigureWidth(figure);

            if (rows.empty() || (used > 0 && used + width > room))
            {
                rows.emplace_back();
                used = 0;
            }

            rows.back().push_back(figure);
            used += width + figureGap;
        }

        return rows;
    }

    SampleEditorView& view;
    juce::String scope;
    EditorButton setButton { "Set project tempo", EditorButton::Kind::pill, EditorStyle::Glyph::none, "Set project tempo" };
    EditorButton copyButton { "Copy", EditorButton::Kind::pill, EditorStyle::Glyph::none, "Copy" };
};

//==============================================================================
/** Export: what to write, in which format, depth and rate, and where. */
class SampleEditorView::ExportCard final : public juce::Component
{
public:
    static constexpr int cardWidth = 420;

    explicit ExportCard(SampleEditorView& owner) : view(owner)
    {
        closeButton.setGlyphSize(15.0f);
        closeButton.onClick = [this] { view.closeExportCard(); };
        cancelButton.onClick = [this] { view.closeExportCard(); };
        exportButton.setFilled(true);
        exportButton.onClick = [this] { view.writeExport(); };

        for (auto* segments : { &range, &format, &depth, &rate })
        {
            segments->onChange = [this] (int) { optionsChanged(); };
            addAndMakeVisible(*segments);
        }

        normalise.onClick = [this] { repaint(); };
        styleField(file, Style::mono(11.0f));
        file.onReturnKey = [this] { view.writeExport(); };
        file.onTextChange = [this] { repaint(); };

        for (auto* component : std::initializer_list<juce::Component*> { &closeButton, &cancelButton, &exportButton, &normalise, &file })
            addAndMakeVisible(component);

        setWantsKeyboardFocus(true);
    }

    void setUp(bool hasSelection, double selectionSeconds, double clipRate, const juce::File& suggested,
               juce::AudioFormatManager* formats)
    {
        range.setOptions({ TRANS("Whole sample"), TRANS("Selection") + " " + juce::String(selectionSeconds, 3) + " s" });
        range.setOptionEnabled(1, hasSelection);
        range.setSelected(hasSelection ? 1 : 0);

        // Only the formats there is something to write them with.
        formatExtensions.clear();
        juce::StringArray labels;

        for (const auto& [label, extension] : { std::pair<const char*, const char*> { "WAV", "wav" }, { "FLAC", "flac" },
                                                { "OGG", "ogg" }, { "AIFF", "aiff" } })
        {
            if (formats != nullptr && formats->findFormatForFileExtension(extension) != nullptr)
            {
                labels.add(label);
                formatExtensions.add(extension);
            }
        }

        format.setOptions(labels);
        depth.setOptions({ "16", "24", "32 float" });
        depth.setSelected(1);

        rates = { 44100.0, 48000.0, 96000.0 };
        juce::StringArray rateLabels { "44.1k", "48k", "96k" };

        // The audio's own rate is always offered: writing it unchanged is
        // the export that loses nothing.
        if (! rates.contains(clipRate) && clipRate > 0.0)
        {
            rates.insert(0, clipRate);
            rateLabels.insert(0, juce::String(clipRate / 1000.0, 1) + "k");
        }

        rate.setOptions(rateLabels);
        rate.setSelected(juce::jmax(0, rates.indexOf(clipRate)));

        const auto extension = suggested.getFileExtension().fromFirstOccurrenceOf(".", false, false).toLowerCase();
        format.setSelected(juce::jmax(0, formatExtensions.indexOf(extension)));
        file.setText(withTilde(suggested), false);
        optionsChanged();
    }

    juce::File getFile() const
    {
        auto path = file.getText().trim();

        if (path.startsWith("~"))
            path = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getFullPathName() + path.substring(1);

        const auto chosen = juce::File::isAbsolutePath(path) ? juce::File(path) : juce::File();
        return chosen == juce::File() ? chosen : chosen.withFileExtension(getExtension());
    }

    juce::String getExtension() const { return formatExtensions[format.getSelected()]; }
    bool selectionOnly() const { return range.getSelected() == 1; }
    int getBitDepth() const { return depth.getSelected() == 0 ? 16 : depth.getSelected() == 1 ? 24 : 32; }
    double getSampleRate() const { return rates[rate.getSelected()]; }
    bool shouldNormalise() const { return normalise.getToggleState(); }

    bool hitTest(int, int) override { return true; }

    void mouseDown(const juce::MouseEvent& event) override
    {
        // A click outside the card closes it, as Cancel would.
        if (! getCard().contains(event.getPosition()))
            view.closeExportCard();
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey)
        {
            view.closeExportCard();
            return true;
        }

        return true;
    }

    void resized() override
    {
        auto card = getCard();
        auto header = card.removeFromTop(52).reduced(16, 12);
        closeButton.setBounds(header.removeFromRight(28));
        card.removeFromTop(1);

        auto footer = card.removeFromBottom(57).withTrimmedTop(1).reduced(16, 12);
        exportButton.setBounds(footer.removeFromRight(exportButton.getPreferredWidth() + 14));
        footer.removeFromRight(8);
        cancelButton.setBounds(footer.removeFromRight(cancelButton.getPreferredWidth()));

        auto body = card.reduced(16, 12);
        const auto rowFor = [&] (juce::Component& control, int width)
        {
            auto row = body.removeFromTop(30);
            body.removeFromTop(4);
            control.setBounds(row.removeFromRight(width).withSizeKeepingCentre(width, 28));
        };

        rowFor(range, range.getPreferredWidth());
        rowFor(format, format.getPreferredWidth());
        rowFor(depth, depth.getPreferredWidth());
        rowFor(rate, rate.getPreferredWidth());
        rowFor(normalise, 34);
        body.removeFromTop(2);
        body.removeFromTop(13);
        file.setBounds(body.removeFromTop(30));
    }

    void paint(juce::Graphics& g) override
    {
        const auto card = getCard().toFloat();
        juce::Path shape;
        shape.addRoundedRectangle(card, 12.0f);
        juce::DropShadow(juce::Colours::black.withAlpha(0.6f), 60, { 0, 24 }).drawForPath(g, shape);
        g.setColour(Style::toolbar());
        g.fillPath(shape);
        g.setColour(Style::pillBorder());
        g.strokePath(shape, juce::PathStrokeType(1.0f));

        auto area = getCard();
        auto header = area.removeFromTop(52);
        g.setColour(Style::text());
        g.setFont(Style::condensed(15.0f).withExtraKerningFactor(0.1f));
        g.drawText(TRANS("Export sample").toUpperCase(), header.reduced(16, 0), juce::Justification::centredLeft, false);
        g.setColour(Style::divider());
        g.fillRect(area.removeFromTop(1));
        g.fillRect(area.withTop(area.getBottom() - 57).withHeight(1));

        auto body = area.reduced(16, 12);
        g.setFont(Style::sans(13.0f));

        for (const auto& label : { TRANS("Range"), TRANS("Format"), TRANS("Bit depth"), TRANS("Sample rate"),
                                   TRANS("Normalize to -1 dB") })
        {
            g.setColour(Style::soft());
            g.drawText(label, body.removeFromTop(30), juce::Justification::centredLeft, false);
            body.removeFromTop(4);
        }

        body.removeFromTop(2);
        Style::drawCaption(g, TRANS("File"), body.removeFromTop(9));

        auto footer = getCard().removeFromBottom(57).withTrimmedTop(1).reduced(16, 12);
        g.setColour(Style::label());
        g.setFont(Style::sans(12.0f));
        g.drawText(getSizeEstimate(), footer, juce::Justification::centredLeft, false);
    }

private:
    juce::Rectangle<int> getCard() const
    {
        return getLocalBounds().withSizeKeepingCentre(cardWidth, 52 + 1 + 12 + 5 * 34 + 2 + 13 + 30 + 12 + 57);
    }

    void optionsChanged()
    {
        // Ogg is quality, not depth; FLAC stops at 24.
        const auto extension = getExtension();
        depth.setEnabled(extension != "ogg");
        depth.setOptionEnabled(2, extension == "wav" || extension == "aiff");

        if (extension == "flac" && depth.getSelected() == 2)
            depth.setSelected(1);

        if (const auto chosen = getFile(); chosen != juce::File())
            file.setText(withTilde(chosen), false);

        repaint();
    }

    /** The path as the design writes it: the home folder as ~. */
    static juce::String withTilde(const juce::File& chosen)
    {
        const auto home = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
        return chosen.isAChildOf(home) ? "~/" + chosen.getRelativePathFrom(home) : chosen.getFullPathName();
    }

    juce::String getSizeEstimate() const
    {
        const auto seconds = view.getExportSeconds(selectionOnly());
        const auto channels = juce::jmax(1, view.clip != nullptr ? view.clip->getNumSourceChannels() : 1);
        const auto extension = getExtension();
        auto bytes = seconds * getSampleRate() * channels * getBitDepth() / 8.0;

        if (extension == "flac")
            bytes *= 0.6;
        else if (extension == "ogg")
            bytes = seconds * 192000.0 / 8.0;

        return approx + juce::File::descriptionOfSizeInBytes(static_cast<juce::int64>(bytes));
    }

    SampleEditorView& view;
    Segments range, format, depth, rate;
    juce::StringArray formatExtensions;
    juce::Array<double> rates;
    Switch normalise;
    juce::TextEditor file;
    EditorButton closeButton { "Close", EditorButton::Kind::chip, EditorStyle::Glyph::close };
    EditorButton cancelButton { "Cancel", EditorButton::Kind::pill, EditorStyle::Glyph::none, "Cancel" };
    EditorButton exportButton { "Export", EditorButton::Kind::pill, EditorStyle::Glyph::none, "Export" };
};

//==============================================================================
juce::Array<juce::Button*> SampleEditorView::allButtons()
{
    return { &recordButton, &modeButton, &appendButton, &lengthButton, &clearButton, &loadButton, &exportButton, &sendButton,
             &playButton, &stopButton, &loopButton, &undoButton, &redoButton, &cutButton, &copyButton, &pasteButton,
             &deleteButton, &trimButton, &silenceButton, &insertSilenceButton, &dcButton, &noiseButton, &gateButton, &denoiseButton, &profileButton, &spectrumButton, &editNotesButton, &regionButton, &sliceButton, &envelopeButton, &envelopeApplyButton, &envelopeCancelButton, &detectButton, &beatsButton, &chordsButton,
             &normaliseButton, &amplifyButton, &reverseButton, &fadeInButton, &fadeOutButton, &pitchButton,
             &stretchButton, &swapButton, &monoButton, &declickButton, &snapButton, &zoomSelectionButton,
             &zoomOutButton, &zoomInButton, &fitButton };
}

SampleEditorView::SampleEditorView()
{
    // The design's tooltips: what it does, then its key.
    const auto tip = [] (EditorButton& button, const juce::String& what, const juce::String& key = {})
    {
        button.setTooltip(key.isNotEmpty() ? what + dot + key : what);
    };

    tip(recordButton, TRANS("Record what passes through this insert"), "R");
    tip(playButton, TRANS("Play the selection, or from the cursor"), "Space");
    tip(stopButton, TRANS("Stop"));
    tip(loopButton, TRANS("Loop: play the selection round and round"));
    tip(modeButton, TRANS("Record when: now, on the first sound, or when the transport plays"));
    tip(lengthButton, TRANS("Length: how long a take runs before it stops by itself"));
    tip(appendButton, TRANS("Append: a take continues the audio already here. Off, it replaces it"));
    tip(clearButton, TRANS("Clear: throw the audio away"));
    tip(loadButton, TRANS("Load an audio file"), "Ctrl+O");
    tip(exportButton, TRANS("Export the sample to a file"));
    tip(sendButton, TRANS("Send to playlist, click or drag onto a track"));
    tip(undoButton, TRANS("Undo"), "Ctrl+Z");
    tip(redoButton, TRANS("Redo"), "Ctrl+Y");
    tip(cutButton, TRANS("Cut"), "Ctrl+X");
    tip(copyButton, TRANS("Copy"), "Ctrl+C");
    tip(pasteButton, TRANS("Paste"), "Ctrl+V");
    tip(deleteButton, TRANS("Delete"), "Del");
    tip(trimButton, TRANS("Trim to selection"), "T");
    tip(silenceButton, TRANS("Silence selection"), "S");
    tip(insertSilenceButton, TRANS("Insert silence"), "I");
    tip(dcButton, TRANS("Center: remove a DC offset"));
    tip(noiseButton, TRANS("Noise: white or pink"));
    tip(editNotesButton, TRANS("Edit notes: see every note in the audio, with the pitch it was sung at"));
    editNotesButton.setOn(true);
    tip(regionButton, TRANS("Region: mark the selection as a region you can pick, rename and send"), "M");
    tip(sliceButton, TRANS("Slice: cut at every hit into regions. Right-click for how readily"));
    tip(gateButton, TRANS("Noise gate: silences what stays below a level"));
    tip(denoiseButton, TRANS("Denoise: takes the captured noise profile out of the sound"));
    tip(profileButton, TRANS("Noise profile: select a stretch of the noise alone, then press this"));
    tip(spectrumButton, TRANS("Spectrum: the loudness of each frequency in the selection"));
    tip(envelopeButton, TRANS("Envelope: draw a volume curve, click again for pan, again to leave"));
    tip(detectButton, TRANS("Detect tempo, key and pitch"));
    tip(beatsButton, TRANS("Mark the beats: reads the tempo of the selection, or of everything, and flags each beat. "
                           "Click again with nothing selected to clear them"));
    chordsButton.addMouseListener(this, false);
    tip(chordsButton, TRANS("Mark the chords: reads the chords of the selection, or of everything, and flags each place "
                            "the chord changes. Click again with nothing selected to clear them. Right-click to choose how many changes it finds"));
    tip(normaliseButton, TRANS("Normalize"), "N");
    tip(amplifyButton, TRANS("Gain"), "G");
    tip(reverseButton, TRANS("Reverse"), "R");
    tip(fadeInButton, TRANS("Fade in"), "F");
    tip(fadeOutButton, TRANS("Fade out"), "Shift+F");
    tip(pitchButton, TRANS("Pitch shift: higher or lower in semitones, the length kept"), "P");
    tip(stretchButton, TRANS("Time stretch: longer or shorter, the pitch kept"), "E");
    tip(swapButton, TRANS("Swap channels"));
    tip(monoButton, TRANS("Mix to mono"));
    tip(declickButton, TRANS("Declick"));
    tip(snapButton, TRANS("Snap to zero crossings"));
    tip(zoomSelectionButton, TRANS("Zoom to selection"));
    tip(zoomOutButton, TRANS("Zoom out"));
    tip(zoomInButton, TRANS("Zoom in"));
    tip(fitButton, TRANS("Fit the whole sample"));

    for (auto* button : { &playButton, &detectButton, &sendButton })
        button->setBright(true);

    for (auto* button : allButtons())
    {
        button->addListener(this);
        addAndMakeVisible(button);
    }

    // Not there yet: shown, as the design has them, but not offered.

    envelopeApplyButton.setVisible(false);
    envelopeCancelButton.setVisible(false);

    // Shown when the host says what they drive.
    for (auto* button : std::initializer_list<juce::Button*> { &recordButton, &modeButton, &appendButton, &lengthButton, &clearButton,
                                                                &loadButton, &sendButton, &playButton, &stopButton,
                                                                &loopButton, &undoButton, &redoButton })
        button->setVisible(false);

    snapButton.setFilled(snapToZero);

    styleField(titleField, Style::sans(12.0f, 600));
    titleField.setTextToShowWhenEmpty(TRANS("Untitled capture"), Style::label());
    titleField.onReturnKey = [this] { grabKeyboardFocus(); };
    titleField.onEscapeKey = [this] { titleField.setText(clipTitle, false); grabKeyboardFocus(); };
    titleField.onFocusLost = [this]
    {
        const auto name = titleField.getText().trim();

        if (name.isNotEmpty() && name != clipTitle && titleCallback)
        {
            titleCallback(name);
            clipTitle = name;
            setNotice(TRANS("Renamed: ") + name);
        }
        else
        {
            titleField.setText(clipTitle, false);
        }
    };
    titleField.setReadOnly(true);
    addAndMakeVisible(titleField);

    // For the editing keys; a key it has no use for goes on to the host.
    setWantsKeyboardFocus(true);
}

SampleEditorView::~SampleEditorView()
{
    // The reading first: it calls back into this view when it ends.
    noteJob.reset();
    noteProgress.reset();
    noteDialog.reset();
    noteEditor.reset();
    exportCard.reset();
    detectCard.reset();

    for (auto* button : allButtons())
        button->removeListener(this);
}

void SampleEditorView::setLevelCallback(std::function<std::pair<float, float>()> levels)
{
    levelCallback = std::move(levels);

    if (levelCallback)
        meterTimer.startTimerHz(30);
    else
        meterTimer.stopTimer();

    resized();
}

void SampleEditorView::pollLevels()
{
    if (! levelCallback)
        return;

    const auto [left, right] = levelCallback();

    // Up at once, down slowly: a peak is seen, and the bar does not flicker.
    const auto follow = [] (float shown, float amplitude)
    {
        return juce::jmax(Theme::meterPosition(amplitude), shown - 0.025f);
    };

    const auto newLeft = follow(meterLeft, left);
    const auto newRight = follow(meterRight, right);

    if (! juce::approximatelyEqual(newLeft, meterLeft) || ! juce::approximatelyEqual(newRight, meterRight))
    {
        meterLeft = newLeft;
        meterRight = newRight;
        repaint(meterArea);
    }
}

void SampleEditorView::setTitleCallback(std::function<void(const juce::String&)> rename)
{
    titleCallback = std::move(rename);
    titleField.setReadOnly(titleCallback == nullptr);
}

void SampleEditorView::setFileDropCallback(std::function<void(const juce::File&)> open)
{
    fileDropCallback = std::move(open);
}

void SampleEditorView::setTempoCallback(std::function<void(double)> setTempo)
{
    tempoCallback = std::move(setTempo);
}

void SampleEditorView::setIdleSampleRate(double rate)
{
    if (! juce::approximatelyEqual(rate, idleSampleRate))
    {
        idleSampleRate = rate;
        repaint(getInfoArea());
    }
}

void SampleEditorView::setSourceLabel(const juce::String& source)
{
    sourceLabel = source;
    repaint(getInfoArea());
}

bool SampleEditorView::isInterestedInFileDrag(const juce::StringArray& files)
{
    if (fileDropCallback == nullptr || captureActive)
        return false;

    for (const auto& path : files)
        if (juce::File(path).hasFileExtension("wav;aiff;aif;flac;ogg;mp3"))
            return true;

    return false;
}

void SampleEditorView::filesDropped(const juce::StringArray& files, int, int)
{
    for (const auto& path : files)
    {
        if (juce::File(path).hasFileExtension("wav;aiff;aif;flac;ogg;mp3") && fileDropCallback)
        {
            fileDropCallback(juce::File(path));
            return;
        }
    }
}

void SampleEditorView::setClipSource(std::function<AudioClip*()> source, const juce::String& title)
{
    clipSource = std::move(source);
    clipTitle = title;
    refreshClipPointer();
    zoomToFit();
    titleField.setText(clipTitle.isNotEmpty() ? clipTitle : clip != nullptr ? clip->getName() : juce::String(), false);

    // Another clip: nothing of it is selected yet.
    selectionStart = selectionEnd = cursor = 0;
    clampSelection();
    refreshButtons();
    repaint();
}

void SampleEditorView::refreshScrollBar()
{
    // The overview shows where the view is; it is drawn, not a component.
    repaint(getBottomBarArea());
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

    for (auto* button : std::initializer_list<juce::Button*> { &recordButton, &modeButton, &appendButton, &lengthButton, &clearButton })
        button->setVisible(captureControlsVisible);

    resized();
}

void SampleEditorView::setNotesCallback(std::function<void(const std::vector<AudioAnalysis::Note>&, double, const juce::String&)> callback)
{
    notesCallback = std::move(callback);

    if (noteEditor != nullptr)
        noteEditor->setCanSendToPianoRoll(notesCallback != nullptr);
}

void SampleEditorView::sendNotesToPianoRoll()
{
    if (! notesCallback || noteEditor == nullptr || noteEditor->getNoteMap() == nullptr)
        return;

    // The notes as the note editor shows them, edits and all, from the start
    // of what was read.
    const auto& map = *noteEditor->getNoteMap();
    std::vector<AudioAnalysis::Note> notes;

    for (int i = 0; i < static_cast<int>(map.notes.size()); ++i)
    {
        const auto& note = map.notes[static_cast<size_t>(i)];

        const auto edit = i < static_cast<int>(noteEditor->getEdits().size()) ? noteEditor->getEdits()[static_cast<size_t>(i)] : NoteEdit {};

        if (! note.isPitched() || edit.muted)
            continue;

        // Where it now is, as long as it now is, as loud as it is now heard.
        AudioAnalysis::Note sent;
        sent.startSamples = noteEditor->getPlacedStart(i) - map.firstSample;
        sent.lengthSamples = noteEditor->getPlacedEnd(i) - noteEditor->getPlacedStart(i);
        sent.midi = juce::jlimit(0, 127, juce::roundToInt(noteEditor->getShownPitch(i)));
        sent.velocity = juce::jlimit(0.3f, 1.0f, 0.3f + 0.7f * note.level * static_cast<float>(edit.levelFactor()));
        notes.push_back(sent);
    }

    if (notes.empty())
    {
        setNotice(TRANS("There are no pitched notes to send."));
        return;
    }

    notesCallback(notes, map.sampleRate, clip != nullptr ? clip->getName() : juce::String());
    setNotice(juce::String(static_cast<int>(notes.size())) + TRANS(" notes sent to a new piano roll track"));
}

void SampleEditorView::setSendRegionsCallback(std::function<void(bool toSampler)> callback)
{
    sendRegionsCallback = std::move(callback);
}

void SampleEditorView::setCaptureOptionsCallback(std::function<void(int, bool, double)> callback)
{
    captureOptionsCallback = std::move(callback);
    appendButton.setOn(true);
    announceCaptureOptions();
}

void SampleEditorView::announceCaptureOptions()
{
    if (captureOptionsCallback)
        captureOptionsCallback(recordWhen, appendButton.isOn(), takeLengthSeconds(takeLengthChoice));
}

double SampleEditorView::takeLengthSeconds(int choice)
{
    static constexpr double seconds[] { 0.0, 5.0, 10.0, 30.0, 60.0 };
    return seconds[juce::jlimit(0, 4, choice)];
}

void SampleEditorView::showLengthMenu()
{
    const juce::StringArray names { TRANS("Max"), "5 s", "10 s", "30 s", "60 s" };
    juce::PopupMenu menu;

    for (int i = 0; i < names.size(); ++i)
        menu.addItem(i + 1, names[i], ! captureActive, takeLengthChoice == i);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&lengthButton),
                       [safe = juce::Component::SafePointer<SampleEditorView>(this), names] (int result)
                       {
                           if (safe == nullptr || result <= 0)
                               return;

                           safe->takeLengthChoice = result - 1;
                           safe->lengthButton.setButtonText(names[result - 1]);
                           safe->resized();
                           safe->announceCaptureOptions();
                       });
}

void SampleEditorView::showRecordWhenMenu()
{
    const juce::StringArray names { TRANS("Now"), TRANS("On input"), TRANS("On play") };
    juce::PopupMenu menu;

    for (int i = 0; i < names.size(); ++i)
        menu.addItem(i + 1, names[i], ! captureActive, recordWhen == i);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&modeButton),
                       [safe = juce::Component::SafePointer<SampleEditorView>(this), names] (int result)
                       {
                           if (safe == nullptr || result <= 0)
                               return;

                           safe->recordWhen = result - 1;
                           safe->modeButton.setButtonText(names[result - 1]);
                           safe->resized();
                           safe->announceCaptureOptions();
                       });
}

void SampleEditorView::setCaptureState(bool capturing, double seconds, int droppedSamples, bool reachedLimit, bool waiting)
{
    if (capturing == captureActive
        && waiting == captureWaiting
        && juce::approximatelyEqual(seconds, captureSeconds)
        && droppedSamples == captureDropped
        && reachedLimit == captureLimitReached)
        return;

    const auto changed = capturing != captureActive;
    captureActive = capturing;
    captureWaiting = waiting;
    captureSeconds = seconds;
    captureDropped = droppedSamples;
    captureLimitReached = reachedLimit;

    // Recording and stopping are the same button, the way the transport's is:
    // one control, and its label says which half you are in.
    recordButton.setRecording(captureActive, formatSeconds(captureSeconds, 1).paddedLeft('0', 7));
    refreshButtons();

    if (changed)
        resized();

    repaint();
}

juce::String SampleEditorView::getCaptureStatusText() const
{
    if (! captureControlsVisible)
        return {};

    juce::String text;

    if (captureActive)
        text = captureWaiting ? TRANS("ARMED") + dot + (recordWhen == 2 ? TRANS("waiting for Play") : TRANS("waiting for sound"))
                              : TRANS("REC") + dot + TRANS("what passes through this insert is being captured");
    else if (captureLimitReached)
        text = TRANS("Capture limit reached");

    // A hole in the audio outranks the rest: the reader needs to know the
    // recording is not what passed through, and here rather than by
    // noticing a click later.
    if (captureDropped > 0)
        text = (text.isNotEmpty() ? text + dot : juce::String())
             + juce::String(captureDropped) + TRANS(" samples dropped");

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

    // Not while it is being typed over.
    if (! titleField.hasKeyboardFocus(true))
        titleField.setText(clipTitle, false);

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
    checkNoteEditorStillCurrent();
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
    // Below the toolbar, the info strip and the ruler; right of the channel
    // names; above the bottom bar.
    return getLocalBounds()
        .withTrimmedTop(headerHeight + rulerHeight)
        .withTrimmedBottom(bottomBarHeight)
        .withTrimmedLeft(labelColumnWidth)
        .withTrimmedRight(waveRightMargin);
}

juce::Rectangle<int> SampleEditorView::getChannelLane(int channel, int numChannels) const
{
    const auto area = getWaveformArea();

    if (numChannels <= 1)
        return area;

    // Stereo is drawn as two lanes rather than one merged envelope: at sample
    // level a merged picture would show two channels' points on one line and
    // no way to tell which is which. A dark band sets them apart.
    const auto laneHeight = (area.getHeight() - channelGap * (numChannels - 1)) / numChannels;
    return area.withHeight(laneHeight).translated(0, channel * (laneHeight + channelGap));
}

void SampleEditorView::resized()
{
    refreshClipPointer();
    separators.clear();

    // A clip handed over before the view had a width was fitted to nothing;
    // fitted again now there is room to fit it to.
    if (laidOutWidth <= 0 && getWidth() > 0)
        zoomToFit();

    laidOutWidth = getWidth();

    // A row of the toolbar: buttons `gap` apart, a separator where there is
    // a null. Separators between two groups only, never at an end.
    const auto layoutRow = [this] (std::initializer_list<juce::Component*> items, int x, int y, int gap, int separatorHeight)
    {
        auto pendingSeparator = false;
        auto any = false;

        for (auto* item : items)
        {
            if (item == nullptr)
            {
                pendingSeparator = any;
                continue;
            }

            if (! item->isVisible())
                continue;

            if (pendingSeparator)
            {
                separators.add({ x + 3, y + (rowHeight - separatorHeight) / 2, 1, separatorHeight });
                x += 7 + gap;
                pendingSeparator = false;
            }

            const auto width = dynamic_cast<EditorButton*>(item) != nullptr ? dynamic_cast<EditorButton*>(item)->getPreferredWidth()
                                                                              : item->getWidth();
            item->setBounds(x, y, width, rowHeight);
            x += width + gap;
            any = true;
        }

        return any ? x - gap : -1;
    };

    // The left block: getting audio in and hearing it above; how a take
    // starts in the middle; then out, and back, below.
    const auto rowAt = [] (int row) { return toolbarPad + row * (rowHeight + rowGap); };
    const auto hasTopRow = recordButton.isVisible() || playButton.isVisible();
    auto leftEnd = toolbarSidePad;

    if (hasTopRow)
    {
        leftEnd = juce::jmax(leftEnd, layoutRow({ &recordButton, &playButton, &stopButton, &loopButton },
                                                toolbarSidePad, rowAt(0), 5, 20));
        leftEnd = juce::jmax(leftEnd, layoutRow({ &modeButton, &appendButton, &lengthButton },
                                                toolbarSidePad, rowAt(1), 5, 20));
    }

    leftEnd = juce::jmax(leftEnd, layoutRow({ &loadButton, &exportButton, &clearButton, &sendButton, nullptr,
                                              &undoButton, &redoButton },
                                            toolbarSidePad, hasTopRow ? rowAt(2) : rowAt(1), 5, 20));

    // The divider, then the tools in three rows: cutting and cleaning,
    // changing the sound, finding and marking.
    const auto toolsX = leftEnd + 14;
    separators.add({ toolsX, toolbarPad, 1, toolbarHeight - 1 - 2 * toolbarPad });
    const auto gridX = toolsX + 1 + 14;
    auto toolsEnd = layoutRow({ &cutButton, &copyButton, &pasteButton, &deleteButton, nullptr, &trimButton, &silenceButton,
                                &insertSilenceButton, nullptr, &dcButton, &noiseButton, nullptr, &detectButton, &spectrumButton },
                              gridX, rowAt(0), 3, 26);
    toolsEnd = juce::jmax(toolsEnd, layoutRow({ &normaliseButton, &amplifyButton, &reverseButton, nullptr, &fadeInButton, &fadeOutButton, nullptr,
                                                &pitchButton, &stretchButton, nullptr, &swapButton, &monoButton, &declickButton, nullptr,
                                                &envelopeButton },
                                              gridX, rowAt(1), 3, 26));
    toolsEnd = juce::jmax(toolsEnd, layoutRow({ &gateButton, &denoiseButton, &profileButton, nullptr, &beatsButton, &chordsButton, nullptr,
                                                &regionButton, &sliceButton, nullptr, &editNotesButton },
                                              gridX, rowAt(2), 3, 26));

    // The meter, on the right, where there is one.
    // It takes what the buttons leave: 126 wide with room, narrower - and
    // without its caption - when the window is, and gone when there is no
    // room for a reading at all, rather than drawn over the last button.
    meterArea = {};

    if (levelCallback)
    {
        const auto right = getWidth() - toolbarSidePad;
        const auto buttonsEnd = toolsEnd + 10;
        const auto left = juce::jmax(right - 126, buttonsEnd);

        if (right - left >= 70)
            meterArea = { left, (toolbarHeight - 1 - 50) / 2, right - left, 50 };
    }

    // The bottom bar: cursor, overview, then the view on the right.
    auto bar = getBottomBarArea().withTrimmedTop(1).reduced(12, 0);
    fitButton.setBounds(bar.removeFromRight(fitButton.getPreferredWidth()).withSizeKeepingCentre(fitButton.getPreferredWidth(), rowHeight));

    for (auto* button : { &zoomInButton, &zoomOutButton, &zoomSelectionButton, &snapButton })
    {
        bar.removeFromRight(4);
        button->setBounds(bar.removeFromRight(rowHeight).withSizeKeepingCentre(rowHeight, rowHeight));
    }

    {
        auto corner = getWaveformArea().reduced(8).removeFromTop(26);
        envelopeCancelButton.setBounds(corner.removeFromRight(envelopeCancelButton.getPreferredWidth()));
        corner.removeFromRight(4);
        envelopeApplyButton.setBounds(corner.removeFromRight(envelopeApplyButton.getPreferredWidth()));
    }

    layoutDetectCard();

    if (exportCard != nullptr)
        exportCard->setBounds(getLocalBounds());

    for (auto* cover : std::initializer_list<juce::Component*> { noteEditor.get(), noteDialog.get(), noteProgress.get() })
        if (cover != nullptr)
            cover->setBounds(getLocalBounds());

    clampView();
    refreshScrollBar();
    refreshButtons();
}

juce::Rectangle<int> SampleEditorView::getInfoArea() const
{
    return getLocalBounds().withY(toolbarHeight).withHeight(infoHeight);
}

juce::Rectangle<int> SampleEditorView::getBottomBarArea() const
{
    return getLocalBounds().removeFromBottom(bottomBarHeight);
}

juce::Rectangle<int> SampleEditorView::getRulerArea() const
{
    const auto wave = getWaveformArea();
    return { wave.getX(), headerHeight, wave.getWidth(), rulerHeight };
}

juce::Rectangle<int> SampleEditorView::getOverviewArea() const
{
    auto bar = getBottomBarArea().withTrimmedTop(1).reduced(12, 0);
    const auto captionWidth = Style::captionWidth(TRANS("Cursor"));
    bar.removeFromLeft(captionWidth + 10 + 64 + 10);
    return bar.removeFromLeft(overviewWidth).withSizeKeepingCentre(overviewWidth, 26);
}

juce::String SampleEditorView::formatSeconds(double seconds, int decimals)
{
    const auto scale = std::pow(10.0, decimals);
    const auto total = static_cast<juce::int64>(std::round(seconds * scale));
    const auto whole = total / static_cast<juce::int64>(scale);
    auto text = juce::String(whole / 60) + ":" + juce::String(whole % 60).paddedLeft('0', 2);

    if (decimals > 0)
        text << "." << juce::String(total % static_cast<juce::int64>(scale)).paddedLeft('0', decimals);

    return text;
}

juce::String SampleEditorView::formatPosition(double samples) const
{
    const auto rate = clip != nullptr ? clip->getClipSampleRate() : 0.0;

    if (showSamplesInInfo || rate <= 0.0)
        return juce::String(juce::roundToInt(samples));

    // m:ss.mmm - minutes, seconds, milliseconds, as a recorder counts.
    return formatSeconds(samples / rate, 3);
}

juce::String SampleEditorView::getFormatText() const
{
    if (captureActive)
        return TRANS("32-bit float") + dot + TRANS("Stereo");

    if (clip == nullptr)
        return juce::String::fromUTF8("\xe2\x80\x94");

    const auto channels = clip->getNumSourceChannels() >= 2 ? TRANS("Stereo") : TRANS("Mono");
    const auto source = clip->getFile();

    // The depth of the file behind the clip, when there is one: read once,
    // when the file changes, not at every repaint.
    if (source.getFullPathName() != formatFileRead)
    {
        formatFileRead = source.getFullPathName();
        formatBits = 0;

        if (exportFormats != nullptr && source.existsAsFile())
            if (std::unique_ptr<juce::AudioFormatReader> reader(exportFormats->createReaderFor(source)); reader != nullptr)
                formatBits = static_cast<int>(reader->bitsPerSample) * (reader->usesFloatingPointData ? -1 : 1);
    }

    if (formatBits == 0)
        return channels;

    return (formatBits < 0 ? juce::String(-formatBits) + TRANS("-bit float") : juce::String(formatBits) + "-bit") + dot + channels;
}

juce::Array<SampleEditorView::InfoCell> SampleEditorView::getInfoCells() const
{
    const auto none = juce::String::fromUTF8("\xe2\x80\x94");
    const auto rate = clip != nullptr && ! captureActive ? clip->getClipSampleRate() : idleSampleRate;
    juce::Array<InfoCell> cells;
    cells.add({ TRANS("Sample rate"), rate > 0.0 ? grouped(juce::roundToInt(rate)) + " Hz" : none });
    cells.add({ TRANS("Format"), getFormatText() });

    if (captureActive)
    {
        cells.add({ TRANS("Recording"),
                    formatSeconds(captureSeconds, 1) + " / max " + formatSeconds(SampleCapture::maxCaptureSeconds, 0), true });

        if (sourceLabel.isNotEmpty())
            cells.add({ TRANS("Source"), sourceLabel });

        cells.add({ TRANS("Dropped"), juce::String(captureDropped) + TRANS(" samples") });
        return cells;
    }

    if (clip == nullptr)
    {
        cells.add({ TRANS("Length"), none });

        if (sourceLabel.isNotEmpty())
            cells.add({ TRANS("Source"), sourceLabel });

        return cells;
    }

    int first = 0, end = 0;
    getPlayedRegion(first, end);
    cells.add({ TRANS("Length"), formatPosition(end - first) });

    if (hasSelection())
    {
        const auto length = selectionEnd - selectionStart;
        const auto duration = showSamplesInInfo ? juce::String(length) + " smp"
                                                : juce::String(length / clip->getClipSampleRate(), 3) + " s";
        cells.add({ TRANS("Selection"),
                    formatPosition(selectionStart - first) + juce::String::fromUTF8(" \xe2\x80\x93 ")
                        + formatPosition(selectionEnd - first) + dot + duration, true });
    }
    else
    {
        cells.add({ TRANS("Selection"), none });
    }

    // Only what was found in this audio: after loading another file, the last
    // one's key and pitch would otherwise stay on screen under the new one.
    if (detectionCurrent())
    {
        if (detectedTempo.isNotEmpty())
            cells.add({ TRANS("Tempo"), approx + detectedTempo });

        if (detectedKey.isNotEmpty())
            cells.add({ TRANS("Key"), approx + detectedKey });

        if (detectedPitchNote.isNotEmpty())
            cells.add({ TRANS("Pitch"), approx + getDetectedPitchText() });
    }

    return cells;
}

juce::StringArray SampleEditorView::getInfoText() const
{
    juce::StringArray lines;

    for (const auto& cell : getInfoCells())
        lines.add(cell.caption + ": " + cell.value);

    return lines;
}

//==============================================================================
void SampleEditorView::paint(juce::Graphics& g)
{
    refreshClipPointer();
    // Once for each version of the audio, not for every repaint: zoomed out
    // over a whole song, every column would otherwise read thousands of
    // samples, many times a second while the meter and playhead move.
    peaks.update(clip != nullptr ? clip->getSharedSamples() : nullptr);

    g.fillAll(Style::wave());
    drawToolbar(g);
    drawInfoStrip(g);
    drawBottomBar(g);

    if (clip == nullptr)
    {
        drawEmptyState(g);
        drawNotice(g);
        return;
    }

    drawChannelLabels(g);
    drawRuler(g, getRulerArea());

    const auto area = getWaveformArea();
    const auto numChannels = juce::jmax(1, clip->getNumSourceChannels());

    // The band between the channels, and each lane's middle line.
    for (int channel = 1; channel < numChannels; ++channel)
    {
        const auto lane = getChannelLane(channel, numChannels);
        g.setColour(Style::root());
        g.fillRect(area.getX(), lane.getY() - channelGap, area.getWidth(), channelGap);
    }

    // The selection under the audio, so the audio stays the brightest thing.
    if (hasSelection())
    {
        const auto left = juce::jmax(static_cast<float>(area.getX()), static_cast<float>(xAtSample(selectionStart)));
        const auto right = juce::jmin(static_cast<float>(area.getRight()), static_cast<float>(xAtSample(selectionEnd)));

        if (right > left)
        {
            g.setColour(Style::accent().withAlpha(0.18f));
            g.fillRect(juce::Rectangle<float>(left, static_cast<float>(area.getY()), right - left, static_cast<float>(area.getHeight())));
        }
    }

    // A repaint of the meter or the bottom bar alone leaves the waveform as it was.
    if (g.clipRegionIntersects(area))
        for (int channel = 0; channel < numChannels; ++channel)
            drawChannel(g, channel, getChannelLane(channel, numChannels));

    // What lies outside the part the clip plays, dimmed: an edit never
    // reaches it.
    const auto rate = clip->getClipSampleRate();
    const auto first = clip->getSourceOffsetSeconds() * rate;
    const auto last = first + clip->getPlayLengthSeconds() * rate;
    g.setColour(Style::wave().withAlpha(0.6f));

    if (const auto regionLeft = xAtSample(first); regionLeft > area.getX())
        g.fillRect(juce::Rectangle<double>(area.getX(), area.getY(), juce::jmin(regionLeft, static_cast<double>(area.getRight())) - area.getX(), area.getHeight()).toFloat());

    if (const auto regionRight = xAtSample(last); regionRight < area.getRight())
        g.fillRect(juce::Rectangle<double>(juce::jmax(regionRight, static_cast<double>(area.getX())), area.getY(),
                                           area.getRight() - juce::jmax(regionRight, static_cast<double>(area.getX())), area.getHeight()).toFloat());

    drawBeatMarkers(g, area);
    drawChordMarkers(g, area);
    drawSelection(g, area);
    drawRegions(g, area);
    drawEnvelope(g, area);
    drawSpectrum(g, area);
    drawFadePreview(g, area);
    drawNotice(g);
}

void SampleEditorView::drawToolbar(juce::Graphics& g) const
{
    auto bar = getLocalBounds().withHeight(toolbarHeight);
    g.setColour(Style::toolbar());
    g.fillRect(bar);
    g.setColour(Style::divider());
    g.fillRect(bar.removeFromBottom(1));

    for (const auto& separator : separators)
        g.fillRect(separator);

    drawMeter(g);
}

void SampleEditorView::drawMeter(juce::Graphics& g) const
{
    if (meterArea.isEmpty())
        return;

    const auto box = meterArea.toFloat().reduced(0.5f);
    g.setColour(Style::strip());
    g.fillRoundedRectangle(box, 8.0f);
    g.setColour(Style::chipBorder());
    g.drawRoundedRectangle(box, 8.0f, 1.0f);

    auto inner = meterArea.reduced(11, 7);
    auto top = inner.removeFromTop(11);
    if (meterArea.getWidth() >= 110)
        Style::drawCaption(g, captureActive ? TRANS("Input") : TRANS("Output"), top);

    const auto loudest = juce::jmax(meterLeft, meterRight);
    const auto db = Theme::meterPositionToDecibels(loudest);
    g.setColour(Style::soft());
    g.setFont(Style::mono(11.0f));
    g.drawText(loudest <= 0.001f ? juce::String::fromUTF8("-\xe2\x88\x9e dB") : juce::String(db, 1) + " dB",
               top, juce::Justification::centredRight, false);

    for (const auto& [name, level] : { std::pair<const char*, float> { "L", meterLeft }, { "R", meterRight } })
    {
        inner.removeFromTop(6);
        auto row = inner.removeFromTop(8);
        Style::drawCaption(g, name, row.removeFromLeft(8));
        row.removeFromLeft(6);
        Style::drawStripMeter(g, row.toFloat().withSizeKeepingCentre(static_cast<float>(row.getWidth()), 6.0f), level);
    }
}

void SampleEditorView::drawInfoStrip(juce::Graphics& g) const
{
    auto strip = getInfoArea();
    g.setColour(Style::strip());
    g.fillRect(strip);
    g.setColour(Style::divider());
    g.fillRect(strip.removeFromBottom(1));

    for (const auto& cell : getInfoCells())
    {
        const auto valueFont = Style::mono(11.0f, 500);
        const auto width = 24 + juce::jmax(Style::captionWidth(cell.caption),
                                           juce::roundToInt(juce::GlyphArrangement::getStringWidth(valueFont, cell.value)) + 2);
        auto area = strip.removeFromLeft(width);
        g.setColour(Style::divider());
        g.fillRect(area.removeFromRight(1));
        area = area.reduced(12, 0);
        const auto top = area.getCentreY() - 12;
        Style::drawCaption(g, cell.caption, { area.getX(), top + 1, area.getWidth(), 10 });
        g.setColour(cell.accent ? Style::accent() : Style::text());
        g.setFont(valueFont);
        g.drawText(cell.value, juce::Rectangle<int>(area.getX(), top + 11, area.getWidth() + 4, 14), juce::Justification::centredLeft, false);
    }

    // The title, in the space that is left.
    auto title = strip.reduced(12, 0);
    const auto captionWidth = Style::captionWidth(TRANS("Title"));
    Style::drawCaption(g, TRANS("Title"), title.removeFromLeft(captionWidth));
    title.removeFromLeft(8);
    auto pencil = title.removeFromRight(14);

    if (titleCallback != nullptr)
        Style::drawGlyph(g, Style::Glyph::pencil, pencil.toFloat().withSizeKeepingCentre(14.0f, 14.0f), Style::label());

    title.removeFromRight(8);
    const auto fieldBounds = title.withSizeKeepingCentre(title.getWidth(), 22);

    // Placed from here because it sits where the cells end, and they change
    // width with what they hold.
    if (titleField.getBounds() != fieldBounds)
    {
        auto& field = const_cast<juce::TextEditor&>(titleField);
        field.setBounds(fieldBounds);
    }
}

void SampleEditorView::drawChannelLabels(juce::Graphics& g) const
{
    const auto numChannels = juce::jmax(1, clip->getNumSourceChannels());

    for (int channel = 0; channel < numChannels; ++channel)
    {
        const auto lane = getChannelLane(channel, numChannels);
        const auto column = juce::Rectangle<int>(0, lane.getY(), labelColumnWidth, lane.getHeight()).reduced(0, 4);
        g.setColour(Style::label());
        g.setFont(Style::mono(9.0f));
        g.drawText("0", column.withHeight(11), juce::Justification::centred, false);
        g.drawText(juce::String::fromUTF8("-\xe2\x88\x9e"), column.withTrimmedTop(column.getHeight() - 11), juce::Justification::centred, false);
        g.setColour(Style::soft());
        g.setFont(Style::sans(11.0f, 800));
        g.drawText(numChannels == 1 ? "M" : channel == 0 ? "L" : channel == 1 ? "R" : juce::String(channel + 1),
                   column, juce::Justification::centred, false);
    }
}

void SampleEditorView::drawNotice(juce::Graphics& g) const
{
    const auto captureStatus = getCaptureStatusText();
    const auto text = captureStatus.isNotEmpty() ? captureStatus : notice;

    if (text.isEmpty())
        return;

    const auto font = Style::sans(11.0f, 600);
    const auto maxWidth = getWidth() - 2 * waveRightMargin - labelColumnWidth;
    const auto width = juce::jmin(maxWidth, 22 + juce::roundToInt(juce::GlyphArrangement::getStringWidth(font, text)));
    const auto pill = juce::Rectangle<int>(getWidth() - waveRightMargin - width, headerHeight + 30, width, 24).toFloat();
    g.setColour(Style::popover());
    g.fillRoundedRectangle(pill, 12.0f);
    g.setColour(Style::pillBorder());
    g.drawRoundedRectangle(pill.reduced(0.5f), 11.5f, 1.0f);
    g.setColour(captureActive ? Style::record() : Style::soft());
    g.setFont(font);
    g.drawText(text, pill.reduced(10.0f, 0.0f), juce::Justification::centred, true);
}

void SampleEditorView::drawBottomBar(juce::Graphics& g) const
{
    auto bar = getBottomBarArea();
    g.setColour(Style::toolbar());
    g.fillRect(bar);
    g.setColour(Style::divider());
    g.fillRect(bar.removeFromTop(1));
    bar = bar.reduced(12, 0);

    const auto caption = TRANS("Cursor").toUpperCase();
    const auto captionWidth = Style::captionWidth(caption);
    Style::drawCaption(g, caption, bar.removeFromLeft(captionWidth));
    bar.removeFromLeft(10);

    // Where playback is, or where the cursor - or the selection - starts,
    // counted from the start of what plays.
    auto at = 0.0;
    int first = 0, end = 0;

    if (clip != nullptr)
    {
        getPlayedRegion(first, end);
        at = (shownPlayhead >= 0.0 ? shownPlayhead : hasSelection() ? selectionStart : cursor) - first;
    }

    g.setColour(Style::text());
    g.setFont(Style::mono(12.0f));
    g.drawText(clip != nullptr ? formatPosition(juce::jmax(0.0, at)) : juce::String("0:00.000"),
               bar.removeFromLeft(64), juce::Justification::centredLeft, false);

    drawOverview(g, getOverviewArea());
}

void SampleEditorView::drawOverview(juce::Graphics& g, juce::Rectangle<int> area) const
{
    const auto box = area.toFloat().reduced(0.5f);
    g.setColour(Style::strip());
    g.fillRoundedRectangle(box, 4.0f);
    g.setColour(Style::chipBorder());
    g.drawRoundedRectangle(box, 4.0f, 1.0f);

    const auto total = getTotalSamples();

    if (clip == nullptr || total <= 0)
        return;

    // The whole sample, small: loudest of the channels, mirrored about the middle.
    const auto wave = area.withTrimmedTop(4).withHeight(18);
    const auto samplesPerColumn = static_cast<double>(total) / area.getWidth();
    const auto centre = static_cast<float>(wave.getCentreY());
    const auto halfHeight = wave.getHeight() * 0.5f;
    g.setColour(Style::label());

    for (int x = 0; x < area.getWidth(); ++x)
    {
        const auto from = static_cast<int>(x * samplesPerColumn);
        const auto count = juce::jmax(1, static_cast<int>((x + 1) * samplesPerColumn) - from);
        auto peak = 0.0f;

        for (int channel = 0; channel < clip->getNumSourceChannels(); ++channel)
        {
            float low = 0.0f, high = 0.0f;

            if (peaks.getRange(channel, from, count, low, high))
                peak = juce::jmax(peak, std::abs(low), std::abs(high));
        }

        const auto h = juce::jmax(0.5f, juce::jmin(1.0f, peak) * halfHeight);
        g.fillRect(juce::Rectangle<float>(static_cast<float>(area.getX() + x), centre - h, 1.0f, 2.0f * h));
    }

    // The part on screen.
    const auto visible = getVisibleLength();
    const auto left = area.getX() + static_cast<float>(viewStartSample / total) * area.getWidth();
    const auto width = juce::jmax(6.0f, static_cast<float>(visible / total) * area.getWidth());
    const auto window = juce::Rectangle<float>(juce::jmin(left, area.getRight() - width), static_cast<float>(area.getY()),
                                               width, static_cast<float>(area.getHeight())).reduced(0.75f);
    g.setColour(juce::Colours::white.withAlpha(0.04f));
    g.fillRoundedRectangle(window, 4.0f);
    g.setColour(Style::accent());
    g.drawRoundedRectangle(window, 4.0f, 1.5f);
}

void SampleEditorView::drawSelection(juce::Graphics& g, juce::Rectangle<int> area) const
{
    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(area.expanded(4, 0));
    const auto top = static_cast<float>(area.getY());
    const auto height = static_cast<float>(area.getHeight());

    if (hasSelection())
    {
        const auto handleY = area.getCentreY() - 12.0f;

        for (const auto sample : { selectionStart, selectionEnd })
        {
            const auto x = static_cast<float>(xAtSample(sample));
            g.setColour(Style::accent());
            g.fillRect(juce::Rectangle<float>(x - 0.75f, top, 1.5f, height));
            g.fillRoundedRectangle(x - 4.0f, handleY, 8.0f, 24.0f, 3.0f);
        }
    }
    else if (shownPlayhead < 0.0)
    {
        g.setColour(Style::text());
        g.fillRect(juce::Rectangle<float>(static_cast<float>(xAtSample(cursor)) - 0.75f, top, 1.5f, height));
    }

    if (shownPlayhead >= 0.0)
    {
        g.setColour(Style::text());
        g.fillRect(juce::Rectangle<float>(static_cast<float>(xAtSample(shownPlayhead)) - 0.75f, top, 1.5f, height));
    }
}

void SampleEditorView::drawFadePreview(juce::Graphics& g, juce::Rectangle<int> area) const
{
    // While a fade's button is under the pointer, the shape it will give.
    const auto fadeIn = fadeInButton.isOver() && fadeInButton.isEnabled();
    const auto fadeOut = fadeOutButton.isOver() && fadeOutButton.isEnabled();

    if (! fadeIn && ! fadeOut)
        return;

    int first = 0, length = 0;
    getEditRange(first, length);

    if (length <= 0)
        return;

    const auto left = static_cast<float>(xAtSample(first));
    const auto right = static_cast<float>(xAtSample(first + length));
    const auto top = static_cast<float>(area.getY());
    const auto bottom = static_cast<float>(area.getBottom());
    juce::Path curve;

    for (int step = 0; step <= 48; ++step)
    {
        const auto t = step / 48.0f;
        auto gain = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::pi * t);

        if (fadeOut)
            gain = 1.0f - gain;

        const auto point = juce::Point<float>(left + t * (right - left), bottom - gain * (bottom - top));

        if (step == 0)
            curve.startNewSubPath(point);
        else
            curve.lineTo(point);
    }

    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(area);
    juce::Path dashed;
    const float dashes[] = { 4.0f, 3.0f };
    juce::PathStrokeType(1.5f).createDashedStroke(dashed, curve, dashes, 2);
    g.setColour(Style::accent());
    g.fillPath(dashed);
}

void SampleEditorView::drawEmptyState(juce::Graphics& g) const
{
    const auto region = getLocalBounds().withTrimmedTop(headerHeight).withTrimmedBottom(bottomBarHeight);

    // Faint lines across, the paper a recording will land on - and one quiet
    // line saying how to get audio onto it. No card over it: the buttons for
    // that are already in the toolbar.
    g.setColour(Style::grid());

    for (auto y = region.getY() + 38; y < region.getBottom(); y += 77)
        g.fillRect(region.getX(), y, region.getWidth(), 1);

    juce::String hint;

    if (captureControlsVisible)
        hint = TRANS("Press Record, then play") + dot + TRANS("or load or drop an audio file");
    else
        hint = emptyMessage;

    g.setColour(Style::label());
    g.setFont(Style::sans(13.0f));
    g.drawText(hint, region.reduced(20, 0), juce::Justification::centred, true);
}

void SampleEditorView::drawRuler(juce::Graphics& g, juce::Rectangle<int> area) const
{
    const auto waveform = getWaveformArea();
    const auto rate = clip != nullptr ? clip->getClipSampleRate() : 0.0;

    if (rate <= 0.0 || waveform.getWidth() <= 0)
        return;

    // Ticks are chosen in whichever unit the zoom has reached: seconds while
    // the whole file is in view, and milliseconds once they are wide.
    const auto secondsPerPixel = samplesPerPixel / rate;
    const auto niceSteps = { 0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0 };
    auto step = 60.0;

    for (const auto candidate : niceSteps)
    {
        if (candidate / secondsPerPixel >= 64.0)
        {
            step = candidate;
            break;
        }
    }

    const auto decimals = step >= 1.0 ? 0 : step >= 0.1 ? 1 : step >= 0.01 ? 2 : 3;
    const auto offset = clip->getSourceOffsetSeconds();
    const auto firstTick = std::floor((viewStartSample / rate) / step) * step;

    {
        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(area.getUnion(waveform));

        for (auto seconds = firstTick; ; seconds += step)
        {
            const auto x = static_cast<float>(xAtSample(seconds * rate));

            if (x > waveform.getRight())
                break;

            // Four small ticks to each labelled one.
            g.setColour(Style::grid());

            for (int minor = 1; minor < 4; ++minor)
                g.fillRect(juce::Rectangle<float>(x + static_cast<float>(minor * step / 4.0 / secondsPerPixel),
                                                  static_cast<float>(area.getY() + 17), 1.0f, 5.0f));

            if (x < waveform.getX())
                continue;

            g.setColour(Style::grid().withAlpha(0.6f));
            g.fillRect(juce::Rectangle<float>(x, static_cast<float>(waveform.getY()), 1.0f, static_cast<float>(waveform.getHeight())));
            g.setColour(Style::tickMajor());
            g.fillRect(juce::Rectangle<float>(x, static_cast<float>(area.getY() + 12), 1.0f, 10.0f));
            g.setColour(Style::label());
            g.setFont(Style::mono(9.0f));
            g.drawText(formatSeconds(juce::jmax(0.0, seconds - offset), decimals),
                       juce::Rectangle<int>(static_cast<int>(x) + 3, area.getY() + 2, 70, 11),
                       juce::Justification::centredLeft, false);
        }
    }

    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(area.expanded(6, 0));

    // The selection, as a bar along the top of the ruler.
    if (hasSelection())
    {
        const auto left = static_cast<float>(xAtSample(selectionStart));
        const auto right = static_cast<float>(xAtSample(selectionEnd));
        g.setColour(Style::accent());
        g.fillRoundedRectangle(left, static_cast<float>(area.getY()), juce::jmax(2.0f, right - left), 6.0f, 2.0f);
    }

    // Where play starts or is: a small triangle over the line.
    const auto marker = shownPlayhead >= 0.0 ? shownPlayhead : hasSelection() ? selectionStart : cursor;
    const auto x = static_cast<float>(xAtSample(marker));
    juce::Path triangle;
    triangle.addTriangle(x - 5.0f, area.getY() + 12.0f, x + 5.0f, area.getY() + 12.0f, x, area.getY() + 20.0f);
    g.setColour(Style::text());
    g.fillPath(triangle);
}

void SampleEditorView::drawChannel(juce::Graphics& g, int channel, juce::Rectangle<int> lane) const
{
    if (clip == nullptr || lane.getHeight() <= 2)
        return;

    const auto centre = static_cast<float>(lane.getCentreY());
    const auto halfHeight = static_cast<float>(lane.getHeight()) * 0.5f - 1.0f;

    g.setColour(Style::grid());
    g.fillRect(juce::Rectangle<float>(static_cast<float>(lane.getX()), centre,
                                      static_cast<float>(lane.getWidth()), 1.0f));

    const auto amplitudeToY = [centre, halfHeight] (float value)
    {
        return centre - juce::jlimit(-1.0f, 1.0f, value) * halfHeight;
    };

    g.setColour(Style::waveform());

    if (samplesPerPixel >= 1.0)
    {
        // Zoomed out: one column per pixel between the loudest and the
        // quietest sample it covers, which is the only honest way to draw more
        // samples than there are pixels.
        juce::RectangleList<float> columns;
        // Only the columns being repainted: a playhead strip is a few pixels.
        const auto painted = g.getClipBounds();
        const auto fromX = juce::jmax(lane.getX(), painted.getX());
        const auto toX = juce::jmin(lane.getRight(), painted.getRight());

        for (int x = fromX; x < toX; ++x)
        {
            const auto firstSample = static_cast<int>(std::floor(sampleAtX(x)));
            const auto count = juce::jmax(1, static_cast<int>(std::ceil(samplesPerPixel)));

            float lowest = 0.0f;
            float highest = 0.0f;

            if (! peaks.getRange(channel, firstSample, count, lowest, highest))
                continue;

            columns.addWithoutMerging(juce::Rectangle<float>(static_cast<float>(x), amplitudeToY(highest), 1.0f,
                                                             juce::jmax(1.0f, amplitudeToY(lowest) - amplitudeToY(highest))));
        }

        g.fillRectList(columns);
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

        if (! peaks.getRange(channel, sample, 1, value, unused))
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
            g.setColour(Style::waveform().withMultipliedAlpha(0.4f));
            g.fillRect(juce::Rectangle<float>(x - 0.5f, juce::jmin(y, centre), 1.0f, std::abs(y - centre)));
            g.setColour(Style::waveform());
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

    // A right-click on the slice button chooses how readily a soft hit is cut.
    if (event.eventComponent == &sliceButton && event.mods.isPopupMenu())
    {
        juce::PopupMenu menu;
        const juce::String labels[] = { TRANS("Slice: only clear hits"), TRANS("Slice: normal"),
                                        TRANS("Slice: soft hits too"), TRANS("Slice: nearly everything") };

        for (int level = 0; level < 4; ++level)
            menu.addItem(level + 1, labels[level], true, level == sliceSensitivity);

        juce::Component::SafePointer<SampleEditorView> self(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&sliceButton),
                           [self] (int result)
                           {
                               if (self != nullptr && result > 0)
                                   self->sliceSensitivity = result - 1;
                           });
        return;
    }

    // A right-click on the chords button chooses how readily a change is called.
    if (event.eventComponent == &chordsButton && event.mods.isPopupMenu())
    {
        juce::PopupMenu menu;
        const juce::String labels[] = { TRANS("Chords: every change"), TRANS("Chords: normal"),
                                        TRANS("Chords: fewer changes"), TRANS("Chords: only clear changes") };

        for (int level = 0; level < 4; ++level)
            menu.addItem(level + 1, labels[level], true, level == chordSteadiness);

        juce::Component::SafePointer<SampleEditorView> self(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&chordsButton),
                           [self] (int result)
                           {
                               if (self != nullptr && result > 0)
                                   self->setChordSteadiness(result - 1);
                           });
        return;
    }

    refreshClipPointer();
    dragMode = DragMode::none;
    hideDetectCard();

    if (clip == nullptr)
        return;

    grabKeyboardFocus();

    // The info strip: a click there switches between time and samples.
    if (getInfoArea().contains(event.getPosition()))
    {
        showSamplesInInfo = ! showSamplesInInfo;
        repaint();
        return;
    }

    // The overview: take hold of the window on it, or move it to the click.
    if (const auto overview = getOverviewArea(); overview.contains(event.getPosition()) && ! captureActive)
    {
        const auto total = getTotalSamples();
        const auto left = overview.getX() + viewStartSample / juce::jmax(1, total) * overview.getWidth();
        const auto width = getVisibleLength() / juce::jmax(1, total) * overview.getWidth();

        if (event.x >= left && event.x <= left + width)
            overviewGrabOffset = event.x - left;
        else
            overviewGrabOffset = width * 0.5;

        dragMode = DragMode::overview;
        moveViewToOverview(event.x);
        return;
    }

    if (envelopeMode == 0 && pressRegion(event))
        return;

    if (envelopeMode != 0 && getWaveformArea().contains(event.getPosition())
        && ! event.mods.isMiddleButtonDown() && ! event.mods.isAltDown())
    {
        pressEnvelope(event);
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

    if (envelopeDragIndex >= 0)
    {
        dragEnvelope(event);
        return;
    }

    if (dragMode == DragMode::overview)
    {
        moveViewToOverview(event.x);
        return;
    }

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

    if (envelopeDragIndex >= 0)
    {
        envelopeDragIndex = -1;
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

void SampleEditorView::moveViewToOverview(int x)
{
    const auto overview = getOverviewArea();
    const auto total = getTotalSamples();

    if (total <= 0 || overview.getWidth() <= 0)
        return;

    viewStartSample = (x - overviewGrabOffset - overview.getX()) / overview.getWidth() * total;
    clampView();
    repaint();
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

    if (button != &detectButton)
        hideDetectCard();

    if (button == &editNotesButton)
    {
        openNoteEditor();
        return;
    }

    if (button == &recordButton)
    {
        if (captureCallback)
            captureCallback();

        return;
    }

    if (button == &modeButton)
    {
        showRecordWhenMenu();
        return;
    }

    if (button == &lengthButton)
    {
        showLengthMenu();
        return;
    }

    if (button == &appendButton)
    {
        appendButton.setOn(! appendButton.isOn());
        announceCaptureOptions();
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
        // With regions marked, there is a choice of what to send and where.
        if (sendRegionsCallback && regionsCurrent())
        {
            const auto count = juce::String(static_cast<int>(regions.size()));
            juce::PopupMenu menu;
            menu.addItem(1, TRANS("Send the whole audio to the playlist"), sendCallback != nullptr);
            menu.addItem(2, TRANS("Send ") + count + TRANS(" regions to the playlist, laid out as they were"));
            menu.addItem(3, TRANS("Send the first ") + juce::String(juce::jmin(16, static_cast<int>(regions.size())))
                                + TRANS(" regions to a sampler, one per pad"));
            juce::Component::SafePointer<SampleEditorView> self(this);
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&sendButton),
                               [self] (int result)
                               {
                                   if (self == nullptr || result <= 0)
                                       return;

                                   if (result == 1 && self->sendCallback)
                                       self->sendCallback();
                                   else if (result > 1)
                                       self->sendRegionsCallback(result == 3);
                               });
            return;
        }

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
        loopButton.setOn(! loopButton.isOn());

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
    else if (button == &amplifyButton)
        perform(Command::amplify);
    else if (button == &fadeInButton)
        perform(Command::fadeIn);
    else if (button == &fadeOutButton)
        perform(Command::fadeOut);
    else if (button == &declickButton)
        perform(Command::declick);
    else if (button == &dcButton)
        perform(Command::removeDc);
    else if (button == &swapButton)
        perform(Command::swapChannels);
    else if (button == &monoButton)
        perform(Command::mono);
    else if (button == &noiseButton)
        perform(Command::noise);
    else if (button == &gateButton)
        askForGate();
    else if (button == &denoiseButton)
        askForDenoise();
    else if (button == &profileButton)
        captureNoiseProfile();
    else if (button == &spectrumButton)
    {
        spectrumShown = ! spectrumShown;
        spectrumButton.setOn(spectrumShown);
        repaint();
    }
    else if (button == &pitchButton)
        perform(Command::pitchShift);
    else if (button == &stretchButton)
        perform(Command::stretch);
    else if (button == &regionButton)
        addRegionFromSelection();
    else if (button == &sliceButton)
        sliceAudio();
    else if (button == &envelopeButton)
        setEnvelopeMode((envelopeMode + 1) % 3);
    else if (button == &envelopeApplyButton)
        applyEnvelopeCurves();
    else if (button == &envelopeCancelButton)
        setEnvelopeMode(0);
    else if (button == &detectButton)
        detectTempoAndPitch();
    else if (button == &beatsButton)
        detectBeatMarkers();
    else if (button == &chordsButton)
        detectChordMarkers();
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

void SampleEditorView::buttonStateChanged(juce::Button* button)
{
    // The fade buttons draw the shape they would give while pointed at.
    if (button == &fadeInButton || button == &fadeOutButton)
        repaint(getWaveformArea());
}

//==============================================================================
bool SampleEditorView::regionsCurrent() const
{
    if (regions.empty() || clip == nullptr)
        return false;

    const std::weak_ptr<const juce::AudioBuffer<float>> now = clip->getSharedSamples();
    return ! regionsFor.owner_before(now) && ! now.owner_before(regionsFor);
}

std::vector<SampleEditorView::Region> SampleEditorView::getRegions() const
{
    return regionsCurrent() ? regions : std::vector<Region>();
}

void SampleEditorView::addRegionFromSelection()
{
    refreshClipPointer();

    if (clip == nullptr || captureActive)
        return;

    if (! hasSelection())
    {
        setNotice(TRANS("Select a stretch first, then mark it as a region."));
        return;
    }

    if (! regionsCurrent())
        regions.clear();

    regions.push_back({ static_cast<double>(selectionStart), static_cast<double>(selectionEnd),
                        TRANS("Region ") + juce::String(static_cast<int>(regions.size()) + 1) });
    std::sort(regions.begin(), regions.end(), [] (const Region& a, const Region& b) { return a.start < b.start; });
    regionsFor = clip->getSharedSamples();
    setNotice(TRANS("Region marked: ") + juce::String(regions.size()) + TRANS(" in all"));
    repaint();
}

void SampleEditorView::sliceAudio()
{
    refreshClipPointer();

    if (clip == nullptr || captureActive)
        return;

    int first = 0;
    int length = 0;
    getEditRange(first, length);
    juce::AudioBuffer<float> heard;

    if (length <= 0 || ! clip->copySamples(first, length, heard))
    {
        setNotice(TRANS("That audio could not be read."));
        return;
    }

    static constexpr double eagerness[] { 0.2, 0.5, 0.75, 1.0 };
    const auto onsets = AudioAnalysis::detectSlices(heard, length, clip->getClipSampleRate(),
                                                    eagerness[juce::jlimit(0, 3, sliceSensitivity)]);

    if (onsets.empty())
    {
        setNotice(TRANS("No hits stood out to cut at."));
        return;
    }

    // Slicing again over the same stretch replaces its regions, not adds to them.
    if (! regionsCurrent())
        regions.clear();

    std::erase_if(regions, [first, length] (const Region& region) { return region.start >= first && region.end <= first + length; });

    std::vector<double> edges { 0.0 };
    edges.insert(edges.end(), onsets.begin(), onsets.end());
    edges.push_back(static_cast<double>(length));

    for (size_t i = 0; i + 1 < edges.size(); ++i)
        regions.push_back({ first + edges[i], first + edges[i + 1], TRANS("Slice ") + juce::String(static_cast<int>(i) + 1) });

    std::sort(regions.begin(), regions.end(), [] (const Region& a, const Region& b) { return a.start < b.start; });
    regionsFor = clip->getSharedSamples();
    setNotice(juce::String(static_cast<int>(edges.size()) - 1) + TRANS(" slices"));
    repaint();
}

void SampleEditorView::deleteRegion(size_t index)
{
    if (index < regions.size())
        regions.erase(regions.begin() + static_cast<std::ptrdiff_t>(index));

    repaint();
}

void SampleEditorView::renameRegion(size_t index)
{
    if (index >= regions.size())
        return;

    auto* window = new juce::AlertWindow(TRANS("Rename region"), {}, juce::MessageBoxIconType::NoIcon);
    window->addTextEditor("name", regions[index].name);
    window->addButton(TRANS("OK"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    window->enterModalState(true,
                            juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<SampleEditorView>(this), window, index] (int result)
                            {
                                if (safe != nullptr && result == 1 && index < safe->regions.size())
                                {
                                    const auto name = window->getTextEditorContents("name").trim();

                                    if (name.isNotEmpty())
                                        safe->regions[index].name = name;

                                    safe->repaint();
                                }
                            }),
                            true);
}

int SampleEditorView::regionStripAt(juce::Point<int> where) const
{
    const auto area = getWaveformArea();

    if (! regionsCurrent() || where.y < area.getY() || where.y >= area.getY() + 16 || ! area.contains(where))
        return -1;

    const auto sample = sampleAtX(where.x);

    for (size_t i = 0; i < regions.size(); ++i)
        if (sample >= regions[i].start && sample < regions[i].end)
            return static_cast<int>(i);

    return -1;
}

bool SampleEditorView::pressRegion(const juce::MouseEvent& event)
{
    refreshClipPointer();
    const auto index = regionStripAt(event.getPosition());

    if (index < 0 || clip == nullptr || captureActive)
        return false;

    const auto at = static_cast<size_t>(index);

    if (event.mods.isPopupMenu())
    {
        juce::PopupMenu menu;
        menu.addItem(1, TRANS("Rename"));
        menu.addItem(2, TRANS("Delete"));
        menu.addItem(3, TRANS("Delete all regions"));
        juce::Component::SafePointer<SampleEditorView> self(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea({ event.getScreenX(), event.getScreenY(), 1, 1 }),
                           [self, at] (int result)
                           {
                               if (self == nullptr)
                                   return;

                               if (result == 1)
                                   self->renameRegion(at);
                               else if (result == 2)
                                   self->deleteRegion(at);
                               else if (result == 3)
                               {
                                   self->regions.clear();
                                   self->repaint();
                               }
                           });
        return true;
    }

    // A click on its strip takes the region as the selection.
    setSelection(juce::roundToInt(regions[at].start), juce::roundToInt(regions[at].end));
    return true;
}

void SampleEditorView::drawRegions(juce::Graphics& g, juce::Rectangle<int> area) const
{
    if (! regionsCurrent() || ! g.clipRegionIntersects(area))
        return;

    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(area);
    g.setFont(Style::sans(10.0f, 600));
    const auto tints = std::array { juce::Colour(0xff7cc576), juce::Colour(0xffe0a458) };

    for (size_t i = 0; i < regions.size(); ++i)
    {
        const auto left = static_cast<float>(xAtSample(regions[i].start));
        const auto right = static_cast<float>(xAtSample(regions[i].end));

        if (right < static_cast<float>(area.getX()) || left > static_cast<float>(area.getRight()))
            continue;

        const auto tint = tints[i % tints.size()];
        const auto width = juce::jmax(1.0f, right - left);
        g.setColour(tint.withAlpha(0.06f));
        g.fillRect(juce::Rectangle<float>(left, static_cast<float>(area.getY()), width, static_cast<float>(area.getHeight())));
        g.setColour(tint.withAlpha(0.85f));
        g.fillRect(juce::Rectangle<float>(left, static_cast<float>(area.getY()), 1.0f, static_cast<float>(area.getHeight())));
        g.setColour(tint.withAlpha(0.28f));
        g.fillRect(juce::Rectangle<float>(left, static_cast<float>(area.getY()), width, 16.0f));

        if (width > 22.0f)
        {
            g.setColour(Style::text());
            g.drawText(regions[i].name, juce::Rectangle<float>(left + 4.0f, static_cast<float>(area.getY()), width - 6.0f, 16.0f),
                       juce::Justification::centredLeft, true);
        }
    }
}

namespace
{
    constexpr float envelopeVolumeMax = 2.0f;
    constexpr int envelopeGrabPixels = 8;
    const auto envelopeVolumeColour = juce::Colour(0xfff0a030);
    const auto envelopePanColour = juce::Colour(0xff5cc8ff);
}

void SampleEditorView::setEnvelopeMode(int mode)
{
    refreshClipPointer();

    if (mode != 0 && (clip == nullptr || captureActive))
        mode = 0;

    if (mode != 0 && envelopeMode == 0)
    {
        // The stretch is fixed now, so a curve means the same thing however
        // the selection is touched while it is being drawn.
        getEditRange(envelopeFirst, envelopeLength);

        if (envelopeLength <= 1)
            mode = 0;
    }

    envelopeMode = mode;
    envelopeDragIndex = -1;

    if (mode == 0)
    {
        envelopeVolume.clear();
        envelopePan.clear();
    }
    else
    {
        setNotice((mode == 1 ? TRANS("Envelope: volume") : TRANS("Envelope: pan"))
                  + dot + TRANS("click to add a point, drag to move, right-click to remove, Enter applies"));
    }

    envelopeApplyButton.setVisible(mode != 0);
    envelopeCancelButton.setVisible(mode != 0);
    envelopeButton.setOn(mode != 0);
    repaint();
}

void SampleEditorView::applyEnvelopeCurves()
{
    if (envelopeMode == 0)
        return;

    AudioClip::EditParams params;
    params.volume = envelopeVolume;
    params.pan = envelopePan;

    // The same stretch the curves were drawn over, whatever the selection did.
    const auto savedStart = selectionStart;
    const auto savedEnd = selectionEnd;
    setSelection(envelopeFirst, envelopeFirst + envelopeLength);

    if (! applyEdit(AudioClip::SampleEdit::envelope, params))
        setNotice(TRANS("The curves leave the sound as it is."));

    if (savedEnd > savedStart)
        setSelection(savedStart, savedEnd);
    else
        setSelection(cursor, cursor);

    setEnvelopeMode(0);
}

juce::Point<float> SampleEditorView::envelopeToScreen(double position, float value) const
{
    const auto area = getWaveformArea();
    const auto norm = envelopeMode == 2 ? (value + 1.0f) * 0.5f : value / envelopeVolumeMax;
    return { static_cast<float>(xAtSample(envelopeFirst + position * envelopeLength)),
             static_cast<float>(area.getBottom()) - juce::jlimit(0.0f, 1.0f, norm) * static_cast<float>(area.getHeight()) };
}

void SampleEditorView::screenToEnvelope(juce::Point<int> where, double& position, float& value) const
{
    const auto area = getWaveformArea();
    position = juce::jlimit(0.0, 1.0, (sampleAtX(where.x) - envelopeFirst) / juce::jmax(1, envelopeLength));
    const auto norm = juce::jlimit(0.0f, 1.0f, static_cast<float>(area.getBottom() - where.y) / static_cast<float>(juce::jmax(1, area.getHeight())));
    value = envelopeMode == 2 ? norm * 2.0f - 1.0f : norm * envelopeVolumeMax;

    // Close to "no change" sticks to it: a curve that is meant to be flat is.
    if (std::abs(value - envelopeNeutral()) < 0.04f)
        value = envelopeNeutral();
}

void SampleEditorView::pressEnvelope(const juce::MouseEvent& event)
{
    auto& curve = envelopeCurve();
    auto nearest = -1;
    auto nearestDistance = static_cast<float>(envelopeGrabPixels);

    for (size_t i = 0; i < curve.size(); ++i)
    {
        const auto distance = envelopeToScreen(curve[i].first, curve[i].second).getDistanceFrom(event.getPosition().toFloat());

        if (distance <= nearestDistance)
        {
            nearest = static_cast<int>(i);
            nearestDistance = distance;
        }
    }

    if (event.mods.isPopupMenu())
    {
        if (nearest >= 0)
            curve.erase(curve.begin() + nearest);

        repaint(getWaveformArea());
        return;
    }

    if (nearest < 0)
    {
        double position = 0.0;
        auto value = 0.0f;
        screenToEnvelope(event.getPosition(), position, value);

        // Outside the stretch there is nothing for a point to do.
        const auto sample = sampleAtX(event.x);

        if (sample < envelopeFirst || sample > envelopeFirst + envelopeLength)
            return;

        auto at = std::find_if(curve.begin(), curve.end(), [position] (const auto& point) { return point.first > position; });
        nearest = static_cast<int>(curve.insert(at, { position, value }) - curve.begin());
    }

    envelopeDragIndex = nearest;
    repaint(getWaveformArea());
}

void SampleEditorView::dragEnvelope(const juce::MouseEvent& event)
{
    auto& curve = envelopeCurve();

    if (envelopeDragIndex < 0 || envelopeDragIndex >= static_cast<int>(curve.size()))
        return;

    double position = 0.0;
    auto value = 0.0f;
    screenToEnvelope(event.getPosition(), position, value);

    // Between its neighbours: points do not pass each other.
    const auto index = static_cast<size_t>(envelopeDragIndex);
    const auto lower = index > 0 ? curve[index - 1].first : 0.0;
    const auto upper = index + 1 < curve.size() ? curve[index + 1].first : 1.0;
    curve[index] = { juce::jlimit(lower, upper, position), value };
    repaint(getWaveformArea());
}

void SampleEditorView::drawEnvelope(juce::Graphics& g, juce::Rectangle<int> area) const
{
    if (envelopeMode == 0 || envelopeLength <= 1)
        return;

    const auto& curve = envelopeCurve();
    const auto colour = envelopeMode == 2 ? envelopePanColour : envelopeVolumeColour;
    const auto neutral = envelopeToScreen(0.0, envelopeNeutral()).y;
    const auto left = envelopeToScreen(0.0, 0.0f).x;
    const auto right = envelopeToScreen(1.0, 0.0f).x;

    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(area);

    // The stretch the curve spans, and the line of "no change" across it.
    g.setColour(colour.withAlpha(0.07f));
    g.fillRect(juce::Rectangle<float>(left, static_cast<float>(area.getY()), right - left, static_cast<float>(area.getHeight())));
    g.setColour(colour.withAlpha(0.45f));
    const float dashes[] { 4.0f, 4.0f };
    g.drawDashedLine({ left, neutral, right, neutral }, dashes, 2, 1.0f);

    g.setFont(Style::sans(10.0f, 600));
    g.setColour(colour);
    g.drawText(envelopeMode == 2 ? "R" : "+6 dB", juce::Rectangle<float>(left + 4, static_cast<float>(area.getY()) + 2, 40.0f, 12.0f),
               juce::Justification::centredLeft, false);
    g.drawText(envelopeMode == 2 ? "L" : "-inf", juce::Rectangle<float>(left + 4, static_cast<float>(area.getBottom()) - 14, 40.0f, 12.0f),
               juce::Justification::centredLeft, false);

    juce::Path line;
    line.startNewSubPath(left, envelopeToScreen(0.0, SampleTools::envelopeAt(curve, 0.0, envelopeNeutral())).y);

    for (const auto& point : curve)
    {
        const auto at = envelopeToScreen(point.first, point.second);
        line.lineTo(at);
    }

    line.lineTo(right, envelopeToScreen(1.0, SampleTools::envelopeAt(curve, 1.0, envelopeNeutral())).y);
    g.strokePath(line, juce::PathStrokeType(2.0f));

    for (const auto& point : curve)
    {
        const auto at = envelopeToScreen(point.first, point.second);
        g.setColour(Style::root());
        g.fillEllipse(at.x - 5.0f, at.y - 5.0f, 10.0f, 10.0f);
        g.setColour(colour);
        g.drawEllipse(at.x - 5.0f, at.y - 5.0f, 10.0f, 10.0f, 2.0f);
    }
}

bool SampleEditorView::applyEdit(AudioClip::SampleEdit edit, const AudioClip::EditParams& params)
{
    if (clip == nullptr)
        return false;

    using Edit = AudioClip::SampleEdit;
    const auto name = [edit]
    {
        switch (edit)
        {
            case Edit::normalise:    return TRANS("Normalize");
            case Edit::reverse:      return TRANS("Reverse");
            case Edit::silence:      return TRANS("Silence");
            case Edit::amplify:      return TRANS("Amplify");
            case Edit::fadeIn:       return TRANS("Fade in");
            case Edit::fadeOut:      return TRANS("Fade out");
            case Edit::removeDc:     return TRANS("Center");
            case Edit::declick:      return TRANS("Declick");
            case Edit::swapChannels: return TRANS("Swap channels");
            case Edit::mono:         return TRANS("Mono");
            case Edit::noise:        return TRANS("Noise");
            case Edit::envelope:     return TRANS("Envelope");
        }

        return juce::String();
    }();
    int first = 0;
    int length = 0;
    getEditRange(first, length);

    // Asked before the snapshot: normalising audio that already reaches full
    // scale changes nothing, and an undo step that undoes nothing is worse than
    // no step at all.
    if (! clip->canApplySampleEdit(edit, first, length, params))
    {
        if (editCallback)
            editCallback({});

        // Why, for the tools whose "nothing to do" is an answer in itself.
        if (edit == Edit::declick)
            setNotice(TRANS("No clicks found here."));
        else if (edit == Edit::removeDc)
            setNotice(TRANS("No DC offset here: the wave already sits on the middle line."));
        else if (edit == Edit::swapChannels || edit == Edit::mono)
            setNotice(clip->getNumSourceChannels() < 2 ? TRANS("This audio is mono already.")
                                                       : TRANS("Left and right are the same here."));

        return false;
    }

    // Snapshot first: the edit replaces the clip's audio, and undo restores the
    // clip that still points at the old buffer.
    if (beforeEditCallback)
        beforeEditCallback(name);

    if (stopCallback)
        stopCallback();

    if (! clip->applySampleEdit(edit, first, length, params))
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
    snapButton.setFilled(shouldSnap);
}

void SampleEditorView::setPlaybackCallbacks(std::function<void(int, int, bool)> play, std::function<void()> stop,
                                            std::function<double()> position)
{
    playCallback = std::move(play);
    stopCallback = std::move(stop);
    positionCallback = std::move(position);

    for (auto* button : { &playButton, &loopButton, &stopButton })
        button->setVisible(playCallback != nullptr);

    if (noteEditor != nullptr)
        noteEditor->setPlaybackCallbacks(playCallback, stopCallback, positionCallback);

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

    const auto previous = shownPlayhead;
    shownPlayhead = position;
    playButton.setGlyph(shownPlayhead >= 0.0 ? EditorStyle::Glyph::pause : EditorStyle::Glyph::play);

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

    if (previous < 0.0 || shownPlayhead < 0.0)
    {
        // Starting or stopping: the cursor line comes or goes with it.
        repaint(getWaveformArea());
    }
    else
    {
        // Moving: only the strips it left and reached, ruler marker included,
        // rather than the whole waveform thirty times a second.
        repaintPlayheadStrip(previous);
        repaintPlayheadStrip(shownPlayhead);
    }

    if (shownPlayhead < 0.0)
        playheadTimer.stopTimer();
}

void SampleEditorView::repaintPlayheadStrip(double sample)
{
    const auto wave = getWaveformArea();
    const auto top = getRulerArea().getY();
    const auto x = juce::roundToInt(xAtSample(sample));
    const auto strip = juce::Rectangle<int>(x - 7, top, 14, wave.getBottom() - top)
                           .getIntersection(wave.withTop(top));

    if (! strip.isEmpty())
        repaint(strip);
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
        case Command::amplify:
        case Command::fadeIn:
        case Command::fadeOut:
        case Command::declick:
        case Command::removeDc:
        case Command::noise:
        case Command::stretch:
        case Command::pitchShift:
            return true;
        case Command::swapChannels:
        case Command::mono:
            return clip->getNumSourceChannels() >= 2;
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

        case Command::amplify:
            askForAmplify();
            return true;

        case Command::stretch:
            askForStretch();
            return true;

        case Command::pitchShift:
            askForPitch();
            return true;

        case Command::noise:
            askForNoise();
            return true;

        case Command::fadeIn:
            return applyEdit(AudioClip::SampleEdit::fadeIn, { 0.0f, 1, 0 });

        case Command::fadeOut:
            return applyEdit(AudioClip::SampleEdit::fadeOut, { 0.0f, 1, 0 });

        case Command::declick:
            return applyEdit(AudioClip::SampleEdit::declick);

        case Command::removeDc:
            return applyEdit(AudioClip::SampleEdit::removeDc);

        case Command::swapChannels:
            return applyEdit(AudioClip::SampleEdit::swapChannels);

        case Command::mono:
            return applyEdit(AudioClip::SampleEdit::mono);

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

            playCallback(from, to, loopButton.isOn());
            shownPlayhead = from;
            playButton.setGlyph(EditorStyle::Glyph::pause);
            playheadTimer.startTimerHz(30);
            return true;
        }

        case Command::stop:
            stopCallback();
            shownPlayhead = -1.0;
            playButton.setGlyph(EditorStyle::Glyph::play);
            repaint(getWaveformArea());
            return true;
    }

    return false;
}

namespace
{
    /** What Amplify and Noise asked for last, offered again next time. */
    float lastAmplifyDb = 3.0f;
    float lastNoiseDb = -18.0f;
    bool lastNoisePink = false;

    /** "+3", "-6 dB", "4,5" - a number of dB, however it was typed. */
    bool parseDb(juce::String text, float& result)
    {
        text = text.trim().replaceCharacter(',', '.').upToFirstOccurrenceOf("d", false, true).trim();

        if (text.startsWithChar('+'))
            text = text.substring(1);

        if (! text.containsAnyOf("0123456789"))
            return false;

        result = text.getFloatValue();
        return std::isfinite(result);
    }
}

bool SampleEditorView::amplifyBy(float gainDb)
{
    refreshClipPointer();

    if (clip == nullptr)
        return false;

    lastAmplifyDb = gainDb;
    return applyEdit(AudioClip::SampleEdit::amplify, { gainDb, 0, 0 });
}

bool SampleEditorView::generateNoise(float levelDb, bool pink)
{
    refreshClipPointer();

    if (clip == nullptr)
        return false;

    lastNoiseDb = levelDb;
    lastNoisePink = pink;

    if (hasSelection())
        return applyEdit(AudioClip::SampleEdit::noise, { levelDb, pink ? 1 : 0, 0 });

    // Nothing selected: a second of it, put in at the cursor.
    juce::AudioBuffer<float> made(juce::jmax(1, clip->getNumSourceChannels()), juce::roundToInt(clip->getClipSampleRate()));
    SampleTools::fillNoise(made, 0, made.getNumSamples(), levelDb,
                           pink ? SampleTools::NoiseColour::pink : SampleTools::NoiseColour::white,
                           juce::Random::getSystemRandom().nextInt64() | 1);
    const auto at = cursor;

    if (! applySplice(TRANS("Noise"), at, 0, &made, made.getNumSamples()))
        return false;

    setSelection(at, at + made.getNumSamples());
    return true;
}

void SampleEditorView::askForAmplify()
{
    auto* window = new juce::AlertWindow(TRANS("Amplify"),
                                         hasSelection() ? TRANS("Make the selection louder, or quieter with a minus.")
                                                        : TRANS("Make all of it louder, or quieter with a minus."),
                                         juce::MessageBoxIconType::NoIcon, this);
    DJRLookAndFeel::makeRounded(*window, this);
    window->addTextEditor("gain", (lastAmplifyDb > 0.0f ? "+" : "") + juce::String(lastAmplifyDb, 1), TRANS("Gain in dB (e.g. +3 or -6)"));
    window->addButton(TRANS("Amplify"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    if (auto* editor = window->getTextEditor("gain"))
        editor->selectAll();

    window->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer<SampleEditorView>(this), window] (int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(window);
            auto gain = 0.0f;

            if (result != 1 || safe == nullptr)
                return;

            if (! parseDb(owned->getTextEditorContents("gain"), gain) || std::abs(gain) > 60.0f)
            {
                safe->setNotice(TRANS("Amplify needs a number of dB between -60 and +60."));
                return;
            }

            safe->amplifyBy(gain);
        }));
}

void SampleEditorView::applyTimeTool(bool pitch, double amount)
{
    refreshClipPointer();

    if (clip == nullptr)
        return;

    int first = 0;
    int length = 0;
    getEditRange(first, length);
    juce::AudioBuffer<float> region;

    // Under about 90 ms there is not enough to window: the stretcher would hand it back unchanged.
    if (length < 4096 || ! clip->copySamples(first, length, region))
    {
        setNotice(TRANS("That is too short to stretch or shift."));
        return;
    }

    auto changed = pitch ? SampleTools::shiftPitch(region, amount) : SampleTools::stretchTime(region, amount);
    const auto count = changed.getNumSamples();

    if (! applySplice(pitch ? TRANS("Pitch shift") : TRANS("Time stretch"), first, length, &changed, count))
        return;

    setSelection(first, first + count);
    setNotice(pitch ? TRANS("Shifted by ") + juce::String(amount, 2) + TRANS(" semitones")
                    : TRANS("Stretched to ") + juce::String(amount * 100.0, 1) + "%");
}

bool SampleEditorView::applyBufferTool(const juce::String& name, const std::function<void(juce::AudioBuffer<float>&)>& tool)
{
    refreshClipPointer();

    if (clip == nullptr || captureActive)
        return false;

    int first = 0;
    int length = 0;
    getEditRange(first, length);
    juce::AudioBuffer<float> region;

    if (length < SampleTools::spectrumFrameSize || ! clip->copySamples(first, length, region))
    {
        setNotice(TRANS("That is too short for this tool."));
        return false;
    }

    tool(region);

    if (! applySplice(name, first, length, &region, length))
        return false;

    setSelection(first, first + length);
    return true;
}

void SampleEditorView::askForGate()
{
    auto* window = new juce::AlertWindow(TRANS("Noise gate"),
                                         (hasSelection() ? TRANS("Silence what stays quieter than the level, in the selection.")
                                                         : TRANS("Silence what stays quieter than the level."))
                                             + "\n" + TRANS("It opens fast and closes gently, so tails are kept."),
                                         juce::MessageBoxIconType::NoIcon, this);
    DJRLookAndFeel::makeRounded(*window, this);
    window->addTextEditor("level", juce::String(lastGateDb, 1), TRANS("Threshold in dB (-80 to -1, e.g. -45)"));
    window->addButton(TRANS("Gate"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    window->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer<SampleEditorView>(this), window] (int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(window);

            if (result != 1 || safe == nullptr)
                return;

            const auto text = owned->getTextEditorContents("level");
            const auto level = text.getDoubleValue();

            if (! text.containsAnyOf("0123456789") || level > -1.0 || level < -80.0)
            {
                safe->setNotice(TRANS("The gate needs a threshold between -80 and -1 dB."));
                return;
            }

            safe->lastGateDb = level;
            const auto rate = safe->clip != nullptr ? safe->clip->getClipSampleRate() : 44100.0;
            safe->applyBufferTool(TRANS("Noise gate"), [level, rate] (juce::AudioBuffer<float>& audio)
                                  {
                                      SampleTools::noiseGate(audio, 0, audio.getNumSamples(), static_cast<float>(level), 60.0f, rate);
                                  });
        }));
}

void SampleEditorView::captureNoiseProfile()
{
    refreshClipPointer();

    if (clip == nullptr || captureActive)
        return;

    if (! hasSelection() || selectionEnd - selectionStart < SampleTools::spectrumFrameSize)
    {
        setNotice(TRANS("Select a stretch of just the noise, a twentieth of a second or more, then press Noise profile."));
        return;
    }

    juce::AudioBuffer<float> heard;

    if (! clip->copySamples(selectionStart, selectionEnd - selectionStart, heard))
        return;

    noiseProfile = SampleTools::averageSpectrum(heard, 0, heard.getNumSamples());
    noiseProfileRate = clip->getClipSampleRate();
    profileButton.setOn(! noiseProfile.empty());
    setNotice(TRANS("Noise profile taken from ") + juce::String((selectionEnd - selectionStart) / noiseProfileRate, 2)
              + TRANS(" s. Now select what to clean, or nothing for all of it, and press Denoise."));
    repaint();
}

void SampleEditorView::askForDenoise()
{
    refreshClipPointer();

    if (clip == nullptr)
        return;

    if (noiseProfile.empty() || ! juce::approximatelyEqual(noiseProfileRate, clip->getClipSampleRate()))
    {
        setNotice(TRANS("Take a noise profile first: select a stretch of the noise alone and press Noise profile."));
        return;
    }

    auto* window = new juce::AlertWindow(TRANS("Denoise"),
                                         TRANS("Takes the noise profile out of ") + (hasSelection() ? TRANS("the selection.") : TRANS("all of it."))
                                             + "\n" + TRANS("More reduction cleans more and can make the sound thin or watery."),
                                         juce::MessageBoxIconType::NoIcon, this);
    DJRLookAndFeel::makeRounded(*window, this);
    window->addTextEditor("reduction", juce::String(lastDenoiseDb, 0), TRANS("Reduction in dB (6 to 40)"));
    window->addButton(TRANS("Denoise"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    window->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer<SampleEditorView>(this), window] (int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(window);

            if (result != 1 || safe == nullptr)
                return;

            const auto text = owned->getTextEditorContents("reduction");
            const auto reduction = text.getDoubleValue();

            if (! text.containsAnyOf("0123456789") || reduction < 6.0 || reduction > 40.0)
            {
                safe->setNotice(TRANS("Denoise needs a reduction between 6 and 40 dB."));
                return;
            }

            safe->lastDenoiseDb = reduction;
            const auto profile = safe->noiseProfile;
            safe->applyBufferTool(TRANS("Denoise"), [profile, reduction] (juce::AudioBuffer<float>& audio)
                                  {
                                      SampleTools::reduceNoise(audio, 0, audio.getNumSamples(), profile, static_cast<float>(reduction));
                                  });
        }));
}

void SampleEditorView::drawSpectrum(juce::Graphics& g, juce::Rectangle<int> area) const
{
    if (! spectrumShown || clip == nullptr || ! g.clipRegionIntersects(area))
        return;

    int first = 0;
    int length = 0;
    getEditRange(first, length);
    const std::weak_ptr<const juce::AudioBuffer<float>> now = clip->getSharedSamples();

    if (first != spectrumFirst || length != spectrumLength || spectrumFor.owner_before(now) || now.owner_before(spectrumFor))
    {
        juce::AudioBuffer<float> heard;
        spectrumCache = length >= SampleTools::spectrumFrameSize && clip->copySamples(first, length, heard)
                            ? SampleTools::averageSpectrum(heard, 0, length)
                            : std::vector<float>();
        spectrumFirst = first;
        spectrumLength = length;
        spectrumFor = now;
    }

    auto panel = area.reduced(10).removeFromBottom(130).removeFromRight(340);
    g.setColour(Style::root().withAlpha(0.88f));
    g.fillRoundedRectangle(panel.toFloat(), 6.0f);
    g.setColour(Style::chipBorder());
    g.drawRoundedRectangle(panel.toFloat().reduced(0.5f), 6.0f, 1.0f);
    g.setColour(Style::soft());
    g.setFont(Style::sans(10.0f, 600));
    g.drawText(TRANS("Spectrum") + (hasSelection() ? juce::String() : TRANS(" (all)")), panel.reduced(8, 4).removeFromTop(14),
               juce::Justification::centredLeft, false);

    const auto plot = panel.reduced(10, 22).withTrimmedBottom(10).toFloat();

    if (spectrumCache.empty())
    {
        g.drawText(TRANS("Needs a twentieth of a second or more"), plot, juce::Justification::centred, false);
        return;
    }

    const auto rate = clip->getClipSampleRate();
    const auto lowHz = 20.0;
    const auto highHz = juce::jmin(20000.0, rate * 0.5);
    const auto curve = [&] (const std::vector<float>& bins, juce::Colour colour)
    {
        juce::Path path;
        auto started = false;

        for (int px = 0; px <= static_cast<int>(plot.getWidth()); ++px)
        {
            const auto hz = lowHz * std::pow(highHz / lowHz, px / juce::jmax(1.0f, plot.getWidth()));
            const auto bin = juce::jlimit(1, static_cast<int>(bins.size()) - 1,
                                          static_cast<int>(hz * SampleTools::spectrumFrameSize / rate));
            const auto db = juce::Decibels::gainToDecibels(bins[static_cast<size_t>(bin)] / (SampleTools::spectrumFrameSize * 0.25f), -100.0f);
            const auto y = plot.getBottom() - juce::jlimit(0.0f, 1.0f, (db + 100.0f) / 100.0f) * plot.getHeight();

            if (! started)
                path.startNewSubPath(plot.getX() + px, y);
            else
                path.lineTo(plot.getX() + px, y);

            started = true;
        }

        g.setColour(colour);
        g.strokePath(path, juce::PathStrokeType(1.5f));
    };

    if (! noiseProfile.empty() && juce::approximatelyEqual(noiseProfileRate, rate))
        curve(noiseProfile, juce::Colour(0xff5cc8ff).withAlpha(0.7f));

    curve(spectrumCache, Style::accent());

    // A few landmarks along the bottom.
    g.setColour(Style::soft().withAlpha(0.7f));
    g.setFont(Style::mono(9.0f, 500));

    for (const auto hz : { 100.0, 1000.0, 10000.0 })
    {
        if (hz > highHz)
            continue;

        const auto x = plot.getX() + static_cast<float>(std::log(hz / lowHz) / std::log(highHz / lowHz)) * plot.getWidth();
        g.fillRect(x, plot.getY(), 1.0f, plot.getHeight());
        g.drawText(hz >= 1000.0 ? juce::String(static_cast<int>(hz / 1000)) + "k" : juce::String(static_cast<int>(hz)),
                   juce::Rectangle<float>(x + 2, plot.getBottom() - 12, 30, 11), juce::Justification::centredLeft, false);
    }
}

void SampleEditorView::askForStretch()
{
    auto* window = new juce::AlertWindow(TRANS("Time stretch"),
                                         (hasSelection() ? TRANS("Make the selection longer or shorter; the pitch stays.")
                                                         : TRANS("Make all of it longer or shorter; the pitch stays."))
                                             + "\n" + TRANS("200 is twice as long, 50 is half as long."),
                                         juce::MessageBoxIconType::NoIcon, this);
    DJRLookAndFeel::makeRounded(*window, this);
    window->addTextEditor("percent", juce::String(lastStretchPercent, 1), TRANS("New length in percent (25 to 400)"));
    window->addButton(TRANS("Stretch"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    if (auto* editor = window->getTextEditor("percent"))
        editor->selectAll();

    window->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer<SampleEditorView>(this), window] (int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(window);

            if (result != 1 || safe == nullptr)
                return;

            const auto text = owned->getTextEditorContents("percent");
            const auto percent = text.getDoubleValue();

            if (! text.containsAnyOf("0123456789") || percent < 25.0 || percent > 400.0)
            {
                safe->setNotice(TRANS("Time stretch needs a percent between 25 and 400."));
                return;
            }

            safe->lastStretchPercent = percent;
            safe->applyTimeTool(false, percent / 100.0);
        }));
}

void SampleEditorView::askForPitch()
{
    auto* window = new juce::AlertWindow(TRANS("Pitch shift"),
                                         (hasSelection() ? TRANS("Move the selection up or down; the length stays.")
                                                         : TRANS("Move all of it up or down; the length stays."))
                                             + "\n" + TRANS("12 is an octave up, -12 an octave down; decimals are cents."),
                                         juce::MessageBoxIconType::NoIcon, this);
    DJRLookAndFeel::makeRounded(*window, this);
    window->addTextEditor("semitones", (lastPitchSemitones > 0.0 ? "+" : "") + juce::String(lastPitchSemitones, 2),
                          TRANS("Semitones (-24 to +24)"));
    window->addButton(TRANS("Shift"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    if (auto* editor = window->getTextEditor("semitones"))
        editor->selectAll();

    window->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer<SampleEditorView>(this), window] (int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(window);

            if (result != 1 || safe == nullptr)
                return;

            const auto text = owned->getTextEditorContents("semitones");
            const auto semitones = text.getDoubleValue();

            if (! text.containsAnyOf("0123456789") || std::abs(semitones) > 24.0 || std::abs(semitones) < 0.005)
            {
                safe->setNotice(TRANS("Pitch shift needs a number of semitones between -24 and +24."));
                return;
            }

            safe->lastPitchSemitones = semitones;
            safe->applyTimeTool(true, semitones);
        }));
}

void SampleEditorView::askForNoise()
{
    auto* window = new juce::AlertWindow(TRANS("Noise"),
                                         hasSelection() ? TRANS("Fill the selection with noise.")
                                                        : TRANS("Nothing is selected: a second of noise goes in at the cursor."),
                                         juce::MessageBoxIconType::NoIcon, this);
    DJRLookAndFeel::makeRounded(*window, this);
    window->addComboBox("colour", { TRANS("White - an even hiss"), TRANS("Pink - a softer, deeper rush") }, TRANS("Kind"));
    window->getComboBoxComponent("colour")->setSelectedItemIndex(lastNoisePink ? 1 : 0, juce::dontSendNotification);
    window->addTextEditor("level", juce::String(lastNoiseDb, 1), TRANS("Loudest peak in dB (e.g. -18)"));
    window->addButton(TRANS("Make noise"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    window->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer<SampleEditorView>(this), window] (int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(window);
            auto level = 0.0f;

            if (result != 1 || safe == nullptr)
                return;

            if (! parseDb(owned->getTextEditorContents("level"), level) || level > 0.0f || level < -90.0f)
            {
                safe->setNotice(TRANS("Noise needs a level in dB between -90 and 0."));
                return;
            }

            safe->generateNoise(level, owned->getComboBoxComponent("colour")->getSelectedItemIndex() == 1);
        }));
}


void SampleEditorView::refreshButtons()
{
    const auto has = clip != nullptr;
    // While a capture runs the audio is still arriving: nothing edits it yet.
    const auto editable = has && ! captureActive;

    for (auto* button : { &cutButton, &copyButton, &deleteButton, &trimButton, &zoomSelectionButton })
        button->setEnabled(editable && hasSelection());

    pasteButton.setEnabled(editable && clipboardAudio.getNumSamples() > 0);

    for (auto* button : { &silenceButton, &insertSilenceButton, &normaliseButton, &reverseButton, &detectButton, &beatsButton, &chordsButton,
                          &exportButton, &amplifyButton, &fadeInButton, &fadeOutButton, &declickButton, &dcButton,
                          &noiseButton, &gateButton, &denoiseButton, &profileButton, &spectrumButton, &pitchButton, &stretchButton, &editNotesButton, &regionButton, &sliceButton, &envelopeButton, &playButton, &loopButton, &stopButton })
        button->setEnabled(editable);

    const auto stereo = editable && clip->getNumSourceChannels() >= 2;
    swapButton.setEnabled(stereo);
    monoButton.setEnabled(stereo);

    // The view's own controls go quiet with nothing to view.
    for (auto* button : { &snapButton, &zoomSelectionButton, &zoomOutButton, &zoomInButton, &fitButton })
        if (button != &zoomSelectionButton)
            button->setEnabled(editable);

    for (auto* button : { &loadButton, &sendButton })
        button->setEnabled(! captureActive);

    sendButton.setEnabled(editable);
    clearButton.setEnabled(! captureActive && has);

    undoButton.setEnabled(! captureActive && canUndoCallback != nullptr && canUndoCallback());
    redoButton.setEnabled(! captureActive && canRedoCallback != nullptr && canRedoCallback());
}

bool SampleEditorView::keyPressed(const juce::KeyPress& key)
{
    refreshClipPointer();

    // Over the notes, the waveform's keys would edit audio not on screen.
    if (isNoteEditorShown() || noteDialog != nullptr || noteProgress != nullptr)
        return false;

    const auto mods = key.getModifiers();
    const auto code = key.getKeyCode();
    const auto command = mods.isCommandDown() || mods.isCtrlDown();
    // From the key code, not the text: with Ctrl held, X11 hands over a
    // control character as the text (Ctrl+C is 0x03) and the key as its
    // lower-case letter - so "the letter typed" is never 'c' at all.
    const auto letter = code < 0x10000 ? juce::CharacterFunctions::toLowerCase(static_cast<juce::juce_wchar>(code))
                                       : static_cast<juce::juce_wchar>(0);
    const auto plain = ! command && ! mods.isAltDown();

    if (command && letter == 'o' && loadCallback && ! captureActive)
        return loadCallback(), true;

    // R records an empty editor, or stops a recording; with audio there it
    // is Reverse, as the design has it.
    if (plain && letter == 'r' && captureCallback && (clip == nullptr || captureActive))
        return captureCallback(), true;

    if (clip == nullptr || captureActive)
        return false;

    if (envelopeMode != 0)
    {
        if (code == juce::KeyPress::returnKey)
            return applyEnvelopeCurves(), true;

        if (code == juce::KeyPress::escapeKey)
            return setEnvelopeMode(0), true;
    }

    // Undo and redo only for a host that keeps its own steps; otherwise the
    // keys go on to the app's.
    if (command && letter == 'z' && ! mods.isShiftDown() && undoCallback)
        return undoCallback(), true;

    if (command && (letter == 'y' || (letter == 'z' && mods.isShiftDown())) && redoCallback)
        return redoCallback(), true;

    if (command && letter == 'x')
        return perform(Command::cut) || hasSelection();

    if (command && letter == 'c')
        return perform(Command::copy) || hasSelection();

    if (command && letter == 'v')
        return perform(Command::paste) || clipboardAudio.getNumSamples() > 0;

    if (command && letter == 'a')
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

    // The tools' single keys, as their tooltips give them.
    if (plain)
    {
        switch (letter)
        {
            case 'n': return perform(Command::normalise), true;
            case 'g': return perform(Command::amplify), true;
            case 'p': return perform(Command::pitchShift), true;
            case 'e': return perform(Command::stretch), true;
            case 'r': return perform(Command::reverse), true;
            case 't': return perform(Command::trim) || hasSelection();
            case 's': return perform(Command::silence), true;
            case 'i': return perform(Command::insertSilence), true;
            case 'm': return addRegionFromSelection(), true;
            case 'f': return perform(mods.isShiftDown() ? Command::fadeOut : Command::fadeIn), true;
            default: break;
        }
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

    // The selection if there is one, as the card says; all of it otherwise.
    int first = 0;
    int length = 0;
    getEditRange(first, length);

    juce::AudioBuffer<float> region;

    if (length <= 0 || ! clip->copySamples(first, length, region))
    {
        setNotice(TRANS("That audio could not be read."));
        return;
    }

    const auto rate = clip->getClipSampleRate();
    const auto tempo = AudioAnalysis::detectTempo(region, length, rate);
    const auto key = AudioAnalysis::detectKey(region, length, rate);
    const auto pitch = AudioAnalysis::detectPitch(region, length, rate);

    // Kept as approximations because that is what they are. A number with no
    // hedge in front of it reads as a measurement.
    detectedBpm = tempo.bpm > 0.0 && tempo.confidence > minimumBeatConfidence ? tempo.bpm : 0.0;
    detectedTempo = detectedBpm > 0.0 ? juce::String(detectedBpm, 1) + " BPM" : juce::String();
    detectedKey = key.tonic >= 0 ? key.getName() : juce::String();
    const auto pitchFound = pitchTexts(pitch);
    detectedPitchNote = pitchFound.note;
    detectedPitchDetail = pitchFound.detail;
    detectedFor = clip->getSharedSamples();

    if (detectedTempo.isEmpty() && detectedKey.isEmpty() && detectedPitchNote.isEmpty())
    {
        hideDetectCard();
        setNotice(TRANS("No tempo, key or pitch stood out."));
        return;
    }

    if (detectCard == nullptr)
    {
        detectCard = std::make_unique<DetectCard>(*this);
        addAndMakeVisible(*detectCard);
    }

    detectCard->setScope(hasSelection() ? TRANS("Selection") : TRANS("Whole sample"));
    detectCard->setVisible(true);
    layoutDetectCard();
    detectCard->toFront(false);
    repaint();
}

bool SampleEditorView::beatMarkersCurrent() const
{
    if (beatMarkers.empty() || clip == nullptr)
        return false;

    const std::weak_ptr<const juce::AudioBuffer<float>> now = clip->getSharedSamples();
    return ! beatMarkersFor.owner_before(now) && ! now.owner_before(beatMarkersFor);
}

std::vector<double> SampleEditorView::getBeatMarkers() const
{
    return beatMarkersCurrent() ? beatMarkers : std::vector<double>();
}

void SampleEditorView::clearBeatMarkers()
{
    beatMarkers.clear();
    beatMarkersFor.reset();
}

void SampleEditorView::detectBeatMarkers()
{
    refreshClipPointer();

    if (clip == nullptr)
    {
        setNotice(TRANS("There is nothing to listen to yet."));
        return;
    }

    // Markers up and nothing chosen to read again: the click takes them away.
    if (beatMarkersCurrent() && ! hasSelection())
    {
        clearBeatMarkers();
        setNotice(TRANS("Beat markers cleared."));
        repaint();
        return;
    }

    int first = 0;
    int length = 0;
    getEditRange(first, length);

    juce::AudioBuffer<float> region;

    if (length <= 0 || ! clip->copySamples(first, length, region))
    {
        setNotice(TRANS("That audio could not be read."));
        return;
    }

    const auto grid = AudioAnalysis::detectBeats(region, length, clip->getClipSampleRate());

    if (! grid.isValid() || grid.confidence <= minimumBeatConfidence)
    {
        clearBeatMarkers();
        setNotice(TRANS("No steady beat stood out. Four seconds or more are needed."));
        repaint();
        return;
    }

    clearBeatMarkers();
    // Live music drifts: past the stretch the grid keeps time with, its lines
    // would sit beside the beats rather than on them, so they stop there.
    const auto reliableEnd = grid.reliableSamples > 0.0
                                 ? juce::jmin(static_cast<double>(length), grid.reliableStartSamples + grid.reliableSamples)
                                 : static_cast<double>(length);
    const auto partOnly = reliableEnd - grid.reliableStartSamples < 0.98 * length;
    const auto count = grid.countBeats(reliableEnd);
    beatMarkers.reserve(static_cast<size_t>(count));

    for (int i = 0; i < count; ++i)
        beatMarkers.push_back(first + grid.getBeatPosition(i));

    beatMarkersFor = clip->getSharedSamples();
    detectedFor = beatMarkersFor;
    detectedBpm = grid.bpm;
    detectedTempo = juce::String(grid.bpm, 1) + " BPM";
    setNotice(juce::String(count) + TRANS(" beats at ") + juce::String(grid.bpm, 1) + " BPM"
              + (partOnly ? TRANS(", first part only") : juce::String()));
    repaint();
}

void SampleEditorView::drawBeatMarkers(juce::Graphics& g, juce::Rectangle<int> area) const
{
    if (! beatMarkersCurrent() || ! g.clipRegionIntersects(area))
        return;

    // However far in or out the view is, the lines stay a few pixels apart
    // and a flag keeps room for its name: every second, fourth, eighth beat
    // gets one as the beats close up.
    const auto beatLength = beatMarkers.size() > 1 ? beatMarkers[1] - beatMarkers[0] : 0.0;
    const auto spacing = beatLength > 0.0 ? beatLength / samplesPerPixel : 1.0e9;
    auto lineEvery = 1;
    auto flagEvery = 1;

    while (spacing * lineEvery < 10.0)
        lineEvery *= 2;

    while (spacing * flagEvery < 58.0)
        flagEvery *= 2;

    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(area);
    const auto painted = g.getClipBounds();

    const auto firstVisible = std::lower_bound(beatMarkers.begin(), beatMarkers.end(), sampleAtX(painted.getX() - 80));
    const auto colour = Theme::amber();
    const auto font = Style::mono(9.0f, 700);
    g.setFont(font);

    for (auto it = firstVisible; it != beatMarkers.end(); ++it)
    {
        const auto index = static_cast<int>(it - beatMarkers.begin());
        const auto x = xAtSample(*it);

        if (x > painted.getRight())
            break;

        if (index % lineEvery != 0)
            continue;

        const auto labelled = index % flagEvery == 0;
        g.setColour(colour.withAlpha(labelled ? 0.85f : 0.5f));
        g.fillRect(juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(area.getY()), 1.0f,
                                          static_cast<float>(area.getHeight())));

        if (! labelled)
            continue;

        const auto text = TRANS("Beat") + " " + juce::String(index + 1);
        const auto width = juce::roundToInt(juce::GlyphArrangement::getStringWidth(font, text)) + 10;
        const auto flag = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(area.getY()),
                                                 static_cast<float>(width), 13.0f);
        g.setColour(colour);
        g.fillRoundedRectangle(flag, 2.0f);
        g.setColour(Style::wave());
        g.drawText(text, flag.toNearestInt(), juce::Justification::centred, false);
    }
}

namespace
{
    bool sameBuffer(const std::weak_ptr<const juce::AudioBuffer<float>>& a, const std::shared_ptr<const juce::AudioBuffer<float>>& b)
    {
        const std::weak_ptr<const juce::AudioBuffer<float>> other = b;
        return b != nullptr && ! a.owner_before(other) && ! other.owner_before(a);
    }
}

std::unique_ptr<juce::XmlElement> SampleEditorView::exportMarks()
{
    refreshClipPointer();

    if (clip == nullptr)
        return nullptr;

    auto marks = std::make_unique<juce::XmlElement>("Marks");
    auto any = false;

    if (beatMarkersCurrent())
    {
        juce::StringArray beats;

        for (const auto beat : beatMarkers)
            beats.add(juce::String(beat, 1));

        marks->setAttribute("beats", beats.joinIntoString(" "));
        any = true;
    }

    if (chordMarkersCurrent())
    {
        for (const auto& chord : chordMarkers)
        {
            auto* child = marks->createNewChildElement("Chord");
            child->setAttribute("start", chord.start);
            child->setAttribute("length", chord.length);
            child->setAttribute("name", chord.name);
        }

        any = true;
    }

    if (regionsCurrent())
    {
        for (const auto& region : regions)
        {
            auto* child = marks->createNewChildElement("Region");
            child->setAttribute("start", region.start);
            child->setAttribute("end", region.end);
            child->setAttribute("name", region.name);
        }

        any = true;
    }

    if (noteDetectionRemembered)
    {
        marks->setAttribute("noteDetection", NoteDetections::toId(noteDetection));
        any = true;
    }

    if (sameBuffer(detectedFor, clip->getSharedSamples())
        && (detectedTempo.isNotEmpty() || detectedKey.isNotEmpty() || detectedPitchNote.isNotEmpty()))
    {
        marks->setAttribute("bpm", detectedBpm);
        marks->setAttribute("tempo", detectedTempo);
        marks->setAttribute("key", detectedKey);
        marks->setAttribute("pitchNote", detectedPitchNote);
        marks->setAttribute("pitchDetail", detectedPitchDetail);
        any = true;
    }

    return any ? std::move(marks) : nullptr;
}

void SampleEditorView::importMarks(const juce::XmlElement& marks)
{
    refreshClipPointer();

    if (clip == nullptr || ! marks.hasTagName("Marks"))
        return;

    const auto buffer = clip->getSharedSamples();
    noteDetectionRemembered = marks.hasAttribute("noteDetection");
    noteDetection = NoteDetections::fromId(marks.getStringAttribute("noteDetection"), NoteDetection::melodic);

    if (marks.hasAttribute("beats"))
    {
        beatMarkers.clear();

        for (const auto& token : juce::StringArray::fromTokens(marks.getStringAttribute("beats"), " ", {}))
            beatMarkers.push_back(token.getDoubleValue());

        beatMarkersFor = buffer;
    }

    chordMarkers.clear();

    for (const auto* child : marks.getChildWithTagNameIterator("Chord"))
        chordMarkers.push_back({ child->getDoubleAttribute("start"), child->getDoubleAttribute("length"),
                                 child->getStringAttribute("name") });

    if (! chordMarkers.empty())
        chordMarkersFor = buffer;

    regions.clear();

    for (const auto* child : marks.getChildWithTagNameIterator("Region"))
        regions.push_back({ child->getDoubleAttribute("start"), child->getDoubleAttribute("end"), child->getStringAttribute("name") });

    if (! regions.empty())
        regionsFor = buffer;

    if (marks.hasAttribute("tempo") || marks.hasAttribute("key") || marks.hasAttribute("pitchNote"))
    {
        detectedBpm = marks.getDoubleAttribute("bpm");
        detectedTempo = marks.getStringAttribute("tempo");
        detectedKey = marks.getStringAttribute("key");
        detectedPitchNote = marks.getStringAttribute("pitchNote");
        detectedPitchDetail = marks.getStringAttribute("pitchDetail");
        detectedFor = buffer;
    }

    repaint();
}

bool SampleEditorView::detectionCurrent() const
{
    return clip != nullptr && sameBuffer(detectedFor, clip->getSharedSamples());
}

bool SampleEditorView::chordMarkersCurrent() const
{
    if (chordMarkers.empty() || clip == nullptr)
        return false;

    const std::weak_ptr<const juce::AudioBuffer<float>> now = clip->getSharedSamples();
    return ! chordMarkersFor.owner_before(now) && ! now.owner_before(chordMarkersFor);
}

std::vector<std::pair<double, juce::String>> SampleEditorView::getChordMarkers() const
{
    std::vector<std::pair<double, juce::String>> result;

    if (chordMarkersCurrent())
        for (const auto& marker : chordMarkers)
            result.emplace_back(marker.start, marker.name);

    return result;
}

void SampleEditorView::clearChordMarkers()
{
    chordMarkers.clear();
    chordMarkersFor.reset();
}

namespace
{
    /** The price of a chord change at each steadiness level. */
    double chordPenaltyFor(int level)
    {
        static const double penalties[] = { 0.3, AudioAnalysis::defaultChordChangePenalty, 1.5, 3.0 };
        return penalties[juce::jlimit(0, 3, level)];
    }
}

void SampleEditorView::setChordSteadiness(int level)
{
    chordSteadiness = juce::jlimit(0, 3, level);
    readChordsAgain = true;
    detectChordMarkers();
}

void SampleEditorView::detectChordMarkers()
{
    refreshClipPointer();

    if (clip == nullptr)
    {
        setNotice(TRANS("There is nothing to listen to yet."));
        return;
    }

    const auto again = readChordsAgain;
    readChordsAgain = false;

    if (chordMarkersCurrent() && ! hasSelection() && ! again)
    {
        clearChordMarkers();
        setNotice(TRANS("Chord markers cleared."));
        repaint();
        return;
    }

    int first = 0;
    int length = 0;
    getEditRange(first, length);

    juce::AudioBuffer<float> region;

    if (length <= 0 || ! clip->copySamples(first, length, region))
    {
        setNotice(TRANS("That audio could not be read."));
        return;
    }

    const auto found = AudioAnalysis::detectChords(region, length, clip->getClipSampleRate(),
                                                       chordPenaltyFor(chordSteadiness));
    clearChordMarkers();

    if (found.empty())
    {
        setNotice(TRANS("No chords stood out. Music with held notes, and about a second or more of it, is needed."));
        repaint();
        return;
    }

    chordMarkers.reserve(found.size());

    for (const auto& segment : found)
        chordMarkers.push_back({ first + segment.startSamples, segment.lengthSamples, segment.getName() });

    chordMarkersFor = clip->getSharedSamples();
    setNotice(juce::String(static_cast<int>(found.size())) + (found.size() == 1 ? TRANS(" chord: ") : TRANS(" chords: "))
              + chordMarkers.front().name + (found.size() > 1 ? " ..." : ""));
    repaint();
}

void SampleEditorView::drawChordMarkers(juce::Graphics& g, juce::Rectangle<int> area) const
{
    if (! chordMarkersCurrent() || ! g.clipRegionIntersects(area))
        return;

    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(area);
    const auto painted = g.getClipBounds();
    const auto colour = Theme::cyan();
    const auto font = Style::mono(10.0f, 700);
    g.setFont(font);

    // Along the bottom of the waveform, so the flags do not sit on the beat
    // flags up on the ruler.
    constexpr float flagHeight = 14.0f;
    const auto flagY = static_cast<float>(area.getBottom()) - flagHeight - 2.0f;

    // However far out the view is, lines stay a few pixels apart and a flag
    // is only drawn where it clears the one before it: the rest are faint
    // lines, so a long song reads as a handful of names, not a wall.
    //
    // Which marker gets a flag is worked out from the first marker on, every
    // time, whatever part of the view is being painted. Playback repaints only
    // a thin strip around the playhead; skipping the markers left of that
    // strip forgot the flag that had crowded the next one out, so the strip
    // drew a flag the full paint had not - a sliver of it per strip, smeared
    // along behind the playhead.
    auto lastLineX = -1.0e9;
    auto lastFlagRight = -1.0e9;

    for (const auto& marker : chordMarkers)
    {
        const auto x = xAtSample(marker.start);

        if (x > painted.getRight())
            break;

        const auto width = juce::roundToInt(juce::GlyphArrangement::getStringWidth(font, marker.name)) + 10;
        const auto flagFits = x >= lastFlagRight + 3.0;

        if (! flagFits && x - lastLineX < 6.0)
            continue;

        lastLineX = x;

        if (flagFits)
            lastFlagRight = x + width;

        // Only the drawing is skipped off to the left, not the bookkeeping above.
        if (x + (flagFits ? width : 1) < painted.getX())
            continue;

        g.setColour(colour.withAlpha(flagFits ? 0.8f : 0.3f));
        g.fillRect(juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(area.getY()), 1.0f,
                                          static_cast<float>(area.getHeight())));

        if (! flagFits)
            continue;

        const auto flag = juce::Rectangle<float>(static_cast<float>(x), flagY, static_cast<float>(width), flagHeight);
        g.setColour(colour);
        g.fillRoundedRectangle(flag, 2.0f);
        g.setColour(Style::wave());
        g.drawText(marker.name, flag.toNearestInt(), juce::Justification::centred, false);
    }
}

void SampleEditorView::layoutDetectCard()
{
    if (detectCard == nullptr)
        return;

    // Under the Detect button, kept inside the window.
    const auto width = DetectCard::cardWidth + 2 * DetectCard::margin;
    const auto height = detectCard->getCardHeight() + 2 * DetectCard::margin;
    const auto x = juce::jlimit(-DetectCard::margin, getWidth() - width + DetectCard::margin,
                                detectButton.getX() - DetectCard::margin);
    detectCard->setBounds(x, detectButton.getBottom() + 6 - DetectCard::margin, width, height);
}

void SampleEditorView::hideDetectCard()
{
    if (detectCard == nullptr || ! detectCard->isVisible())
        return;

    // Hidden now, freed later: this may be running inside one of its own
    // buttons' clicks.
    detectCard->setVisible(false);
    juce::Component::SafePointer<SampleEditorView> self(this);
    juce::MessageManager::callAsync([self]
    {
        if (self != nullptr && self->detectCard != nullptr && ! self->detectCard->isVisible())
            self->detectCard.reset();
    });
}

double SampleEditorView::getExportSeconds(bool selectionOnly) const
{
    if (clip == nullptr || clip->getClipSampleRate() <= 0.0)
        return 0.0;

    int first = 0, end = 0;
    getPlayedRegion(first, end);
    const auto samples = selectionOnly && hasSelection() ? selectionEnd - selectionStart : end - first;
    return samples / clip->getClipSampleRate();
}

void SampleEditorView::exportSample()
{
    refreshClipPointer();

    if (clip == nullptr)
        return;

    const auto folder = exportFolder != juce::File()
        ? exportFolder
        : juce::File::getSpecialLocation(juce::File::userMusicDirectory);

    // Named after the clip, with a suffix, because the point of exporting an
    // edited sample is that it is not the file it came from.
    const auto name = juce::File::createLegalFileName(clipTitle.isNotEmpty() ? clipTitle : clip->getName());
    const auto suggested = folder.getChildFile(name + (hasSelection() ? "-selection" : "-edit") + ".wav");

    exportCard = std::make_unique<ExportCard>(*this);
    exportCard->setUp(hasSelection(), (selectionEnd - selectionStart) / juce::jmax(1.0, clip->getClipSampleRate()),
                      clip->getClipSampleRate(), suggested, exportFormats);
    addAndMakeVisible(*exportCard);
    exportCard->setBounds(getLocalBounds());
    exportCard->toFront(true);
}

void SampleEditorView::closeExportCard()
{
    if (exportCard == nullptr)
        return;

    exportCard->setVisible(false);
    juce::Component::SafePointer<SampleEditorView> self(this);
    juce::MessageManager::callAsync([self]
    {
        if (self != nullptr && self->exportCard != nullptr && ! self->exportCard->isVisible())
            self->exportCard.reset();
    });

    grabKeyboardFocus();
}

juce::String SampleEditorView::writeExport()
{
    refreshClipPointer();

    if (exportCard == nullptr)
        return {};

    auto error = [&]() -> juce::String
    {
        if (clip == nullptr)
            return TRANS("There is no sample to export.");

        if (exportFormats == nullptr)
            return TRANS("No audio formats are available to write with.");

        const auto file = exportCard->getFile();

        if (file == juce::File())
            return TRANS("Give the export a full path to write to.");

        int first = 0, end = 0;
        getPlayedRegion(first, end);
        const auto start = exportCard->selectionOnly() && hasSelection() ? selectionStart : first;
        const auto length = exportCard->selectionOnly() && hasSelection() ? selectionEnd - selectionStart : end - first;
        juce::AudioBuffer<float> audio;

        if (length <= 0 || ! clip->copySamples(start, length, audio))
            return TRANS("That audio could not be read.");

        audio = SampleTools::resample(audio, clip->getClipSampleRate(), exportCard->getSampleRate());

        if (exportCard->shouldNormalise())
            SampleTools::normaliseTo(audio, -1.0f);

        if (auto problem = SampleTools::writeAudioFile(audio, exportCard->getSampleRate(), file, *exportFormats,
                                                       exportCard->getBitDepth());
            problem.isNotEmpty())
            return problem;

        exportedFile = file;
        return {};
    }();

    if (error.isNotEmpty())
    {
        // Left open, so the choice can be corrected rather than made again.
        setNotice(error);
        return error;
    }

    closeExportCard();
    setNotice(TRANS("Exported: ") + exportedFile.getFileName());

    if (exportCallback)
        exportCallback(exportedFile, {});

    return {};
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

//==============================================================================
// The note editor

void SampleEditorView::setNoteSession(std::shared_ptr<NoteSession> session)
{
    noteSession = session != nullptr ? std::move(session) : std::make_shared<NoteSession>();
}

void SampleEditorView::setNoteTempoSource(std::function<double()> tempo)
{
    noteTempoSource = std::move(tempo);

    if (noteEditor != nullptr)
        noteEditor->setTempoSource(noteTempoSource);
}

void SampleEditorView::openNoteEditor()
{
    refreshClipPointer();

    if (clip == nullptr || captureActive || noteJob != nullptr)
        return;

    hideDetectCard();
    const auto audio = clip->getSharedSamples();

    // Read already, and the audio not touched since: straight there.
    if (noteEditor != nullptr && noteEditor->isShowing(audio))
    {
        showNoteEditor(true);
        return;
    }

    // Edited before - in a window since closed, or a project since reopened:
    // the same notes and edits, read again from the audio as it was sung if
    // they have to be.
    if (noteSession->belongsTo(audio))
    {
        if (noteSession->map != nullptr)
            showNoteSession();
        else
            startNoteAnalysis(noteSession->detection);

        return;
    }

    noteSession->clear();

    if (noteDetectionRemembered)
    {
        startNoteAnalysis(noteDetection);
        return;
    }

    int first = 0;
    int end = 0;
    getPlayedRegion(first, end);

    noteDialog = std::make_unique<NoteDetectDialog>();
    noteDialog->setDetection(noteDetection);
    noteDialog->setEstimate(estimateNoteReading(first, end - first));
    noteDialog->onCancel = [this] { closeNoteDialog(); };
    noteDialog->onAnalyse = [this] (NoteDetection detection, bool remember)
    {
        noteDetection = detection;
        noteDetectionRemembered = remember;
        closeNoteDialog();
        startNoteAnalysis(detection);
    };
    addAndMakeVisible(*noteDialog);
    noteDialog->setBounds(getLocalBounds());
    noteDialog->toFront(true);

    if (isShowing())
        noteDialog->grabKeyboardFocus();
}

void SampleEditorView::closeNoteDialog()
{
    if (noteDialog == nullptr)
        return;

    // Hidden now, freed later: this runs inside one of its own buttons' clicks.
    noteDialog->setVisible(false);
    juce::Component::SafePointer<SampleEditorView> self(this);
    juce::MessageManager::callAsync([self]
    {
        if (self != nullptr && self->noteDialog != nullptr && ! self->noteDialog->isVisible())
            self->noteDialog.reset();
    });

    if (isShowing())
        grabKeyboardFocus();
}

juce::String SampleEditorView::estimateNoteReading(int first, int length) const
{
    if (clip == nullptr || length <= 0)
        return {};

    const auto rate = clip->getClipSampleRate();
    const auto audio = clip->getSharedSamples();

    if (audio == nullptr || rate <= 0.0)
        return {};

    // A second and a half of the middle of it, read for real and timed: the
    // only honest answer on a machine of unknown speed.
    const auto sampleLength = juce::jmin(length, juce::roundToInt(rate * 1.5));
    const auto sampleFirst = first + (length - sampleLength) / 2;
    const auto started = juce::Time::getMillisecondCounterHiRes();
    analyseNotes(*audio, sampleFirst, sampleLength, rate, NoteDetection::melodic);
    const auto took = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
    const auto seconds = took * length / juce::jmax(1, sampleLength);
    const auto total = length / rate;
    const auto minutes = static_cast<int>(total / 60.0);
    const auto duration = juce::String(minutes) + ":" + juce::String(juce::roundToInt(total - minutes * 60.0)).paddedLeft('0', 2);
    const auto approx = juce::String::fromUTF8("\xe2\x89\x88 ");

    return approx + (seconds < 1.0 ? TRANS("1 s") : juce::String(juce::roundToInt(seconds)) + " s")
         + TRANS(" for ") + duration + TRANS(" of audio");
}

void SampleEditorView::startNoteAnalysis(NoteDetection detection)
{
    refreshClipPointer();

    if (clip == nullptr || captureActive)
        return;

    int first = 0;
    int end = 0;
    getPlayedRegion(first, end);
    std::shared_ptr<const juce::AudioBuffer<float>> audio = clip->getSharedSamples();

    // Notes already edited are read again from the audio as it was sung, the
    // part read before: the edited audio would be read as what the edits made.
    if (noteSession->belongsTo(audio) && noteSession->original->getNumSamples() == audio->getNumSamples())
    {
        audio = noteSession->original;
        first = noteSession->firstSample;
        end = first + noteSession->numSamples;
    }

    if (audio == nullptr || end <= first)
        return;

    noteDetection = detection;
    noteJob.reset();
    std::weak_ptr<const juce::AudioBuffer<float>> readFrom = audio;
    noteJob = std::make_unique<NoteAnalysisJob>(audio, first, end - first, clip->getClipSampleRate(), detection,
                                                [this, readFrom] (std::unique_ptr<NoteMap> map)
                                                { finishNoteAnalysis(std::move(map), readFrom); });

    noteProgress = std::make_unique<NoteProgressOverlay>([this] { return noteJob != nullptr ? noteJob->getProgress() : 1.0; });
    noteProgress->setTitle(TRANS("Reading notes") + dot + NoteDetections::getName(detection));
    noteProgress->onCancel = [this] { if (noteJob != nullptr) noteJob->cancel(); };
    addAndMakeVisible(*noteProgress);
    noteProgress->setBounds(getLocalBounds());
    noteProgress->toFront(true);

    if (isShowing())
        noteProgress->grabKeyboardFocus();

    noteJob->start();
}

void SampleEditorView::finishNoteAnalysis(std::unique_ptr<NoteMap> map, std::weak_ptr<const juce::AudioBuffer<float>> readFrom)
{
    // Done with: called from the job's own handover, which has let go of it.
    noteJob.reset();
    noteProgress.reset();
    refreshClipPointer();

    if (map == nullptr)
    {
        setNotice(TRANS("Reading the notes was stopped."));
        return;
    }

    const auto audio = clip != nullptr ? clip->getSharedSamples() : nullptr;
    const auto source = readFrom.lock();
    const auto fromSession = source != nullptr && noteSession->isActive() && source == noteSession->original;

    if (audio == nullptr || source == nullptr || (fromSession ? ! noteSession->belongsTo(audio) : source != audio))
    {
        setNotice(TRANS("The audio changed while its notes were read. Press Edit notes again."));
        return;
    }

    if (map->notes.empty())
    {
        setNotice(map->detection == NoteDetection::percussive
                      ? TRANS("No hits stood out in this audio.")
                      : TRANS("No single melody stood out. This works on one voice or one instrument at a time."));
        return;
    }

    // A project's session read again: its edits find their notes by where they
    // start, and the clip already plays them. Any other reading starts from
    // the audio as it was sung - and the clip goes back to that if an earlier
    // reading's edits were in it.
    std::vector<NoteEdit> edits;
    const auto restoring = fromSession && noteSession->map == nullptr && map->detection == noteSession->detection;

    if (restoring)
    {
        // The notes as they were left - split, joined - over the pitch just
        // read; any that no longer fit the reading drop the lot back to it.
        const auto fits = std::all_of(noteSession->savedNotes.begin(), noteSession->savedNotes.end(), [&map] (const NoteMap::Note& note)
                                      { return note.firstFrame + note.numFrames <= map->track.size(); });

        if (! noteSession->savedNotes.empty() && fits)
        {
            map->notes = noteSession->savedNotes;
            edits = noteSession->savedNoteEdits;
        }
        else
        {
            edits = NoteSession::matchSavedEdits(*map, noteSession->savedEdits, 0.02 * map->sampleRate);
        }
    }

    const auto needsRender = audio != source && ! restoring;

    noteSession->original = source;
    noteSession->sampleRate = map->sampleRate;
    noteSession->detection = map->detection;
    noteSession->firstSample = map->firstSample;
    noteSession->numSamples = map->numSamples;
    noteSession->savedNotes.clear();
    noteSession->savedNoteEdits.clear();
    noteSession->savedEdits.clear();
    noteSession->rendered = audio;
    edits.resize(map->notes.size());
    noteSession->edits = std::move(edits);
    noteSession->map = std::make_shared<const NoteMap>(std::move(*map));

    const auto count = static_cast<int>(noteSession->map->notes.size());
    const auto percussive = noteSession->map->detection == NoteDetection::percussive;
    showNoteSession();

    if (needsRender)
        renderNoteEdits();

    setNotice(juce::String(count) + (percussive ? TRANS(" hits read") : TRANS(" notes read")));
}

NoteEditorView& SampleEditorView::getOrMakeNoteEditor()
{
    if (noteEditor == nullptr)
    {
        noteEditor = std::make_unique<NoteEditorView>();
        noteEditor->setPlaybackCallbacks(playCallback, stopCallback, positionCallback);
        noteEditor->onBackToWaveform = [this] { showNoteEditor(false); };
        noteEditor->onDetectionChosen = [this] (NoteDetection detection)
        {
            noteDetection = detection;
            startNoteAnalysis(detection);
        };
        noteEditor->onEditsChanged = [this] { renderNoteEdits(); };
        noteEditor->onKeepChoiceChosen = [this] (NoteKeepChoice choice)
        {
            noteSession->keepChoice = choice;
            noteEditor->setKeepChoice(choice);
        };
        noteEditor->onApplyNow = [this] { applyNoteEditsNow(); };
        noteEditor->onSendToPianoRoll = [this] { sendNotesToPianoRoll(); };
        noteEditor->setCanSendToPianoRoll(notesCallback != nullptr);
        noteEditor->setTempoSource(noteTempoSource);
        addChildComponent(*noteEditor);
    }

    return *noteEditor;
}

void SampleEditorView::showNoteSession()
{
    refreshClipPointer();

    if (clip == nullptr || noteSession->map == nullptr)
        return;

    auto& editor = getOrMakeNoteEditor();
    editor.setBounds(getLocalBounds());
    editor.setNoteMap(std::make_unique<NoteMap>(*noteSession->map), clip->getSharedSamples());
    editor.setEdits(noteSession->edits);
    editor.setKeepChoice(noteSession->keepChoice);
    showNoteEditor(true);
}

bool SampleEditorView::renderNoteEdits()
{
    refreshClipPointer();

    if (clip == nullptr || noteEditor == nullptr || ! noteSession->isActive() || noteSession->map == nullptr)
        return false;

    const auto audio = clip->getSharedSamples();
    const auto& original = *noteSession->original;

    if (audio == nullptr || ! noteSession->belongsTo(audio) || audio->getNumSamples() != original.getNumSamples()
        || audio->getNumChannels() != original.getNumChannels())
    {
        setNotice(TRANS("The audio changed, so the note edits could not be put into it. Press Edit notes again."));
        return false;
    }

    // From the audio as it was sung every time, with every edit: moving a note
    // twice never renders the first move's result again.
    // The notes too: a split or a join changes them.
    noteSession->map = std::make_shared<const NoteMap>(*noteEditor->getNoteMap());
    noteSession->edits = noteEditor->getEdits();
    const auto first = noteSession->firstSample;
    const auto length = noteSession->numSamples;
    const auto rendered = NoteRender::render(original, *noteSession->map, noteSession->edits);
    juce::AudioBuffer<float> region(rendered.getNumChannels(), length);

    for (int channel = 0; channel < rendered.getNumChannels(); ++channel)
        region.copyFrom(channel, 0, rendered, channel, first, length);

    const juce::ScopedValueSetter<bool> applying(applyingNoteEdits, true);

    if (! applySplice(TRANS("Note edit"), first, length, &region, length))
    {
        setNotice(TRANS("The note edits could not be put into the audio: part of what was read is no longer played."));
        return false;
    }

    noteSession->rendered = clip->getSharedSamples();
    noteEditor->adoptAudio(clip->getSharedSamples());
    return true;
}

void SampleEditorView::applyNoteEditsNow()
{
    // The clip already plays the edits: only the audio as it was sung goes.
    noteSession->clear();

    if (noteEditor != nullptr)
    {
        noteEditor->clear();
        showNoteEditor(false);
    }

    setNotice(TRANS("Note edits applied. Press Edit notes to read the notes again."));
}

void SampleEditorView::showNoteEditor(bool shouldShow)
{
    if (noteEditor == nullptr)
        return;

    noteEditor->setVisible(shouldShow);

    if (shouldShow)
    {
        noteEditor->setBounds(getLocalBounds());
        noteEditor->toFront(false);

        // What covers it - a reading under way - stays on top.
        for (auto* cover : std::initializer_list<juce::Component*> { noteDialog.get(), noteProgress.get() })
            if (cover != nullptr)
                cover->toFront(false);

        if (isShowing())
            noteEditor->grabKeyboardFocus();
    }
    else if (isShowing())
    {
        grabKeyboardFocus();
    }

    repaint();
}

void SampleEditorView::checkNoteEditorStillCurrent()
{
    if (noteEditor == nullptr || ! noteEditor->isVisible() || applyingNoteEdits)
        return;

    if (clip == nullptr || ! noteEditor->isShowing(clip->getSharedSamples()))
    {
        showNoteEditor(false);
        setNotice(TRANS("The audio changed, so its notes are read again next time you press Edit notes."));
    }
}

} // namespace djr
