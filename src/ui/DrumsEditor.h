#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <memory>
#include <set>
#include <vector>

namespace djr
{

class DrumsProcessor;
namespace drums { struct ImportResult; }

/** DJR Drums' front panel, drawn to the DJR Drum design (see assets/drums).

    Along the top the kit, the master and the output; then three pages - Kit,
    the drawn drum set where clicking a drum plays it and picks it; Pads, a
    grid of every voice; and Custom, the kit library and each drum's sample -
    beside the knobs of the drum picked; and along the
    bottom a mixer strip for each drum and the master. Laid out at 1100 by 740
    and drawn larger or smaller as a whole, to suit the screen.
*/
class DrumsEditor final : public juce::AudioProcessorEditor,
                          public juce::FileDragAndDropTarget,
                          public juce::DragAndDropTarget,
                          private juce::Timer
{
public:
    static constexpr int designWidth = 1100;
    static constexpr int designHeight = 740;

    explicit DrumsEditor(DrumsProcessor& processorToEdit);
    ~DrumsEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool keyStateChanged(bool isKeyDown) override;

    enum class View { kit, pads, custom, demo };
    void showView(View view);
    View getView() const noexcept { return view; }

    /** Picks the drum the voice belongs to, on the articulation that plays it. */
    void selectVoice(int voice);
    int getSelectedVoice() const noexcept;
    /** Plays a drum the way clicking it does: on the articulation it is set to. */
    void strikePiece(int piece, float velocity);

    // Size ---------------------------------------------------------------------
    /** What the panel can be drawn at, as a fraction of its own size. */
    static const std::array<float, 6>& getScaleChoices();
    /** The largest scale up to 1 that leaves the panel and its window on a
        screen area `screenHeight` tall, so it opens whole on a laptop.
    */
    static float fitScale(int screenHeight);
    void setScale(float scale);
    float getScale() const noexcept { return scale; }

    // What the panel is made of: static, so it can be checked without a window.
    /** A drum as the panel shows it: one or more voices, one per articulation. */
    struct Piece
    {
        const char* name;
        /** The panel's title for it: name, size and material. */
        const char* title;
        std::vector<int> voices;
        std::vector<const char*> articulations;
        /** Where it is in the kit picture, in percent of the picture; a piece
            with no width is not in the picture, only on the Pads page.
        */
        float left, top, width, height;
        bool round;
    };

    enum PieceId
    {
        kickPiece = 0, snarePiece, hatPiece, tom1Piece, tom2Piece, floorPiece,
        crash1Piece, crash2Piece, ridePiece, clapPiece, percPiece,
        numPieces
    };

    static const std::array<Piece, numPieces>& getPieces();
    static int pieceForVoice(int voice);
    /** The picture in a Kit page `stage` big: as tall as it, in the middle. */
    static juce::Rectangle<float> kitImageArea(juce::Rectangle<float> stage);
    static juce::Rectangle<float> pieceBounds(juce::Rectangle<float> image, int piece);
    /** The piece under `point` in a picture drawn at `image`, or -1. */
    static int pieceAt(juce::Rectangle<float> image, juce::Point<float> point);

    static constexpr int padColumns = 5;
    static constexpr int padRows = 3;
    /** The voice on each pad of the grid, top row first; -1 for an empty one. */
    static const std::array<int, padColumns * padRows>& getPadOrder();
    static juce::Rectangle<float> padBounds(juce::Rectangle<float> area, int cell);
    /** The voice under `point` in a Pads page filling `area`, or -1. */
    static int padVoiceAt(juce::Rectangle<float> area, juce::Point<float> point);

    /** Whether the computer keys play the kit: only while the plugin window's
        keyboard button has handed them over and the panel has the focus.
    */
    bool areKeysPlaying() const;

    // Keys and pads (the map is drums::InputMap::shared()) --------------------
    /** What a key given to `voice` plays: the drum's articulation as set on the
        panel when it is the drum's first voice - the snare's key plays the
        sidestick once that is picked - otherwise `voice` itself.
    */
    int voicePlayedFor(int voice) const;
    /** The key that plays `voice` now, or 0. */
    int keyPlaying(int voice) const;
    /** The next key pressed becomes `voice`'s - Backspace takes its key away,
        Escape gives up. -1 stops listening.
    */
    void listenForKey(int voice);
    int getKeyListenVoice() const noexcept { return keyListenVoice; }
    /** Plays one voice as a click on its pad does. */
    void strikeVoice(int voice, float velocity);

    // Samples ------------------------------------------------------------------
    /** The voice a file dropped at `position` (in the editor's own
        coordinates) goes to: the drum or pad under it, else the drum shown.
    */
    int voiceAt(juce::Point<int> position) const;
    /** What a drop does: a folder, SFZ or SF2 becomes the kit; an audio file
        the sample of the drum it lands on. Says so when it cannot.
    */
    void dropFile(const juce::File& file, juce::Point<int> position);
    /** Lets the user pick a folder, or an SFZ or SF2 file, to import as the kit. */
    void chooseKitToImport(bool folder);

    // Notices ------------------------------------------------------------------
    /** A message drawn on the panel itself, over everything until closed, in
        place of the system's message boxes. `kicker` is the small line over
        `heading`; `command`, when given, sits in a box with a Copy button
        between `message` and `after`.
    */
    struct Message
    {
        juce::String kicker, heading, message, command, after;
        bool problem = false;
    };
    void showMessage(const Message& message);
    /** What importing `source` did: every drum and the file it plays now,
        what could not be read, what was left out, and a way to keep it.
    */
    void showImport(const drums::ImportResult& result, const juce::File& source);
    /** Asks for a name on the panel and keeps the kit as one of the user's. */
    void askKitName();
    bool isShowingNotice() const;

    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;
    bool isInterestedInDragSource(const SourceDetails& details) override;
    void itemDropped(const SourceDetails& details) override;

    class Knob;
    class Fader;
    struct Style;

private:
    class Content;
    class KitBar;
    class TabButton;
    class Stage;
    class PadsPage;
    class CustomPage;
    class DemoPage;
    class InstrumentPanel;
    class MixerStrip;
    class Readouts;
    class IconButton;
    class Notice;
    struct Parts;

    void timerCallback() override;
    void choosePiece(int piece);
    void setArticulation(int piece, int articulation);
    void showSizeMenu();

    DrumsProcessor& drums;
    std::unique_ptr<Style> style;
    std::unique_ptr<Content> content;
    std::unique_ptr<Parts> parts;
    std::unique_ptr<Notice> notice;
    View view = View::kit;
    float scale = 1.0f;

    int selectedPiece = snarePiece;
    std::array<int, numPieces> articulation {};
    std::set<int> keysDown;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::uint32 shownSampleVersion = 0;
    int keyListenVoice = -1;
    juce::uint32 shownMapVersion = 0;
    int shownLearning = -1;
    bool keysShown = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DrumsEditor)
};

} // namespace djr
