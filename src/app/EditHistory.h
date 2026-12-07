#pragma once

#include "SessionState.h"
#include "audio/AudioClip.h"
#include "audio/AutomationLane.h"
#include "audio/Mixer.h"
#include "audio/Transport.h"
#include "audio/PatternPlacement.h"
#include "midi/MidiNote.h"

#include <juce_core/juce_core.h>
#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace djr
{

/** Undo and redo for everything the playlist and the note editors change.

    This keeps whole snapshots rather than one hand written command per
    operation. A snapshot is cheap - a placement is five doubles, audio clips
    share their samples through duplicate(), notes are plain structs - and it
    cannot silently miss an edit, which is the usual way a command per operation
    scheme rots as new tools are added.

    Snapshots are taken *before* an edit and at the start of a gesture, so a
    drag or a paint sweep collapses into a single undo step.
*/
class EditHistory
{
public:
    /** `transport` and `session` are optional: pass them and tempo, time
        signature, pattern names and pattern lengths join the snapshot. The
        engine tests construct without them.
    */
    explicit EditHistory(Mixer& mixerToWatch,
                         Transport* transportToWatch = nullptr,
                         SessionState* sessionToWatch = nullptr);

    /** Records the state as it is now, tagged with what is about to happen.
        Call this immediately before mutating anything.
    */
    /** Takes a snapshot, unless a gesture has already taken one.

        Returns whether it actually took one: a drag fires this on every mouse
        move, and everything that follows an undo step - refreshing menus,
        marking the project dirty - is work only the first one is worth.
    */
    bool pushSnapshot(const juce::String& actionName);
    /** Drops the newest snapshot again, for a gesture that changed nothing. */
    void abandonSnapshot();

    /** Opens a gesture: further pushes are ignored until endGesture, so a drag
        or a paint sweep leaves exactly one undo step. Views call this on mouse
        down and endGesture on mouse up; forgetting only costs extra steps, it
        never loses an edit.
    */
    void beginGesture(const juce::String& actionName);
    void endGesture();

    bool canUndo() const noexcept;
    bool canRedo() const noexcept;
    /** Name of the edit undo would reverse, for the menu item. */
    juce::String getUndoName() const;
    juce::String getRedoName() const;

    bool undo();
    bool redo();
    void clear();

    /** Fired after undo or redo, so the UI can re-read the model. */
    std::function<void()> onChanged;

    /** How far back you can go before the oldest step is dropped. */
    static constexpr int maxDepth = 64;
    /** How much audio the history may keep alive on its own - the buffers
        destructive sample edits replaced, which nothing on the timeline uses
        any more. Past it the oldest steps go, as they do past maxDepth -
        checked as each step is taken, so the edit after it can go over by
        what that one edit replaced. A
        reverse of a long take is a whole new copy of it, and sixty-four of
        those do not fit in a laptop's memory.
    */
    static constexpr size_t maxAudioBytes = 256u * 1024u * 1024u;

    /** The audio only the history holds, in bytes; a buffer the timeline
        still plays, or two steps share, is counted once or not at all. */
    size_t getHeldAudioBytes() const;

private:
    struct TrackState
    {
        /** Recorded on every snapshot, not just on a rename: a value that is
            restored but not recorded would let an unrelated undo drag it back.
        */
        juce::String name;
        /** Where the main output goes, and what each send slot is doing. Part of
            the document like everything else here, so it is captured on every
            snapshot rather than only when routing is what changed.
        */
        int outputDestination = Track::masterDestination;
        std::array<TrackSend, Track::maxSends> sends {};
        std::vector<PatternPlacement> placements;
        std::vector<std::unique_ptr<AudioClip>> audioClips;
        std::vector<juce::Array<MidiNote>> patterns;
        /** Every track kind can carry automation, so unlike the rest of this
            struct it is filled in for all of them.
        */
        std::vector<AutomationLaneState> automation;
    };

    /** Song-wide settings that are part of the document, not the view.

        Deliberately excluded: lane heights and zoom (how you look at the song,
        not the song), the active pattern (navigation), and **tempo**. Anything
        restored here must also be recorded when it changes, otherwise undoing a
        clip edit would silently drag that value back too - and tempo is dragged
        continuously, which would need its own gesture handling.
    */
    struct SessionSnapshot
    {
        int timeSigNumerator = 4;
        int timeSigDenominator = 4;
        std::array<juce::String, SessionState::maxPatterns> patternNames {};
        std::array<double, SessionState::maxPatterns> patternLengths {};
    };

    struct Snapshot
    {
        juce::String name;
        std::vector<TrackState> tracks;
        SessionSnapshot session;
    };

    Snapshot capture(const juce::String& actionName) const;
    void restore(const Snapshot& snapshot);

    Mixer& mixer;
    Transport* transport = nullptr;
    SessionState* session = nullptr;
    std::vector<Snapshot> undoStack;
    std::vector<Snapshot> redoStack;
    bool gestureOpen = false;
    bool gestureCaptured = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EditHistory)
};

} // namespace djr
