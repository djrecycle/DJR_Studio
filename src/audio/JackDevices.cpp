#include "JackDevices.h"

#include <utility>

namespace djr
{

juce::String JackDevices::clientOfPort(const juce::String& portName)
{
    return portName.upToFirstOccurrenceOf(":", false, false);
}

juce::StringArray JackDevices::withAudio(const juce::StringArray& listed, const std::vector<Client>& clients)
{
    juce::StringArray hardware, others;

    for (const auto& name : listed)
        for (const auto& client : clients)
            if (client.name == name)
            {
                (client.physical ? hardware : others).addIfNotAlreadyThere(name);
                break;
            }

    hardware.addArray(others);
    return hardware;
}

juce::String JackDevices::choose(const juce::String& wanted, const std::vector<Client>& clients)
{
    juce::String firstHardware;

    for (const auto& client : clients)
    {
        if (client.name == wanted)
            return wanted;

        if (client.physical && firstHardware.isEmpty())
            firstHardware = client.name;
    }

    return firstHardware;
}

juce::StringArray JackDevices::toOffer(const juce::StringArray& listed, const std::vector<Client>& clients)
{
    const auto audible = withAudio(listed, clients);
    return audible.isEmpty() ? listed : audible;
}

juce::String JackDevices::betterStandIn(const juce::String& open, const juce::String& chosen, const std::vector<Client>& clients)
{
    if (open == chosen)
        return {};

    for (const auto& client : clients)
        if (client.physical && client.name == open)
            return {};

    return choose(chosen, clients);
}

void JackDevices::Choice::openedInstead(const juce::String& name)
{
    standIn.reset();

    if (wanted.has_value() && *wanted != name)
        standIn = name;
}

void JackDevices::Choice::nowOpen(const juce::String& name)
{
    if (! standIn.has_value() || *standIn != name)
        set(name);
}

JackDevices::Recovery::Action JackDevices::Recovery::step(bool wantedIsThere) noexcept
{
    if (! wantedIsThere)
    {
        missing = true;
        return Action::wait;
    }

    return std::exchange(missing, false) ? Action::reopen : Action::finished;
}

} // namespace djr
