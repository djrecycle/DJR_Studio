#include "DrumsEditor.h"

#include "DJRLookAndFeel.h"

#include "DrumsBinaryData.h"
#include "plugins/DrumsProcessor.h"
#include "plugins/drums/DrumInputMap.h"
#include "plugins/PluginKeyboard.h"
#include "ui/BrowserPanel.h"

#include <cmath>
#include <numeric>

namespace djr
{

namespace dr = drums;

namespace
{
    /** The DJR Drum design's colours (its tokens.json): nothing in this file
        writes a colour of its own.
    */
    namespace token
    {
        const juce::Colour bg000 { 0xff0e0c0b }, bg100 { 0xff171412 }, bg200 { 0xff221e1b }, bg300 { 0xff2e2925 };
        const juce::Colour line { 0xff3b342e }, lineStrong { 0xff7b6f62 };
        const juce::Colour ink { 0xffefe7db }, inkMuted { 0xffa69c8f }, inkFaint { 0xff6f665c };
        const juce::Colour bronze { 0xffd19a45 }, bronzeDeep { 0xff8a5f24 }, teak { 0xff6b3f22 }, onAccent { 0xff120e0a };
        const juce::Colour ledGreen { 0xff5bd47e }, ledAmber { 0xfff0b43c }, ledRed { 0xfff0524a };
        const juce::Colour mute { 0xffef6a3a }, solo { 0xff4fc6d6 };

        constexpr float radiusSm = 3.0f, radiusMd = 6.0f;
        constexpr int knobMd = 44, knobSm = 28;
        constexpr int controlHeight = 24;
    }

    // Where everything goes, on the design's 1100 x 740.
    constexpr int headerHeight = 56, tabsHeight = 38, gap = 12;
    const juce::Rectangle<int> stageArea { gap, headerHeight + tabsHeight + gap, 724, 400 };
    const juce::Rectangle<int> panelArea { stageArea.getRight() + gap, stageArea.getY(), 340, 400 };
    constexpr int stripWidth = 76, stripGap = 8;
    const juce::Rectangle<int> mixerArea { gap, stageArea.getBottom() + gap, DrumsEditor::designWidth - 2 * gap,
                                           DrumsEditor::designHeight - stageArea.getBottom() - 2 * gap };

    /** A pad's flash, and how long a struck drum glows. */
    constexpr double flashMs = 140.0;

    juce::String utf8(const char* text) { return juce::String::fromUTF8(text); }

    juce::String formatDb(float db, float off)
    {
        if (db <= off + 0.05f)
            return "-inf dB";

        return (db > 0.05f ? "+" : "") + juce::String(db, 1) + " dB";
    }

    juce::String formatPan(float pan)
    {
        const auto amount = juce::roundToInt(std::abs(pan) * 100.0f);
        return amount == 0 ? juce::String("C") : juce::String(pan < 0.0f ? "L" : "R") + juce::String(amount);
    }

    juce::String formatPercent(float value) { return juce::String(juce::roundToInt(value * 100.0f)) + "%"; }

    /** A Mix knob: how much synthesis goes in with the sample. */
    juce::String formatBlend(float value)
    {
        if (value <= 0.0f) return "Sample";
        if (value >= 1.0f) return "Synth";
        return juce::String(juce::roundToInt(value * 100.0f)) + "% synth";
    }

    /** Audio a pad can play, as the file choosers and drops take it. */
    const char* const sampleWildcard = "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3";

    bool isSampleFile(const juce::File& file)
    {
        return file.existsAsFile() && juce::StringArray::fromTokens(sampleWildcard, ";", {}).contains("*" + file.getFileExtension().toLowerCase());
    }

    /** Where the last sample or kit was picked from, to start the next pick there. */
    juce::File& lastSampleFolder()
    {
        static juce::File folder = juce::File::getSpecialLocation(juce::File::userMusicDirectory);
        return folder;
    }

    /** A message on the panel `from` is in, or a system box when it is in none. */
    void tell(juce::Component& from, const DrumsEditor::Message& message)
    {
        auto* editor = dynamic_cast<DrumsEditor*>(&from);

        if (editor == nullptr)
            editor = from.findParentComponentOfClass<DrumsEditor>();

        if (editor != nullptr)
        {
            editor->showMessage(message);
            return;
        }

        auto text = message.message;

        for (const auto& more : { message.command, message.after })
            if (more.isNotEmpty())
                text << "\n\n" << more;

        juce::AlertWindow::showAsync(juce::MessageBoxOptions::makeOptionsOk(message.problem ? juce::MessageBoxIconType::WarningIcon
                                                                                             : juce::MessageBoxIconType::InfoIcon,
                                                                            message.heading, text), nullptr);
    }

    void tellCannotLoad(juce::Component& from, const juce::String& error)
    {
        tell(from, { TRANS("Load sample"), TRANS("This file can't go on a drum"), error, {}, {}, true });
    }

    /** The kits other programs installed, looked for once a session - the
        menu opens straight away after - and again only when a place changed.
    */
    const std::vector<drums::FoundKit>& foundKits()
    {
        static std::vector<drums::FoundKit> kits;
        static juce::String stamp { "-" };
        juce::String now;

        for (const auto& place : drums::standardKitPlaces())
            now << place.getLastModificationTime().toMilliseconds() << ";";

        if (now != stamp)
        {
            stamp = now;
            kits = drums::findKits(drums::standardKitPlaces());
        }

        return kits;
    }

    void tellWhereKitsAre(juce::Component& from)
    {
        tell(from, { TRANS("Free drum kits"), TRANS("Get more kits for free"),
                     TRANS("DJR Drums plays the free kits Linux packages carry. Install them in a terminal:"),
                     "sudo apt install hydrogen-drumkits avldrums.lv2-soundfont fluid-soundfont-gm",
                     TRANS("They then show under On this computer, on the Custom page and in the kit menu. "
                           "A folder of samples, an SFZ or an SF2 from anywhere can be dropped onto the panel too."),
                     false });
    }

    /** A sample's name as the panel shows it: without the number and user
        Freesound puts first - "86335__zgump__tom-0105" is "tom-0105".
    */
    juce::String sampleName(const juce::File& file)
    {
        const auto stem = file.getFileNameWithoutExtension();
        const auto first = stem.indexOf("__");

        if (first > 0 && stem.substring(0, first).containsOnly("0123456789"))
        {
            const auto second = stem.indexOf(first + 2, "__");

            if (second > first + 2 && stem.length() > second + 2)
                return stem.substring(second + 2);
        }

        return stem;
    }

    /** What a pad shows for a sample it should have and does not: gone from
        the disk, or there but not audio this can read.
    */
    juce::String missingText(const juce::File& file)
    {
        return (file.existsAsFile() ? TRANS("Can't read: ") : TRANS("Missing: ")) + file.getFileName();
    }

    juce::String formatSemitones(float value)
    {
        return (value > 0.05f ? "+" : "") + juce::String(value, 1) + " st";
    }

    /** A level meter's reach, in the design's scale: -44 dB at the bottom,
        -12 where amber starts (64%), 0 where red starts (88%), +6 at the top.
    */
    float meterLevel(float linear)
    {
        if (linear <= 1.0e-6f)
            return 0.0f;

        return juce::jlimit(0.0f, 1.0f, (juce::Decibels::gainToDecibels(linear) + 44.0f) / 50.0f);
    }

    // The design's three shadows ------------------------------------------------
    // Layers of plain fills rather than a blurred image: the panel repaints
    // its meters thirty times a second, and a blur per knob made that crawl.
    void raisedShadow(juce::Graphics& g, juce::Rectangle<float> area, float radius)
    {
        g.setColour(juce::Colours::black.withAlpha(0.16f));

        for (float spread = 3.0f; spread >= 1.0f; spread -= 1.0f)
            g.fillRoundedRectangle(area.translated(0.0f, 2.0f).expanded(spread), radius + spread);
    }

    void raisedHighlight(juce::Graphics& g, juce::Rectangle<float> area, float radius)
    {
        g.setColour(juce::Colours::white.withAlpha(0.06f));
        g.fillRect(area.getX() + radius, area.getY() + 1.0f, area.getWidth() - 2.0f * radius, 1.0f);
    }

    void wellShadow(juce::Graphics& g, juce::Rectangle<float> area, float radius)
    {
        juce::Graphics::ScopedSaveState saved(g);
        juce::Path shape;
        shape.addRoundedRectangle(area, radius);
        g.reduceClipRegion(shape);
        g.setGradientFill(juce::ColourGradient(juce::Colours::black.withAlpha(0.7f), 0.0f, area.getY(),
                                               juce::Colours::transparentBlack, 0.0f, area.getY() + 5.0f, false));
        g.fillRect(area.withHeight(6.0f));
    }

    /** A bronze ring with its halo, outside `shape` only: the drum stays as drawn. */
    void glow(juce::Graphics& g, const juce::Path& shape)
    {
        {
            juce::Graphics::ScopedSaveState saved(g);
            juce::Path outside;
            outside.addRectangle(shape.getBounds().expanded(40.0f));
            outside.addPath(shape);
            outside.setUsingNonZeroWinding(false);
            g.reduceClipRegion(outside);

            // The halo: widening strokes, fainter as they go out.
            for (const auto width : { 28.0f, 16.0f, 7.0f })
            {
                g.setColour(token::bronze.withAlpha(0.13f));
                g.strokePath(shape, juce::PathStrokeType(width));
            }
        }

        g.setColour(token::bronze);
        g.strokePath(shape, juce::PathStrokeType(2.0f));
    }

    void drawMeter(juce::Graphics& g, juce::Rectangle<float> area, float level, bool vertical)
    {
        g.setColour(token::bg000);
        g.fillRoundedRectangle(area, 2.0f);
        const auto length = vertical ? area.getHeight() : area.getWidth();
        const auto lit = length * juce::jlimit(0.0f, 1.0f, level);

        // Three lit pixels and one dark, from the bottom (or the left) up.
        for (float at = 0.0f; at < lit; at += 4.0f)
        {
            const auto where = at / length;
            g.setColour(where < 0.64f ? token::ledGreen : where < 0.88f ? token::ledAmber : token::ledRed);
            const auto size = juce::jmin(3.0f, lit - at);

            if (vertical)
                g.fillRect(area.getX(), area.getBottom() - at - size, area.getWidth(), size);
            else
                g.fillRect(area.getX() + at, area.getY(), size, area.getHeight());
        }

        // The sunken top edge, without the clipping a rounded well needs.
        g.setGradientFill(juce::ColourGradient(juce::Colours::black.withAlpha(0.6f), area.getX(), area.getY(),
                                               juce::Colours::transparentBlack, vertical ? area.getX() : area.getX(),
                                               area.getY() + 4.0f, false));
        g.fillRect(area.withHeight(juce::jmin(4.0f, area.getHeight())));
    }

    juce::Path chevron(juce::Rectangle<float> box, int direction)
    {
        // The design's 16 x 16 icons, at the box's size.
        juce::Path path;

        if (direction < 0)      { path.startNewSubPath(10.0f, 3.5f); path.lineTo(5.5f, 8.0f); path.lineTo(10.0f, 12.5f); }
        else if (direction > 0) { path.startNewSubPath(6.0f, 3.5f); path.lineTo(10.5f, 8.0f); path.lineTo(6.0f, 12.5f); }
        else                    { path.startNewSubPath(4.5f, 6.5f); path.lineTo(8.0f, 10.0f); path.lineTo(11.5f, 6.5f); }

        path.applyTransform(juce::AffineTransform::scale(box.getWidth() / 16.0f, box.getHeight() / 16.0f).translated(box.getX(), box.getY()));
        return path;
    }

    juce::Path saveIcon(juce::Rectangle<float> box)
    {
        juce::Path path;
        path.startNewSubPath(3.0f, 2.5f); path.lineTo(11.0f, 2.5f); path.lineTo(13.0f, 4.5f); path.lineTo(13.0f, 13.5f);
        path.lineTo(3.0f, 13.5f); path.closeSubPath();
        path.startNewSubPath(5.5f, 2.5f); path.lineTo(5.5f, 5.5f); path.lineTo(9.5f, 5.5f); path.lineTo(9.5f, 2.5f);
        path.startNewSubPath(5.0f, 13.5f); path.lineTo(5.0f, 9.5f); path.lineTo(11.0f, 9.5f); path.lineTo(11.0f, 13.5f);
        path.applyTransform(juce::AffineTransform::scale(box.getWidth() / 16.0f, box.getHeight() / 16.0f).translated(box.getX(), box.getY()));
        return path;
    }

    juce::Path slidersIcon(juce::Rectangle<float> box)
    {
        juce::Path path;
        path.startNewSubPath(2.5f, 4.5f); path.lineTo(13.5f, 4.5f);
        path.startNewSubPath(2.5f, 8.0f); path.lineTo(13.5f, 8.0f);
        path.startNewSubPath(2.5f, 11.5f); path.lineTo(13.5f, 11.5f);
        path.addEllipse(3.6f, 3.1f, 2.8f, 2.8f);
        path.addEllipse(9.1f, 6.6f, 2.8f, 2.8f);
        path.addEllipse(5.6f, 10.1f, 2.8f, 2.8f);
        path.applyTransform(juce::AffineTransform::scale(box.getWidth() / 16.0f, box.getHeight() / 16.0f).translated(box.getX(), box.getY()));
        return path;
    }

    void strokeIcon(juce::Graphics& g, const juce::Path& icon)
    {
        g.strokePath(icon, juce::PathStrokeType(1.75f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    /** Short enough for a pad: eight letters at most. */
    juce::String padName(int voice)
    {
        switch (voice)
        {
            case dr::kick:       return "Kick";
            case dr::rim:        return "Rim";
            case dr::snare:      return "Snare";
            case dr::clap:       return "Clap";
            case dr::closedHat:  return "Hi-Hat C";
            case dr::openHat:    return "Hi-Hat O";
            case dr::tomLow:     return "Floor";
            case dr::tomMid:     return "Tom 2";
            case dr::tomHigh:    return "Tom 1";
            case dr::crash:      return "Crash 1";
            case dr::ride:       return "Ride";
            case dr::percussion: return "Perc";
            case dr::crash2:     return "Crash 2";
            default:             return {};
        }
    }

    juce::String noteName(int note)
    {
        return juce::MidiMessage::getMidiNoteName(note, true, true, 3);
    }
}

//==============================================================================
/** A level meter on its own, painted over a flat background so the meters can
    move thirty times a second without the strip or header under them being
    drawn again each time.
*/
class DrumsMeter final : public juce::Component
{
public:
    explicit DrumsMeter(bool isVertical) : vertical(isVertical) { setOpaque(true); }

    void setBackground(juce::Colour colour)
    {
        if (colour != background)
        {
            background = colour;
            repaint();
        }
    }

    /** Falls by 1.3 of the scale a second at most, as the design's do. */
    void push(float peak)
    {
        const auto next = juce::jmax(0.0f, juce::jmax(meterLevel(peak), level - 1.3f / 30.0f));

        if (! juce::approximatelyEqual(next, level))
        {
            level = next;
            repaint();
        }
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(background);
        drawMeter(g, getLocalBounds().toFloat(), level, vertical);
    }

private:
    bool vertical;
    juce::Colour background = token::bg100;
    float level = 0.0f;
};

//==============================================================================
/** The design's three typefaces, loaded from the app itself once per panel. */
struct DrumsEditor::Style
{
    static juce::Typeface::Ptr load(const char* data, int size)
    {
        return juce::Typeface::createSystemTypefaceFor(data, static_cast<size_t>(size));
    }

    juce::Typeface::Ptr condensedMedium = load(DrumsBinaryData::BarlowCondensedMedium_ttf, DrumsBinaryData::BarlowCondensedMedium_ttfSize);
    juce::Typeface::Ptr condensedSemiBold = load(DrumsBinaryData::BarlowCondensedSemiBold_ttf, DrumsBinaryData::BarlowCondensedSemiBold_ttfSize);
    juce::Typeface::Ptr condensedBold = load(DrumsBinaryData::BarlowCondensedBold_ttf, DrumsBinaryData::BarlowCondensedBold_ttfSize);
    juce::Typeface::Ptr regular = load(DrumsBinaryData::BarlowRegular_ttf, DrumsBinaryData::BarlowRegular_ttfSize);
    juce::Typeface::Ptr medium = load(DrumsBinaryData::BarlowMedium_ttf, DrumsBinaryData::BarlowMedium_ttfSize);
    juce::Typeface::Ptr semiBold = load(DrumsBinaryData::BarlowSemiBold_ttf, DrumsBinaryData::BarlowSemiBold_ttfSize);
    juce::Typeface::Ptr mono = load(DrumsBinaryData::JetBrainsMonoMedium_ttf, DrumsBinaryData::JetBrainsMonoMedium_ttfSize);

    juce::Image kit = juce::ImageCache::getFromMemory(DrumsBinaryData::drumkit_png, DrumsBinaryData::drumkit_pngSize);

    /** `px` as CSS means it, the em; `tracking` in ems too. */
    static juce::Font font(const juce::Typeface::Ptr& face, float px, float tracking = 0.0f)
    {
        // JUCE spaces letters by a share of the line height, about 1.2 ems here.
        return juce::Font(juce::FontOptions(face).withPointHeight(px).withKerningFactor(tracking / 1.2f));
    }

    juce::Font wordmark() const     { return font(condensedBold, 26.0f, 0.14f); }
    juce::Font brandSub() const     { return font(condensedMedium, 10.0f, 0.3f); }
    juce::Font panelTitle() const   { return font(condensedSemiBold, 16.0f, 0.08f); }
    juce::Font tab() const          { return font(condensedSemiBold, 14.0f, 0.12f); }
    juce::Font channel() const      { return font(condensedSemiBold, 12.0f, 0.08f); }
    juce::Font button(float px = 12.0f) const { return font(condensedSemiBold, px, 0.08f); }
    juce::Font label() const        { return font(semiBold, 11.0f, 0.06f); }
    juce::Font body() const         { return font(regular, 13.0f); }
    juce::Font preset() const       { return font(medium, 14.0f); }
    juce::Font readout() const      { return font(mono, 11.0f); }

    /** The picture at `width` by `height` pixels, shrunk in halves first so a
        small panel still shows it smooth.
    */
    juce::Image kitAt(int width, int height)
    {
        if (width <= 0 || height <= 0)
            return {};

        if (scaledKit.getWidth() == width && scaledKit.getHeight() == height)
            return scaledKit;

        auto image = kit;

        while (image.getWidth() >= width * 2 && image.getHeight() >= height * 2)
            image = image.rescaled(image.getWidth() / 2, image.getHeight() / 2, juce::Graphics::highResamplingQuality);

        scaledKit = image.rescaled(width, height, juce::Graphics::highResamplingQuality);
        return scaledKit;
    }

private:
    juce::Image scaledKit;
};

//==============================================================================
// What the panel is made of.

const std::array<DrumsEditor::Piece, DrumsEditor::numPieces>& DrumsEditor::getPieces()
{
    // Positions are the design's hotspots on its kit picture, in percent.
    static const std::array<Piece, numPieces> pieces { {
        { "Kick",    "Kick \xc2\xb7 22\xc3\x97" "18 Teak",      { dr::kick },                    {},                        37.0f, 48.2f, 26.0f, 42.0f, true },
        { "Snare",   "Snare \xc2\xb7 14\xc3\x97" "6.5 Steel",   { dr::snare, dr::rim },          { "Center", "Sidestick" }, 20.2f, 52.5f, 17.0f, 18.5f, false },
        { "Hi-Hat",  "Hi-Hat \xc2\xb7 14\"",                    { dr::closedHat, dr::openHat },  { "Closed", "Open" },      5.5f,  42.5f, 17.0f, 10.0f, true },
        { "Tom 1",   "Tom 1 \xc2\xb7 12\xc3\x97" "8",           { dr::tomHigh },                 {},                        35.8f, 29.0f, 13.2f, 19.5f, false },
        { "Tom 2",   "Tom 2 \xc2\xb7 13\xc3\x97" "9",           { dr::tomMid },                  {},                        50.8f, 27.5f, 14.4f, 21.0f, false },
        { "Floor",   "Floor Tom \xc2\xb7 16\xc3\x97" "16",      { dr::tomLow },                  {},                        64.6f, 49.0f, 19.2f, 37.5f, false },
        { "Crash 1", "Crash 1 \xc2\xb7 16\"",                   { dr::crash },                   {},                        17.0f, 18.0f, 20.0f, 13.0f, true },
        { "Crash 2", "Crash 2 \xc2\xb7 18\"",                   { dr::crash2 },                  {},                        53.5f, 14.0f, 22.0f, 10.5f, true },
        { "Ride",    "Ride \xc2\xb7 20\"",                      { dr::ride },                    {},                        68.5f, 26.0f, 26.0f, 12.5f, true },
        { "Clap",    "Clap",                                      { dr::clap },                    {},                        0.0f,  0.0f,  0.0f,  0.0f,  false },
        { "Perc",    "Perc \xc2\xb7 Cowbell",                     { dr::percussion },              {},                        0.0f,  0.0f,  0.0f,  0.0f,  false },
    } };

    return pieces;
}

int DrumsEditor::pieceForVoice(int voice)
{
    for (int piece = 0; piece < numPieces; ++piece)
        for (auto v : getPieces()[static_cast<size_t>(piece)].voices)
            if (v == voice)
                return piece;

    return -1;
}

juce::Rectangle<float> DrumsEditor::kitImageArea(juce::Rectangle<float> stage)
{
    const auto height = juce::jmin(stage.getHeight(), stage.getWidth() * 620.0f / 1000.0f);
    return stage.withSizeKeepingCentre(height * 1000.0f / 620.0f, height);
}

juce::Rectangle<float> DrumsEditor::pieceBounds(juce::Rectangle<float> image, int piece)
{
    if (! juce::isPositiveAndBelow(piece, static_cast<int>(numPieces)))
        return {};

    const auto& p = getPieces()[static_cast<size_t>(piece)];
    return { image.getX() + image.getWidth() * p.left / 100.0f, image.getY() + image.getHeight() * p.top / 100.0f,
             image.getWidth() * p.width / 100.0f, image.getHeight() * p.height / 100.0f };
}

namespace
{
    juce::Path pieceShape(juce::Rectangle<float> bounds, bool round)
    {
        juce::Path shape;

        if (round)
            shape.addEllipse(bounds);
        else
            shape.addRoundedRectangle(bounds, juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.22f);

        return shape;
    }
}

int DrumsEditor::pieceAt(juce::Rectangle<float> image, juce::Point<float> point)
{
    // Front to back, as they are drawn: the kick in front of the toms.
    static constexpr std::array<int, 9> order { hatPiece, snarePiece, kickPiece, floorPiece, tom1Piece, tom2Piece,
                                                crash1Piece, crash2Piece, ridePiece };

    for (auto piece : order)
        if (pieceShape(pieceBounds(image, piece), getPieces()[static_cast<size_t>(piece)].round).contains(point))
            return piece;

    return -1;
}

const std::array<int, DrumsEditor::padColumns * DrumsEditor::padRows>& DrumsEditor::getPadOrder()
{
    // Cymbals along the top, toms below, the kick and snare at the bottom
    // where a thumb finds them.
    static const std::array<int, padColumns * padRows> order {
        dr::crash, dr::crash2, dr::ride, dr::openHat, dr::percussion,
        dr::tomHigh, dr::tomMid, dr::tomLow, dr::closedHat, dr::clap,
        dr::kick, dr::snare, dr::rim, -1, -1,
    };

    return order;
}

juce::Rectangle<float> DrumsEditor::padBounds(juce::Rectangle<float> area, int cell)
{
    const auto inner = area.reduced(16.0f);
    constexpr float spacing = 12.0f;
    const auto width = (inner.getWidth() - spacing * (padColumns - 1)) / padColumns;
    const auto height = (inner.getHeight() - spacing * (padRows - 1)) / padRows;
    const auto column = cell % padColumns, row = cell / padColumns;
    return { inner.getX() + static_cast<float>(column) * (width + spacing), inner.getY() + static_cast<float>(row) * (height + spacing),
             width, height };
}

int DrumsEditor::padVoiceAt(juce::Rectangle<float> area, juce::Point<float> point)
{
    for (int cell = 0; cell < padColumns * padRows; ++cell)
        if (padBounds(area, cell).contains(point))
            return getPadOrder()[static_cast<size_t>(cell)];

    return -1;
}

const std::array<float, 6>& DrumsEditor::getScaleChoices()
{
    static constexpr std::array<float, 6> choices { 0.75f, 0.8f, 0.9f, 1.0f, 1.25f, 1.5f };
    return choices;
}

float DrumsEditor::fitScale(int screenHeight)
{
    // The plugin window's title bar and its strip of controls above the panel.
    constexpr int windowChrome = 100;
    auto best = getScaleChoices().front();

    for (auto choice : getScaleChoices())
        if (choice <= 1.0f && static_cast<float>(designHeight) * choice + windowChrome <= static_cast<float>(screenHeight))
            best = choice;

    return best;
}

//==============================================================================
/** A knob as the design draws it: a bronze arc on a dark track around a cap,
    its label and its value underneath. Drag up and down, Shift for fine,
    double-click for its default, or the wheel.
*/
class DrumsEditor::Knob final : public juce::Component
{
public:
    using Format = std::function<juce::String(float)>;

    Knob(Style& styleToUse, int dialSize, juce::String labelText, bool showsValue, bool isBipolar)
        : style(styleToUse), dial(dialSize), label(std::move(labelText)), showValue(showsValue), bipolar(isBipolar)
    {
    }

    void setParameter(juce::RangedAudioParameter* parameterToUse, Format formatToUse)
    {
        parameter = parameterToUse;
        format = std::move(formatToUse);
        shown = -1.0f;
        refresh();
    }

    static int heightFor(int dialSize, bool hasLabel, bool hasValue)
    {
        return dialSize + (hasLabel ? 18 : 0) + (hasValue ? 18 : 0);
    }

    void refresh()
    {
        if (parameter != nullptr && ! juce::approximatelyEqual(normalised(), shown))
        {
            shown = normalised();
            repaint();
        }
    }

    void paint(juce::Graphics& g) override
    {
        const auto box = dialBounds();
        const auto centre = box.getCentre();
        const auto value = parameter != nullptr ? normalised() : 0.0f;
        const auto radius = box.getWidth() * 0.44f;
        const auto thickness = box.getWidth() * 0.07f;
        constexpr auto start = -juce::MathConstants<float>::pi * 0.75f;
        constexpr auto sweep = juce::MathConstants<float>::pi * 1.5f;

        juce::Path track;
        track.addCentredArc(centre.x, centre.y, radius, radius, 0.0f, start, start + sweep, true);
        const juce::PathStrokeType stroke(thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        g.setColour(token::bg300);
        g.strokePath(track, stroke);

        const auto from = bipolar ? 0.0f : start;
        const auto to = start + sweep * value;

        if (std::abs(to - from) > 0.01f)
        {
            juce::Path fill;
            fill.addCentredArc(centre.x, centre.y, radius, radius, 0.0f, juce::jmin(from, to), juce::jmax(from, to), true);
            g.setColour(token::bronze);
            g.strokePath(fill, stroke);
        }

        const auto cap = box.reduced(box.getWidth() * (dial <= token::knobSm ? 0.15f : 0.17f));
        raisedShadow(g, cap, cap.getWidth() * 0.5f);
        g.setGradientFill(juce::ColourGradient(token::bg300, cap.getX() + cap.getWidth() * 0.35f, cap.getY() + cap.getHeight() * 0.28f,
                                               token::bg000, cap.getRight(), cap.getBottom(), true));
        g.fillEllipse(cap);
        g.setColour(isMouseOverOrDragging() ? token::lineStrong : token::line);
        g.drawEllipse(cap, 1.0f);

        const auto pointer = juce::Rectangle<float>(2.0f, cap.getHeight() * 0.34f)
                                 .withCentre({ centre.x, cap.getY() + cap.getHeight() * (0.09f + 0.17f) });
        g.setColour(token::ink);
        juce::Path needle;
        needle.addRoundedRectangle(pointer, 1.0f);
        g.fillPath(needle, juce::AffineTransform::rotation(start + sweep * value, centre.x, centre.y));

        auto text = getLocalBounds().withTop(static_cast<int>(box.getBottom()) + 4);

        if (label.isNotEmpty())
        {
            g.setColour(token::inkMuted);
            g.setFont(style.label());
            g.drawText(label.toUpperCase(), text.removeFromTop(14), juce::Justification::centred, false);
            text.removeFromTop(4);
        }

        if (showValue && parameter != nullptr && format)
        {
            g.setColour(token::ink);
            g.setFont(style.readout());
            g.drawText(format(parameter->convertFrom0to1(value)), text.removeFromTop(14), juce::Justification::centred, false);
        }
    }

    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (parameter == nullptr)
            return;

        dragFrom = normalised();
        dragY = e.position.y;
        parameter->beginChangeGesture();
        dragging = true;
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (! dragging)
            return;

        const auto perPixel = e.mods.isShiftDown() ? 0.001f : 0.006f;
        parameter->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, dragFrom + (dragY - e.position.y) * perPixel));
        refresh();
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (dragging)
            parameter->endChangeGesture();

        dragging = false;
    }

    void mouseDoubleClick(const juce::MouseEvent&) override
    {
        if (parameter == nullptr)
            return;

        set(static_cast<juce::AudioProcessorParameter&>(*parameter).getDefaultValue());
    }

    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
    {
        if (parameter != nullptr && ! juce::approximatelyEqual(wheel.deltaY, 0.0f))
            set(juce::jlimit(0.0f, 1.0f, normalised() + (wheel.deltaY > 0.0f ? 0.02f : -0.02f)));
    }

private:
    float normalised() const { return static_cast<juce::AudioProcessorParameter&>(*parameter).getValue(); }

    void set(float value)
    {
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(value);
        parameter->endChangeGesture();
        refresh();
    }

    juce::Rectangle<float> dialBounds() const
    {
        return juce::Rectangle<float>(static_cast<float>(dial), static_cast<float>(dial))
            .withCentre({ getWidth() * 0.5f, dial * 0.5f });
    }

    Style& style;
    int dial;
    juce::String label;
    bool showValue, bipolar;
    juce::RangedAudioParameter* parameter = nullptr;
    Format format;
    float shown = -1.0f, dragFrom = 0.0f, dragY = 0.0f;
    bool dragging = false;
};

//==============================================================================
/** A mixer fader: the design's law, with 0 dB a little over half way and the
    last fifth of the travel for everything below -12.
*/
class DrumsEditor::Fader final : public juce::Component
{
public:
    explicit Fader(juce::RangedAudioParameter& parameterToUse) : parameter(parameterToUse) {}

    static float toNormal(float db) { return db >= -12.0f ? 0.55f + (db + 12.0f) / 18.0f * 0.45f : juce::jmax(0.0f, 0.55f * (db + 60.0f) / 48.0f); }
    static float toDb(float n) { return n >= 0.55f ? -12.0f + (n - 0.55f) / 0.45f * 18.0f : -60.0f + n / 0.55f * 48.0f; }

    void refresh()
    {
        if (! juce::approximatelyEqual(db(), shown))
        {
            shown = db();
            repaint();
        }
    }

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        const auto span = area.getHeight() - 2.0f * pad;
        const auto yFor = [&] (float d) { return pad + (1.0f - toNormal(d)) * span; };
        const auto track = juce::Rectangle<float>(4.0f, area.getHeight()).withCentre(area.getCentre());

        g.setColour(token::bg000);
        g.fillRoundedRectangle(track, 2.0f);
        wellShadow(g, track, 2.0f);
        g.setColour(token::bronzeDeep);
        g.fillRoundedRectangle(track.withTop(yFor(db())), 2.0f);
        g.setColour(token::inkFaint);
        g.fillRect(0.0f, yFor(0.0f), area.getWidth(), 1.0f);

        const auto thumb = juce::Rectangle<float>(area.getWidth(), 12.0f).withCentre({ area.getCentreX(), yFor(db()) });
        raisedShadow(g, thumb, 2.0f);
        g.setGradientFill(juce::ColourGradient::vertical(token::bg300, thumb.getY(), token::bg300, thumb.getBottom()));
        g.fillRoundedRectangle(thumb, 2.0f);
        g.setColour(token::bg000);
        g.fillRect(thumb.withSizeKeepingCentre(thumb.getWidth() - 2.0f, 1.5f));
        g.setColour(token::lineStrong);
        g.drawRoundedRectangle(thumb.reduced(0.5f), 2.0f, 1.0f);
        g.setColour(token::ink);
        g.fillRoundedRectangle(thumb.withSizeKeepingCentre(thumb.getWidth() - 6.0f, 2.0f), 1.0f);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        parameter.beginChangeGesture();
        setFrom(e.position.y);
    }

    void mouseDrag(const juce::MouseEvent& e) override { setFrom(e.position.y); }
    void mouseUp(const juce::MouseEvent&) override { parameter.endChangeGesture(); }
    void mouseDoubleClick(const juce::MouseEvent&) override { set(0.0f); }

    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
    {
        if (! juce::approximatelyEqual(wheel.deltaY, 0.0f))
            set(db() + (wheel.deltaY > 0.0f ? 0.5f : -0.5f));
    }

private:
    float db() const { return parameter.convertFrom0to1(static_cast<juce::AudioProcessorParameter&>(parameter).getValue()); }

    void setFrom(float y)
    {
        const auto span = static_cast<float>(getHeight()) - 2.0f * pad;
        const auto n = juce::jlimit(0.0f, 1.0f, 1.0f - (y - pad) / span);
        apply(toDb(n));
    }

    void set(float value)
    {
        parameter.beginChangeGesture();
        apply(value);
        parameter.endChangeGesture();
    }

    void apply(float value)
    {
        const auto range = parameter.getNormalisableRange();
        parameter.setValueNotifyingHost(parameter.convertTo0to1(juce::jlimit(range.start, range.end, value)));
        refresh();
    }

    static constexpr float pad = 6.0f;
    juce::RangedAudioParameter& parameter;
    float shown = 1000.0f;
};

//==============================================================================
/** The design's small square-cornered button: an icon, a letter, or a word. */
class DrumsEditor::IconButton final : public juce::Component, public juce::SettableTooltipClient
{
public:
    enum class Kind { previous, next, save, settings, text };

    IconButton(Style& styleToUse, Kind kindToUse, juce::String textToUse = {})
        : style(styleToUse), kind(kindToUse), text(std::move(textToUse))
    {
    }

    std::function<void()> onClick;
    std::function<bool()> isOn;
    juce::Colour onColour = token::bronze;
    float fontSize = 12.0f;

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat().reduced(0.5f);
        const auto on = isOn != nullptr && isOn();

        if (on)
        {
            g.setColour(onColour);
            g.fillRoundedRectangle(area, token::radiusSm);
        }
        else
        {
            raisedShadow(g, area, token::radiusSm);
            g.setColour(isMouseOver() ? token::bg300 : token::bg200);
            g.fillRoundedRectangle(area, token::radiusSm);
            raisedHighlight(g, area, token::radiusSm);
            g.setColour(token::lineStrong);
            g.drawRoundedRectangle(area, token::radiusSm, 1.0f);
        }

        const auto ink = on ? token::onAccent : isMouseOver() ? token::ink : token::inkMuted;
        g.setColour(ink);
        const auto icon = area.withSizeKeepingCentre(14.0f, 14.0f);

        switch (kind)
        {
            case Kind::previous: strokeIcon(g, chevron(icon, -1)); break;
            case Kind::next:     strokeIcon(g, chevron(icon, 1)); break;
            case Kind::save:     strokeIcon(g, saveIcon(icon)); break;
            case Kind::settings: strokeIcon(g, slidersIcon(icon)); break;
            case Kind::text:
                g.setFont(style.button(fontSize));
                g.drawText(text.toUpperCase(), getLocalBounds(), juce::Justification::centred, false);
                break;
        }
    }

    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (e.mouseWasClicked() && getLocalBounds().contains(e.getPosition()) && onClick)
            onClick();

        repaint();
    }

    void refresh()
    {
        const auto on = isOn != nullptr && isOn();

        if (on != shownOn)
        {
            shownOn = on;
            repaint();
        }
    }

    void setText(const juce::String& newText)
    {
        if (newText != text)
        {
            text = newText;
            repaint();
        }
    }

private:
    Style& style;
    Kind kind;
    juce::String text;
    bool shownOn = false;
};

//==============================================================================
/** The kit in use, in the design's preset box: arrows either side, the name to
    pick another or to save and delete the user's own, and a dot once a knob
    has moved.
*/
class DrumsEditor::KitBar final : public juce::Component
{
public:
    KitBar(Style& styleToUse, DrumsProcessor& drumsToUse) : style(styleToUse), drums(drumsToUse)
    {
        previous.setTooltip(TRANS("Previous kit"));
        next.setTooltip(TRANS("Next kit"));
        save.setTooltip(TRANS("Save kit as..."));
        previous.onClick = [this] { drums.stepKit(-1); refresh(); };
        next.onClick = [this] { drums.stepKit(1); refresh(); };
        save.onClick = [this] { askForName(); };

        for (auto* button : { &previous, &next, &save })
            addAndMakeVisible(*button);
    }

    void refresh()
    {
        const auto name = drums.getKitName();
        const auto modified = drums.isKitModified();

        if (name != shownName || modified != shownModified)
        {
            shownName = name;
            shownModified = modified;
            repaint();
        }
    }

    void resized() override
    {
        auto area = getLocalBounds();
        const auto button = [] (juce::Rectangle<int> r) { return r.withSizeKeepingCentre(token::controlHeight, token::controlHeight); };
        save.setBounds(button(area.removeFromRight(token::controlHeight)));
        area.removeFromRight(4);
        next.setBounds(button(area.removeFromRight(token::controlHeight)));
        area.removeFromRight(4);
        previous.setBounds(button(area.removeFromLeft(token::controlHeight)));
        area.removeFromLeft(4);
        box = area.withSizeKeepingCentre(area.getWidth(), 30);
    }

    void paint(juce::Graphics& g) override
    {
        const auto area = box.toFloat().reduced(0.5f);
        g.setColour(token::bg000);
        g.fillRoundedRectangle(area, token::radiusMd);
        wellShadow(g, area, token::radiusMd);
        g.setColour(boxHover ? token::bronze : token::lineStrong);
        g.drawRoundedRectangle(area, token::radiusMd, 1.0f);

        auto inner = box.reduced(12, 0);
        const auto current = drums.getCurrentKit();
        const auto isFactory = current >= 0 && drums.getKits()[static_cast<size_t>(current)].isFactory();
        const auto category = current < 0 ? TRANS("Custom") : isFactory ? TRANS("Factory") : TRANS("User");

        g.setColour(token::bronze);
        g.setFont(style.button(11.0f));
        const auto categoryWidth = juce::roundToInt(juce::GlyphArrangement::getStringWidth(style.button(11.0f), category.toUpperCase())) + 4;
        g.drawText(category.toUpperCase(), inner.removeFromLeft(categoryWidth), juce::Justification::centredLeft, false);
        inner.removeFromLeft(8);

        auto caret = inner.removeFromRight(14);
        g.setColour(token::inkMuted);
        strokeIcon(g, chevron(caret.toFloat().withSizeKeepingCentre(14.0f, 14.0f), 0));

        if (shownModified)
        {
            inner.removeFromRight(6);
            g.setColour(token::bronze);
            g.fillEllipse(inner.removeFromRight(7).toFloat().withSizeKeepingCentre(7.0f, 7.0f));
        }

        inner.removeFromRight(6);
        g.setColour(token::ink);
        g.setFont(style.preset());
        g.drawText(shownName.isNotEmpty() ? shownName : TRANS("(no kit)"), inner, juce::Justification::centredLeft, true);
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        const auto over = box.contains(e.getPosition());

        if (over != boxHover)
        {
            boxHover = over;
            repaint();
        }
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        boxHover = false;
        repaint();
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (e.mouseWasClicked() && box.contains(e.getPosition()))
            showMenu();
    }

private:
    void showMenu()
    {
        juce::PopupMenu menu;
        const auto& kits = drums.getKits();
        bool userHeading = false;
        menu.addSectionHeader(TRANS("Factory kits"));

        for (size_t i = 0; i < kits.size(); ++i)
        {
            if (! kits[i].isFactory() && ! userHeading)
            {
                menu.addSectionHeader(TRANS("Your kits"));
                userHeading = true;
            }

            menu.addItem(static_cast<int>(i) + 1, kits[i].name, true, static_cast<int>(i) == drums.getCurrentKit());
        }

        menu.addSeparator();
        menu.addItem(saveId, TRANS("Save kit as..."));
        const auto current = drums.getCurrentKit();
        const auto deletable = current >= 0 && ! kits[static_cast<size_t>(current)].isFactory();
        menu.addItem(deleteId, TRANS("Delete this kit"), deletable);
        menu.addSeparator();

        // Kits other programs put on the computer, a click away.
        juce::PopupMenu onComputer;
        const auto& found = foundKits();

        for (size_t i = 0; i < found.size() && i < 200; ++i)
            onComputer.addItem(foundKitId + static_cast<int>(i),
                               found[i].name + "  (" + juce::String(found[i].drums) + ")");

        if (found.empty())
            onComputer.addItem(noKitsId, TRANS("None found - how to get free kits..."));

        menu.addSubMenu(TRANS("Import a kit on this computer"), onComputer);
        menu.addItem(importFolderId, TRANS("Import kit from a folder of samples..."));
        menu.addItem(importFileId, TRANS("Import kit from SFZ / SF2..."));

        juce::Component::SafePointer<KitBar> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(box)),
                           [safe] (int chosen)
        {
            if (safe == nullptr || chosen == 0)
                return;

            if (chosen == saveId)
                safe->askForName();
            else if (chosen == importFolderId || chosen == importFileId)
            {
                if (safe->onImport)
                    safe->onImport(chosen == importFolderId);
            }
            else if (chosen == noKitsId)
            {
                tellWhereKitsAre(*safe);
            }
            else if (chosen >= foundKitId && chosen < foundKitId + static_cast<int>(foundKits().size()))
            {
                if (safe->onImportFile)
                    safe->onImportFile(foundKits()[static_cast<size_t>(chosen - foundKitId)].source);
            }
            else if (chosen == deleteId)
                safe->drums.deleteKit(safe->drums.getCurrentKit());
            else
                safe->drums.loadKit(chosen - 1);

            safe->refresh();
        });
    }

    void askForName()
    {
        if (auto* editor = findParentComponentOfClass<DrumsEditor>())
        {
            editor->askKitName();
            return;
        }

        auto* window = new juce::AlertWindow(TRANS("Save kit"), TRANS("A name for this kit:"), juce::MessageBoxIconType::NoIcon, this);
        DJRLookAndFeel::makeRounded(*window, this);
        const auto current = drums.getCurrentKit();
        const auto suggestion = current >= 0 && ! drums.getKits()[static_cast<size_t>(current)].isFactory() ? drums.getKitName()
                                                                                                          : juce::String();
        window->addTextEditor("name", suggestion);
        window->addButton(TRANS("Save"), 1, juce::KeyPress(juce::KeyPress::returnKey));
        window->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

        juce::Component::SafePointer<KitBar> safe(this);
        window->enterModalState(true, juce::ModalCallbackFunction::create([safe, window] (int result)
        {
            if (safe == nullptr || result != 1)
                return;

            if (! safe->drums.saveKit(window->getTextEditorContents("name")))
                juce::AlertWindow::showAsync(juce::MessageBoxOptions::makeOptionsOk(juce::MessageBoxIconType::WarningIcon, TRANS("Save kit"),
                    TRANS("The kit could not be saved. Use a name that none of your other kits has.")), nullptr);

            safe->refresh();
        }), true);
    }

    static constexpr int saveId = 10000;
    static constexpr int deleteId = 10001;
    static constexpr int importFolderId = 10002;
    static constexpr int importFileId = 10003;
    static constexpr int noKitsId = 10004;
    static constexpr int foundKitId = 20000;

public:
    /** Asks for a name and keeps the kit as one of the user's. */
    void saveAs() { askForName(); }
    /** Import from a folder (true) or an SFZ / SF2 file. */
    std::function<void(bool folder)> onImport;
    /** Import this one, picked from the kits on the computer. */
    std::function<void(const juce::File&)> onImportFile;

private:

    Style& style;
    DrumsProcessor& drums;
    IconButton previous { style, IconButton::Kind::previous }, next { style, IconButton::Kind::next }, save { style, IconButton::Kind::save };
    juce::Rectangle<int> box;
    juce::String shownName;
    bool shownModified = false, boxHover = false;
};

//==============================================================================
class DrumsEditor::TabButton final : public juce::Component
{
public:
    TabButton(Style& styleToUse, juce::String textToUse) : style(styleToUse), text(std::move(textToUse)) {}

    std::function<void()> onClick;
    bool selected = false;

    int getIdealWidth() const
    {
        return juce::roundToInt(juce::GlyphArrangement::getStringWidth(style.tab(), text.toUpperCase())) + 4;
    }

    void paint(juce::Graphics& g) override
    {
        g.setColour(selected || isMouseOver() ? token::ink : token::inkMuted);
        g.setFont(style.tab());
        g.drawText(text.toUpperCase(), getLocalBounds(), juce::Justification::centred, false);

        if (selected)
        {
            g.setColour(token::bronze);
            g.fillRect(getLocalBounds().removeFromBottom(2));
        }
    }

    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (e.mouseWasClicked() && onClick)
            onClick();
    }

private:
    Style& style;
    juce::String text;
};

//==============================================================================
/** The 1100 x 740 the design lays out; the editor scales it as a whole. Keeps
    what every part shares: which drums are lit, and how bright the meters are.
*/
class DrumsEditor::Content final : public juce::Component
{
public:
    Content(DrumsEditor& ownerToUse, DrumsProcessor& drumsToUse, Style& styleToUse)
        : owner(ownerToUse), drums(drumsToUse), style(styleToUse)
    {
        for (int voice = 0; voice < dr::numVoices; ++voice)
            seenHits[static_cast<size_t>(voice)] = drums.getHitCount(voice);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(token::bg000);

        // Header.
        auto header = juce::Rectangle<int>(0, 0, designWidth, headerHeight).toFloat();
        g.setColour(token::bg200);
        g.fillRect(header);
        g.setColour(token::line);
        g.fillRect(header.removeFromBottom(1.0f));

        const auto mark = juce::Rectangle<float>(16.0f, 13.0f, 30.0f, 30.0f);
        const auto centre = mark.getCentre();
        g.setColour(token::bg000);
        g.fillEllipse(mark.withSizeKeepingCentre(26.0f, 26.0f));
        g.setColour(token::bronze);
        g.drawEllipse(mark.withSizeKeepingCentre(26.0f, 26.0f), 2.0f);
        g.setColour(token::bronze.withAlpha(0.6f));
        g.drawEllipse(juce::Rectangle<float>(18.0f, 18.0f).withCentre(centre), 1.0f);
        g.setColour(token::bronze);
        g.drawEllipse(juce::Rectangle<float>(6.4f, 6.4f).withCentre(centre), 2.0f);

        g.setFont(style.wordmark());
        g.drawText("DJR", 54, 8, 120, 28, juce::Justification::centredLeft, false);
        g.setColour(token::inkMuted);
        g.setFont(style.brandSub());
        g.drawText("DRUM", 55, 35, 120, 12, juce::Justification::centredLeft, false);

        // Tabs.
        const auto tabs = juce::Rectangle<int>(0, headerHeight, designWidth, tabsHeight).toFloat();
        g.setColour(token::bg100);
        g.fillRect(tabs);
        g.setColour(token::line);
        g.fillRect(tabs.withTop(tabs.getBottom() - 1.0f));
    }

    // Hits -----------------------------------------------------------------------
    /** Picks up every strike since the last look; true when one is new. */
    bool collectHits()
    {
        bool any = false;
        const auto now = juce::Time::getMillisecondCounterHiRes();

        for (int voice = 0; voice < dr::numVoices; ++voice)
        {
            const auto count = drums.getHitCount(voice);
            auto& seen = seenHits[static_cast<size_t>(voice)];

            if (count != seen)
            {
                seen = count;
                flashUntil[static_cast<size_t>(voice)] = now + flashMs;
                any = true;
            }
        }

        return any;
    }

    bool isFlashing(int voice) const
    {
        return juce::isPositiveAndBelow(voice, static_cast<int>(dr::numVoices))
               && flashUntil[static_cast<size_t>(voice)] > juce::Time::getMillisecondCounterHiRes();
    }

    /** The voices whose flash has just started or run out, so whoever
        shows them redraws just those.
    */
    std::vector<int> flashesChanged()
    {
        std::vector<int> changed;

        for (int voice = 0; voice < dr::numVoices; ++voice)
        {
            const auto lit = isFlashing(voice);

            if (lit != wasLit[static_cast<size_t>(voice)])
            {
                wasLit[static_cast<size_t>(voice)] = lit;
                changed.push_back(voice);
            }
        }

        return changed;
    }

    DrumsEditor& owner;
    DrumsProcessor& drums;
    Style& style;

private:
    std::array<juce::uint32, dr::numVoices> seenHits {};
    std::array<double, dr::numVoices> flashUntil {};
    std::array<bool, dr::numVoices> wasLit {};
};

//==============================================================================
/** The Kit page: the design's picture of the kit on its stage, every drum and
    cymbal in it clickable.
*/
class DrumsEditor::Stage final : public juce::Component
{
public:
    explicit Stage(Content& contentToUse) : content(contentToUse) {}

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        juce::Path frame;
        frame.addRoundedRectangle(area, token::radiusMd);

        {
            juce::Graphics::ScopedSaveState saved(g);
            g.reduceClipRegion(frame);

            const auto pixels = juce::Component::getApproximateScaleFactorForComponent(this);
            g.drawImage(backgroundAt(juce::roundToInt(area.getWidth() * pixels), juce::roundToInt(area.getHeight() * pixels)), area);

            const auto image = kitImageArea(area);

            for (int piece = 0; piece < numPieces; ++piece)
                if (getPieces()[static_cast<size_t>(piece)].width > 0.0f && g.clipRegionIntersects(pieceArea(piece)))
                    paintPiece(g, image, piece);

            if (g.clipRegionIntersects(hintArea()))
            {
                g.setColour(token::inkMuted);
                g.setFont(content.style.body());
                g.drawText(content.owner.areKeysPlaying() ? TRANS(utf8("Your keys play the kit (the letter on each drum) \xc2\xb7 Shift for a soft hit"))
                                                      : TRANS(utf8("Click a drum \xc2\xb7 turn on the keyboard button above to play it with your keys")),
                           hintArea().toFloat(), juce::Justification::bottomLeft, true);
            }
        }

        g.setColour(token::line);
        g.drawRoundedRectangle(area.reduced(0.5f), token::radiusMd, 1.0f);
    }

    /** All a piece draws: its glow and the tag above it. */
    juce::Rectangle<int> pieceArea(int piece) const
    {
        const auto bounds = pieceBounds(kitImageArea(getLocalBounds().toFloat()), piece);
        return bounds.expanded(18.0f).withTop(bounds.getY() - 30.0f).getSmallestIntegerContainer()
            .withLeft(juce::roundToInt(bounds.getCentreX() - 80.0f)).withRight(juce::roundToInt(bounds.getCentreX() + 80.0f))
            .getUnion(bounds.expanded(18.0f).getSmallestIntegerContainer());
    }

    juce::Rectangle<int> hintArea() const { return getLocalBounds().reduced(16, 12).removeFromBottom(20); }

    void repaintPiece(int piece)
    {
        if (juce::isPositiveAndBelow(piece, static_cast<int>(numPieces)) && getPieces()[static_cast<size_t>(piece)].width > 0.0f)
            repaint(pieceArea(piece));
    }

    void repaintHint() { repaint(hintArea()); }

    /** The wall, the light, the floor and the kit: all that never changes,
        drawn once at the size it is shown.
    */
    juce::Image backgroundAt(int width, int height)
    {
        if (background.getWidth() == width && background.getHeight() == height)
            return background;

        background = juce::Image(juce::Image::ARGB, width, height, true);
        juce::Graphics g(background);
        const auto area = juce::Rectangle<float>(static_cast<float>(width), static_cast<float>(height));
        {
            juce::ColourGradient wall(token::bg100, 0.0f, area.getY(), token::bg100, 0.0f, area.getBottom(), false);
            wall.addColour(0.78, token::bg000);
            g.setGradientFill(wall);
            g.fillRect(area);

            // The warm light on the wall behind the kit: an ellipse 70% by 55%.
            {
                juce::Graphics::ScopedSaveState light(g);
                const juce::Point<float> centre(area.getCentreX(), area.getY() + area.getHeight() * 0.38f);
                const auto rx = area.getWidth() * 0.7f, ry = area.getHeight() * 0.55f;
                g.addTransform(juce::AffineTransform::scale(1.0f, ry / rx, centre.x, centre.y));
                juce::ColourGradient warm(token::teak, centre.x, centre.y, token::teak.withAlpha(0.0f), centre.x + rx * 0.7f, centre.y, true);
                g.setGradientFill(warm);
                g.fillEllipse(juce::Rectangle<float>(rx * 2.0f, rx * 2.0f).withCentre(centre));
            }

            // The floor.
            const auto floor = area.withTop(area.getBottom() - area.getHeight() * 0.16f);
            g.setGradientFill(juce::ColourGradient::vertical(token::bg100, floor.getY(), token::bg000, floor.getBottom()));
            g.fillRect(floor);
            g.setColour(token::line);
            g.fillRect(floor.withHeight(1.0f));

            const auto image = kitImageArea(area);
            const auto kit = content.style.kitAt(juce::roundToInt(image.getWidth()), juce::roundToInt(image.getHeight()));
            g.drawImageAt(kit, juce::roundToInt(image.getX()), juce::roundToInt(image.getY()));
        }

        return background;
    }

    void mouseMove(const juce::MouseEvent& e) override { setHover(pieceAt(kitImageArea(getLocalBounds().toFloat()), e.position)); }
    void mouseExit(const juce::MouseEvent&) override { setHover(-1); }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const auto piece = pieceAt(kitImageArea(getLocalBounds().toFloat()), e.position);

        if (piece < 0)
            return;

        content.owner.choosePiece(piece);
        content.owner.strikePiece(piece, e.mods.isShiftDown() ? 0.5f : 0.9f);
    }

private:
    void setHover(int piece)
    {
        if (piece != hover)
        {
            repaintPiece(hover);
            hover = piece;
            repaintPiece(hover);
            setMouseCursor(piece >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        }
    }

    void paintPiece(juce::Graphics& g, juce::Rectangle<float> image, int piece)
    {
        const auto& p = getPieces()[static_cast<size_t>(piece)];
        const auto bounds = pieceBounds(image, piece);
        const auto shape = pieceShape(bounds, p.round);
        const auto selected = content.owner.selectedPiece == piece;
        bool struck = false;

        for (auto voice : p.voices)
            struck = struck || content.isFlashing(voice);

        if (selected || struck)
            glow(g, shape);
        else if (hover == piece)
        {
            g.setColour(token::lineStrong);
            g.strokePath(shape, juce::PathStrokeType(2.0f));
        }

        if (selected || hover == piece)
        {
            const auto key = content.owner.keyPlaying(p.voices[static_cast<size_t>(content.owner.articulation[static_cast<size_t>(piece)])]);
            const auto text = juce::String(p.name).toUpperCase()
                            + (key != 0 ? utf8(" \xc2\xb7 ") + dr::InputMap::keyName(key) : juce::String());
            const auto font = content.style.button(11.0f);
            const auto width = juce::GlyphArrangement::getStringWidth(font, text) + 14.0f;
            const auto tag = juce::Rectangle<float>(width, 19.0f).withCentre({ bounds.getCentreX(), bounds.getY() - 4.0f - 9.5f });
            g.setColour(token::bg000);
            g.fillRoundedRectangle(tag, token::radiusSm);
            g.setColour(token::lineStrong);
            g.drawRoundedRectangle(tag.reduced(0.5f), token::radiusSm, 1.0f);
            g.setColour(token::ink);
            g.setFont(font);
            g.drawText(text, tag, juce::Justification::centred, false);
        }
    }

    Content& content;
    juce::Image background;
    int hover = -1;
};

//==============================================================================
/** The Pads page: every voice on a pad of its own, struck harder towards the
    top of it.
*/
class DrumsEditor::PadsPage final : public juce::Component
{
public:
    explicit PadsPage(Content& contentToUse) : content(contentToUse) {}

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        g.setColour(token::bg100);
        g.fillRoundedRectangle(area, token::radiusMd);
        g.setColour(token::line);
        g.drawRoundedRectangle(area.reduced(0.5f), token::radiusMd, 1.0f);

        const auto selectedVoice = content.owner.getSelectedVoice();

        for (int cell = 0; cell < padColumns * padRows; ++cell)
        {
            const auto voice = getPadOrder()[static_cast<size_t>(cell)];
            const auto pad = padBounds(area, cell);

            if (! g.clipRegionIntersects(pad.expanded(20.0f).getSmallestIntegerContainer()))
                continue;

            if (voice < 0)
            {
                g.setColour(token::bg000);
                g.fillRoundedRectangle(pad, token::radiusMd);
                wellShadow(g, pad, token::radiusMd);
                g.setColour(token::line);
                g.drawRoundedRectangle(pad.reduced(0.5f), token::radiusMd, 1.0f);
                continue;
            }

            const auto struck = content.isFlashing(voice);

            if (struck)
            {
                juce::Path shape;
                shape.addRoundedRectangle(pad, token::radiusMd);
                g.setColour(token::bronzeDeep);
                g.fillPath(shape);
                glow(g, shape);
            }
            else
            {
                raisedShadow(g, pad, token::radiusMd);
                g.setGradientFill(juce::ColourGradient::vertical(token::bg300, pad.getY(), token::bg200, pad.getBottom()));
                g.fillRoundedRectangle(pad, token::radiusMd);
                raisedHighlight(g, pad, token::radiusMd);
                g.setColour(voice == selectedVoice || hover == voice ? token::bronze : token::lineStrong);
                g.drawRoundedRectangle(pad.reduced(0.5f), token::radiusMd, voice == selectedVoice ? 2.0f : 1.0f);
            }

            const auto inner = pad.reduced(10.0f, 8.0f);

            // How hard it was last struck.
            const auto bar = juce::Rectangle<float>(inner.getX(), inner.getY() + 2.0f, 30.0f, 3.0f);
            g.setColour(token::bg000);
            g.fillRoundedRectangle(bar, 1.5f);
            g.setColour(token::bronze);
            g.fillRoundedRectangle(bar.withWidth(30.0f * content.drums.getLastHitVelocity(voice)), 1.5f);

            if (const auto key = content.owner.keyPlaying(voice); key != 0)
            {
                g.setColour(token::inkMuted);
                g.setFont(content.style.readout());
                g.drawText(dr::InputMap::keyName(key), inner.withHeight(14.0f), juce::Justification::topRight, false);
            }

            // A sample on it, or one it should have and cannot find.
            if (content.drums.hasSample(voice) || content.drums.isSampleMissing(voice))
            {
                const auto missing = content.drums.isSampleMissing(voice);
                g.setColour(missing ? token::ledRed : token::bronze);
                g.setFont(content.style.button(10.0f));
                g.drawText(missing ? TRANS("MISSING") : juce::String("SMP"), inner.withTrimmedTop(16.0f).withHeight(14.0f),
                           juce::Justification::topRight, false);
            }

            g.setColour(token::inkMuted);
            g.setFont(content.style.readout());
            g.drawText(noteName(dr::noteForVoice(voice)) + "  " + juce::String(dr::noteForVoice(voice)),
                       inner.withTop(inner.getBottom() - 32.0f).withHeight(14.0f), juce::Justification::bottomLeft, false);
            g.setColour(token::ink);
            g.setFont(content.style.channel());
            g.drawText(padName(voice).toUpperCase(), inner.withTop(inner.getBottom() - 16.0f), juce::Justification::bottomLeft, false);
        }
    }

    void mouseMove(const juce::MouseEvent& e) override { setHover(padVoiceAt(getLocalBounds().toFloat(), e.position)); }
    void mouseExit(const juce::MouseEvent&) override { setHover(-1); }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const auto area = getLocalBounds().toFloat();
        const auto voice = padVoiceAt(area, e.position);

        if (voice < 0)
            return;

        for (int cell = 0; cell < padColumns * padRows; ++cell)
        {
            if (getPadOrder()[static_cast<size_t>(cell)] != voice)
                continue;

            const auto pad = padBounds(area, cell);
            const auto height = juce::jlimit(0.0f, 1.0f, 1.0f - (e.position.y - pad.getY()) / pad.getHeight());
            content.owner.selectVoice(voice);
            content.drums.strikeFromPanel(voice, 0.35f + 0.65f * height);
        }
    }

private:
    void setHover(int voice)
    {
        if (voice != hover)
        {
            repaintVoice(hover);
            hover = voice;
            repaintVoice(hover);
            setMouseCursor(voice >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        }
    }

public:
    void repaintVoice(int voice)
    {
        if (voice < 0)
            return;

        for (int cell = 0; cell < padColumns * padRows; ++cell)
            if (getPadOrder()[static_cast<size_t>(cell)] == voice)
                repaint(padBounds(getLocalBounds().toFloat(), cell).expanded(20.0f).getSmallestIntegerContainer());
    }

private:
    Content& content;
    int hover = -1;
};

//==============================================================================
/** The Custom page: where a kit is put together from samples. On the left
    the library - the factory kits, the user's own, and the kits other
    programs installed - with importing and saving; on the right every drum
    of the kit playing now, its sample and how much of it the Mix lets through.
*/
class DrumsEditor::CustomPage final : public juce::Component, private juce::ListBoxModel
{
public:
    static constexpr int libraryWidth = 250;
    static constexpr int rowHeight = 26;

    explicit CustomPage(Content& contentToUse) : content(contentToUse)
    {
        library.setModel(this);
        library.setRowHeight(24);
        library.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        library.setColour(juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
        library.getVerticalScrollBar().setColour(juce::ScrollBar::thumbColourId, token::lineStrong);
        addAndMakeVisible(library);
        library.addMouseListener(&hoverWatch, true);

        importFolder.setTooltip(TRANS("Make the kit from a folder of samples, each matched to a drum by its name"));
        importFile.setTooltip(TRANS("Make the kit from an SFZ or SF2 file"));
        saveAs.setTooltip(TRANS("Keep the kit as it is now - samples and knobs - as one of your kits"));
        remove.setTooltip(TRANS("Move this kit of yours to the trash"));
        importFolder.onClick = [this] { content.owner.chooseKitToImport(true); };
        importFile.onClick = [this] { content.owner.chooseKitToImport(false); };
        saveAs.onClick = [this] { saveKitAs(); };
        remove.onClick = [this]
        {
            content.drums.deleteKit(content.drums.getCurrentKit());
            kitChanged();
            refresh();
        };

        for (auto* button : { &importFolder, &importFile, &saveAs, &remove })
        {
            button->fontSize = 11.0f;
            addAndMakeVisible(*button);
        }

        refresh();
    }

    /** The order the drums are listed in: as they sit in a kit, foot to cymbals. */
    static const std::array<int, dr::numVoices>& rowOrder()
    {
        static const std::array<int, dr::numVoices> order { dr::kick, dr::snare, dr::rim, dr::clap, dr::closedHat, dr::openHat,
                                                             dr::tomHigh, dr::tomMid, dr::tomLow, dr::crash, dr::crash2, dr::ride,
                                                             dr::percussion };
        return order;
    }

    juce::Rectangle<int> sampleListArea() const
    {
        return getLocalBounds().reduced(14).withTrimmedLeft(libraryWidth + 14).withTrimmedTop(26);
    }

    juce::Rectangle<int> rowBounds(int row) const
    {
        return sampleListArea().withHeight(rowHeight).translated(0, row * rowHeight);
    }

    /** The drum whose row is under `point`, or -1. */
    int voiceAt(juce::Point<int> point) const
    {
        for (int row = 0; row < dr::numVoices; ++row)
            if (rowBounds(row).contains(point))
                return rowOrder()[static_cast<size_t>(row)];

        return -1;
    }

    /** Catches up with whatever changed elsewhere: a kit loaded, saved or
        deleted, a sample, a Mix knob - repainting only what did.
    */
    void refresh()
    {
        const auto& kits = content.drums.getKits();
        juce::String libraryState;
        libraryState << static_cast<int>(kits.size()) << "|" << content.drums.getCurrentKit() << "|" << content.drums.getKitName() << "|"
                     << static_cast<int>(foundKits().size());

        for (const auto& kit : kits)
            libraryState << kit.name << ";";

        if (libraryState != shownLibrary)
        {
            shownLibrary = libraryState;
            rebuildLibrary();
        }

        const auto current = content.drums.getCurrentKit();
        remove.setEnabled(current >= 0 && ! kits[static_cast<size_t>(current)].isFactory());

        for (int row = 0; row < dr::numVoices; ++row)
        {
            const auto voice = rowOrder()[static_cast<size_t>(row)];
            juce::String state;
            state << content.drums.getSampleFile(voice).getFullPathName() << "|" << (content.drums.hasSample(voice) ? 1 : 0) << "|"
                  << content.drums.getParam(DrumsProcessor::blendParam(voice)).get() << "|"
                  << (voice == content.owner.getSelectedVoice() ? 1 : 0) << "|" << (hoverRow == row ? 1 : 0);

            if (state != shownRows[static_cast<size_t>(row)])
            {
                shownRows[static_cast<size_t>(row)] = state;
                repaint(rowBounds(row));
            }
        }

        const auto title = content.drums.getKitName();

        if (title != shownTitle)
        {
            shownTitle = title;
            repaint(sampleListArea().withY(14).withHeight(22));
        }
    }

    void resized() override
    {
        auto left = getLocalBounds().reduced(14).removeFromLeft(libraryWidth);
        left.removeFromTop(26);
        auto buttons = left.removeFromBottom(2 * token::controlHeight + 6);
        auto top = buttons.removeFromTop(token::controlHeight);
        importFolder.setBounds(top.removeFromLeft((top.getWidth() - 6) / 2));
        top.removeFromLeft(6);
        importFile.setBounds(top);
        buttons.removeFromTop(6);
        saveAs.setBounds(buttons.removeFromLeft((buttons.getWidth() - 6) / 2));
        buttons.removeFromLeft(6);
        remove.setBounds(buttons);
        left.removeFromBottom(8);
        library.setBounds(left);
    }

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        g.setColour(token::bg100);
        g.fillRoundedRectangle(area, token::radiusMd);
        g.setColour(token::line);
        g.drawRoundedRectangle(area.reduced(0.5f), token::radiusMd, 1.0f);

        // The two columns' headings, and the line between them.
        auto inner = getLocalBounds().reduced(14);
        const auto left = inner.removeFromLeft(libraryWidth);
        g.setColour(token::line);
        g.fillRect(left.getRight() + 7, inner.getY(), 1, inner.getHeight());
        inner.removeFromLeft(14);

        g.setFont(content.style.label());
        g.setColour(token::inkMuted);
        g.drawText(TRANS("Library").toUpperCase(), left.withHeight(18), juce::Justification::centredLeft, false);
        g.drawText(TRANS("Samples").toUpperCase(), inner.withHeight(18), juce::Justification::centredLeft, false);
        g.setColour(token::ink);
        g.setFont(content.style.preset());
        g.drawText(shownTitle.isNotEmpty() ? shownTitle : TRANS("(no kit)"), inner.withHeight(18).withTrimmedLeft(70).withTrimmedRight(170),
                   juce::Justification::centredLeft, true);
        g.setColour(token::inkFaint);
        g.setFont(content.style.readout());
        g.drawText(TRANS("drop audio on a drum"), inner.withHeight(18), juce::Justification::centredRight, false);

        for (int row = 0; row < dr::numVoices; ++row)
            if (g.clipRegionIntersects(rowBounds(row)))
                paintRow(g, row);
    }

    void mouseMove(const juce::MouseEvent& e) override { setHover(rowAt(e.getPosition())); }
    void mouseExit(const juce::MouseEvent&) override { setHover(-1); }

    void mouseDown(const juce::MouseEvent& e) override
    {
        dragRow = -1;
        const auto row = rowAt(e.getPosition());

        if (row < 0)
            return;

        const auto voice = rowOrder()[static_cast<size_t>(row)];
        const auto parts = rowParts(row);

        if (parts.mix.contains(e.getPosition()))
        {
            if (! content.drums.hasSample(voice))
                return;

            auto& param = content.drums.getParam(DrumsProcessor::blendParam(voice));

            if (e.getNumberOfClicks() > 1)
            {
                param.setValueNotifyingHost(0.0f);
                return;
            }

            dragRow = row;
            param.beginChangeGesture();
            setMix(row, e.getPosition().x);
            return;
        }

        if (parts.load.contains(e.getPosition()))
        {
            chooseSample(voice);
            return;
        }

        if (parts.clear.contains(e.getPosition()) && content.drums.getSampleFile(voice) != juce::File())
        {
            content.drums.clearSample(voice);
            kitChanged();
            return;
        }

        // Anywhere else on the row: that drum, picked and heard.
        content.owner.selectVoice(voice);
        content.owner.strikeVoice(voice, 0.8f);
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (dragRow >= 0)
            setMix(dragRow, e.getPosition().x);
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (dragRow >= 0)
            content.drums.getParam(DrumsProcessor::blendParam(rowOrder()[static_cast<size_t>(dragRow)])).endChangeGesture();

        dragRow = -1;
    }

private:
    /** Tells the kit bar and the drum's panel - defined once they are. */
    void kitChanged();
    void saveKitAs();

    struct RowParts { juce::Rectangle<int> name, sample, mix, load, clear; };

    RowParts rowParts(int row) const
    {
        auto r = rowBounds(row).reduced(0, 2);
        RowParts p;
        p.name = r.removeFromLeft(78);
        p.clear = r.removeFromRight(22);
        r.removeFromRight(4);
        p.load = r.removeFromRight(52);
        r.removeFromRight(8);
        p.mix = r.removeFromRight(96);
        r.removeFromRight(8);
        p.sample = r;
        return p;
    }

    int rowAt(juce::Point<int> point) const
    {
        for (int row = 0; row < dr::numVoices; ++row)
            if (rowBounds(row).contains(point))
                return row;

        return -1;
    }

    void setHover(int row)
    {
        if (row != hoverRow)
        {
            hoverRow = row;
            refresh();
        }
    }

    void setMix(int row, int x)
    {
        const auto mix = rowParts(row).mix.reduced(2, 0);
        const auto value = juce::jlimit(0.0f, 1.0f, static_cast<float>(x - mix.getX()) / static_cast<float>(juce::jmax(1, mix.getWidth())));
        content.drums.getParam(DrumsProcessor::blendParam(rowOrder()[static_cast<size_t>(row)])).setValueNotifyingHost(value);
    }

    void chooseSample(int voice)
    {
        const auto current = content.drums.getSampleFile(voice);
        const auto start = current != juce::File() && current.getParentDirectory().isDirectory() ? current.getParentDirectory() : lastSampleFolder();
        chooser = std::make_unique<juce::FileChooser>(TRANS("A sample for ") + padName(voice), start, sampleWildcard);

        juce::Component::SafePointer<CustomPage> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe, voice] (const juce::FileChooser& fc)
        {
            if (safe == nullptr || fc.getResult() == juce::File())
                return;

            lastSampleFolder() = fc.getResult().getParentDirectory();

            if (const auto error = safe->content.drums.loadSample(voice, fc.getResult()); error.isNotEmpty())
                tellCannotLoad(*safe, error);

            safe->content.owner.selectVoice(voice);
            safe->kitChanged();
        });
    }

    void paintRow(juce::Graphics& g, int row)
    {
        const auto voice = rowOrder()[static_cast<size_t>(row)];
        const auto p = rowParts(row);
        const auto bounds = rowBounds(row).toFloat();
        const auto selected = voice == content.owner.getSelectedVoice();

        if (selected || hoverRow == row)
        {
            g.setColour(selected ? token::bg300 : token::bg200);
            g.fillRoundedRectangle(bounds.reduced(0.0f, 1.0f), token::radiusSm);
        }

        if (selected)
        {
            g.setColour(token::bronze);
            g.fillRect(bounds.getX(), bounds.getY() + 4.0f, 2.0f, bounds.getHeight() - 8.0f);
        }

        g.setColour(selected ? token::bronze : token::ink);
        g.setFont(content.style.button(12.0f));
        g.drawText(padName(voice).toUpperCase(), p.name.withTrimmedLeft(8), juce::Justification::centredLeft, false);

        const auto file = content.drums.getSampleFile(voice);
        const auto missing = content.drums.isSampleMissing(voice);
        const auto has = content.drums.hasSample(voice);
        g.setFont(content.style.readout());
        g.setColour(missing ? token::ledRed : file != juce::File() ? token::ink : token::inkFaint);
        g.drawText(file == juce::File() ? TRANS("its own sound") : missing ? missingText(file) : sampleName(file),
                   p.sample, juce::Justification::centredLeft, true);

        // Mix: a bar filling with synthesis, empty for the sample alone.
        const auto value = content.drums.getParam(DrumsProcessor::blendParam(voice)).get();
        auto bar = p.mix.toFloat().withSizeKeepingCentre(static_cast<float>(p.mix.getWidth()), 16.0f);
        g.setColour(token::bg000);
        g.fillRoundedRectangle(bar, token::radiusSm);
        g.setColour(has ? token::bronzeDeep : token::line);
        g.fillRoundedRectangle(bar.withWidth(juce::jmax(0.0f, bar.getWidth() * (has ? value : 0.0f))), token::radiusSm);
        g.setColour(token::line);
        g.drawRoundedRectangle(bar.reduced(0.5f), token::radiusSm, 1.0f);
        g.setColour(has ? token::ink : token::inkFaint);
        g.drawText(has ? formatBlend(value) : juce::String(utf8("\xe2\x80\x94")), bar.toNearestInt(), juce::Justification::centred, false);

        // Load and clear, as words and a cross.
        const auto load = p.load.toFloat();
        g.setColour(token::bg200);
        g.fillRoundedRectangle(load, token::radiusSm);
        g.setColour(token::lineStrong);
        g.drawRoundedRectangle(load.reduced(0.5f), token::radiusSm, 1.0f);
        g.setColour(token::ink);
        g.setFont(content.style.button(11.0f));
        g.drawText((file != juce::File() ? TRANS("Change") : TRANS("Load")).toUpperCase(), p.load, juce::Justification::centred, false);

        if (file != juce::File())
        {
            g.setColour(hoverRow == row ? token::ink : token::inkMuted);
            const auto cross = p.clear.toFloat().withSizeKeepingCentre(8.0f, 8.0f);
            g.drawLine({ cross.getTopLeft(), cross.getBottomRight() }, 1.5f);
            g.drawLine({ cross.getTopRight(), cross.getBottomLeft() }, 1.5f);
        }
    }

    // The library ---------------------------------------------------------------
    struct Entry
    {
        enum class Kind { heading, kit, found, hint } kind;
        juce::String text, detail;
        int index = -1;
    };

    void rebuildLibrary()
    {
        entries.clear();
        const auto& kits = content.drums.getKits();
        entries.push_back({ Entry::Kind::heading, TRANS("Factory kits"), {}, -1 });

        for (size_t i = 0; i < kits.size(); ++i)
            if (kits[i].isFactory())
                entries.push_back({ Entry::Kind::kit, kits[i].name, {}, static_cast<int>(i) });

        entries.push_back({ Entry::Kind::heading, TRANS("Your kits"), {}, -1 });
        const auto before = entries.size();

        for (size_t i = 0; i < kits.size(); ++i)
            if (! kits[i].isFactory())
                entries.push_back({ Entry::Kind::kit, kits[i].name, {}, static_cast<int>(i) });

        if (entries.size() == before)
            entries.push_back({ Entry::Kind::hint, TRANS("None yet - Save as... keeps one"), {}, -1 });

        entries.push_back({ Entry::Kind::heading, TRANS("On this computer"), {}, -1 });
        const auto& found = foundKits();

        for (size_t i = 0; i < found.size(); ++i)
            entries.push_back({ Entry::Kind::found, found[i].name, juce::String(found[i].drums), static_cast<int>(i) });

        if (found.empty())
            entries.push_back({ Entry::Kind::hint, TRANS("None found - click for free kits"), {}, -2 });

        library.updateContent();
        library.repaint();
    }

    int getNumRows() override { return static_cast<int>(entries.size()); }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool) override
    {
        if (! juce::isPositiveAndBelow(row, static_cast<int>(entries.size())))
            return;

        const auto& entry = entries[static_cast<size_t>(row)];
        auto area = juce::Rectangle<int>(width, height);

        if (entry.kind == Entry::Kind::heading)
        {
            g.setColour(token::bronze);
            g.setFont(content.style.button(11.0f));
            g.drawText(entry.text.toUpperCase(), area.withTrimmedTop(6), juce::Justification::centredLeft, false);
            return;
        }

        if (entry.kind == Entry::Kind::hint)
        {
            g.setColour(token::inkFaint);
            g.setFont(content.style.readout());
            g.drawText(entry.text, area.withTrimmedLeft(10), juce::Justification::centredLeft, true);
            return;
        }

        const auto current = entry.kind == Entry::Kind::kit && entry.index == content.drums.getCurrentKit();
        const auto hovered = row == libraryHover;

        if (current || hovered)
        {
            g.setColour(current ? token::bg300 : token::bg200);
            g.fillRoundedRectangle(area.toFloat().reduced(0.0f, 1.0f), token::radiusSm);
        }

        if (current)
        {
            g.setColour(token::bronze);
            g.fillRect(0, 5, 2, height - 10);
        }

        g.setFont(content.style.body());
        g.setColour(current ? token::bronze : token::ink);
        g.drawText(entry.text, area.withTrimmedLeft(10).withTrimmedRight(36), juce::Justification::centredLeft, true);

        if (entry.detail.isNotEmpty())
        {
            g.setColour(token::inkMuted);
            g.setFont(content.style.readout());
            g.drawText(entry.detail + "/13", area.withTrimmedRight(4), juce::Justification::centredRight, false);
        }
    }

    void listBoxItemClicked(int row, const juce::MouseEvent&) override
    {
        if (! juce::isPositiveAndBelow(row, static_cast<int>(entries.size())))
            return;

        const auto entry = entries[static_cast<size_t>(row)];

        if (entry.kind == Entry::Kind::kit)
        {
            content.drums.loadKit(entry.index);
            kitChanged();
        }
        else if (entry.kind == Entry::Kind::found && entry.index < static_cast<int>(foundKits().size()))
        {
            content.owner.dropFile(foundKits()[static_cast<size_t>(entry.index)].source, {});
        }
        else if (entry.kind == Entry::Kind::hint && entry.index == -2)
        {
            tellWhereKitsAre(*this);
        }

        refresh();
    }

    void listBoxItemDoubleClicked(int, const juce::MouseEvent&) override {}

    juce::String getTooltipForRow(int row) override
    {
        if (! juce::isPositiveAndBelow(row, static_cast<int>(entries.size())))
            return {};

        const auto& entry = entries[static_cast<size_t>(row)];

        if (entry.kind == Entry::Kind::found && entry.index < static_cast<int>(foundKits().size()))
            return foundKits()[static_cast<size_t>(entry.index)].source.getFullPathName() + "\n"
                 + entry.detail + TRANS(" of 13 drums get a sample from it; the rest keep their own sound.");

        return {};
    }

    /** Tracks the pointer over the library, for its hover. */
    struct HoverWatch final : public juce::MouseListener
    {
        explicit HoverWatch(CustomPage& pageToUse) : page(pageToUse) {}
        void mouseMove(const juce::MouseEvent& e) override { set(page.library.getRowContainingPosition(e.getEventRelativeTo(&page.library).x,
                                                                                                          e.getEventRelativeTo(&page.library).y)); }
        void mouseExit(const juce::MouseEvent&) override { set(-1); }
        void set(int row)
        {
            if (row != page.libraryHover)
            {
                page.libraryHover = row;
                page.library.repaint();
            }
        }
        CustomPage& page;
    };

    Content& content;
    juce::ListBox library;
    std::vector<Entry> entries;
    IconButton importFolder { content.style, IconButton::Kind::text, "Folder..." };
    IconButton importFile { content.style, IconButton::Kind::text, "SFZ / SF2..." };
    IconButton saveAs { content.style, IconButton::Kind::text, "Save as..." };
    IconButton remove { content.style, IconButton::Kind::text, "Delete" };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String shownLibrary, shownTitle;
    std::array<juce::String, dr::numVoices> shownRows;
    int hoverRow = -1, dragRow = -1, libraryHover = -1;
    HoverWatch hoverWatch { *this };

public:
    ~CustomPage() override { library.removeMouseListener(&hoverWatch); }
};


//==============================================================================
/** The drum picked: its name, its articulations, its knobs, and how hard it
    was last played.
*/
class DrumsEditor::InstrumentPanel final : public juce::Component
{
public:
    explicit InstrumentPanel(Content& contentToUse) : content(contentToUse)
    {
        const std::array<std::pair<const char*, bool>, 6> layout { {
            { "Volume", false }, { "Pan", true }, { "Tune", true }, { "Decay", false }, { "Tone", false }, { "Mix", false },
        } };

        for (const auto& [label, bipolar] : layout)
        {
            auto knob = std::make_unique<Knob>(content.style, token::knobMd, label, true, bipolar);
            addAndMakeVisible(*knob);
            knobs.push_back(std::move(knob));
        }

        // The key and the pad that play the drum shown.
        keyButton.onColour = padButton.onColour = token::bronzeDeep;
        keyButton.fontSize = padButton.fontSize = 11.0f;
        keyButton.isOn = [this] { return content.owner.getKeyListenVoice() >= 0; };
        padButton.isOn = [this] { return dr::InputMap::shared().getLearningVoice() >= 0; };
        keyButton.onClick = [this]
        {
            content.owner.listenForKey(content.owner.getKeyListenVoice() >= 0 ? -1 : shownVoice);
        };
        padButton.onClick = [this]
        {
            auto& map = dr::InputMap::shared();

            if (map.getLearningVoice() >= 0)
                map.stopLearning();
            else
            {
                content.owner.listenForKey(-1);
                map.startLearning(shownVoice);
            }

            update();
        };
        keyButton.setTooltip(TRANS("Give this drum a key of your own"));
        padButton.setTooltip(TRANS("Then strike a pad on your controller: it plays this drum"));
        addAndMakeVisible(keyButton);
        addAndMakeVisible(padButton);

        // The drum's sample, beside the Mix knob that weighs it against the synthesis.
        loadButton.fontSize = clearButton.fontSize = 11.0f;
        loadButton.setTooltip(TRANS("Pick an audio file for this drum - or drop one onto it"));
        clearButton.setTooltip(TRANS("Take the sample off: the drum plays its own sound again"));
        loadButton.onClick = [this] { chooseSample(); };
        clearButton.onClick = [this] { content.drums.clearSample(shownVoice); update(); };
        addAndMakeVisible(loadButton);
        addAndMakeVisible(clearButton);
    }

    void chooseSample()
    {
        const auto voice = shownVoice;
        const auto current = content.drums.getSampleFile(voice);
        const auto start = current != juce::File() && current.getParentDirectory().isDirectory() ? current.getParentDirectory() : lastSampleFolder();
        chooser = std::make_unique<juce::FileChooser>(TRANS("A sample for ") + getPieces()[static_cast<size_t>(shownPiece)].name, start, sampleWildcard);

        juce::Component::SafePointer<InstrumentPanel> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe, voice] (const juce::FileChooser& fc)
        {
            if (safe == nullptr || fc.getResult() == juce::File())
                return;

            lastSampleFolder() = fc.getResult().getParentDirectory();

            if (const auto error = safe->content.drums.loadSample(voice, fc.getResult()); error.isNotEmpty())
                tellCannotLoad(*safe, error);

            safe->update();
        });
    }

    /** What the KEY and PAD boxes show: right-click or click either for more. */
    juce::Rectangle<int> keyValueArea() const { auto row = assignRow(); return row.withLeft(row.getX() + 30).withWidth(34); }
    juce::Rectangle<int> padValueArea() const { auto row = assignRow(); return row.withLeft(row.getX() + padGroupX + 30).withWidth(80); }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (! e.mouseWasClicked())
            return;

        const auto onKey = keyValueArea().contains(e.getPosition());
        const auto onPad = padValueArea().contains(e.getPosition());

        if (! onKey && ! onPad)
            return;

        auto& map = dr::InputMap::shared();
        juce::PopupMenu menu;
        menu.addItem(1, TRANS("Clear this drum's key"), map.getKey(shownVoice) != dr::InputMap::noKey);
        menu.addItem(2, TRANS("Clear this drum's pad"), map.getPad(shownVoice) != dr::InputMap::noPad);
        menu.addSeparator();
        menu.addItem(3, TRANS("Reset every key and pad"), ! map.isDefault());

        juce::Component::SafePointer<InstrumentPanel> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(onKey ? keyValueArea() : padValueArea())),
                           [safe] (int chosen)
        {
            if (safe == nullptr)
                return;

            auto& m = dr::InputMap::shared();

            if (chosen == 1)
                m.setKey(safe->shownVoice, dr::InputMap::noKey);
            else if (chosen == 2)
                m.setPad(safe->shownVoice, dr::InputMap::noPad);
            else if (chosen == 3)
                m.resetToDefaults();
        });
    }

    void update()
    {
        const auto piece = content.owner.selectedPiece;
        const auto& p = getPieces()[static_cast<size_t>(piece)];
        const auto voice = content.owner.getSelectedVoice();

        if (piece != shownPiece)
        {
            shownPiece = piece;
            segments.clear();

            if (p.articulations.size() > 1)
            {
                for (size_t i = 0; i < p.articulations.size(); ++i)
                {
                    auto segment = std::make_unique<IconButton>(content.style, IconButton::Kind::text, p.articulations[i]);
                    segment->onColour = token::bronzeDeep;
                    segment->isOn = [this, i] { return content.owner.articulation[static_cast<size_t>(shownPiece)] == static_cast<int>(i); };
                    segment->onClick = [this, i] { content.owner.setArticulation(shownPiece, static_cast<int>(i)); };
                    addAndMakeVisible(*segment);
                    segments.push_back(std::move(segment));
                }
            }

            resized();
            repaint();
        }

        if (voice != shownVoice)
        {
            shownVoice = voice;
            using P = DrumsProcessor;
            const auto param = [this] (int field) { return &content.drums.getParam(P::paramIndex(shownVoice, field)); };
            knobs[0]->setParameter(param(P::level), [] (float v) { return formatDb(v, -40.0f); });
            knobs[1]->setParameter(param(P::pan), formatPan);
            knobs[2]->setParameter(param(P::tune), formatSemitones);
            knobs[3]->setParameter(param(P::decay), formatPercent);
            knobs[4]->setParameter(param(P::tone), formatPercent);
            knobs[5]->setParameter(&content.drums.getParam(P::blendParam(shownVoice)), formatBlend);
            repaint();
        }

        // The sample box, and the Mix knob only where there is a sample to mix.
        const auto file = content.drums.getSampleFile(voice);
        const auto sampleState = juce::String(voice) + "|" + file.getFullPathName() + "|" + juce::String(content.drums.hasSample(voice) ? 1 : 0);

        if (sampleState != shownSample)
        {
            shownSample = sampleState;
            const auto has = content.drums.hasSample(voice);
            knobs[5]->setEnabled(has);
            knobs[5]->setAlpha(has ? 1.0f : 0.35f);
            clearButton.setVisible(file != juce::File());
            loadButton.setText(file != juce::File() ? TRANS("Change") : TRANS("Load"));
            repaint(sampleArea());
        }

        for (auto& knob : knobs)
            knob->refresh();

        for (auto& segment : segments)
            segment->refresh();

        // The key and pad row, and the hint under it, which says what to do
        // while a key or pad is awaited.
        const auto& map = dr::InputMap::shared();
        const auto listening = content.owner.getKeyListenVoice();
        const auto assignState = juce::String(content.owner.keyPlaying(voice)) + "/" + juce::String(map.getPad(voice))
                               + "/" + juce::String(listening) + "/" + juce::String(map.getLearningVoice());

        if (assignState != shownAssign)
        {
            shownAssign = assignState;
            keyButton.setText(listening >= 0 ? TRANS("Cancel") : TRANS("Set"));
            padButton.setText(map.getLearningVoice() >= 0 ? TRANS("Cancel") : TRANS("Learn"));
            keyButton.refresh();
            padButton.refresh();
            repaint(assignRow().getUnion(hintArea()));
        }

        // The velocity row: lit as hard as the pad was last struck.
        const auto velocity = content.drums.getLastHitVelocity(voice);
        const auto flashing = content.isFlashing(voice);

        if (! juce::approximatelyEqual(velocity, shownVelocity) || flashing != shownFlash)
        {
            shownVelocity = velocity;
            shownFlash = flashing;
            repaint(velocityArea());
        }
    }

    void resized() override
    {
        auto body = getLocalBounds().withTrimmedTop(headHeight).reduced(16);
        auto segmentRow = body.removeFromTop(token::controlHeight);

        if (! segments.empty())
        {
            const auto width = 92;

            for (auto& segment : segments)
                segment->setBounds(segmentRow.removeFromLeft(width));
        }

        body.removeFromTop(16);
        const auto knobHeight = Knob::heightFor(token::knobMd, true, true);
        const auto column = body.getWidth() / 4;

        for (size_t i = 0; i < knobs.size(); ++i)
        {
            const auto row = static_cast<int>(i) / 4, col = static_cast<int>(i) % 4;
            knobs[i]->setBounds(body.getX() + col * column, body.getY() + row * (knobHeight + 12), column, knobHeight);
        }

        auto buttons = sampleArea().removeFromBottom(24);
        clearButton.setBounds(buttons.removeFromRight(56));
        buttons.removeFromRight(6);
        loadButton.setBounds(buttons);

        const auto row = assignRow();
        keyButton.setBounds(row.withLeft(row.getX() + 30 + 34 + 4).withWidth(56));
        padButton.setBounds(row.withLeft(row.getX() + padGroupX + 30 + 80 + 4).withRight(row.getRight()));
    }

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        g.setColour(token::bg100);
        g.fillRoundedRectangle(area, token::radiusMd);
        g.setColour(token::line);
        g.drawRoundedRectangle(area.reduced(0.5f), token::radiusMd, 1.0f);
        g.fillRect(0.0f, static_cast<float>(headHeight), area.getWidth(), 1.0f);

        const auto& p = getPieces()[static_cast<size_t>(shownPiece)];
        auto head = getLocalBounds().removeFromTop(headHeight).reduced(16, 0);

        // Only what the repaint reaches: the velocity row lights on every hit.
        if (g.clipRegionIntersects(head))
        {
            const auto note = dr::noteForVoice(shownVoice);
            g.setColour(token::inkMuted);
            g.setFont(content.style.readout());
            g.drawText("NOTE " + juce::String(note) + "  " + noteName(note), head, juce::Justification::centredRight, false);
            g.setColour(token::ink);
            g.setFont(content.style.panelTitle());
            g.drawText(utf8(p.title).toUpperCase(), head, juce::Justification::centredLeft, true);
        }

        if (segments.empty() && g.clipRegionIntersects(getLocalBounds().withTrimmedTop(headHeight).reduced(16).removeFromTop(token::controlHeight)))
        {
            g.setColour(token::inkMuted);
            g.setFont(content.style.body());
            g.drawText(TRANS("One articulation"), getLocalBounds().withTrimmedTop(headHeight).reduced(16).removeFromTop(token::controlHeight),
                       juce::Justification::centredLeft, false);
        }

        // Velocity: sixteen steps, lit up to the last hit, its top one bright as it lands.
        auto rows = velocityArea();
        auto top = rows.removeFromTop(14);
        g.setColour(token::inkMuted);
        g.setFont(content.style.label());
        g.drawText(TRANS("Last velocity").toUpperCase(), top, juce::Justification::centredLeft, false);
        g.setFont(content.style.readout());
        g.drawText(juce::String(juce::roundToInt(shownVelocity * 127.0f)) + " / 127", top, juce::Justification::centredRight, false);
        rows.removeFromTop(6);

        const auto cells = rows.removeFromTop(22).toFloat();
        const auto width = (cells.getWidth() - 2.0f * 15.0f) / 16.0f;
        const auto lit = shownVelocity > 0.0f ? juce::jlimit(1, 16, static_cast<int>(std::ceil(shownVelocity * 16.0f))) : 0;

        for (int i = 0; i < 16; ++i)
        {
            const auto cell = juce::Rectangle<float>(cells.getX() + static_cast<float>(i) * (width + 2.0f), cells.getY(), width, cells.getHeight());
            g.setColour(i + 1 == lit && shownFlash ? token::bronze : i < lit ? token::bronzeDeep : token::bg300);
            g.fillRoundedRectangle(cell, 1.0f);
        }

        if (const auto box = sampleArea(); g.clipRegionIntersects(box))
        {
            auto text = box.withTrimmedBottom(30);
            g.setColour(token::inkMuted);
            g.setFont(content.style.label());
            g.drawText(TRANS("Sample").toUpperCase(), text.removeFromTop(14), juce::Justification::centredLeft, false);

            const auto file = content.drums.getSampleFile(shownVoice);
            const auto missing = content.drums.isSampleMissing(shownVoice);
            auto well = text.reduced(0, 4).toFloat();
            g.setColour(token::bg000);
            g.fillRoundedRectangle(well, token::radiusSm);
            g.setColour(missing ? token::ledRed : file != juce::File() ? token::bronzeDeep : token::line);
            g.drawRoundedRectangle(well.reduced(0.5f), token::radiusSm, 1.0f);

            g.setFont(content.style.readout());
            g.setColour(missing ? token::ledRed : file != juce::File() ? token::ink : token::inkMuted);
            const auto name = file == juce::File() ? TRANS("None - its own sound")
                            : missing ? missingText(file)
                            : sampleName(file);
            g.drawFittedText(name, well.reduced(6.0f, 2.0f).toNearestInt(), juce::Justification::centredLeft, 2, 0.9f);
        }

        if (const auto row = assignRow(); g.clipRegionIntersects(row))
        {
            const auto& map = dr::InputMap::shared();
            const auto drawBox = [&] (const char* label, juce::Rectangle<int> labelArea, juce::Rectangle<int> box, const juce::String& value, bool waiting)
            {
                g.setColour(token::inkMuted);
                g.setFont(content.style.label());
                g.drawText(label, labelArea, juce::Justification::centredLeft, false);
                g.setColour(token::bg000);
                g.fillRoundedRectangle(box.toFloat(), token::radiusSm);
                g.setColour(waiting ? token::bronze : token::line);
                g.drawRoundedRectangle(box.toFloat().reduced(0.5f), token::radiusSm, 1.0f);
                g.setColour(waiting ? token::bronze : token::ink);
                g.setFont(content.style.readout());
                g.drawText(value, box.reduced(4, 0), juce::Justification::centred, true);
            };

            const auto keyWaiting = content.owner.getKeyListenVoice() >= 0;
            const auto padWaiting = map.getLearningVoice() >= 0;
            const auto key = content.owner.keyPlaying(shownVoice);
            drawBox("KEY", row.withWidth(30), keyValueArea(), keyWaiting ? juce::String("?") : dr::InputMap::keyName(key), keyWaiting);
            drawBox("PAD", row.withLeft(row.getX() + padGroupX).withWidth(30), padValueArea(),
                    padWaiting ? juce::String("?") : dr::InputMap::padName(map.getPad(shownVoice)), padWaiting);
        }

        if (const auto hint = hintArea(); g.clipRegionIntersects(hint))
        {
            const auto& map = dr::InputMap::shared();
            const auto name = juce::String(getPieces()[static_cast<size_t>(shownPiece)].name);
            g.setColour(content.owner.getKeyListenVoice() >= 0 || map.getLearningVoice() >= 0 ? token::bronze : token::inkMuted);
            g.setFont(content.style.body());
            g.drawText(content.owner.getKeyListenVoice() >= 0
                           ? TRANS(utf8("Press a key for ")) + name + TRANS(utf8(" \xc2\xb7 Backspace clears \xc2\xb7 Esc cancels"))
                           : map.getLearningVoice() >= 0
                               ? TRANS(utf8("Strike a pad on your controller for ")) + name
                               : TRANS(utf8("Double-click to reset \xc2\xb7 Shift-drag for fine steps")),
                       hint, juce::Justification::bottomLeft, true);
        }
    }

private:
    static constexpr int headHeight = 44;

    juce::Rectangle<int> velocityArea() const
    {
        const auto knobsBottom = headHeight + 16 + token::controlHeight + 16 + 2 * Knob::heightFor(token::knobMd, true, true) + 12;
        return { 16, knobsBottom + 16, getWidth() - 32, 42 };
    }

    static constexpr int padGroupX = 136;

    /** Where the knobs' second row leaves room: beside Tone and Mix. */
    juce::Rectangle<int> sampleArea() const
    {
        auto body = getLocalBounds().withTrimmedTop(headHeight).reduced(16);
        body.removeFromTop(token::controlHeight + 16);
        const auto knobHeight = Knob::heightFor(token::knobMd, true, true);
        const auto column = body.getWidth() / 4;
        return { body.getX() + 2 * column + 4, body.getY() + knobHeight + 12, body.getRight() - (body.getX() + 2 * column + 4), knobHeight };
    }
    juce::Rectangle<int> assignRow() const { return { 16, velocityArea().getBottom() + 10, getWidth() - 32, 24 }; }
    juce::Rectangle<int> hintArea() const { return getLocalBounds().reduced(16).removeFromBottom(18); }

    Content& content;
    IconButton loadButton { content.style, IconButton::Kind::text, "Load" };
    IconButton clearButton { content.style, IconButton::Kind::text, "Clear" };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String shownSample;
    IconButton keyButton { content.style, IconButton::Kind::text, "Set" };
    IconButton padButton { content.style, IconButton::Kind::text, "Learn" };
    juce::String shownAssign;
    std::vector<std::unique_ptr<Knob>> knobs;
    std::vector<std::unique_ptr<IconButton>> segments;
    int shownPiece = -1, shownVoice = -1;
    float shownVelocity = -1.0f;
    bool shownFlash = false;
};

//==============================================================================
/** One strip of the mixer: name, pan, mute and solo, fader and meter, level.
    The master's has no pan or solo.
*/
class DrumsEditor::MixerStrip final : public juce::Component
{
public:
    MixerStrip(Content& contentToUse, int channelToShow)
        : content(contentToUse), channel(channelToShow),
          fader(content.drums.getParam(isMaster() ? DrumsProcessor::masterParam : DrumsProcessor::mixParam(channel, DrumsProcessor::mixLevel)))
    {
        using P = DrumsProcessor;
        addAndMakeVisible(fader);
        addAndMakeVisible(meter);

        const auto toggle = [this] (int index)
        {
            auto& parameter = content.drums.getParam(index);
            parameter.beginChangeGesture();
            parameter.setValueNotifyingHost(parameter.get() >= 0.5f ? 0.0f : 1.0f);
            parameter.endChangeGesture();
        };

        const auto muteIndex = isMaster() ? P::masterMuteParam : P::mixParam(channel, P::mixMute);
        mute.onColour = token::mute;
        mute.fontSize = 11.0f;
        mute.isOn = [this, muteIndex] { return content.drums.getParam(muteIndex).get() >= 0.5f; };
        mute.onClick = [toggle, muteIndex] { toggle(muteIndex); };
        mute.setTooltip(TRANS("Mute"));
        addAndMakeVisible(mute);

        if (! isMaster())
        {
            const auto soloIndex = P::mixParam(channel, P::mixSolo);
            solo.onColour = token::solo;
            solo.fontSize = 11.0f;
            solo.isOn = [this, soloIndex] { return content.drums.getParam(soloIndex).get() >= 0.5f; };
            solo.onClick = [toggle, soloIndex] { toggle(soloIndex); };
            solo.setTooltip(TRANS("Solo"));
            addAndMakeVisible(solo);

            pan.setParameter(&content.drums.getParam(P::mixParam(channel, P::mixPan)), formatPan);
            addAndMakeVisible(pan);
        }
    }

    bool isMaster() const noexcept { return channel < 0; }

    void update(float peak, bool isCurrent)
    {
        fader.refresh();
        pan.refresh();
        mute.refresh();
        solo.refresh();
        meter.push(peak);
        const auto db = content.drums.getParam(faderIndex()).get();

        if (isCurrent != current || ! juce::approximatelyEqual(db, shownDb))
        {
            current = isCurrent;
            shownDb = db;
            meter.setBackground(current ? token::bg200 : token::bg100);
            repaint();
        }
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(4, 6);
        area.removeFromTop(20 + 6);
        pan.setBounds(area.removeFromTop(token::knobSm).withSizeKeepingCentre(token::knobSm + 8, token::knobSm));
        area.removeFromTop(6);
        auto buttons = area.removeFromTop(20);

        if (isMaster())
        {
            mute.setBounds(buttons.withSizeKeepingCentre(26, 20));
        }
        else
        {
            buttons = buttons.withSizeKeepingCentre(26 * 2 + 4, 20);
            mute.setBounds(buttons.removeFromLeft(26));
            solo.setBounds(buttons.removeFromRight(26));
        }

        area.removeFromTop(6);
        area.removeFromBottom(14 + 6);
        const auto body = area.withSizeKeepingCentre(22 + 8 + 6, juce::jmin(area.getHeight(), 92));
        fader.setBounds(body.withWidth(22));
        meter.setBounds(body.withLeft(body.getRight() - 6));
    }

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(current ? token::bg200 : token::bg100);
        g.fillRoundedRectangle(area, token::radiusMd);
        g.setColour(current || isMaster() ? token::lineStrong : token::line);
        g.drawRoundedRectangle(area, token::radiusMd, 1.0f);

        auto name = getLocalBounds().reduced(4, 6).removeFromTop(20);
        g.setColour(current ? token::bronze : token::line);
        g.fillRect(name.removeFromBottom(2));
        g.setColour(current ? token::bronze : token::ink);
        g.setFont(content.style.channel());
        g.drawText(juce::String(isMaster() ? "Master" : dr::channelName(channel)).toUpperCase(), name, juce::Justification::centredTop, true);

        auto value = getLocalBounds().reduced(4, 6).removeFromBottom(14);
        const auto text = shownDb <= -59.95f ? juce::String("-inf") : (shownDb > 0.05f ? "+" : "") + juce::String(shownDb, 1);
        const auto font = content.style.readout();
        const auto numberWidth = juce::GlyphArrangement::getStringWidth(font, text);
        const auto unitWidth = juce::GlyphArrangement::getStringWidth(font, " dB");
        const auto left = value.getCentreX() - juce::roundToInt((numberWidth + unitWidth) * 0.5f);
        g.setFont(font);
        g.setColour(token::ink);
        g.drawText(text, left, value.getY(), juce::roundToInt(numberWidth) + 1, value.getHeight(), juce::Justification::centredLeft, false);
        g.setColour(token::inkMuted);
        g.drawText(" dB", left + juce::roundToInt(numberWidth), value.getY(), juce::roundToInt(unitWidth) + 2, value.getHeight(),
                   juce::Justification::centredLeft, false);
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        // Clicking a channel's name picks its drum.
        if (! isMaster() && e.mouseWasClicked() && e.y < 30)
            for (int voice = 0; voice < dr::numVoices; ++voice)
                if (dr::channelForVoice(voice) == channel)
                {
                    content.owner.selectVoice(voice);
                    break;
                }
    }

private:
    int faderIndex() const { return isMaster() ? DrumsProcessor::masterParam : DrumsProcessor::mixParam(channel, DrumsProcessor::mixLevel); }

    Content& content;
    int channel;
    Fader fader;
    Knob pan { content.style, token::knobSm, {}, false, true };
    IconButton mute { content.style, IconButton::Kind::text, "M" }, solo { content.style, IconButton::Kind::text, "S" };
    DrumsMeter meter { true };
    float shownDb = 1000.0f;
    bool current = false;
};

//==============================================================================
/** The header's right side: the output's two meters with its peak, and how
    many hits ring and whether the keys play.
*/
class DrumsEditor::Readouts final : public juce::Component
{
public:
    explicit Readouts(Content& contentToUse) : content(contentToUse)
    {
        for (auto* meter : { &left, &right })
        {
            meter->setBackground(token::bg200);
            addAndMakeVisible(*meter);
        }
    }

    void update(float leftPeak, float rightPeak)
    {
        left.push(leftPeak);
        right.push(rightPeak);
        latest = juce::jmax(leftPeak, rightPeak);

        // The peak readout holds the loudest of the last second and a half.
        const auto now = juce::Time::getMillisecondCounterHiRes();

        if (latest > heldPeak || now > heldUntil)
        {
            heldPeak = latest;
            heldUntil = now + 1500.0;
        }

        const auto voices = content.drums.getNumActiveVoices();
        const auto keys = content.owner.areKeysPlaying();
        const auto peakText = heldPeak > 1.0e-6f ? juce::Decibels::gainToDecibels(heldPeak) : -1000.0f;

        if (voices != shownVoices || keys != shownKeys || std::abs(peakText - shownPeakDb) >= 0.05f)
        {
            shownVoices = voices;
            shownKeys = keys;
            shownPeakDb = peakText;
            repaint();
        }
    }

    /** The output's peak as last read, for the master strip's meter. */
    float lastPeak() const noexcept { return latest; }

    void resized() override
    {
        auto out = getLocalBounds().removeFromLeft(120).withSizeKeepingCentre(120, 14 + 3 + 6 + 3 + 6);
        out.removeFromTop(14 + 3);
        left.setBounds(out.removeFromTop(6));
        out.removeFromTop(3);
        right.setBounds(out.removeFromTop(6));
    }

    void paint(juce::Graphics& g) override
    {
        auto area = getLocalBounds();
        const auto row = area.removeFromLeft(120).withSizeKeepingCentre(120, 14 + 3 + 6 + 3 + 6).removeFromTop(14);
        g.setFont(content.style.readout());
        g.setColour(token::inkMuted);
        g.drawText("OUT", row, juce::Justification::centredLeft, false);
        g.setColour(shownPeakDb > 0.0f ? token::ledRed : token::ink);
        g.drawText(shownPeakDb < -99.0f ? juce::String("-inf") : (shownPeakDb > 0.05f ? "+" : "") + juce::String(shownPeakDb, 1) + " dB",
                   row, juce::Justification::centredRight, false);

        area.removeFromLeft(16);
        auto lines = area.withSizeKeepingCentre(area.getWidth(), 30);
        const auto top = lines.removeFromTop(15);
        g.setColour(token::inkMuted);
        g.drawText("VOICES", top, juce::Justification::centredLeft, false);
        g.setColour(token::ink);
        g.drawText(juce::String(shownVoices), top, juce::Justification::centredRight, false);
        g.setColour(token::inkMuted);
        g.drawText("KEYS", lines, juce::Justification::centredLeft, false);
        g.setColour(shownKeys ? token::bronze : token::ink);
        g.drawText(shownKeys ? "ON" : "OFF", lines, juce::Justification::centredRight, false);
    }

private:
    Content& content;
    DrumsMeter left { false }, right { false };
    float latest = 0.0f, heldPeak = 0.0f, shownPeakDb = 1000.0f;
    double heldUntil = 0.0;
    int shownVoices = -1;
    bool shownKeys = false;
};

//==============================================================================
/** The editor's parts, kept where the timer reaches them. All are children of
    the content.
*/
//==============================================================================
/** The Demo tab: ready-made grooves to hear on the kit as it is now, and to
    take into a pattern - by dragging one onto the piano roll, or with "Use in
    pattern" for the pattern of this kit's own track.
*/
class DrumsEditor::DemoPage final : public juce::Component,
                                    public juce::DragAndDropContainer,
                                    private juce::ListBoxModel
{
public:
    static constexpr int libraryWidth = 230;
    static constexpr int labelWidth = 76;

    explicit DemoPage(Content& contentToUse) : content(contentToUse)
    {
        for (const auto& style : dr::grooveStyles())
        {
            rows.push_back({ -1, style });

            for (int i = 0; i < static_cast<int>(dr::grooves().size()); ++i)
                if (dr::grooves()[static_cast<size_t>(i)].style == style)
                    rows.push_back({ i, {} });
        }

        list.setModel(this);
        list.setRowHeight(22);
        list.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        list.setColour(juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
        list.getVerticalScrollBar().setColour(juce::ScrollBar::thumbColourId, token::lineStrong);
        addAndMakeVisible(list);

        play.isOn = [this] { return content.drums.getPreviewingGroove().isNotEmpty(); };
        play.onClick = [this] { togglePreview(); };
        play.setTooltip(TRANS("Hear the groove on this kit, at the song's tempo, over and over"));
        use.onClick = [this] { useInPattern(); };
        use.setTooltip(TRANS("Put the groove into the pattern of this kit's track, in place of what is there"));

        for (auto* button : { &play, &use })
        {
            button->fontSize = 11.0f;
            addAndMakeVisible(*button);
        }

        choose(0);
    }

    ~DemoPage() override
    {
        content.drums.stopGroovePreview();
    }

    const dr::Groove& groove() const { return dr::grooves()[static_cast<size_t>(selected)]; }
    int getSelected() const noexcept { return selected; }

    void choose(int grooveIndex)
    {
        if (! juce::isPositiveAndBelow(grooveIndex, static_cast<int>(dr::grooves().size())))
            return;

        selected = grooveIndex;

        // A groove that is playing gives way to the one just picked.
        if (content.drums.getPreviewingGroove().isNotEmpty())
            startPreview();

        for (int row = 0; row < static_cast<int>(rows.size()); ++row)
            if (rows[static_cast<size_t>(row)].groove == grooveIndex)
                list.selectRow(row, true, true);

        lanes.clear();

        for (auto voice : CustomPage::rowOrder())
            for (const auto& hit : groove().hits)
                if (hit.voice == voice)
                {
                    lanes.push_back(voice);
                    break;
                }

        use.setEnabled(content.drums.onUseGroove != nullptr);
        repaint();
    }

    void togglePreview()
    {
        if (content.drums.getPreviewingGroove().isNotEmpty())
            content.drums.stopGroovePreview();
        else
            startPreview();

        play.repaint();
        repaint(gridArea());
    }

    void startPreview()
    {
        // While the song plays it is the song that is heard.
        if (content.drums.isSongPlaying != nullptr && content.drums.isSongPlaying())
            return;

        const auto bpm = content.drums.tempoProvider != nullptr ? content.drums.tempoProvider() : 0.0;
        content.drums.startGroovePreview(groove().id, bpm);
        play.repaint();
    }

    void useInPattern()
    {
        if (content.drums.onUseGroove != nullptr)
            content.drums.onUseGroove(groove().id);
    }

    /** Called by the editor's timer while shown: moves the cursor along. */
    void refresh()
    {
        // The song started: the preview stops rather than play over it.
        if (content.drums.getPreviewingGroove().isNotEmpty() && content.drums.isSongPlaying != nullptr
            && content.drums.isSongPlaying())
            content.drums.stopGroovePreview();

        const auto playing = content.drums.getPreviewingGroove() == groove().id;
        const auto step = playing ? static_cast<int>(content.drums.getPreviewPosition() / stepBeats()) : -1;

        if (step != shownStep)
        {
            shownStep = step;
            repaint(gridArea());
        }

        play.setText(content.drums.getPreviewingGroove().isNotEmpty() ? TRANS("Stop") : TRANS("Play"));
        const auto songPlaying = content.drums.isSongPlaying != nullptr && content.drums.isSongPlaying();

        if (play.isEnabled() == songPlaying)
        {
            play.setEnabled(! songPlaying);
            play.setAlpha(songPlaying ? 0.4f : 1.0f);
            play.setTooltip(songPlaying ? TRANS("The song is playing - stop it to hear a groove on its own")
                                        : TRANS("Hear the groove on this kit, at the song's tempo, over and over"));
        }

        if (playing != shownPlaying)
        {
            shownPlaying = playing;
            play.repaint();
            list.repaint();
        }
    }

    double stepBeats() const
    {
        // Triplet grooves have a hit on a third of a beat; the rest sixteenths.
        for (const auto& hit : groove().hits)
        {
            const auto thirds = hit.beat * 3.0;

            if (std::abs(thirds - std::round(thirds)) < 1.0e-6 && std::abs(hit.beat * 4.0 - std::round(hit.beat * 4.0)) > 1.0e-6)
                return 1.0 / 3.0;
        }

        return 0.25;
    }

    int numSteps() const { return juce::jmax(1, juce::roundToInt(groove().lengthBeats / stepBeats())); }

    juce::Rectangle<int> rightArea() const
    {
        return getLocalBounds().reduced(14).withTrimmedLeft(libraryWidth + 14);
    }

    juce::Rectangle<int> gridArea() const
    {
        auto area = rightArea().withTrimmedTop(58);
        return area.withHeight(juce::jmin(area.getHeight() - token::controlHeight - 52, static_cast<int>(lanes.size()) * 34));
    }

    juce::Rectangle<int> dragHandleArea() const
    {
        const auto area = rightArea();
        return { area.getX(), area.getBottom() - token::controlHeight - 34, area.getWidth(), 26 };
    }

    juce::Rectangle<float> cellBounds(int lane, int step) const
    {
        const auto grid = gridArea().withTrimmedLeft(labelWidth);
        const auto laneHeight = static_cast<float>(grid.getHeight()) / static_cast<float>(juce::jmax(1, static_cast<int>(lanes.size())));
        const auto width = static_cast<float>(grid.getWidth()) / static_cast<float>(numSteps());
        return { grid.getX() + step * width, grid.getY() + lane * laneHeight, width, laneHeight };
    }

    void resized() override
    {
        auto left = getLocalBounds().reduced(14).removeFromLeft(libraryWidth);
        left.removeFromTop(26);
        list.setBounds(left);

        auto buttons = rightArea().removeFromBottom(token::controlHeight);
        play.setBounds(buttons.removeFromLeft(96));
        buttons.removeFromLeft(8);
        use.setBounds(buttons.removeFromLeft(140));
    }

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        g.setColour(token::bg100);
        g.fillRoundedRectangle(area, token::radiusMd);
        g.setColour(token::line);
        g.drawRoundedRectangle(area.reduced(0.5f), token::radiusMd, 1.0f);

        auto inner = getLocalBounds().reduced(14);
        const auto left = inner.removeFromLeft(libraryWidth);
        g.fillRect(left.getRight() + 7, inner.getY(), 1, inner.getHeight());

        g.setFont(content.style.label());
        g.setColour(token::inkMuted);
        g.drawText(TRANS("Grooves").toUpperCase(), left.withHeight(18), juce::Justification::centredLeft, false);

        const auto right = rightArea();
        const auto& shown = groove();
        g.setColour(token::ink);
        g.setFont(content.style.panelTitle());
        g.drawText(shown.name.toUpperCase(), right.withHeight(20), juce::Justification::centredLeft, true);

        g.setColour(token::inkMuted);
        g.setFont(content.style.readout());
        const auto bars = juce::roundToInt(shown.lengthBeats / 4.0);
        g.drawText(shown.style + "  -  " + juce::String(bars) + (bars == 1 ? " bar" : " bars") + "  -  "
                       + TRANS("made at") + " " + juce::String(juce::roundToInt(shown.bpm)) + " BPM",
                   right.withHeight(16).translated(0, 24), juce::Justification::centredLeft, true);

        paintGrid(g);
        paintDragHandle(g);
    }

    void paintGrid(juce::Graphics& g) const
    {
        const auto steps = numSteps();
        const auto stepsPerBeat = juce::roundToInt(1.0 / stepBeats());

        for (int lane = 0; lane < static_cast<int>(lanes.size()); ++lane)
        {
            const auto voice = lanes[static_cast<size_t>(lane)];
            const auto first = cellBounds(lane, 0);

            g.setColour(token::inkMuted);
            g.setFont(content.style.label());
            g.drawText(juce::String(dr::voiceName(voice)).toUpperCase(),
                       juce::Rectangle<float>(static_cast<float>(gridArea().getX()), first.getY(), labelWidth - 6.0f, first.getHeight()),
                       juce::Justification::centredLeft, true);

            for (int step = 0; step < steps; ++step)
            {
                const auto cell = cellBounds(lane, step).reduced(1.0f, 2.0f);
                const auto beatStart = step % stepsPerBeat == 0;
                const auto barStart = step % (stepsPerBeat * 4) == 0;
                g.setColour(step == shownStep ? token::bg300.brighter(0.15f)
                          : (step / stepsPerBeat) % 2 == 0 ? token::bg200 : token::bg200.darker(0.25f));
                g.fillRoundedRectangle(cell, 2.0f);

                if (barStart && step > 0)
                {
                    g.setColour(token::lineStrong);
                    g.fillRect(cell.getX() - 1.5f, cell.getY(), 1.0f, cell.getHeight());
                }
                else if (beatStart)
                {
                    g.setColour(token::line);
                    g.fillRect(cell.getX() - 1.5f, cell.getY(), 1.0f, cell.getHeight());
                }
            }
        }

        // The hits, lit by how hard they are played; a swung one leans late in its cell.
        for (const auto& hit : groove().hits)
        {
            const auto lane = static_cast<int>(std::find(lanes.begin(), lanes.end(), hit.voice) - lanes.begin());
            const auto stepPosition = hit.beat / stepBeats();
            const auto step = static_cast<int>(std::floor(stepPosition + 1.0e-6));
            auto cell = cellBounds(lane, step).reduced(2.0f, 4.0f);
            cell = cell.translated(static_cast<float>(stepPosition - step) * cell.getWidth(), 0.0f);
            const auto lit = step == shownStep;
            g.setColour((lit ? token::ledAmber : token::bronze).withAlpha(0.35f + 0.65f * hit.velocity));
            g.fillRoundedRectangle(cell, 2.0f);
        }
    }

    void paintDragHandle(juce::Graphics& g) const
    {
        const auto handle = dragHandleArea().toFloat();
        g.setColour(handleHover ? token::bg300 : token::bg200);
        g.fillRoundedRectangle(handle, token::radiusSm);
        g.setColour(token::lineStrong);
        const float dash[] = { 4.0f, 3.0f };
        juce::Path outline;
        outline.addRoundedRectangle(handle.reduced(0.5f), token::radiusSm);
        juce::PathStrokeType(1.0f).createDashedStroke(outline, outline, dash, 2);
        g.fillPath(outline);

        // A grip, then what to do with it.
        g.setColour(token::inkMuted);

        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 2; ++column)
                g.fillEllipse(handle.getX() + 10.0f + column * 5.0f, handle.getCentreY() - 6.0f + row * 5.0f, 2.5f, 2.5f);

        g.setColour(token::ink);
        g.setFont(content.style.button(12.0f));
        g.drawText(TRANS("Drag onto the piano roll").toUpperCase(), handle.withTrimmedLeft(28.0f),
                   juce::Justification::centredLeft, true);
        g.setColour(token::inkFaint);
        g.setFont(content.style.readout());
        g.drawText(TRANS("or a name from the list"), handle.withTrimmedRight(10.0f), juce::Justification::centredRight, false);
    }

    void mouseMove(const juce::MouseEvent& e) override { setHandleHover(dragHandleArea().contains(e.getPosition())); }
    void mouseExit(const juce::MouseEvent&) override { setHandleHover(false); }

    void mouseDown(const juce::MouseEvent& e) override
    {
        // A click on a drum's lane strikes it, like a pad.
        const auto grid = gridArea().withTrimmedLeft(labelWidth);

        if (grid.contains(e.getPosition()) && ! lanes.empty())
        {
            const auto lane = juce::jlimit(0, static_cast<int>(lanes.size()) - 1,
                                           (e.y - grid.getY()) * static_cast<int>(lanes.size()) / juce::jmax(1, grid.getHeight()));
            content.drums.strikeFromPanel(lanes[static_cast<size_t>(lane)], 0.8f);
        }
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (dragHandleArea().contains(e.getMouseDownPosition()) && e.getDistanceFromDragStart() > 4 && ! isDragAndDropActive())
            startDragging(dr::grooveDragPrefix + groove().id, this, dragImage(), true);
    }

private:
    struct Row
    {
        int groove;         // -1 for a heading
        juce::String heading;
    };

    Content& content;
    juce::ListBox list;
    IconButton play { content.style, IconButton::Kind::text, TRANS("Play") };
    IconButton use { content.style, IconButton::Kind::text, TRANS("Use in pattern") };
    std::vector<Row> rows;
    std::vector<int> lanes;
    int selected = 0;
    int shownStep = -1;
    bool shownPlaying = false;
    bool handleHover = false;

    void setHandleHover(bool hover)
    {
        if (hover != handleHover)
        {
            handleHover = hover;
            repaint(dragHandleArea());
        }
    }

    juce::ScaledImage dragImage() const
    {
        juce::Image image(juce::Image::ARGB, 180, 26, true);
        juce::Graphics g(image);
        g.setColour(token::bronze.withAlpha(0.85f));
        g.fillRoundedRectangle(0.0f, 0.0f, 180.0f, 26.0f, token::radiusSm);
        g.setColour(token::onAccent);
        g.setFont(content.style.button(12.0f));
        g.drawText(groove().name.toUpperCase(), 0, 0, 180, 26, juce::Justification::centred, true);
        return juce::ScaledImage(image);
    }

    // ListBoxModel ------------------------------------------------------------
    int getNumRows() override { return static_cast<int>(rows.size()); }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool isSelected) override
    {
        if (! juce::isPositiveAndBelow(row, static_cast<int>(rows.size())))
            return;

        const auto& entry = rows[static_cast<size_t>(row)];
        const auto area = juce::Rectangle<int>(width, height);

        if (entry.groove < 0)
        {
            g.setColour(token::bronze);
            g.setFont(content.style.button(11.0f));
            g.drawText(entry.heading.toUpperCase(), area.withTrimmedTop(6), juce::Justification::centredLeft, false);
            return;
        }

        const auto& item = dr::grooves()[static_cast<size_t>(entry.groove)];

        if (isSelected)
        {
            g.setColour(token::bg300);
            g.fillRoundedRectangle(area.toFloat().reduced(0.0f, 1.0f), token::radiusSm);
        }

        if (content.drums.getPreviewingGroove() == item.id)
        {
            g.setColour(token::ledGreen);
            g.fillEllipse(static_cast<float>(width) - 14.0f, height * 0.5f - 3.0f, 6.0f, 6.0f);
        }

        g.setColour(isSelected ? token::ink : token::inkMuted);
        g.setFont(content.style.body());
        g.drawText(item.name, area.withTrimmedLeft(10).withTrimmedRight(70), juce::Justification::centredLeft, true);
        g.setColour(token::inkFaint);
        g.setFont(content.style.readout());
        g.drawText(juce::String(juce::roundToInt(item.bpm)) + " BPM", area.withTrimmedRight(20), juce::Justification::centredRight, false);
    }

    void selectedRowsChanged(int lastRowSelected) override
    {
        if (! juce::isPositiveAndBelow(lastRowSelected, static_cast<int>(rows.size())))
            return;

        const auto grooveIndex = rows[static_cast<size_t>(lastRowSelected)].groove;

        if (grooveIndex < 0)
        {
            // A heading: back to the groove that was chosen.
            for (int row = 0; row < static_cast<int>(rows.size()); ++row)
                if (rows[static_cast<size_t>(row)].groove == selected)
                    list.selectRow(row, true, true);

            return;
        }

        if (grooveIndex != selected)
            choose(grooveIndex);
    }

    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override
    {
        if (juce::isPositiveAndBelow(row, static_cast<int>(rows.size())) && rows[static_cast<size_t>(row)].groove >= 0)
            startPreview();
    }

    juce::var getDragSourceDescription(const juce::SparseSet<int>& selectedRows) override
    {
        if (selectedRows.isEmpty())
            return {};

        const auto row = selectedRows[0];

        if (! juce::isPositiveAndBelow(row, static_cast<int>(rows.size())) || rows[static_cast<size_t>(row)].groove < 0)
            return {};

        return dr::grooveDragPrefix + dr::grooves()[static_cast<size_t>(rows[static_cast<size_t>(row)].groove)].id;
    }

    bool mayDragToExternalWindows() const override { return true; }
};

struct DrumsEditor::Parts
{
    std::unique_ptr<KitBar> kitBar;
    std::unique_ptr<Knob> master, velocity;
    std::unique_ptr<Readouts> readouts;
    std::unique_ptr<IconButton> settings;
    std::unique_ptr<TabButton> kitTab, padsTab, customTab, demoTab;
    std::unique_ptr<Stage> stage;
    std::unique_ptr<PadsPage> pads;
    std::unique_ptr<CustomPage> custom;
    std::unique_ptr<DemoPage> demo;
    std::unique_ptr<InstrumentPanel> panel;
    std::vector<std::unique_ptr<MixerStrip>> strips;
};

void DrumsEditor::CustomPage::kitChanged()
{
    content.owner.parts->kitBar->refresh();
    content.owner.parts->panel->update();
}

void DrumsEditor::CustomPage::saveKitAs()
{
    content.owner.parts->kitBar->saveAs();
}

//==============================================================================
/** A card over the whole panel, on a dimmed backdrop, in place of the
    system's message boxes: an import drum by drum, a problem, a question.
    One at a time - a new one takes the place of what is up.

    Only the drum keys get past it, so a kit just imported can be played
    with the card still open; Escape closes it, Return presses its button.
*/
class DrumsEditor::Notice final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    Notice(DrumsEditor& ownerToUse, Style& styleToUse) : owner(ownerToUse), style(styleToUse)
    {
        setWantsKeyboardFocus(true);
        setInterceptsMouseClicks(true, true);

        nameField.setFont(style.preset());
        nameField.setJustification(juce::Justification::centredLeft);
        nameField.setIndents(10, 0);
        nameField.setColour(juce::TextEditor::backgroundColourId, token::bg000);
        nameField.setColour(juce::TextEditor::textColourId, token::ink);
        nameField.setColour(juce::TextEditor::highlightColourId, token::bronze.withAlpha(0.35f));
        nameField.setColour(juce::TextEditor::highlightedTextColourId, token::ink);
        nameField.setColour(juce::CaretComponent::caretColourId, token::bronze);
        nameField.setColour(juce::TextEditor::outlineColourId, token::line);
        nameField.setColour(juce::TextEditor::focusedOutlineColourId, token::bronze);
        nameField.setTextToShowWhenEmpty(TRANS("Kit name"), token::inkFaint);
        nameField.onReturnKey = [this] { pressPrimary(); };
        nameField.onEscapeKey = [this] { close(); };
        nameField.onTextChange = [this] { if (nameError.isNotEmpty()) { nameError.clear(); repaint(); } };
        addChildComponent(nameField);
    }

    void showMessage(const Message& message)
    {
        reset(message.problem ? Kind::problem : Kind::info);
        kicker = message.kicker;
        heading = message.heading;
        text = message.message;
        command = message.command;
        after = message.after;
        primaryText = TRANS("OK");
        onPrimary = [this] { close(); };
        open();
    }

    void showImport(const dr::ImportResult& result, const juce::File& source)
    {
        if (result.countMatched() == 0)
        {
            showMessage({ TRANS("Import kit"), TRANS("No drums found in it"),
                          result.error.isNotEmpty() ? result.error : TRANS("Nothing in it matched a drum."),
                          {}, TRANS("The kit you had is just as it was."), true });
            return;
        }

        reset(Kind::success);
        imported = true;
        files = result.samples;
        sounds = result.sounds;

        for (int voice = 0; voice < dr::numVoices; ++voice)
        {
            const auto& file = result.samples[static_cast<size_t>(voice)];
            choices[static_cast<size_t>(voice)] = { sampleName(file), file, voice, result.tune[static_cast<size_t>(voice)] };
            switchedOn[static_cast<size_t>(voice)] = file != juce::File();
        }

        unused = result.unused;
        unreadable = result.unreadable;
        kitName = result.name;
        kicker = TRANS("Kit imported") + juce::String::fromUTF8("  \xc2\xb7  ") + kindOf(source);
        heading = result.name;

        describe();
        primaryText = TRANS("Save as kit...");
        secondaryText = TRANS("Done");
        onPrimary = [this] { askName(kitName); };
        open();
    }

    /** Turns a drum's sample on or off, as its light does. */
    void toggle(int voice)
    {
        const auto v = static_cast<size_t>(voice);

        if (choices[v].file == juce::File())
        {
            pick(voice);
            return;
        }

        switchedOn[v] = ! switchedOn[v];
        apply(voice);
        fillReport.clear();
        describe();
    }

    /** Every drum on: those turned off back on, and those without a sample
        given the closest sound the kit has (see drums::fillGaps).
    */
    void fillAll()
    {
        juce::StringArray filled, none;

        for (int voice = 0; voice < dr::numVoices; ++voice)
            if (choices[static_cast<size_t>(voice)].file != juce::File() && ! switchedOn[static_cast<size_t>(voice)])
            {
                switchedOn[static_cast<size_t>(voice)] = true;
                apply(voice);
            }

        const auto fills = dr::fillGaps(currentFiles(), currentTunes(), sounds);

        for (int voice = 0; voice < dr::numVoices; ++voice)
        {
            if (choices[static_cast<size_t>(voice)].file != juce::File())
                continue;

            const auto& fill = fills[static_cast<size_t>(voice)];

            if (fill.file == juce::File())
            {
                none.add(dr::voiceName(voice));
                continue;
            }

            choices[static_cast<size_t>(voice)] = { fill.name, fill.file, voice, fill.tune };
            switchedOn[static_cast<size_t>(voice)] = true;
            apply(voice);
            filled.add(juce::String(dr::voiceName(voice)) + juce::String::fromUTF8(" \xe2\x86\x90 ") + fill.name);
        }

        fillReport = filled.isEmpty() ? juce::String() : TRANS("Filled: ") + filled.joinIntoString(", ") + ".";

        if (! none.isEmpty())
            fillReport << (fillReport.isEmpty() ? "" : " ") << TRANS("Nothing in this kit for ") << none.joinIntoString(", ")
                       << TRANS(" - pick a file for it, or it keeps its own sound.");

        describe();
    }

    /** The menu of what can go on a drum: the kit's sounds, nearest first, a
        file of the user's, or its own sound.
    */
    void pick(int voice)
    {
        const auto v = static_cast<size_t>(voice);
        const auto family = [] (int of)
        {
            switch (of)
            {
                case dr::closedHat: case dr::openHat:                return 1;
                case dr::tomHigh: case dr::tomMid: case dr::tomLow:  return 2;
                case dr::crash: case dr::crash2: case dr::ride:      return 3;
                case dr::snare: case dr::rim: case dr::clap:         return 4;
                default:                                             return 10 + of;
            }
        };

        // Its own drum's sounds first, then its kin's, then the rest.
        std::vector<int> order(sounds.size());
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&] (int a, int b)
        {
            const auto rank = [&] (int i)
            {
                const auto of = sounds[static_cast<size_t>(i)].voice;
                return of == voice ? 0 : of >= 0 && family(of) == family(voice) ? 1 : 2;
            };
            return rank(a) < rank(b);
        });

        juce::PopupMenu menu;
        menu.addSectionHeader(juce::String(dr::voiceName(voice)).toUpperCase() + TRANS(" - SOUNDS IN THIS KIT"));
        constexpr int soundId = 1000, fileId = 1, ownId = 2;
        auto shown = 0;

        for (const auto i : order)
        {
            if (shown++ >= 40)
                break;

            const auto& sound = sounds[static_cast<size_t>(i)];
            juce::String label = sound.name;

            for (int other = 0; other < dr::numVoices; ++other)
                if (other != voice && switchedOn[static_cast<size_t>(other)] && choices[static_cast<size_t>(other)].file == sound.file)
                    label << "   (" << TRANS("on ") << dr::voiceName(other) << ")";

            menu.addItem(soundId + i, label, true, switchedOn[v] && choices[v].file == sound.file);
        }

        if (sounds.empty())
            menu.addItem(-1, TRANS("(none other in it)"), false);

        menu.addSeparator();
        menu.addItem(fileId, TRANS("Choose a file..."));
        menu.addItem(ownId, TRANS("Its own sound - no sample"), switchedOn[v], ! switchedOn[v]);

        juce::Component::SafePointer<Notice> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this)
                               .withTargetScreenArea(localAreaToGlobal(chips[v]))
                               .withMinimumWidth(chips[v].getWidth()),
                           [safe, voice, soundId] (int chosen)
        {
            if (safe == nullptr || chosen == 0)
                return;

            if (chosen == fileId)
                safe->chooseFile(voice);
            else if (chosen == ownId)
                safe->setChoice(voice, {}, false);
            else if (chosen >= soundId && chosen - soundId < static_cast<int>(safe->sounds.size()))
                safe->setChoice(voice, safe->sounds[static_cast<size_t>(chosen - soundId)], true);
        });
    }

    void askName(const juce::String& suggestion)
    {
        reset(Kind::ask);
        kicker = TRANS("Save kit");
        heading = TRANS("Name this kit");
        text = TRANS("It goes under Your kits - in the kit menu and on the Custom page - with every knob and sample as they are now.");
        primaryText = TRANS("Save");
        secondaryText = TRANS("Cancel");
        onPrimary = [this]
        {
            const auto name = nameField.getText().trim();

            if (name.isEmpty())
            {
                nameError = TRANS("Give it a name first.");
                repaint();
                return;
            }

            if (! owner.drums.saveKit(name))
            {
                nameError = TRANS("That name is taken by another of your kits, or cannot be a file name.");
                repaint();
                return;
            }

            owner.parts->kitBar->refresh();
            owner.parts->custom->refresh();
            close();
        };

        nameField.setText(suggestion, false);
        nameField.setVisible(true);
        open();
        nameField.selectAll();
        nameField.grabKeyboardFocus();
    }

    void close()
    {
        nameField.setVisible(false);
        setVisible(false);
        stopTimer();
        appear = 1.0f;
        setAlpha(1.0f);

        if (owner.isShowing())
            owner.grabKeyboardFocus();
    }

    void setChoice(int voice, dr::ImportResult::Sound sound, bool on)
    {
        const auto v = static_cast<size_t>(voice);

        if (on)
        {
            sound.voice = voice;
            choices[v] = sound;
        }

        switchedOn[v] = on && choices[v].file != juce::File();
        apply(voice);
        fillReport.clear();
        describe();
    }

    void chooseFile(int voice)
    {
        chooser = std::make_unique<juce::FileChooser>(TRANS("A sample for ") + dr::voiceName(voice), lastSampleFolder(), sampleWildcard);
        juce::Component::SafePointer<Notice> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [safe, voice] (const juce::FileChooser& fc)
        {
            if (safe == nullptr || fc.getResult() == juce::File())
                return;

            lastSampleFolder() = fc.getResult().getParentDirectory();
            safe->setChoice(voice, { sampleName(fc.getResult()), fc.getResult(), voice, 0.0f }, true);
        });
    }

    // Layout ------------------------------------------------------------------
    void resized() override { layout(); }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colours::black.withAlpha(0.6f));

        // Rising into place as it fades in (see timerCallback).
        g.addTransform(juce::AffineTransform::translation(0.0f, (1.0f - appear) * (1.0f - appear) * 14.0f));

        const auto c = card.toFloat();
        juce::DropShadow(juce::Colours::black.withAlpha(0.7f), 36, { 0, 14 }).drawForRectangle(g, card);

        juce::Path shape;
        shape.addRoundedRectangle(c, radius);
        g.setGradientFill(juce::ColourGradient(token::bg200, c.getX(), c.getY(), token::bg100, c.getX(), c.getY() + 160.0f, false));
        g.fillPath(shape);

        {
            // A glow of the accent in the corner, and its line along the top.
            juce::Graphics::ScopedSaveState state(g);
            g.reduceClipRegion(shape);
            g.setGradientFill(juce::ColourGradient(accent().withAlpha(0.13f), c.getX(), c.getY(),
                                                   accent().withAlpha(0.0f), c.getX() + 260.0f, c.getY() + 150.0f, true));
            g.fillRect(c);
            g.setColour(accent());
            g.fillRect(c.withHeight(3.0f));
        }

        g.setColour(token::line);
        g.drawRoundedRectangle(c.reduced(0.5f), radius, 1.0f);

        paintBadge(g, badge.toFloat());

        g.setColour(accent());
        g.setFont(style.label());
        g.drawText(kicker.toUpperCase(), kickerArea, juce::Justification::bottomLeft, true);
        g.setColour(token::ink);
        g.setFont(Style::font(style.condensedBold, 28.0f, 0.02f));
        g.drawText(heading, headingArea, juce::Justification::topLeft, true);

        if (imported)
            paintCount(g);

        g.setColour(imported ? token::inkMuted : token::ink.withAlpha(0.86f));
        g.setFont(style.body());
        g.drawFittedText(text, textArea, juce::Justification::topLeft, 6, 1.0f);

        if (imported)
            paintDrums(g);

        if (command.isNotEmpty())
            paintCommand(g);

        if (after.isNotEmpty())
        {
            g.setColour(token::inkMuted);
            g.setFont(style.body());
            g.drawFittedText(after, afterArea, juce::Justification::topLeft, 6, 1.0f);
        }

        if (nameError.isNotEmpty())
        {
            g.setColour(token::ledRed);
            g.setFont(style.body());
            g.drawText(nameError, errorArea, juce::Justification::centredLeft, true);
        }

        // Footer.
        g.setColour(token::line);
        g.fillRect(footer.withHeight(1).toFloat());

        if (imported)
        {
            g.setColour(token::inkFaint);
            g.setFont(style.body());
            g.drawFittedText(TRANS("Click a drum to hear it, its light to switch it, its arrow for another sound"), hintArea,
                             juce::Justification::centredLeft, 2, 0.9f);
        }

        paintButton(g, primaryButton, primaryText, true, hover == Hover::primary);

        if (tertiaryText.isNotEmpty())
            paintButton(g, tertiaryButton, tertiaryText, false, hover == Hover::tertiary);

        if (secondaryText.isNotEmpty())
            paintButton(g, secondaryButton, secondaryText, false, hover == Hover::secondary);
    }

    // Mouse and keys ----------------------------------------------------------
    void mouseMove(const juce::MouseEvent& e) override { track(e.getPosition()); }
    void mouseExit(const juce::MouseEvent&) override { track({ -1, -1 }); }
    void mouseDrag(const juce::MouseEvent& e) override { track(e.getPosition()); }

    void mouseDown(const juce::MouseEvent& e) override
    {
        downOnCard = card.contains(e.getPosition());
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        const auto at = e.getPosition();

        if (! e.mouseWasClicked())
            return;

        // A click beside the card puts it away, unless a name is being typed.
        if (! downOnCard && ! card.contains(at))
        {
            if (kind != Kind::ask)
                close();

            return;
        }

        if (primaryButton.contains(at))
            pressPrimary();
        else if (secondaryText.isNotEmpty() && secondaryButton.contains(at))
            close();
        else if (tertiaryText.isNotEmpty() && tertiaryButton.contains(at))
            fillAll();
        else if (const auto lit = chipAt(at); lit >= 0 && lightArea(lit).contains(at))
            toggle(lit);
        else if (lit >= 0 && menuArea(lit).contains(at))
            pick(lit);
        else if (command.isNotEmpty() && copyButton.contains(at))
        {
            juce::SystemClipboard::copyTextToClipboard(command);
            copied = true;
            repaint();
        }
        else if (const auto voice = chipAt(at); voice >= 0)
        {
            owner.strikeVoice(voice, 0.85f);
            flashes[static_cast<size_t>(voice)] = 1.0f;
            struckAt[static_cast<size_t>(voice)] = juce::Time::getMillisecondCounterHiRes();
            startTimerHz(60);
        }
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey)
        {
            close();
            return true;
        }

        if (key == juce::KeyPress::returnKey)
        {
            pressPrimary();
            return true;
        }

        // The drum keys go on to the panel.
        return false;
    }

    /** The voice of the drum chip under `point`, or -1. */
    int chipAt(juce::Point<int> point) const
    {
        if (! imported)
            return -1;

        for (int voice = 0; voice < dr::numVoices; ++voice)
            if (chips[static_cast<size_t>(voice)].contains(point))
                return voice;

        return -1;
    }

    /** A chip's light, that switches its sample, and its arrow, for the menu. */
    juce::Rectangle<int> lightArea(int voice) const { return chips[static_cast<size_t>(voice)].withWidth(26); }
    juce::Rectangle<int> menuArea(int voice) const { auto c = chips[static_cast<size_t>(voice)]; return c.withLeft(c.getRight() - 22); }

    juce::Rectangle<int> getCard() const noexcept { return card; }
    juce::Rectangle<int> getPrimaryButton() const noexcept { return primaryButton; }
    juce::String getHeading() const { return heading; }
    juce::String getText() const { return text; }
    bool isAsking() const noexcept { return kind == Kind::ask; }

private:
    enum class Kind { info, success, problem, ask };
    enum class Hover { none, primary, secondary, tertiary, copy, chip, light, menu };

    static constexpr int padding = 26, badgeSize = 46, buttonHeight = 32, chipHeight = 40, chipGap = 8, groupLabelWidth = 74;
    static constexpr float radius = 10.0f;

    struct Group { const char* name; std::vector<int> voices; };

    static const std::array<Group, 5>& groups()
    {
        static const std::array<Group, 5> list { {
            { "Drums",   { dr::kick, dr::snare, dr::rim, dr::clap } },
            { "Hi-hat",  { dr::closedHat, dr::openHat } },
            { "Toms",    { dr::tomHigh, dr::tomMid, dr::tomLow } },
            { "Cymbals", { dr::crash, dr::crash2, dr::ride } },
            { "Perc",    { dr::percussion } },
        } };
        return list;
    }

    static juce::String kindOf(const juce::File& source)
    {
        if (source.isDirectory())
            return source.getChildFile("drumkit.xml").existsAsFile() ? TRANS("Hydrogen kit") : TRANS("Sample folder");

        return source.hasFileExtension("sf2") ? TRANS("SoundFont") : TRANS("SFZ");
    }

    juce::Colour accent() const
    {
        return kind == Kind::problem ? token::ledRed : token::bronze;
    }

    dr::SampleFiles currentFiles() const
    {
        dr::SampleFiles now {};

        for (size_t v = 0; v < now.size(); ++v)
            now[v] = switchedOn[v] ? choices[v].file : juce::File();

        return now;
    }

    std::array<float, dr::numVoices> currentTunes() const
    {
        std::array<float, dr::numVoices> now {};

        for (size_t v = 0; v < now.size(); ++v)
            now[v] = choices[v].tune;

        return now;
    }

    /** Puts a drum's choice on the kit, so it plays at once. */
    void apply(int voice)
    {
        const auto v = static_cast<size_t>(voice);

        if (const auto error = owner.drums.setImportedDrum(voice, switchedOn[v] ? choices[v].file : juce::File(), choices[v].tune);
            error.isNotEmpty())
        {
            switchedOn[v] = false;
            fillReport = juce::String(dr::voiceName(voice)) + ": " + error;
        }

        files = currentFiles();
        owner.parts->kitBar->refresh();
        owner.parts->panel->update();
        owner.parts->custom->refresh();
    }

    /** Whether Fill all would do anything: a drum switched off, or a gap
        the kit has something for.
    */
    bool canFill() const
    {
        for (size_t v = 0; v < files.size(); ++v)
            if (choices[v].file != juce::File() && ! switchedOn[v])
                return true;

        const auto fills = dr::fillGaps(currentFiles(), currentTunes(), sounds);

        for (size_t v = 0; v < files.size(); ++v)
            if (choices[v].file == juce::File() && fills[v].file != juce::File())
                return true;

        return false;
    }

    /** The line under the heading, and the card laid out again to fit it. */
    void describe()
    {
        const auto count = static_cast<int>(std::count_if(files.begin(), files.end(), [] (const juce::File& f) { return f != juce::File(); }));
        text = count == dr::numVoices ? TRANS("Every drum now plays a sample from it.")
                                      : juce::String(count) + TRANS(" of 13 drums play a sample from it; the rest keep their own sound. "
                                                                    "A drum's light turns its sample on or off.");

        if (fillReport.isNotEmpty())
            text << "\n" << fillReport;

        tertiaryText = imported && canFill() ? TRANS("Fill all") : juce::String();

        if (isVisible())
        {
            layout();
            repaint();
        }
    }

    void reset(Kind newKind)
    {
        kind = newKind;
        imported = copied = false;
        kicker = heading = text = command = after = primaryText = secondaryText = nameError = {};
        unused.clear();
        unreadable.clear();
        files = {};
        choices = {};
        switchedOn = {};
        sounds.clear();
        fillReport.clear();
        tertiaryText.clear();
        flashes.fill(0.0f);
        hover = Hover::none;
        hoverChip = -1;
        nameField.setVisible(false);
        setTooltip({});
    }

    void open()
    {
        setBounds(getParentComponent() != nullptr ? getParentComponent()->getLocalBounds() : getBounds());
        layout();
        toFront(false);
        setVisible(true);
        appear = 0.0f;
        openedAt = juce::Time::getMillisecondCounterHiRes();
        setAlpha(0.0f);
        startTimerHz(60);

        if (! nameField.isVisible())
            grabKeyboardFocus();

        repaint();
    }

    void pressPrimary()
    {
        if (onPrimary)
        {
            // It may put up another card in this one's place.
            const auto action = onPrimary;
            action();
        }
    }

    static int textHeight(const juce::String& string, const juce::Font& font, int width)
    {
        if (string.isEmpty())
            return 0;

        juce::AttributedString attributed;
        attributed.append(string, font);
        attributed.setWordWrap(juce::AttributedString::byWord);
        juce::TextLayout measured;
        measured.createLayout(attributed, static_cast<float>(width));
        return static_cast<int>(std::ceil(measured.getHeight()));
    }

    void layout()
    {
        for (auto* r : { &badge, &kickerArea, &headingArea, &countArea, &textArea, &meter, &unreadableBlock, &unusedBlock,
                         &commandBox, &copyButton, &afterArea, &errorArea, &footer, &primaryButton, &secondaryButton, &tertiaryButton, &hintArea })
            *r = {};

        chips = {};
        groupLabels.clear();

        const auto width = imported ? 640 : 500;
        const auto inner = width - 2 * padding;
        int y = padding + 6;

        badge = { padding, y, badgeSize, badgeSize };
        const auto titleX = padding + badgeSize + 16;
        const auto titleWidth = inner - badgeSize - 16 - (imported ? 110 : 0);
        kickerArea = { titleX, y, titleWidth, 16 };
        headingArea = { titleX, y + 17, titleWidth, 32 };
        countArea = { padding + inner - 110, y - 2, 110, badgeSize + 4 };
        y += badgeSize + 18;

        const auto bodyHeight = textHeight(text, style.body(), inner);
        textArea = { padding, y, inner, bodyHeight };
        y += bodyHeight + 14;

        if (imported)
        {
            meter = { padding, y, inner, 6 };
            y += 6 + 16;

            const auto chipWidth = (inner - groupLabelWidth - 3 * chipGap) / 4;

            for (const auto& group : groups())
            {
                for (size_t i = 0; i < group.voices.size(); ++i)
                    chips[static_cast<size_t>(group.voices[i])] = { padding + groupLabelWidth + static_cast<int>(i) * (chipWidth + chipGap), y,
                                                                    chipWidth, chipHeight };

                groupLabels.push_back({ padding, y, groupLabelWidth - 8, chipHeight });
                y += chipHeight + 6;
            }

            y += 8;

            if (! unreadable.isEmpty())
            {
                const auto h = textHeight(unreadable.joinIntoString(", "), style.body(), inner);
                unreadableBlock = { padding, y, inner, 16 + h };
                y += 16 + h + 12;
            }

            if (! unused.isEmpty())
            {
                const auto h = juce::jmin(36, textHeight(unused.joinIntoString(", "), style.body(), inner));
                unusedBlock = { padding, y, inner, 16 + h };
                y += 16 + h + 12;
            }
        }

        if (command.isNotEmpty())
        {
            commandBox = { padding, y, inner, 36 };
            copyButton = commandBox.withLeft(commandBox.getRight() - 74).reduced(5);
            y += 36 + 14;
        }

        if (after.isNotEmpty())
        {
            const auto h = textHeight(after, style.body(), inner);
            afterArea = { padding, y, inner, h };
            y += h + 14;
        }

        if (kind == Kind::ask)
        {
            nameField.setBounds(padding, y, inner, 34);
            y += 34 + 4;
            errorArea = { padding, y, inner, 18 };
            y += 18 + 6;
        }

        y += 4;
        footer = { padding, y, inner, buttonHeight + 18 };
        const auto buttons = footer.withTrimmedTop(18).withHeight(buttonHeight);
        const auto primaryWidth = juce::jmax(92, juce::roundToInt(juce::GlyphArrangement::getStringWidth(style.button(13.0f), primaryText.toUpperCase())) + 36);
        primaryButton = buttons.withLeft(buttons.getRight() - primaryWidth);
        secondaryButton = secondaryText.isEmpty() ? juce::Rectangle<int>()
                                                  : buttons.withRight(primaryButton.getX() - 10).withLeft(primaryButton.getX() - 10 - 96);
        tertiaryButton = tertiaryText.isEmpty() ? juce::Rectangle<int>()
                                                : buttons.withRight(secondaryButton.getX() - 10).withLeft(secondaryButton.getX() - 10 - 104);
        hintArea = buttons.withRight(! tertiaryButton.isEmpty() ? tertiaryButton.getX() - 10
                                     : secondaryText.isEmpty() ? primaryButton.getX() - 10 : secondaryButton.getX() - 10);
        y = footer.getBottom() + padding - 4;

        // Centred, a little above the middle; everything above was laid out
        // from the card's top-left, so moved along with it.
        const auto area = getLocalBounds();
        const auto origin = juce::Point<int>((area.getWidth() - width) / 2, juce::jmax(16, (area.getHeight() - y) / 2 - 20));
        card = juce::Rectangle<int>(width, y) + origin;

        for (auto* r : { &badge, &kickerArea, &headingArea, &countArea, &textArea, &meter, &unreadableBlock, &unusedBlock,
                         &commandBox, &copyButton, &afterArea, &errorArea, &footer, &primaryButton, &secondaryButton, &tertiaryButton, &hintArea })
            if (! r->isEmpty())
                *r += origin;

        for (auto& chip : chips)
            if (! chip.isEmpty())
                chip += origin;

        for (auto& label : groupLabels)
            label += origin;

        if (nameField.isVisible() || kind == Kind::ask)
            nameField.setTopLeftPosition(nameField.getPosition() + origin);
    }

    // Drawing -----------------------------------------------------------------
    void paintBadge(juce::Graphics& g, juce::Rectangle<float> area) const
    {
        const auto colour = accent();
        g.setColour(colour.withAlpha(0.14f));
        g.fillEllipse(area);
        g.setColour(colour);
        g.drawEllipse(area.reduced(1.0f), 1.6f);

        const auto centre = area.getCentre();
        juce::Path glyph;

        if (kind == Kind::success)
        {
            glyph.startNewSubPath(centre.translated(-9.0f, 0.5f));
            glyph.lineTo(centre.translated(-2.5f, 7.0f));
            glyph.lineTo(centre.translated(10.0f, -6.5f));
            g.strokePath(glyph, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        else if (kind == Kind::problem || kind == Kind::info)
        {
            // "!" for a problem, "i" for the rest: a bar and a dot.
            const auto problem = kind == Kind::problem;
            const auto bar = juce::Rectangle<float>(3.6f, 13.0f).withCentre(centre.translated(0.0f, problem ? -3.0f : 3.5f));
            const auto dot = juce::Rectangle<float>(4.4f, 4.4f).withCentre(centre.translated(0.0f, problem ? 8.5f : -8.5f));
            g.fillRoundedRectangle(bar, 1.8f);
            g.fillEllipse(dot);
        }
        else
        {
            // The DJR mark's rings: the kit's own.
            g.drawEllipse(juce::Rectangle<float>(22.0f, 22.0f).withCentre(centre), 1.6f);
            g.drawEllipse(juce::Rectangle<float>(8.0f, 8.0f).withCentre(centre), 2.0f);
        }
    }

    void paintCount(juce::Graphics& g) const
    {
        const auto count = static_cast<int>(std::count_if(files.begin(), files.end(), [] (const juce::File& f) { return f != juce::File(); }));
        auto area = countArea.toFloat();
        const auto big = Style::font(style.condensedBold, 40.0f);
        const auto small = Style::font(style.condensedSemiBold, 18.0f, 0.04f);
        const auto number = juce::String(count);
        const auto of = juce::String::fromUTF8("/13");
        const auto numberWidth = juce::GlyphArrangement::getStringWidth(big, number);
        const auto ofWidth = juce::GlyphArrangement::getStringWidth(small, of);
        const auto right = area.getRight();

        g.setColour(token::bronze);
        g.setFont(big);
        g.drawText(number, juce::Rectangle<float>(right - ofWidth - numberWidth - 3.0f, area.getY(), numberWidth + 2.0f, 40.0f),
                   juce::Justification::bottomRight, false);
        g.setColour(token::inkMuted);
        g.setFont(small);
        g.drawText(of, juce::Rectangle<float>(right - ofWidth - 1.0f, area.getY() + 13.0f, ofWidth + 1.0f, 24.0f),
                   juce::Justification::bottomRight, false);
        g.setColour(token::inkFaint);
        g.setFont(style.label());
        g.drawText(TRANS("WITH SAMPLES"), area.withTop(area.getY() + 38.0f).withHeight(14.0f), juce::Justification::centredRight, false);
    }

    void paintDrums(juce::Graphics& g) const
    {
        // One segment per drum, in the order the chips come.
        const auto segmentWidth = (static_cast<float>(meter.getWidth()) - 12.0f * 3.0f) / 13.0f;
        float x = static_cast<float>(meter.getX());

        for (const auto& group : groups())
            for (auto voice : group.voices)
            {
                const auto has = files[static_cast<size_t>(voice)] != juce::File();
                g.setColour(has ? token::bronze : token::bg300);
                g.fillRoundedRectangle(juce::Rectangle<float>(x, static_cast<float>(meter.getY()), segmentWidth, 6.0f), 2.0f);
                x += segmentWidth + 3.0f;
            }

        for (size_t i = 0; i < groups().size() && i < groupLabels.size(); ++i)
        {
            g.setColour(token::inkFaint);
            g.setFont(style.label());
            g.drawText(juce::String(groups()[i].name).toUpperCase(), groupLabels[i], juce::Justification::centredLeft, false);
        }

        for (int voice = 0; voice < dr::numVoices; ++voice)
            paintChip(g, voice);

        if (! unreadableBlock.isEmpty())
        {
            g.setColour(token::ledRed);
            g.setFont(style.label());
            g.drawText(TRANS("COULDN'T READ - THESE KEEP THEIR OWN SOUND"), unreadableBlock.withHeight(14), juce::Justification::centredLeft, true);
            g.setColour(token::ink);
            g.setFont(style.body());
            g.drawFittedText(unreadable.joinIntoString(", "), unreadableBlock.withTrimmedTop(16), juce::Justification::topLeft, 4, 1.0f);
        }

        if (! unusedBlock.isEmpty())
        {
            g.setColour(token::inkFaint);
            g.setFont(style.label());
            g.drawText(TRANS("NOT USED - NO DRUM FOR THEM"), unusedBlock.withHeight(14), juce::Justification::centredLeft, true);
            g.setColour(token::inkMuted);
            g.setFont(style.body());
            g.drawFittedText(unused.joinIntoString(", "), unusedBlock.withTrimmedTop(16), juce::Justification::topLeft, 2, 1.0f);
        }
    }

    /** "-3", "1.5": a semitone count, its decimal only when it has one. */
    static juce::String formatTune(float semitones)
    {
        return std::abs(semitones - std::round(semitones)) < 0.05f ? juce::String(juce::roundToInt(semitones)) : juce::String(semitones, 1);
    }

    void paintChip(juce::Graphics& g, int voice) const
    {
        const auto v = static_cast<size_t>(voice);
        const auto area = chips[v].toFloat();

        if (area.isEmpty())
            return;

        const auto& kept = choices[v];
        const auto has = files[v] != juce::File();
        const auto off = ! has && kept.file != juce::File();
        const auto over = hoverChip == voice;
        const auto flash = flashes[v];

        g.setColour(over && hover == Hover::chip ? token::bg300 : has ? token::bg200 : token::bg000.withAlpha(0.5f));
        g.fillRoundedRectangle(area, token::radiusMd);

        if (flash > 0.0f)
        {
            g.setColour(token::bronze.withAlpha(0.45f * flash));
            g.fillRoundedRectangle(area, token::radiusMd);
        }

        g.setColour(has ? token::bronzeDeep : over ? token::lineStrong : token::line);
        g.drawRoundedRectangle(area.reduced(0.5f), token::radiusMd, 1.0f);

        // Its light, a switch: green with its sample on, an empty ring with it
        // off or none - a plus for none on hover, to say a click gives one.
        const auto lightBox = lightArea(voice).toFloat();
        const auto led = juce::Rectangle<float>(7.0f, 7.0f).withCentre({ area.getX() + 13.0f, area.getY() + 13.5f });

        if (over && hover == Hover::light)
        {
            g.setColour(token::bg300);
            g.fillRoundedRectangle(lightBox.reduced(2.0f), token::radiusSm);
        }

        if (has)
        {
            g.setColour(token::ledGreen.withAlpha(0.25f));
            g.fillEllipse(led.expanded(3.0f));
            g.setColour(token::ledGreen);
            g.fillEllipse(led);
        }
        else if (! off && over && hover == Hover::light)
        {
            g.setColour(token::bronze);
            g.fillRect(led.withSizeKeepingCentre(9.0f, 1.6f));
            g.fillRect(led.withSizeKeepingCentre(1.6f, 9.0f));
        }
        else
        {
            g.setColour(off ? token::inkMuted : token::inkFaint);
            g.drawEllipse(led, 1.2f);
        }

        // Its arrow, for another sound.
        const auto arrow = menuArea(voice).toFloat();

        if (over && hover == Hover::menu)
        {
            g.setColour(token::bg300);
            g.fillRoundedRectangle(arrow.reduced(2.0f), token::radiusSm);
        }

        juce::Path caret;
        const auto c = arrow.getCentre();
        caret.addTriangle(c.translated(-3.5f, -1.5f), c.translated(3.5f, -1.5f), c.translated(0.0f, 2.5f));
        g.setColour(over ? token::ink : token::inkFaint);
        g.fillPath(caret);

        const auto words = area.withTrimmedLeft(24.0f).withTrimmedRight(22.0f);
        g.setColour(has ? token::ink : token::inkMuted);
        g.setFont(style.button(12.0f));
        g.drawText(juce::String(dr::voiceName(voice)).toUpperCase(), words.withHeight(22.0f).withY(area.getY() + 3.0f),
                   juce::Justification::centredLeft, true);

        juce::String line = kept.file == juce::File() ? TRANS("own sound") : sampleName(kept.file);

        if (off)
            line = TRANS("off - ") + line;
        else if (has && std::abs(kept.tune) > 0.05f)
            line << " " << (kept.tune > 0.0f ? "+" : "") << formatTune(kept.tune) << " st";

        g.setColour(has ? token::inkMuted : token::inkFaint);
        g.setFont(style.readout());
        g.drawText(line, words.withY(area.getY() + 21.0f).withHeight(15.0f), juce::Justification::centredLeft, true);
    }

    void paintCommand(juce::Graphics& g) const
    {
        const auto box = commandBox.toFloat();
        g.setColour(token::bg000);
        g.fillRoundedRectangle(box, token::radiusMd);
        g.setColour(token::line);
        g.drawRoundedRectangle(box.reduced(0.5f), token::radiusMd, 1.0f);

        g.setFont(style.readout());
        g.setColour(token::bronze);
        g.drawText("$", box.withTrimmedLeft(12.0f).withWidth(12.0f), juce::Justification::centredLeft, false);
        g.setColour(token::ink);
        g.drawText(command, box.withTrimmedLeft(26.0f).withRight(static_cast<float>(copyButton.getX()) - 6.0f),
                   juce::Justification::centredLeft, true);

        const auto over = hover == Hover::copy;
        const auto button = copyButton.toFloat();
        g.setColour(copied ? token::ledGreen.withAlpha(0.15f) : over ? token::bg300 : token::bg200);
        g.fillRoundedRectangle(button, token::radiusSm);
        g.setColour(copied ? token::ledGreen : token::lineStrong);
        g.drawRoundedRectangle(button.reduced(0.5f), token::radiusSm, 1.0f);
        g.setColour(copied ? token::ledGreen : token::ink);
        g.setFont(style.button(11.0f));
        g.drawText(copied ? TRANS("COPIED") : TRANS("COPY"), button, juce::Justification::centred, false);
    }

    void paintButton(juce::Graphics& g, juce::Rectangle<int> area, const juce::String& label, bool primary, bool over) const
    {
        const auto r = area.toFloat();

        if (primary)
        {
            const auto colour = kind == Kind::problem ? token::bg300 : token::bronze;
            g.setColour(over ? colour.brighter(0.15f) : colour);
            g.fillRoundedRectangle(r, token::radiusMd);
            g.setColour(kind == Kind::problem ? token::ink : token::onAccent);
        }
        else
        {
            g.setColour(over ? token::bg300 : token::bg200);
            g.fillRoundedRectangle(r, token::radiusMd);
            g.setColour(token::lineStrong);
            g.drawRoundedRectangle(r.reduced(0.5f), token::radiusMd, 1.0f);
            g.setColour(token::ink);
        }

        g.setFont(style.button(13.0f));
        g.drawText(label.toUpperCase(), r, juce::Justification::centred, false);
    }

    void track(juce::Point<int> at)
    {
        auto now = Hover::none;
        auto chip = -1;

        if (primaryButton.contains(at))
            now = Hover::primary;
        else if (secondaryText.isNotEmpty() && secondaryButton.contains(at))
            now = Hover::secondary;
        else if (tertiaryText.isNotEmpty() && tertiaryButton.contains(at))
            now = Hover::tertiary;
        else if (command.isNotEmpty() && copyButton.contains(at))
            now = Hover::copy;
        else if ((chip = chipAt(at)) >= 0)
            now = lightArea(chip).contains(at) ? Hover::light : menuArea(chip).contains(at) ? Hover::menu : Hover::chip;

        if (now != hover || chip != hoverChip)
        {
            hover = now;
            hoverChip = chip;
            setMouseCursor(now == Hover::none ? juce::MouseCursor::NormalCursor : juce::MouseCursor::PointingHandCursor);
            const auto& kept = chip >= 0 ? choices[static_cast<size_t>(chip)].file : juce::File();
            setTooltip(now == Hover::light ? (kept == juce::File() ? TRANS("Give it a sound")
                                              : switchedOn[static_cast<size_t>(chip)] ? TRANS("Switch its sample off - its own sound")
                                                                                       : TRANS("Switch its sample back on"))
                     : now == Hover::menu ? TRANS("Another sound from the kit, or a file")
                     : kept != juce::File() ? kept.getFullPathName() : juce::String());
            repaint();
        }
    }

    void timerCallback() override
    {
        // By the clock, not by the frame: as quick on a slow machine.
        const auto now = juce::Time::getMillisecondCounterHiRes();
        auto busy = false;

        if (appear < 1.0f)
        {
            appear = static_cast<float>(juce::jlimit(0.0, 1.0, (now - openedAt) / appearMs));
            // Eased: quick at first, settling into place.
            setAlpha(1.0f - (1.0f - appear) * (1.0f - appear));
            busy = true;
        }

        for (int voice = 0; voice < dr::numVoices; ++voice)
        {
            auto& flash = flashes[static_cast<size_t>(voice)];

            if (flash > 0.0f)
            {
                flash = static_cast<float>(juce::jmax(0.0, 1.0 - (now - struckAt[static_cast<size_t>(voice)]) / flashMs));
                busy = true;
            }
        }

        repaint();

        if (! busy)
            stopTimer();
    }

    DrumsEditor& owner;
    Style& style;
    juce::TextEditor nameField;

    Kind kind = Kind::info;
    bool imported = false, copied = false, downOnCard = false;
    juce::String kicker, heading, text, command, after, primaryText, secondaryText, nameError, kitName;
    std::function<void()> onPrimary;
    /** What each drum plays now: its choice when switched on. */
    dr::SampleFiles files {};
    /** Each drum's sample, kept while switched off to turn on again. */
    std::array<dr::ImportResult::Sound, dr::numVoices> choices {};
    std::array<bool, dr::numVoices> switchedOn {};
    std::vector<dr::ImportResult::Sound> sounds;
    juce::String fillReport, tertiaryText;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::StringArray unused, unreadable;

    juce::Rectangle<int> card, badge, kickerArea, headingArea, countArea, textArea, meter, unreadableBlock, unusedBlock,
                         commandBox, copyButton, afterArea, errorArea, footer, primaryButton, secondaryButton, tertiaryButton, hintArea;
    std::array<juce::Rectangle<int>, dr::numVoices> chips {};
    std::vector<juce::Rectangle<int>> groupLabels;

    Hover hover = Hover::none;
    int hoverChip = -1;
    std::array<float, dr::numVoices> flashes {};
    std::array<double, dr::numVoices> struckAt {};
    float appear = 1.0f;
    double openedAt = 0.0;
    static constexpr double appearMs = 170.0, flashMs = 320.0;
};

void DrumsEditor::showMessage(const Message& message)
{
    notice->showMessage(message);
}

void DrumsEditor::showImport(const drums::ImportResult& result, const juce::File& source)
{
    notice->showImport(result, source);
}

void DrumsEditor::askKitName()
{
    const auto current = drums.getCurrentKit();
    const auto mine = current >= 0 && ! drums.getKits()[static_cast<size_t>(current)].isFactory();
    notice->askName(mine || current < 0 ? drums.getKitName() : juce::String());
}

bool DrumsEditor::isShowingNotice() const
{
    return notice != nullptr && notice->isVisible();
}


//==============================================================================
DrumsEditor::DrumsEditor(DrumsProcessor& processorToEdit)
    : juce::AudioProcessorEditor(processorToEdit),
      drums(processorToEdit),
      style(std::make_unique<Style>())
{
    content = std::make_unique<Content>(*this, drums, *style);
    addAndMakeVisible(*content);
    setWantsKeyboardFocus(true);

    auto* c = content.get();
    auto kitBar = std::make_unique<KitBar>(*style, drums);
    kitBar->onImport = [this] (bool folder) { chooseKitToImport(folder); };
    kitBar->onImportFile = [this] (const juce::File& source) { dropFile(source, {}); };
    kitBar->setBounds(200, 13, 420, 30);
    c->addAndMakeVisible(*kitBar);

    auto master = std::make_unique<Knob>(*style, token::knobSm, "Master", false, false);
    master->setParameter(&drums.getParam(DrumsProcessor::masterParam), {});
    master->setBounds(692, 5, 56, Knob::heightFor(token::knobSm, true, false));
    c->addAndMakeVisible(*master);

    auto velocity = std::make_unique<Knob>(*style, token::knobSm, "Vel Sens", false, false);
    velocity->setParameter(&drums.getParam(DrumsProcessor::velocityParam), {});
    velocity->setBounds(752, 5, 60, Knob::heightFor(token::knobSm, true, false));
    c->addAndMakeVisible(*velocity);

    auto readouts = std::make_unique<Readouts>(*c);
    readouts->setBounds(828, 0, 120 + 16 + 72, headerHeight);
    c->addAndMakeVisible(*readouts);

    auto settings = std::make_unique<IconButton>(*style, IconButton::Kind::settings);
    settings->setTooltip(TRANS("Panel size"));
    settings->onClick = [this] { showSizeMenu(); };
    settings->setBounds(designWidth - 16 - token::controlHeight, (headerHeight - token::controlHeight) / 2, token::controlHeight, token::controlHeight);
    c->addAndMakeVisible(*settings);

    auto kitTab = std::make_unique<TabButton>(*style, "Kit");
    auto padsTab = std::make_unique<TabButton>(*style, "Pads");
    kitTab->setBounds(16, headerHeight, kitTab->getIdealWidth(), tabsHeight);
    padsTab->setBounds(kitTab->getRight() + 24, headerHeight, padsTab->getIdealWidth(), tabsHeight);
    auto customTab = std::make_unique<TabButton>(*style, "Custom");
    customTab->setBounds(padsTab->getRight() + 24, headerHeight, customTab->getIdealWidth(), tabsHeight);
    auto demoTab = std::make_unique<TabButton>(*style, "Demo");
    demoTab->setBounds(customTab->getRight() + 24, headerHeight, demoTab->getIdealWidth(), tabsHeight);
    demoTab->onClick = [this] { showView(View::demo); };
    c->addAndMakeVisible(*demoTab);
    kitTab->onClick = [this] { showView(View::kit); };
    padsTab->onClick = [this] { showView(View::pads); };
    customTab->onClick = [this] { showView(View::custom); };
    c->addAndMakeVisible(*kitTab);
    c->addAndMakeVisible(*padsTab);
    c->addAndMakeVisible(*customTab);

    auto stage = std::make_unique<Stage>(*c);
    stage->setBounds(stageArea);
    c->addAndMakeVisible(*stage);

    auto pads = std::make_unique<PadsPage>(*c);
    pads->setBounds(stageArea);
    c->addChildComponent(*pads);

    auto panel = std::make_unique<InstrumentPanel>(*c);
    panel->setBounds(panelArea);
    c->addAndMakeVisible(*panel);

    std::vector<std::unique_ptr<MixerStrip>> strips;

    for (int channel = 0; channel < dr::numChannels; ++channel)
    {
        auto strip = std::make_unique<MixerStrip>(*c, channel);
        strip->setBounds(mixerArea.getX() + channel * (stripWidth + stripGap), mixerArea.getY(), stripWidth, mixerArea.getHeight());
        c->addAndMakeVisible(*strip);
        strips.push_back(std::move(strip));
    }

    auto masterStrip = std::make_unique<MixerStrip>(*c, -1);
    masterStrip->setBounds(mixerArea.getRight() - stripWidth, mixerArea.getY(), stripWidth, mixerArea.getHeight());
    c->addAndMakeVisible(*masterStrip);
    strips.push_back(std::move(masterStrip));

    parts = std::make_unique<Parts>();
    parts->kitBar = std::move(kitBar);
    parts->master = std::move(master);
    parts->velocity = std::move(velocity);
    parts->readouts = std::move(readouts);
    parts->settings = std::move(settings);
    parts->kitTab = std::move(kitTab);
    parts->padsTab = std::move(padsTab);
    parts->stage = std::move(stage);
    parts->pads = std::move(pads);
    parts->panel = std::move(panel);
    parts->customTab = std::move(customTab);
    parts->demoTab = std::move(demoTab);

    // Made once the kit bar and panel it reaches for are in place.
    parts->custom = std::make_unique<CustomPage>(*c);
    parts->custom->setBounds(stageArea);
    c->addChildComponent(*parts->custom);
    parts->demo = std::make_unique<DemoPage>(*c);
    parts->demo->setBounds(stageArea);
    c->addChildComponent(*parts->demo);
    parts->strips = std::move(strips);

    // Over everything else, so made last.
    notice = std::make_unique<Notice>(*this, *style);
    notice->setBounds(0, 0, designWidth, designHeight);
    c->addChildComponent(*notice);

    showView(View::kit);
    choosePiece(snarePiece);

    const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
    const auto saved = drums.getPanelScale();
    setScale(saved > 0.0f ? saved : display != nullptr ? fitScale(display->userArea.getHeight()) : 1.0f);

    startTimerHz(30);
}

DrumsEditor::~DrumsEditor()
{
    stopTimer();
    // Nothing left on screen would say a pad is awaited.
    dr::InputMap::shared().stopLearning();
    notice = nullptr;
    parts = nullptr;
    content = nullptr;
}

void DrumsEditor::paint(juce::Graphics& g)
{
    g.fillAll(token::bg000);
}

void DrumsEditor::resized()
{
    content->setBounds(0, 0, designWidth, designHeight);
    content->setTransform(juce::AffineTransform::scale(scale));
}

void DrumsEditor::setScale(float newScale)
{
    scale = juce::jlimit(0.5f, 2.0f, newScale);
    setSize(juce::roundToInt(designWidth * scale), juce::roundToInt(designHeight * scale));
    resized();
}

void DrumsEditor::showSizeMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader(TRANS("Panel size"));
    menu.addItem(1, TRANS("Fit the screen"), true, drums.getPanelScale() <= 0.0f);

    for (size_t i = 0; i < getScaleChoices().size(); ++i)
    {
        const auto choice = getScaleChoices()[i];
        menu.addItem(static_cast<int>(i) + 2, juce::String(juce::roundToInt(choice * 100.0f)) + "%", true,
                     drums.getPanelScale() > 0.0f && juce::approximatelyEqual(choice, scale));
    }

    juce::Component::SafePointer<DrumsEditor> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(parts->settings.get()), [safe] (int chosen)
    {
        if (safe == nullptr || chosen == 0)
            return;

        if (chosen == 1)
        {
            const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(safe->getScreenBounds());
            safe->drums.setPanelScale(0.0f);
            safe->setScale(display != nullptr ? fitScale(display->userArea.getHeight()) : 1.0f);
        }
        else
        {
            const auto choice = getScaleChoices()[static_cast<size_t>(chosen - 2)];
            safe->drums.setPanelScale(choice);
            safe->setScale(choice);
        }
    });
}

void DrumsEditor::showView(View newView)
{
    view = newView;
    parts->stage->setVisible(view == View::kit);
    parts->pads->setVisible(view == View::pads);
    parts->custom->setVisible(view == View::custom);
    parts->demo->setVisible(view == View::demo);

    // A groove heard on the Demo tab stops when the tab is left.
    if (view != View::demo)
        drums.stopGroovePreview();
    parts->kitTab->selected = view == View::kit;
    parts->padsTab->selected = view == View::pads;
    parts->customTab->selected = view == View::custom;
    parts->demoTab->selected = view == View::demo;
    parts->kitTab->repaint();
    parts->padsTab->repaint();
    parts->customTab->repaint();
    parts->demoTab->repaint();

    if (view == View::custom)
        parts->custom->refresh();
}

int DrumsEditor::getSelectedVoice() const noexcept
{
    const auto& piece = getPieces()[static_cast<size_t>(selectedPiece)];
    return piece.voices[static_cast<size_t>(juce::jlimit(0, static_cast<int>(piece.voices.size()) - 1, articulation[static_cast<size_t>(selectedPiece)]))];
}

void DrumsEditor::choosePiece(int piece)
{
    if (! juce::isPositiveAndBelow(piece, static_cast<int>(numPieces)))
        return;

    const auto before = selectedPiece;
    const auto beforeVoice = getSelectedVoice();
    selectedPiece = piece;

    // Awaiting a key or a pad is for the drum on show: it follows the pick.
    if (keyListenVoice >= 0)
        keyListenVoice = getSelectedVoice();

    if (auto& map = dr::InputMap::shared(); map.getLearningVoice() >= 0 && map.getLearningVoice() != getSelectedVoice())
        map.startLearning(getSelectedVoice());

    parts->panel->update();
    parts->stage->repaintPiece(before);
    parts->stage->repaintPiece(piece);
    parts->pads->repaintVoice(beforeVoice);
    parts->pads->repaintVoice(getSelectedVoice());

    // The key letters on the pads follow the articulation.
    for (auto voice : getPieces()[static_cast<size_t>(piece)].voices)
        parts->pads->repaintVoice(voice);
}

void DrumsEditor::setArticulation(int piece, int index)
{
    if (! juce::isPositiveAndBelow(piece, static_cast<int>(numPieces))
        || ! juce::isPositiveAndBelow(index, static_cast<int>(getPieces()[static_cast<size_t>(piece)].voices.size())))
        return;

    articulation[static_cast<size_t>(piece)] = index;
    choosePiece(piece);
}

void DrumsEditor::selectVoice(int voice)
{
    const auto piece = pieceForVoice(voice);

    if (piece < 0)
        return;

    const auto& voices = getPieces()[static_cast<size_t>(piece)].voices;

    for (size_t i = 0; i < voices.size(); ++i)
        if (voices[i] == voice)
            articulation[static_cast<size_t>(piece)] = static_cast<int>(i);

    choosePiece(piece);
}

void DrumsEditor::strikePiece(int piece, float velocity)
{
    if (! juce::isPositiveAndBelow(piece, static_cast<int>(numPieces)))
        return;

    const auto& voices = getPieces()[static_cast<size_t>(piece)].voices;
    drums.strikeFromPanel(voices[static_cast<size_t>(juce::jlimit(0, static_cast<int>(voices.size()) - 1, articulation[static_cast<size_t>(piece)]))], velocity);
}

bool DrumsEditor::areKeysPlaying() const
{
    return PluginKeyboard::isInUse() && hasKeyboardFocus(true);
}

int DrumsEditor::voiceAt(juce::Point<int> position) const
{
    const auto inPage = [&] (const juce::Component& page) { return page.getLocalPoint(this, position.toFloat()); };

    if (parts->stage->isVisible())
    {
        const auto local = inPage(*parts->stage);

        if (parts->stage->getLocalBounds().toFloat().contains(local))
            if (const auto piece = pieceAt(kitImageArea(parts->stage->getLocalBounds().toFloat()), local); piece >= 0)
                return voicePlayedFor(getPieces()[static_cast<size_t>(piece)].voices.front());
    }

    if (parts->custom->isVisible())
        if (const auto voice = parts->custom->voiceAt(inPage(*parts->custom).toInt()); voice >= 0)
            return voice;

    if (parts->pads->isVisible())
    {
        const auto local = inPage(*parts->pads);

        if (parts->pads->getLocalBounds().toFloat().contains(local))
            if (const auto voice = padVoiceAt(parts->pads->getLocalBounds().toFloat(), local); voice >= 0)
                return voice;
    }

    return getSelectedVoice();
}

void DrumsEditor::dropFile(const juce::File& file, juce::Point<int> position)
{
    if (dr::canImport(file))
    {
        lastSampleFolder() = file.isDirectory() ? file : file.getParentDirectory();
        showImport(drums.importKit(file), file);
        parts->kitBar->refresh();
        parts->panel->update();
        return;
    }

    if (! isSampleFile(file))
    {
        tell(*this, { "DJR Drums", TRANS("Nothing to do with that file"),
                      TRANS("Drop an audio file onto a drum to give it that sample, or a folder, SFZ or SF2 file to make it the whole kit."),
                      {}, {}, true });
        return;
    }

    const auto voice = voiceAt(position);

    if (const auto error = drums.loadSample(voice, file); error.isNotEmpty())
    {
        tellCannotLoad(*this, error);
        return;
    }

    lastSampleFolder() = file.getParentDirectory();
    selectVoice(voice);
    parts->panel->update();
}

void DrumsEditor::chooseKitToImport(bool folder)
{
    chooser = std::make_unique<juce::FileChooser>(folder ? TRANS("A folder of drum samples") : TRANS("An SFZ or SF2 drum kit"),
                                                  lastSampleFolder(), folder ? juce::String() : juce::String("*.sfz;*.sf2"));
    const auto mode = juce::FileBrowserComponent::openMode
                     | (folder ? juce::FileBrowserComponent::canSelectDirectories : juce::FileBrowserComponent::canSelectFiles);

    juce::Component::SafePointer<DrumsEditor> safe(this);
    chooser->launchAsync(mode, [safe] (const juce::FileChooser& fc)
    {
        if (safe != nullptr && fc.getResult() != juce::File())
            safe->dropFile(fc.getResult(), {});
    });
}

bool DrumsEditor::isInterestedInFileDrag(const juce::StringArray& files)
{
    return files.size() == 1;
}

void DrumsEditor::filesDropped(const juce::StringArray& files, int x, int y)
{
    if (files.size() == 1)
        dropFile(juce::File(files[0]), { x, y });
}

bool DrumsEditor::isInterestedInDragSource(const SourceDetails& details)
{
    return details.description.toString().startsWith(BrowserPanel::fileDragPrefix);
}

void DrumsEditor::itemDropped(const SourceDetails& details)
{
    const auto text = details.description.toString();

    if (text.startsWith(BrowserPanel::fileDragPrefix))
        dropFile(juce::File(text.fromFirstOccurrenceOf(BrowserPanel::fileDragPrefix, false, false)), details.localPosition);
}

int DrumsEditor::voicePlayedFor(int voice) const
{
    const auto piece = pieceForVoice(voice);

    if (piece < 0)
        return voice;

    const auto& voices = getPieces()[static_cast<size_t>(piece)].voices;

    if (voices.front() != voice)
        return voice;

    return voices[static_cast<size_t>(juce::jlimit(0, static_cast<int>(voices.size()) - 1, articulation[static_cast<size_t>(piece)]))];
}

int DrumsEditor::keyPlaying(int voice) const
{
    const auto& map = dr::InputMap::shared();

    for (int owner = 0; owner < dr::numVoices; ++owner)
        if (const auto key = map.getKey(owner); key != dr::InputMap::noKey && voicePlayedFor(owner) == voice)
            return key;

    return 0;
}

void DrumsEditor::listenForKey(int voice)
{
    keyListenVoice = juce::isPositiveAndBelow(voice, static_cast<int>(dr::numVoices)) ? voice : -1;

    // The key has to come here, not to whatever had the focus.
    if (keyListenVoice >= 0)
    {
        dr::InputMap::shared().stopLearning();
        grabKeyboardFocus();
    }

    parts->panel->update();
    parts->stage->repaintHint();
}

void DrumsEditor::strikeVoice(int voice, float velocity)
{
    if (juce::isPositiveAndBelow(voice, static_cast<int>(dr::numVoices)))
        drums.strikeFromPanel(voice, velocity);
}

bool DrumsEditor::keyPressed(const juce::KeyPress& key)
{
    const auto mods = key.getModifiers();

    if (keyListenVoice >= 0)
    {
        const auto code = key.getKeyCode();

        if (code == juce::KeyPress::escapeKey)
            listenForKey(-1);
        else if (code == juce::KeyPress::backspaceKey || code == juce::KeyPress::deleteKey)
        {
            dr::InputMap::shared().setKey(keyListenVoice, dr::InputMap::noKey);
            listenForKey(-1);
        }
        else if (! mods.isCtrlDown() && ! mods.isAltDown() && ! mods.isCommandDown() && dr::InputMap::isUsableKey(code))
        {
            dr::InputMap::shared().setKey(keyListenVoice, code);
            // Held from setting it, it would strike straight away otherwise.
            keysDown.insert(dr::InputMap::normaliseKey(code));
            listenForKey(-1);
        }

        return true;
    }

    if (! areKeysPlaying())
        return false;

    if (mods.isCtrlDown() || mods.isAltDown() || mods.isCommandDown())
        return false;

    const auto code = dr::InputMap::normaliseKey(key.getKeyCode());
    const auto voice = dr::InputMap::shared().voiceForKey(code);

    if (voice < 0)
        return false;

    // Held down, a key repeats: only its first press strikes.
    if (keysDown.insert(code).second)
        strikeVoice(voicePlayedFor(voice), mods.isShiftDown() ? 0.5f : 0.9f);

    return true;
}

bool DrumsEditor::keyStateChanged(bool)
{
    for (auto it = keysDown.begin(); it != keysDown.end();)
        it = juce::KeyPress::isKeyCurrentlyDown(*it) ? std::next(it) : keysDown.erase(it);

    return false;
}

void DrumsEditor::timerCallback()
{
    content->collectHits();

    // A sample loaded, taken off or imported: the pads mark which have one.
    if (drums.getSampleVersion() != shownSampleVersion)
    {
        shownSampleVersion = drums.getSampleVersion();
        parts->pads->repaint();
        parts->kitBar->refresh();
    }

    // The Custom page follows the kit, the samples and the Mix knobs.
    if (parts->custom->isVisible())
        parts->custom->refresh();

    if (parts->demo->isVisible())
        parts->demo->refresh();

    // A key given or a pad learned, here or in another kit's panel.
    if (const auto& map = dr::InputMap::shared(); map.getVersion() != shownMapVersion || map.getLearningVoice() != shownLearning)
    {
        shownMapVersion = map.getVersion();
        shownLearning = map.getLearningVoice();
        parts->stage->repaint();
        parts->pads->repaint();
    }

    for (auto voice : content->flashesChanged())
    {
        if (parts->stage->isVisible())
            parts->stage->repaintPiece(pieceForVoice(voice));

        if (parts->pads->isVisible())
            parts->pads->repaintVoice(voice);
    }

    parts->kitBar->refresh();
    parts->master->refresh();
    parts->velocity->refresh();
    parts->panel->update();
    parts->readouts->update(drums.takeOutputPeak(0), drums.takeOutputPeak(1));

    const auto currentChannel = dr::channelForVoice(getSelectedVoice());

    for (size_t i = 0; i < parts->strips.size(); ++i)
    {
        auto& strip = *parts->strips[i];
        const auto peak = strip.isMaster() ? 0.0f : drums.takeChannelPeak(static_cast<int>(i));
        strip.update(strip.isMaster() ? parts->readouts->lastPeak() : peak, ! strip.isMaster() && static_cast<int>(i) == currentChannel);
    }

    // The hint under the kit says whether the keys play; it changes when the
    // keyboard button or the focus does.
    const auto keys = areKeysPlaying();

    if (keys != keysShown)
    {
        keysShown = keys;
        parts->stage->repaintHint();
    }
}

} // namespace djr
