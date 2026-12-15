#pragma once

#include <juce_core/juce_core.h>

#include <vector>

namespace djr
{

/** A copy of the project that is kept while there is work in it that is not
    saved, and thrown away once it is. If the program dies in between, the
    copy is still there at the next start, and is offered back.

    It is a separate file, not the project's own: auto-save writes over the
    project, which is right for a project that was saved, but it cannot help a
    project that has never been given a file, and a project written over by
    something half done is worse than one a minute old.
*/
namespace CrashRecovery
{
    /** Where the copies live: beside the user's other app data, not in the
        project's folder, which may be on a drive that is not there tomorrow. */
    juce::File defaultFolder();

    /** What was found. `original` is empty for a project that was never saved. */
    struct Entry
    {
        juce::File snapshot;
        juce::File original;
        juce::Time time;
    };

    /** Where the copy of the project saved at `original` goes (empty: unsaved). */
    juce::File snapshotFor(const juce::File& folder, const juce::File& original);

    /** Notes which project a copy is of; call after writing the copy. */
    bool writeNote(const juce::File& folder, const juce::File& original);

    /** Every copy there is, the newest first. */
    std::vector<Entry> find(const juce::File& folder);

    /** The copy of this project, with the plugin states beside it. */
    void discard(const juce::File& folder, const juce::File& original);
    void discard(const juce::File& folder, const Entry& entry);
}

} // namespace djr
