#pragma once

#include <juce_core/juce_core.h>

#include <optional>
#include <vector>

namespace djr
{

/** Which of a JACK server's clients to open, kept apart from the server so it
    can be tested without one.

    JUCE lists every client that has a port of any kind, so under PipeWire the
    MIDI bridge is offered as a sound card and opening on it is silent.
*/
namespace JackDevices
{
    /** A client with audio ports in the direction asked about. */
    struct Client
    {
        juce::String name;
        /** A sound card or a headset, rather than a virtual sink or an app. */
        bool physical = false;
    };

    /** The part of a full port name that JUCE calls the device. */
    juce::String clientOfPort(const juce::String& portName);

    /** `listed` without the clients that carry no audio, hardware first. */
    juce::StringArray withAudio(const juce::StringArray& listed, const std::vector<Client>& clients);

    /** The client to open: `wanted` while it is there, otherwise the first
        piece of hardware. Empty when there is neither.
    */
    juce::String choose(const juce::String& wanted, const std::vector<Client>& clients);

    /** What to list: withAudio(), or everything while nothing has any audio.
        An empty list would make JUCE leave JACK for ALSA, with no way back
        once a sound card is plugged in.
    */
    juce::StringArray toOffer(const juce::StringArray& listed, const std::vector<Client>& clients);

    /** Hardware to move to when `open` is neither what was chosen nor hardware
        itself - a virtual sink, say, opened because there was nothing else.
        Empty to stay. An unplugged chosen device is waited for, not replaced.
    */
    juce::String betterStandIn(const juce::String& open, const juce::String& chosen, const std::vector<Client>& clients);

    /** The device that was picked, told apart from one standing in for it.

        JUCE cannot tell: it writes down whatever is open as the choice each
        time a MIDI input is switched on or reconnects.
    */
    class Choice
    {
    public:
        /** An empty name is a choice too: no device in this direction. */
        void set(const juce::String& name) { wanted = name; standIn.reset(); }
        void forget() { wanted.reset(); standIn.reset(); }

        bool isMade() const noexcept { return wanted.has_value(); }
        bool isNone() const noexcept { return wanted.has_value() && wanted->isEmpty(); }
        juce::String get() const { return wanted.value_or(juce::String()); }

        /** The app, not the user, opened `name`. */
        void openedInstead(const juce::String& name);
        /** `name` is what an open device uses now: anything unexpected was picked. */
        void nowOpen(const juce::String& name);

    private:
        std::optional<juce::String> wanted, standIn;
    };

    /** Decides when a device that went away should be opened again.

        Only a device seen missing is reopened: one that is still there but not
        connected was unplugged by hand in a patchbay, and stays that way.
    */
    class Recovery
    {
    public:
        enum class Action { wait, reopen, finished };

        /** The app opened on something other than the wanted device. */
        void startedWithout() noexcept { missing = true; }
        Action step(bool wantedIsThere) noexcept;

    private:
        bool missing = false;
    };
}

} // namespace djr
