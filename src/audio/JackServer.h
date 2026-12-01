#pragma once

#include "JackDevices.h"

#include <juce_core/juce_core.h>
#include <optional>
#include <vector>

namespace djr
{

/** The few things this app asks a JACK server directly, past what JUCE's
    JACK device does on its own: JUCE only ever reports the buffer size, never
    sets it, and it opens on whichever client sorts first - under PipeWire
    that can be a "Dummy" sink with nothing behind it.

    Under PipeWire's JACK layer with `jack.global-buffer-size = true` (what
    Ubuntu Studio's audio configuration writes) setBufferSize() sets PipeWire's
    `clock.force-quantum`, so it changes the period for every application on
    the graph - the same thing Ardour or Carla's buffer-size menu does.
    Callers are expected to restore the size they found when they are done.

    libjack is loaded with dlopen rather than linked, so the app still starts
    on a system with no JACK library at all; everything then reports "no JACK".
*/
namespace JackServer
{
    /** The server's current period in frames, or nothing when no JACK server
        (PipeWire's included) can be reached.
    */
    std::optional<int> getBufferSize();

    /** Asks the server for a new period. True when the server accepted it. */
    bool setBufferSize(int frames);

    /** The clients with audio ports that play (`playback`) or provide
        (`! playback`) sound, or nothing when no JACK server can be reached.
    */
    std::optional<std::vector<JackDevices::Client>> getAudioClients(bool playback);
}

} // namespace djr
