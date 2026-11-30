#pragma once

namespace djr
{

/** When the session may be written over its project file without being asked.

    Only the decision lives here, as plain logic, because every mistake in it
    costs somebody their project: a save at the wrong moment replaces a good
    file with a half-loaded session.
*/
namespace AutoSave
{
    /** How often an unsaved change is looked for. */
    constexpr int intervalSeconds = 60;

    struct Situation
    {
        bool enabled = true;
        /** The project has been given a place on disk: saved as, or opened. */
        bool hasFile = false;
        /** The session holds the project: opened all the way, plugins included. */
        bool settled = false;
        /** Recording, dragging, or a dialog is up. */
        bool busy = false;
        bool fileExists = true;
        /** Written by something else since this session last read or wrote it. */
        bool fileChangedOnDisk = false;
        /** Plugins the file has but this session could not load; saving would
            drop them, settings and all.
        */
        bool pluginsMissing = false;
    };

    enum class Verdict
    {
        /** Nothing to do now, and nothing wrong. */
        wait,
        save,
        fileMissing,
        fileChangedOnDisk,
        pluginsMissing
    };

    inline Verdict decide(const Situation& now) noexcept
    {
        if (! now.enabled || ! now.hasFile || ! now.settled || now.busy)
            return Verdict::wait;

        if (! now.fileExists)
            return Verdict::fileMissing;

        if (now.fileChangedOnDisk)
            return Verdict::fileChangedOnDisk;

        if (now.pluginsMissing)
            return Verdict::pluginsMissing;

        return Verdict::save;
    }
}

} // namespace djr
