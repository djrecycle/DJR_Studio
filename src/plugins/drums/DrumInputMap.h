#pragma once

#include "DrumEngine.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>

namespace djr::drums
{

/** Which computer key and which controller pad play each drum.

    One map for the whole app, not one per project or kit: the keys are under
    the user's hands and the pads are on their controller, neither of which
    changes with the song. A key is a key code (letters upper-case); a pad is
    the channel and note it sends, as padSource() packs them. Each key and
    each pad plays at most one drum - giving one to a drum takes it from
    whichever drum had it.

    Message thread only. Whoever plays from it sees a change through the
    version number or the change message.
*/
class InputMap final : public juce::ChangeBroadcaster
{
public:
    static constexpr int noKey = 0;
    static constexpr int noPad = -1;

    /** The default keys: Q W E / A S D / Z X C, no pads. */
    InputMap();

    /** The app's own map, read from defaultFile() the first time and written
        back to it on every change.
    */
    static InputMap& shared();
    static juce::File defaultFile();
    /** Points shared() at another file before its first use, so the tests
        never read or write the user's own map.
    */
    static void useFileForShared(const juce::File& file);

    // Keys ----------------------------------------------------------------------
    int getKey(int voice) const noexcept;
    /** Gives `keyCode` to `voice` - noKey takes its key away. False for a key
        that cannot play a drum (see isUsableKey).
    */
    bool setKey(int voice, int keyCode);
    /** The voice a key plays, or -1. Letters in either case are the same key. */
    int voiceForKey(int keyCode) const noexcept;
    /** Escape, Return, Tab, Backspace and Delete are kept for the panel. */
    static bool isUsableKey(int keyCode) noexcept;
    static int normaliseKey(int keyCode) noexcept;
    static juce::String keyName(int keyCode);

    // Pads ----------------------------------------------------------------------
    /** One number for a channel (1-16) and a note (0-127); noPad if outside. */
    static int padSource(int channel, int note) noexcept;
    static int padChannel(int source) noexcept { return source / 128 + 1; }
    static int padNote(int source) noexcept { return source % 128; }
    static constexpr int numPadSources = 16 * 128;

    int getPad(int voice) const noexcept;
    void setPad(int voice, int source);
    int voiceForPad(int source) const noexcept;
    /** "Ch 10 · G#1", or a dash when there is none. */
    static juce::String padName(int source);

    /** Learning: the next pad struck goes to `voice`. -1 when not learning. */
    void startLearning(int voice);
    void stopLearning();
    int getLearningVoice() const noexcept { return learning; }
    /** What a controller just struck, given while learning: it becomes the
        learning drum's pad, and learning ends. False when not learning.
    */
    bool learnFrom(int source);

    // All of it -----------------------------------------------------------------
    void resetToDefaults();
    bool isDefault() const noexcept;
    /** Bumped on every change, so whoever copies the map can tell when to again. */
    juce::uint32 getVersion() const noexcept { return version; }

    juce::var toVar() const;
    /** Takes what it can from `state` and leaves the rest at the defaults. */
    void fromVar(const juce::var& state);
    bool save(const juce::File& file) const;
    bool load(const juce::File& file);

private:
    void changed();

    std::array<int, numVoices> keys {};
    std::array<int, numVoices> pads {};
    int learning = -1;
    juce::uint32 version = 0;
    juce::File file;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(InputMap)
};

} // namespace djr::drums
