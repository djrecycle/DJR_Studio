#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include <functional>
#include <memory>

namespace djr
{

/** Keeps a device that does not know its block size yet from freezing the app.

    PipeWire's JACK layer answers 0 to jack_get_buffer_size() until its driver
    has run. JUCE takes that at its word when it starts the device: from then on
    AudioDeviceManager cuts every block into pieces of min(0, what is left) and
    never reaches the end, spinning on the realtime thread while holding the
    lock that closing the device - from Preferences, say - has to take.

    The device type made here is the one it wraps, except that its devices
    report a usable size instead of 0.
*/
namespace BlockSizeGuard
{
    /** Stands in for a size the device does not report: PipeWire's default
        quantum. Only a maximum to prepare for - larger blocks are still split,
        smaller ones passed on as they are.
    */
    constexpr int fallbackBlockSize = 1024;

    constexpr int usableBlockSize(int reported) noexcept { return reported > 0 ? reported : fallbackBlockSize; }

    /** Reworks a list of device names (inputs when the flag is set). */
    using NameFilter = std::function<juce::StringArray(bool inputs, const juce::StringArray& names)>;

    /** `filter`, when given, decides which of the type's devices are offered
        and in what order; it is asked again at every scan.
    */
    std::unique_ptr<juce::AudioIODeviceType> wrap(std::unique_ptr<juce::AudioIODeviceType> type, NameFilter filter = {});

    /** An AudioDeviceManager whose JACK devices are guarded. */
    class DeviceManager final : public juce::AudioDeviceManager
    {
    public:
        explicit DeviceManager(NameFilter jackNames = {}) : jackFilter(std::move(jackNames)) {}

        void createAudioDeviceTypes(juce::OwnedArray<juce::AudioIODeviceType>& types) override;

    private:
        NameFilter jackFilter;
    };
}

} // namespace djr
