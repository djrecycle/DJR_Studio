#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <optional>
#include <vector>

namespace djr
{

/** The keyboard shortcuts, in one table: FL Studio's own, as its manual lists
    them, for everything DJR_Studio has an equivalent of.

    Like FL's, a key can mean one thing in the playlist and another in the
    piano roll - the area is where the user last clicked - and with the typing
    keyboard on, the bare letters play notes, so Shift + the letter does what
    the letter alone would.
*/
namespace Shortcuts
{
    /** Where a shortcut applies. `anywhere` is looked up after the area's own. */
    enum class Area
    {
        anywhere,
        playlist,
        pianoRoll,
        stepSequencer,
        mixer
    };

    enum class Action
    {
        // File
        undoOrRedo,
        undoStep,
        redo,
        saveNewVersion,
        openProject,
        saveProject,
        saveProjectAs,
        exportWave,
        exportMp3,

        // Transport and recording
        playStop,
        playPause,
        toggleSongMode,
        toggleRecording,
        toggleMetronome,
        togglePrecount,
        toggleTypingKeyboard,
        panic,
        toggleSnap,
        goToStart,
        nextPattern,
        previousPattern,
        nextEmptyPattern,
        renamePattern,
        keyboardOctaveUp,
        keyboardOctaveDown,

        // Windows
        showShortcuts,
        togglePlaylist,
        showStepSequencer,
        showPianoRoll,
        togglePluginPicker,
        toggleMixer,
        toggleBrowser,
        midiSettings,
        closeAllWindows,
        closePluginWindows,
        arrangeWindows,

        // Tools, in the playlist and the piano roll
        toolDraw,
        toolPaint,
        toolSlice,
        toolDelete,
        toolSelect,
        toolSlip,
        toolMute,
        toolPlayback,
        toolZoom,

        // Editing what is selected
        selectAll,
        deselect,
        copy,
        cut,
        paste,
        duplicate,
        deleteSelection,
        zoomIn,
        zoomOut,
        moveLeft,
        moveRight,
        moveUp,
        moveDown,
        octaveUp,
        octaveDown,
        quickQuantize,
        strum,
        flam,
        arpeggiate,

        // Mixer
        soloTrack,
        renameTrack
    };

    struct Binding
    {
        Area area = Area::anywhere;
        juce::KeyPress key;
        Action action = Action::playStop;
        /** What it does, in the words of the shortcuts list. */
        const char* description = "";
    };

    /** Every shortcut, in the order the shortcuts list shows them. */
    const std::vector<Binding>& getBindings();

    /** What `key` does in `area` - nothing when it is no shortcut there.
        With `typingKeyboardOn`, Shift + a letter stands for the letter. */
    std::optional<Action> find(const juce::KeyPress& key, Area area, bool typingKeyboardOn);

    /** "Ctrl+Shift+S", "F5", "NumPad +" - for menus and the shortcuts list. */
    juce::String describe(const juce::KeyPress& key);

    /** The key for `action` in `area` (or anywhere), described; empty if none. */
    juce::String describeAction(Action action, Area area = Area::anywhere);

    juce::String getAreaName(Area area);
}

} // namespace djr
