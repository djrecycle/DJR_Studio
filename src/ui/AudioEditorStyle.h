#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace djr
{

/** DJR Audio Editor's own look: the colours, type and icons of its design.

    The editor is drawn to one design, sizes in pixels as the design gives
    them, rather than to the shell's scaled-down type - the waveform window is
    read at a glance while playing, and the design was made for that. The
    accent alone follows the app's theme.
*/
namespace EditorStyle
{
    // Surfaces
    inline juce::Colour root()        { return juce::Colour(0xff1a1918); }
    inline juce::Colour toolbar()     { return juce::Colour(0xff232427); }
    inline juce::Colour divider()     { return juce::Colour(0xff32363e); }
    inline juce::Colour control()     { return juce::Colour(0xff2d3139); }
    inline juce::Colour chipBorder()  { return juce::Colour(0xff30343c); }
    inline juce::Colour pillBorder()  { return juce::Colour(0xff383d49); }
    inline juce::Colour strip()       { return juce::Colour(0xff1c1d1c); }
    inline juce::Colour field()       { return juce::Colour(0xff1f2022); }
    inline juce::Colour wave()        { return juce::Colour(0xff1f2022); }
    inline juce::Colour grid()        { return juce::Colour(0xff2f343c); }
    inline juce::Colour tickMajor()   { return juce::Colour(0xff3b404b); }
    inline juce::Colour waveform()    { return juce::Colour(0xffc9d6ec).withAlpha(0.82f); }
    inline juce::Colour meterTrack()  { return juce::Colour(0xff121315); }
    inline juce::Colour popover()     { return juce::Colour(0xff282a32); }

    // Text
    inline juce::Colour text()        { return juce::Colour(0xffecf3ff); }
    inline juce::Colour soft()        { return juce::Colour(0xffc3cee0); }
    inline juce::Colour label()       { return juce::Colour(0xff8d99b2); }

    inline juce::Colour record()      { return juce::Colour(0xffff4f7b); }
    juce::Colour accent();

    /** The design's faces at the design's pixel sizes: `px` is the CSS
        font-size, so 12 here is what 12px is there. */
    juce::Font sans(float px, int weight = 400);
    juce::Font condensed(float px);
    juce::Font mono(float px, int weight = 400);
    /** The small upper-case labels - "SAMPLE RATE", "CURSOR". */
    juce::Font caps(float px = 9.0f);

    /** How wide a caption draws, its letter spacing included. */
    int captionWidth(const juce::String& text);
    /** Draws `text` upper-cased in the caption style. */
    void drawCaption(juce::Graphics& g, const juce::String& text, juce::Rectangle<int> area,
                     juce::Justification justification = juce::Justification::centredLeft);

    enum class Glyph
    {
        none, play, pause, stop, loop, load, exportFile, send, undo, redo, cut, copy, paste, remove, trim, silence,
        insertSilence, detect, normalise, gain, reverse, fadeIn, fadeOut, pitchShift, timeStretch,
        swapChannels, mono, declick, dcCenter, noise, snap, zoomSelection, zoomOut, zoomIn, close, pencil, flag, chords, envelope, region, slice, gate, denoise, noiseProfile, spectrum, toNotes,
        // The note editor's.
        editNotes, back, mainTool, pitchTool, formantTool, amplitudeTool, timingTool, separationTool, sibilantTool,
        correctPitch, quantizeTime, leveling, reset
    };

    /** The icon, in a 24 by 24 box, as an outline ready to fill. */
    const juce::Path& glyphPath(Glyph glyph);
    void drawGlyph(juce::Graphics& g, Glyph glyph, juce::Rectangle<float> area, juce::Colour colour);

    /** A small strip meter: green, cyan, amber, red, as the design's. */
    void drawStripMeter(juce::Graphics& g, juce::Rectangle<float> area, float position);
}

/** A button as the editor's design draws them: a square icon chip, or a pill
    with a label and an icon, or the record button with its red light.
*/
class EditorButton final : public juce::Button
{
public:
    enum class Kind { chip, pill, dropdown, record };

    EditorButton(const juce::String& name, Kind kind, EditorStyle::Glyph glyph = EditorStyle::Glyph::none,
                 const juce::String& text = {});

    void setGlyph(EditorStyle::Glyph newGlyph);
    /** Accent label and border: a mode that is on (Loop, Append). */
    void setOn(bool on);
    bool isOn() const noexcept { return on; }
    /** Accent fill and a dark icon: the snap that is on. */
    void setFilled(bool filled);
    /** The brighter label the design gives the actions that matter most. */
    void setBright(bool bright);
    /** Record turned into Stop, with the time it has been running. */
    void setRecording(bool recording, const juce::String& time = {});
    void setGlyphSize(float size);
    void setMinimumWidth(int width);

    int getPreferredWidth() const;

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override;

private:
    Kind kind;
    EditorStyle::Glyph glyph;
    bool on = false, filled = false, bright = false, recording = false;
    juce::String recordingTime;
    float glyphSize = 17.0f;
    int minimumWidth = 0;
};

} // namespace djr
