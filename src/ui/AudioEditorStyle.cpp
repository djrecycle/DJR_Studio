#include "AudioEditorStyle.h"

#include "Theme.h"

#include <map>

namespace djr
{

namespace
{
    juce::String pick(const juce::StringArray& candidates, const juce::String& fallback)
    {
        static const auto available = juce::Font::findAllTypefaceNames();

        for (const auto& candidate : candidates)
            if (available.contains(candidate))
                return candidate;

        return fallback;
    }

    juce::String styleFor(int weight)
    {
        if (weight >= 800) return "ExtraBold";
        if (weight >= 700) return "Bold";
        if (weight >= 600) return "SemiBold";
        if (weight >= 500) return "Medium";
        return "Regular";
    }

    juce::Font face(const juce::String& family, float px, int weight)
    {
        const auto style = styleFor(weight);
        juce::Font font(juce::FontOptions(family, style, 10.0f).withPointHeight(px));

        // A family without that weight answers with its regular one; bold is
        // still closer to what was asked than regular is.
        if (weight >= 600 && ! font.getTypefaceStyle().containsIgnoreCase(style))
            font = juce::Font(juce::FontOptions(family, px, juce::Font::bold).withPointHeight(px));

        return font;
    }

    /** The design's icons: 24 by 24, a 1.7 wide stroke with round ends -
        or, for play and stop, filled. */
    struct GlyphSource
    {
        const char* path;
        bool filled;
    };

    GlyphSource sourceFor(EditorStyle::Glyph glyph)
    {
        using G = EditorStyle::Glyph;

        switch (glyph)
        {
            case G::play:          return { "M7 4v16l13-8z", true };
            case G::pause:         return { "M7 5h3v14H7zM14 5h3v14h-3z", true };
            case G::stop:          return { "M6 5h12a1 1 0 0 1 1 1v12a1 1 0 0 1-1 1H6a1 1 0 0 1-1-1V6a1 1 0 0 1 1-1z", true };
            case G::loop:          return { "M4 12a6 6 0 0 1 6-6h8M15 3l3 3-3 3M20 12a6 6 0 0 1-6 6H6M9 21l-3-3 3-3", false };
            case G::load:          return { "M3 6h6l2 2h10v11H3z", false };
            case G::exportFile:    return { "M12 15V3M7 8l5-5 5 5M4 15v5h16v-5", false };
            case G::send:          return { "M4 12h11M11 6l6 6-6 6M20 5v14", false };
            case G::undo:          return { "M9 14 4 9l5-5M4 9h10a6 6 0 0 1 0 12h-3", false };
            case G::redo:          return { "M15 14l5-5-5-5M20 9H10a6 6 0 0 0 0 12h3", false };
            case G::cut:           return { "M8.5 16 18 4M15.5 16 6 4M9 18a3 3 0 1 1-6 0 3 3 0 0 1 6 0zM21 18a3 3 0 1 1-6 0 3 3 0 0 1 6 0z", false };
            case G::copy:          return { "M8 8h12v12H8zM16 8V4H4v12h4", false };
            case G::paste:         return { "M6 5h12v16H6zM9 5V3h6v2M9 11h6M9 15h4", false };
            case G::remove:        return { "M4 7h16M9 7V4h6v3M6 7l1 13h10l1-13", false };
            case G::trim:          return { "M6 3v15h15M3 6h15v15", false };
            case G::silence:       return { "M4 9h4l5-4v14l-5-4H4zM16 9l5 6M21 9l-5 6", false };
            case G::insertSilence: return { "M4 12h4M16 12h4M10 5v14M14 5v14", false };
            case G::detect:        return { "M16 16l5 5M17 10a7 7 0 1 1-14 0 7 7 0 0 1 14 0zM10 7v6M7.5 9.5 10 7l2.5 2.5", false };
            case G::normalise:     return { "M3 4h18M6 20V10M10 20V6M14 20V5M18 20V9", false };
            case G::gain:          return { "M3 13h2l2-4 2 8 2-6 2 4h1M18 20V5M15 8l3-3 3 3", false };
            case G::reverse:       return { "M20 7H6M9 4 6 7l3 3M4 17h14M15 14l3 3-3 3", false };
            case G::fadeIn:        return { "M3 19h18M3 19C9 19 13 5 21 5", false };
            case G::fadeOut:       return { "M3 19h18M3 5c8 0 12 14 18 14", false };
            case G::pitchShift:    return { "M2 15c2-6 4-6 6 0s4 6 6 0M19 4v10M16 7l3-3 3 3M16 11l3 3 3-3", false };
            case G::timeStretch:   return { "M3 12h18M7 8l-4 4 4 4M17 8l4 4-4 4", false };
            case G::swapChannels:  return { "M4 8h14M14 4l4 4-4 4M20 16H6M10 12l-4 4 4 4", false };
            case G::mono:          return { "M4 6c6 0 6 6 10 6M4 18c6 0 6-6 10-6M14 12h6", false };
            case G::declick:       return { "M12 3v4M12 17v4M3 12h4M17 12h4M6 6l2.5 2.5M15.5 15.5 18 18M6 18l2.5-2.5M15.5 8.5 18 6", false };
            // Not in the design: drawn in its manner, a wave pulled back onto
            // the middle line, and a scatter of noise.
            case G::dcCenter:      return { "M3 12h18M5 7c2 0 2 10 4 10s2-10 4-10 2 10 4 10 2-10 4-10", false };
            case G::noise:         return { "M2 12l2-5 2 9 2-11 2 13 2-8 2 6 2-10 2 12 2-7 2 3", false };
            case G::snap:          return { "M6 4v7a6 6 0 0 0 12 0V4h-4v7a2 2 0 0 1-4 0V4z", false };
            case G::zoomSelection: return { "M3 7V3h4M17 3h4v4M21 17v4h-4M7 21H3v-4M9 12h6", false };
            case G::zoomOut:       return { "M16 16l5 5M17 11a6 6 0 1 1-12 0 6 6 0 0 1 12 0zM8 11h6", false };
            case G::zoomIn:        return { "M16 16l5 5M17 11a6 6 0 1 1-12 0 6 6 0 0 1 12 0zM8 11h6M11 8v6", false };
            case G::close:         return { "M6 6l12 12M18 6 6 18", false };
            case G::pencil:        return { "M4 20h4L19 9l-4-4L4 16z", false };
            case G::flag:          return { "M5 21V4M5 4h12l-3 4 3 4H5", false };
            // Not in the design: a pair of beamed notes, one sounding with another.
            case G::chords:        return { "M8 18V6l10-2v12M8 18a3 3 0 1 1-6 0 3 3 0 0 1 6 0zM18 16a3 3 0 1 1-6 0 3 3 0 0 1 6 0z", false };
            // Not in the design: a curve with three handles on it.
            case G::envelope:      return { "M3 18c4 0 5-12 9-12s5 12 9 12M3 18h.01M12 6h.01M21 18h.01", false };
            // Not in the design: a span between two brackets, and a strip cut in pieces.
            case G::region:        return { "M8 5H5v14h3M16 5h3v14h-3M9 12h6", false };
            case G::slice:         return { "M3 6h18v12H3zM9 6v12M15 6v12", false };
            // Not in the design: a gate between two levels, a sparkle for cleaned sound,
            // a squiggle for a sample of noise, and the bars of a spectrum.
            case G::gate:          return { "M3 8h18M3 16h18M7 8v8M17 8v8M12 5v3M12 16v3", false };
            case G::denoise:       return { "M12 3v5M12 16v5M3 12h5M16 12h5M6 6l3 3M15 15l3 3M6 18l3-3M15 9l3-3", false };
            case G::noiseProfile:  return { "M3 12h3l2-6 3 12 3-9 2 3h5", false };
            case G::spectrum:      return { "M5 20V13M9 20V6M13 20V10M17 20V4M21 20V12", false };
            // Not in the design: the bars of a piano roll.
            case G::toNotes:       return { "M3 6h8M9 11h11M5 16h7M14 16h6", false };
            // The note editor's, from its design: notes at their heights, and its seven tools.
            case G::editNotes:      return { "M3 8h7M8 14h9M5 19h5M14 5h7", false };
            case G::back:           return { "M15 6l-6 6 6 6", false };
            case G::mainTool:       return { "M5 3l13 7.5-5.5 1.8-2 5.7z", false };
            case G::pitchTool:      return { "M12 3v18M8 7l4-4 4 4M8 17l4 4 4-4", false };
            case G::formantTool:    return { "M3 16c3 0 3-8 6-8s3 8 6 8 3-5 6-5", false };
            case G::amplitudeTool:  return { "M4 9h4l5-4v14l-5-4H4zM17 9a4 4 0 0 1 0 6", false };
            case G::timingTool:     return { "M3 12h18M7 8l-4 4 4 4M17 8l4 4-4 4", false };
            case G::separationTool: return { "M12 3v18M4 8h5v8H4zM15 8h5v8h-5z", false };
            case G::sibilantTool:   return { "M16 8c0-2-2-3-4-3s-4 1-4 3c0 4 8 3 8 7 0 2-2 3-4 3s-4-1-4-3", false };
            case G::correctPitch:   return { "M4 7h10M4 17h6M18 4v6M15 7h6M16 14l4 4m0-4l-4 4", false };
            case G::quantizeTime:   return { "M4 4v16M10 4v16M16 4v16M20 8l-4 4 4 4", false };
            case G::leveling:       return { "M3 12h18M6 8v8M10 6v12M14 9v6M18 7v10", false };
            case G::reset:          return { "M4 12a8 8 0 1 0 8-8H7M8 1 5 4l3 3", false };
            case G::none:
            default:               return { "", false };
        }
    }
}

juce::Colour EditorStyle::accent()
{
    return Theme::accent();
}

juce::Font EditorStyle::sans(float px, int weight)
{
    static const auto family = pick({ "Barlow", "Inter", "DejaVu Sans" }, juce::Font::getDefaultSansSerifFontName());
    return face(family, px, weight);
}

juce::Font EditorStyle::condensed(float px)
{
    static const auto family = pick({ "Barlow Condensed", "Inter Display", "Inter", "DejaVu Sans Condensed" },
                                    juce::Font::getDefaultSansSerifFontName());
    return face(family, px, 700);
}

juce::Font EditorStyle::mono(float px, int weight)
{
    static const auto family = pick({ "JetBrains Mono", "JetBrainsMono Nerd Font Mono", "JetBrainsMono Nerd Font",
                                      "DejaVu Sans Mono" },
                                    juce::Font::getDefaultMonospacedFontName());
    return face(family, px, weight);
}

juce::Font EditorStyle::caps(float px)
{
    return sans(px, 700).withExtraKerningFactor(0.13f);
}

int EditorStyle::captionWidth(const juce::String& text)
{
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(caps(), text.toUpperCase(), 0.0f, 0.0f);
    return juce::roundToInt(std::ceil(glyphs.getBoundingBox(0, -1, true).getWidth())) + 3;
}

void EditorStyle::drawCaption(juce::Graphics& g, const juce::String& text, juce::Rectangle<int> area,
                              juce::Justification justification)
{
    g.setColour(label());
    g.setFont(caps());
    g.drawText(text.toUpperCase(), area, justification, false);
}

const juce::Path& EditorStyle::glyphPath(Glyph glyph)
{
    static std::map<Glyph, juce::Path> cache;

    if (const auto found = cache.find(glyph); found != cache.end())
        return found->second;

    const auto source = sourceFor(glyph);
    auto shape = juce::Drawable::parseSVGPath(source.path);
    juce::Path outline;

    if (source.filled)
        outline = shape;
    else
        juce::PathStrokeType(1.7f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)
            .createStrokedPath(outline, shape);

    return cache[glyph] = outline;
}

void EditorStyle::drawGlyph(juce::Graphics& g, Glyph glyph, juce::Rectangle<float> area, juce::Colour colour)
{
    if (glyph == Glyph::none || area.isEmpty())
        return;

    const auto scale = juce::jmin(area.getWidth(), area.getHeight()) / 24.0f;
    const auto& path = glyphPath(glyph);
    g.setColour(colour);
    g.fillPath(path, juce::AffineTransform::scale(scale)
                         .translated(area.getCentreX() - 12.0f * scale, area.getCentreY() - 12.0f * scale));
}

void EditorStyle::drawStripMeter(juce::Graphics& g, juce::Rectangle<float> area, float position)
{
    juce::Graphics::ScopedSaveState state(g);
    juce::Path rounded;
    rounded.addRoundedRectangle(area, area.getHeight() * 0.5f);
    g.reduceClipRegion(rounded);

    g.setColour(meterTrack());
    g.fillRect(area);

    const auto lit = area.withWidth(area.getWidth() * juce::jlimit(0.0f, 1.0f, position));
    const struct { float from, to; juce::uint32 colour; } bands[] = {
        { 0.0f, 0.62f, 0xff44ff9a }, { 0.62f, 0.80f, 0xff19d7ff }, { 0.80f, 0.92f, 0xffffc857 }, { 0.92f, 1.0f, 0xffff4f7b }
    };

    for (const auto& band : bands)
    {
        const auto left = area.getX() + band.from * area.getWidth();
        const auto right = juce::jmin(lit.getRight(), area.getX() + band.to * area.getWidth());

        if (right > left)
        {
            g.setColour(juce::Colour(band.colour));
            g.fillRect(juce::Rectangle<float>(left, area.getY(), right - left, area.getHeight()));
        }
    }
}

//==============================================================================
EditorButton::EditorButton(const juce::String& name, Kind buttonKind, EditorStyle::Glyph buttonGlyph,
                           const juce::String& text)
    : juce::Button(name), kind(buttonKind), glyph(buttonGlyph)
{
    setButtonText(text);

    if (kind == Kind::chip)
        setTooltip(name);

    if (glyph == EditorStyle::Glyph::play || glyph == EditorStyle::Glyph::stop)
        glyphSize = glyph == EditorStyle::Glyph::play ? 14.0f : 12.0f;

    if (kind == Kind::pill || kind == Kind::dropdown || kind == Kind::record)
        glyphSize = 14.0f;

    if (kind == Kind::record || kind == Kind::dropdown)
        minimumWidth = 92;

    // A click leaves the keys with the editor, where its shortcuts are.
    setWantsKeyboardFocus(false);
    setMouseClickGrabsKeyboardFocus(false);
}

void EditorButton::setGlyph(EditorStyle::Glyph newGlyph) { glyph = newGlyph; repaint(); }
void EditorButton::setOn(bool shouldBeOn) { if (on != shouldBeOn) { on = shouldBeOn; repaint(); } }
void EditorButton::setFilled(bool shouldBeFilled) { if (filled != shouldBeFilled) { filled = shouldBeFilled; repaint(); } }
void EditorButton::setBright(bool shouldBeBright) { bright = shouldBeBright; repaint(); }
void EditorButton::setGlyphSize(float size) { glyphSize = size; repaint(); }
void EditorButton::setMinimumWidth(int width) { minimumWidth = width; }

void EditorButton::setRecording(bool isRecording, const juce::String& time)
{
    if (recording == isRecording && recordingTime == time)
        return;

    recording = isRecording;
    recordingTime = time;
    repaint();
}

int EditorButton::getPreferredWidth() const
{
    if (kind == Kind::chip)
        return 30;

    const auto font = EditorStyle::sans(12.0f, 600);
    auto width = 18 + juce::roundToInt(juce::GlyphArrangement::getStringWidth(font, getButtonText()));

    if (glyph != EditorStyle::Glyph::none)
        width += juce::roundToInt(glyphSize) + 6;

    if (kind == Kind::record)
    {
        width = 18 + 16 + juce::roundToInt(juce::GlyphArrangement::getStringWidth(EditorStyle::sans(12.0f, 800),
                                                                                  recording ? "STOP" : "RECORD"));

        if (recording)
            width += 4 + juce::roundToInt(juce::GlyphArrangement::getStringWidth(EditorStyle::mono(11.0f), recordingTime));
    }

    if (kind == Kind::dropdown)
        width += 16;

    return juce::jmax(minimumWidth, width);
}

void EditorButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    using namespace EditorStyle;

    auto bounds = getLocalBounds().toFloat().reduced(0.5f);
    const auto enabled = isEnabled();
    const auto alpha = enabled ? 1.0f : 0.38f;

    auto fill = control();
    auto border = kind == Kind::chip ? chipBorder() : pillBorder();
    auto ink = bright ? EditorStyle::text() : soft();

    if (kind == Kind::dropdown)
        fill = strip();

    if (on)
        ink = border = accent();

    if (filled)
    {
        fill = border = accent();
        ink = root();
    }

    if (kind == Kind::record && recording)
    {
        fill = border = record();
        ink = root();
    }

    if (enabled && ! filled && ! (kind == Kind::record && recording))
    {
        if (down)
            fill = fill.darker(0.25f);
        else if (highlighted)
            fill = fill.brighter(0.12f);
    }
    else if (enabled && down)
        fill = fill.darker(0.15f);

    g.setColour(fill.withMultipliedAlpha(alpha));
    g.fillRoundedRectangle(bounds, 6.0f);
    g.setColour(border.withMultipliedAlpha(alpha));
    g.drawRoundedRectangle(bounds, 6.0f, 1.0f);

    ink = ink.withMultipliedAlpha(alpha);

    if (kind == Kind::chip)
    {
        drawGlyph(g, glyph, bounds.withSizeKeepingCentre(glyphSize, glyphSize), ink);
        return;
    }

    if (kind == Kind::record)
    {
        const auto label = recording ? TRANS("STOP") : TRANS("RECORD");
        const auto labelFont = sans(12.0f, recording ? 800 : 600);
        const auto timeFont = mono(11.0f);
        const auto labelWidth = juce::GlyphArrangement::getStringWidth(labelFont, label);
        const auto timeWidth = recording ? juce::GlyphArrangement::getStringWidth(timeFont, recordingTime) + 4.0f : 0.0f;
        const auto mark = recording ? 9.0f : 10.0f;
        const auto total = mark + 6.0f + labelWidth + timeWidth;
        auto x = bounds.getCentreX() - total * 0.5f;
        const auto cy = bounds.getCentreY();

        if (recording)
        {
            g.setColour(root());
            g.fillRoundedRectangle(x, cy - mark * 0.5f, mark, mark, 2.0f);
        }
        else
        {
            g.setColour(record().withAlpha(0.22f * alpha));
            g.fillEllipse(x - 3.0f, cy - mark * 0.5f - 3.0f, mark + 6.0f, mark + 6.0f);
            g.setColour(record().withMultipliedAlpha(alpha));
            g.fillEllipse(x, cy - mark * 0.5f, mark, mark);
        }

        x += mark + 6.0f;
        g.setColour(recording ? root() : EditorStyle::text().withMultipliedAlpha(alpha));
        g.setFont(labelFont);
        g.drawText(label, juce::Rectangle<float>(x, bounds.getY(), labelWidth + 2.0f, bounds.getHeight()),
                   juce::Justification::centredLeft, false);

        if (recording)
        {
            g.setFont(timeFont);
            g.drawText(recordingTime, juce::Rectangle<float>(x + labelWidth + 4.0f, bounds.getY(), timeWidth, bounds.getHeight()),
                       juce::Justification::centredLeft, false);
        }

        return;
    }

    if (kind == Kind::dropdown)
    {
        auto area = bounds.reduced(9.0f, 0.0f);
        g.setColour(label().withMultipliedAlpha(alpha));
        g.setFont(sans(12.0f));
        g.drawText(juce::String::fromUTF8("\xe2\x96\xbe"), area.removeFromRight(10.0f), juce::Justification::centredRight, false);
        g.setColour((bright ? EditorStyle::text() : soft()).withMultipliedAlpha(alpha));
        g.setFont(mono(11.0f, 500));
        g.drawText(getButtonText(), area, juce::Justification::centredLeft, true);
        return;
    }

    // A pill: the icon, then the label, centred together.
    const auto font = sans(12.0f, 600);
    const auto textWidth = juce::GlyphArrangement::getStringWidth(font, getButtonText());
    const auto hasGlyph = glyph != EditorStyle::Glyph::none;
    const auto total = textWidth + (hasGlyph ? glyphSize + 6.0f : 0.0f);
    auto x = bounds.getCentreX() - total * 0.5f;

    if (hasGlyph)
    {
        drawGlyph(g, glyph, juce::Rectangle<float>(x, bounds.getCentreY() - glyphSize * 0.5f, glyphSize, glyphSize), ink);
        x += glyphSize + 6.0f;
    }

    g.setColour(ink);
    g.setFont(font);
    g.drawText(getButtonText(), juce::Rectangle<float>(x, bounds.getY(), textWidth + 2.0f, bounds.getHeight()),
               juce::Justification::centredLeft, false);
}

} // namespace djr
