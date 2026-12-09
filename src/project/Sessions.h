#pragma once

#include <juce_core/juce_core.h>

#include <vector>

namespace djr
{

/** Sessions on disk. A session is a folder of its own - "Song/Song.djrs" with
    Samples, Recordings and Renders beside it - and its .djrs holds the work
    together with the settings and theme it was made under.

    A .djrs lying anywhere else, as every project did before sessions, opens
    the same way; only its recordings go to the shared folder they always have.
*/
namespace Sessions
{
    /** What was picked: a session that exists, or one to be made. */
    struct Choice
    {
        juce::File file;
        bool isNew = false;
    };

    struct Summary
    {
        juce::File file;
        juce::String name;
        juce::Time modified;
        double tempo = 0.0;
        int numTracks = 0;
        /** False when the file is not a session this app can open. */
        bool readable = false;
    };

    /** The name as it can be used for a folder and a file; empty if nothing of
        it can.
    */
    juce::String cleanName(const juce::String& typed);
    juce::File fileFor(const juce::File& location, const juce::String& name);
    /** "New Session", or the first "New Session 2", "3"... not taken yet. */
    juce::String suggestName(const juce::File& location);
    /** Why a session cannot be made there under that name; empty if it can. */
    juce::String findProblem(const juce::File& location, const juce::String& name);
    /** The session's folder and the ones inside it. */
    juce::Result createFolders(const juce::File& sessionFile);

    bool hasOwnFolder(const juce::File& sessionFile);
    /** Where a session keeps its "Recordings" or "Renders". */
    juce::File getMediaFolder(const juce::File& sessionFile, const juce::String& kind);

    Summary readSummary(const juce::File& file);

    /** Newest first, without duplicates, no longer than is useful. */
    juce::StringArray withRecent(juce::StringArray paths, const juce::String& newest);
    juce::StringArray loadRecent();

    /** FL's "Save new version": song.djrs gives song_2.djrs, song_2.djrs gives
        song_3.djrs - the first number beside it that is not taken yet. */
    juce::File nextVersionFile(const juce::File& projectFile);
    void noteOpened(const juce::File& file);
    /** The ones opened lately, then whatever else is in the projects folder. */
    std::vector<Summary> findSessions(const juce::StringArray& recent, const juce::File& projectsFolder);

    juce::var settingsToVar(const juce::StringPairArray& settings);
    juce::StringPairArray settingsFromVar(const juce::var& settings);
    /** The settings kept in a session file; empty for one that has none. */
    juce::StringPairArray readSettings(const juce::File& file);

    /** Changes the settings and panel layout inside a session file, and leaves
        everything else in it alone: keeping a theme must not also save edits
        nobody asked to save. Does not touch a file that already says the same.
    */
    juce::Result updateSettings(const juce::File& file, const juce::var& settings, const juce::var& panelLayout);
}

} // namespace djr
