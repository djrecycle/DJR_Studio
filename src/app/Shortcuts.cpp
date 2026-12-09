#include "Shortcuts.h"

namespace djr::Shortcuts
{

namespace
{
    constexpr auto keyModifiers = juce::ModifierKeys::shiftModifier
                                | juce::ModifierKeys::ctrlModifier
                                | juce::ModifierKeys::altModifier
                                | juce::ModifierKeys::commandModifier;

    int modifiersOf(const juce::KeyPress& key) noexcept
    {
        // A mouse button held while the key went down is no part of the key.
        return key.getModifiers().getRawFlags() & keyModifiers;
    }

    int codeOf(const juce::KeyPress& key) noexcept
    {
        // Linux gives a letter typed with ctrl as its uppercase code, and one
        // typed alone as either: compared without the case.
        const auto code = key.getKeyCode();
        return code < 256 ? static_cast<int>(juce::CharacterFunctions::toUpperCase(static_cast<juce::juce_wchar>(code)))
                          : code;
    }

    bool sameKey(const juce::KeyPress& a, const juce::KeyPress& b) noexcept
    {
        return codeOf(a) == codeOf(b) && modifiersOf(a) == modifiersOf(b);
    }

    juce::KeyPress key(int code, int modifiers = 0)
    {
        return juce::KeyPress(code, juce::ModifierKeys(modifiers), 0);
    }

    constexpr auto ctrl = juce::ModifierKeys::commandModifier;
    constexpr auto shift = juce::ModifierKeys::shiftModifier;
    constexpr auto alt = juce::ModifierKeys::altModifier;

    std::vector<Binding> makeBindings()
    {
        using K = juce::KeyPress;
        const auto anywhere = Area::anywhere;
        const auto playlist = Area::playlist;
        const auto roll = Area::pianoRoll;
        const auto mixer = Area::mixer;

        std::vector<Binding> list {
            // File - FL's File operations.
            { anywhere, key('S', ctrl),          Action::saveProject,      "Save" },
            { anywhere, key('S', ctrl | shift),  Action::saveProjectAs,    "Save as..." },
            { anywhere, key('N', ctrl),          Action::saveNewVersion,   "Save new version" },
            { anywhere, key('O', ctrl),          Action::openProject,      "Open project" },
            { anywhere, key('R', ctrl),          Action::exportWave,       "Export wave file" },
            { anywhere, key('R', ctrl | shift),  Action::exportMp3,        "Export mp3 file" },
            { anywhere, key('Z', ctrl),          Action::undoOrRedo,       "Undo / redo last edit" },
            { anywhere, key('Z', ctrl | alt),    Action::undoStep,         "Undo step by step" },
            { anywhere, key('Z', ctrl | shift),  Action::redo,             "Redo" },
            { anywhere, key('Y', ctrl),          Action::redo,             "Redo" },

            // Transport and recording.
            { anywhere, key(K::spaceKey),        Action::playStop,         "Start / stop playback" },
            { anywhere, key(K::spaceKey, ctrl),  Action::playPause,        "Start / pause playback" },
            { anywhere, key('L'),                Action::toggleSongMode,   "Switch pattern / song mode" },
            { anywhere, key('R'),                Action::toggleRecording,  "Switch recording on / off" },
            { anywhere, key('M', ctrl),          Action::toggleMetronome,  "Toggle metronome" },
            { anywhere, key('P', ctrl),          Action::togglePrecount,   "Toggle recording precount" },
            { anywhere, key('T', ctrl),          Action::toggleTypingKeyboard, "Toggle typing keyboard to piano" },
            { anywhere, key('H', ctrl),          Action::panic,            "Stop sound (panic)" },
            { anywhere, key(K::backspaceKey),    Action::toggleSnap,       "Toggle line / no snap" },
            { anywhere, key(K::homeKey),         Action::goToStart,        "Move playback marker to start" },
            { anywhere, key(K::numberPadAdd),    Action::nextPattern,      "Next pattern" },
            { anywhere, key(K::numberPadSubtract), Action::previousPattern, "Previous pattern" },
            { anywhere, key(K::F4Key),           Action::nextEmptyPattern, "Next empty pattern" },
            { anywhere, key(K::F2Key),           Action::renamePattern,    "Rename the pattern" },
            { anywhere, key(K::upKey, ctrl),     Action::keyboardOctaveUp, "Typing keyboard octave up" },
            { anywhere, key(K::downKey, ctrl),   Action::keyboardOctaveDown, "Typing keyboard octave down" },

            // Windows.
            { anywhere, key(K::F1Key),           Action::showShortcuts,    "Keyboard shortcuts" },
            { anywhere, key(K::F5Key),           Action::togglePlaylist,   "Toggle playlist" },
            { anywhere, key(K::F6Key),           Action::showStepSequencer, "Step sequencer" },
            { anywhere, key(K::F7Key),           Action::showPianoRoll,    "Piano roll" },
            { anywhere, key(K::F8Key),           Action::togglePluginPicker, "Plugin picker" },
            { anywhere, key(K::F8Key, alt),      Action::toggleBrowser,    "Show / hide browser" },
            { anywhere, key(K::F9Key),           Action::toggleMixer,      "Show / hide mixer" },
            { anywhere, key(K::F10Key),          Action::midiSettings,     "MIDI settings" },
            { anywhere, key(K::F12Key),          Action::closeAllWindows,  "Close all windows" },
            { anywhere, key(K::F12Key, alt),     Action::closePluginWindows, "Close all plugin windows" },
            { anywhere, key('H', ctrl | shift),  Action::arrangeWindows,   "Arrange windows" },
        };

        // The tools: the same letters in the playlist and in the piano roll.
        // The playlist's single paint tool is both FL's draw and its paint.
        for (const auto area : { playlist, roll })
        {
            list.push_back({ area, key('P'), Action::toolDraw,     "Draw tool" });
            list.push_back({ area, key('B'), Action::toolPaint,    "Paint tool" });
            list.push_back({ area, key('C'), Action::toolSlice,    "Slice tool" });
            list.push_back({ area, key('D'), Action::toolDelete,   "Delete tool" });
            list.push_back({ area, key('E'), Action::toolSelect,   "Select tool" });
            list.push_back({ area, key('T'), Action::toolMute,     "Mute tool" });
            list.push_back({ area, key('Y'), Action::toolPlayback, "Playback tool" });
            list.push_back({ area, key('Z'), Action::toolZoom,     "Zoom tool" });

            list.push_back({ area, key('A', ctrl),        Action::selectAll,       "Select all" });
            list.push_back({ area, key('D', ctrl),        Action::deselect,        "Deselect" });
            list.push_back({ area, key('C', ctrl),        Action::copy,            "Copy" });
            list.push_back({ area, key('X', ctrl),        Action::cut,             "Cut" });
            list.push_back({ area, key('V', ctrl),        Action::paste,           "Paste" });
            list.push_back({ area, key('B', ctrl),        Action::duplicate,       "Duplicate selection to the right" });
            list.push_back({ area, key(K::deleteKey),     Action::deleteSelection, "Delete selected" });
            list.push_back({ area, key(K::pageUpKey),     Action::zoomIn,          "Zoom in" });
            list.push_back({ area, key(K::pageDownKey),   Action::zoomOut,         "Zoom out" });
            list.push_back({ area, key(K::leftKey, shift),  Action::moveLeft,      "Move selection left" });
            list.push_back({ area, key(K::rightKey, shift), Action::moveRight,     "Move selection right" });
        }

        list.push_back({ playlist, key('S'), Action::toolSlip, "Slip edit tool" });

        list.push_back({ roll, key(K::upKey, shift),   Action::moveUp,        "Move selection up" });
        list.push_back({ roll, key(K::downKey, shift), Action::moveDown,      "Move selection down" });
        list.push_back({ roll, key(K::upKey, ctrl),    Action::octaveUp,      "Transpose selection an octave up" });
        list.push_back({ roll, key(K::downKey, ctrl),  Action::octaveDown,    "Transpose selection an octave down" });
        list.push_back({ roll, key('Q', ctrl),         Action::quickQuantize, "Quick quantize" });
        list.push_back({ roll, key('S', alt),          Action::strum,         "Strum" });
        list.push_back({ roll, key('F', alt),          Action::flam,          "Flam" });
        list.push_back({ roll, key('A', alt),          Action::arpeggiate,    "Arpeggiator" });

        list.push_back({ mixer, key('S'),        Action::soloTrack,   "Solo current track" });
        list.push_back({ mixer, key(K::F2Key),   Action::renameTrack, "Rename selected track" });

        return list;
    }

    std::optional<Action> findIn(const juce::KeyPress& pressed, Area area)
    {
        for (const auto& binding : getBindings())
            if (binding.area == area && sameKey(binding.key, pressed))
                return binding.action;

        return std::nullopt;
    }

    std::optional<Action> findFor(const juce::KeyPress& pressed, Area area)
    {
        if (area != Area::anywhere)
            if (const auto action = findIn(pressed, area))
                return action;

        return findIn(pressed, Area::anywhere);
    }
}

const std::vector<Binding>& getBindings()
{
    static const std::vector<Binding> bindings = makeBindings();
    return bindings;
}

std::optional<Action> find(const juce::KeyPress& pressed, Area area, bool typingKeyboardOn)
{
    if (const auto action = findFor(pressed, area))
        return action;

    // FL: with the typing keyboard on, the letters are notes, and Shift + a
    // letter does what the letter does when it is off.
    const auto code = codeOf(pressed);

    if (typingKeyboardOn && modifiersOf(pressed) == shift && code >= 'A' && code <= 'Z')
        return findFor(key(code), area);

    return std::nullopt;
}

juce::String describe(const juce::KeyPress& pressed)
{
    juce::String text;
    const auto modifiers = pressed.getModifiers();

    if (modifiers.isCtrlDown() || modifiers.isCommandDown()) text << "Ctrl+";
    if (modifiers.isShiftDown())                             text << "Shift+";
    if (modifiers.isAltDown())                               text << "Alt+";

    const auto code = pressed.getKeyCode();

    for (int f = 1; f <= 12; ++f)
        if (code == juce::KeyPress::F1Key + (f - 1))
            return text + "F" + juce::String(f);

    using K = juce::KeyPress;
    const std::pair<int, const char*> names[] = {
        { K::spaceKey, "Space" },         { K::backspaceKey, "Backspace" },
        { K::deleteKey, "Del" },          { K::insertKey, "Ins" },
        { K::returnKey, "Enter" },        { K::escapeKey, "Esc" },
        { K::tabKey, "Tab" },             { K::homeKey, "Home" },
        { K::endKey, "End" },             { K::pageUpKey, "PgUp" },
        { K::pageDownKey, "PgDown" },     { K::upKey, "Up" },
        { K::downKey, "Down" },           { K::leftKey, "Left" },
        { K::rightKey, "Right" },         { K::numberPadAdd, "NumPad +" },
        { K::numberPadSubtract, "NumPad -" },
        { K::numberPadMultiply, "NumPad *" },
        { K::numberPadDivide, "NumPad /" }
    };

    for (const auto& [keyCode, name] : names)
        if (code == keyCode)
            return text + name;

    return text + juce::String::charToString(static_cast<juce::juce_wchar>(codeOf(pressed)));
}

juce::String describeAction(Action action, Area area)
{
    for (const auto& binding : getBindings())
        if (binding.action == action && binding.area == area)
            return describe(binding.key);

    if (area != Area::anywhere)
        return describeAction(action, Area::anywhere);

    return {};
}

juce::String getAreaName(Area area)
{
    switch (area)
    {
        case Area::playlist:      return "Playlist";
        case Area::pianoRoll:     return "Piano roll";
        case Area::stepSequencer: return "Step sequencer";
        case Area::mixer:         return "Mixer";
        case Area::anywhere:
        default:                  return "Everywhere";
    }
}

} // namespace djr::Shortcuts
