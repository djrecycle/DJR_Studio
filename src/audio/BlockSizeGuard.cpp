#include "BlockSizeGuard.h"

namespace djr
{

namespace
{
    class GuardedDevice final : public juce::AudioIODevice,
                                private juce::AudioIODeviceCallback
    {
    public:
        explicit GuardedDevice(std::unique_ptr<juce::AudioIODevice> deviceToGuard)
            : AudioIODevice(deviceToGuard->getName(), deviceToGuard->getTypeName()),
              device(std::move(deviceToGuard))
        {
        }

        ~GuardedDevice() override
        {
            // Before the callback the device was given goes with this object.
            device->stop();
        }

        juce::AudioIODevice* getDevice() const noexcept { return device.get(); }

        int getCurrentBufferSizeSamples() override { return BlockSizeGuard::usableBlockSize(device->getCurrentBufferSizeSamples()); }
        int getDefaultBufferSize() override        { return BlockSizeGuard::usableBlockSize(device->getDefaultBufferSize()); }

        juce::Array<int> getAvailableBufferSizes() override
        {
            auto sizes = device->getAvailableBufferSizes();

            for (auto& size : sizes)
                size = BlockSizeGuard::usableBlockSize(size);

            return sizes;
        }

        void start(juce::AudioIODeviceCallback* newCallback) override
        {
            if (newCallback == callback)
                return;

            device->stop();
            callback = newCallback;

            if (callback != nullptr)
                device->start(this);
        }

        void stop() override
        {
            device->stop();
            callback = nullptr;
        }

        juce::String open(const juce::BigInteger& inputs, const juce::BigInteger& outputs, double rate, int size) override
        {
            return device->open(inputs, outputs, rate, size);
        }

        void close() override
        {
            device->close();
            callback = nullptr;
        }

        juce::StringArray getOutputChannelNames() override                                { return device->getOutputChannelNames(); }
        juce::StringArray getInputChannelNames() override                                 { return device->getInputChannelNames(); }
        std::optional<juce::BigInteger> getDefaultOutputChannels() const override         { return device->getDefaultOutputChannels(); }
        std::optional<juce::BigInteger> getDefaultInputChannels() const override          { return device->getDefaultInputChannels(); }
        juce::Array<double> getAvailableSampleRates() override                            { return device->getAvailableSampleRates(); }
        bool isOpen() override                                                            { return device->isOpen(); }
        bool isPlaying() override                                                         { return device->isPlaying(); }
        juce::String getLastError() override                                              { return device->getLastError(); }
        double getCurrentSampleRate() override                                            { return device->getCurrentSampleRate(); }
        int getCurrentBitDepth() override                                                 { return device->getCurrentBitDepth(); }
        juce::BigInteger getActiveOutputChannels() const override                         { return device->getActiveOutputChannels(); }
        juce::BigInteger getActiveInputChannels() const override                          { return device->getActiveInputChannels(); }
        int getOutputLatencyInSamples() override                                          { return device->getOutputLatencyInSamples(); }
        int getInputLatencyInSamples() override                                           { return device->getInputLatencyInSamples(); }
        juce::AudioWorkgroup getWorkgroup() const override                                { return device->getWorkgroup(); }
        bool hasControlPanel() const override                                             { return device->hasControlPanel(); }
        bool showControlPanel() override                                                  { return device->showControlPanel(); }
        bool setAudioPreprocessingEnabled(bool enabled) override                          { return device->setAudioPreprocessingEnabled(enabled); }
        int getXRunCount() const noexcept override                                        { return device->getXRunCount(); }

    private:
        // The device is handed this object rather than the callback itself, so
        // that the callback gets to ask the guarded device for its size. JACK
        // announces itself again whenever a port is connected, too.
        void audioDeviceAboutToStart(juce::AudioIODevice*) override     { callback->audioDeviceAboutToStart(this); }
        void audioDeviceStopped() override                              { callback->audioDeviceStopped(); }
        void audioDeviceError(const juce::String& message) override     { callback->audioDeviceError(message); }

        void audioDeviceIOCallbackWithContext(const float* const* inputs, int numInputs,
                                              float* const* outputs, int numOutputs, int numSamples,
                                              const juce::AudioIODeviceCallbackContext& context) override
        {
            callback->audioDeviceIOCallbackWithContext(inputs, numInputs, outputs, numOutputs, numSamples, context);
        }

        std::unique_ptr<juce::AudioIODevice> device;
        /** Only changed while the device is stopped, so the audio thread never
            sees it change.
        */
        juce::AudioIODeviceCallback* callback = nullptr;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GuardedDevice)
    };

    class GuardedDeviceType final : public juce::AudioIODeviceType,
                                    private juce::AudioIODeviceType::Listener
    {
    public:
        explicit GuardedDeviceType(std::unique_ptr<juce::AudioIODeviceType> typeToGuard)
            : AudioIODeviceType(typeToGuard->getTypeName()), type(std::move(typeToGuard))
        {
            type->addListener(this);
        }

        ~GuardedDeviceType() override { type->removeListener(this); }

        void scanForDevices() override                                  { type->scanForDevices(); }
        juce::StringArray getDeviceNames(bool inputs) const override    { return type->getDeviceNames(inputs); }
        int getDefaultDeviceIndex(bool forInput) const override         { return type->getDefaultDeviceIndex(forInput); }
        bool hasSeparateInputsAndOutputs() const override               { return type->hasSeparateInputsAndOutputs(); }

        int getIndexOfDevice(juce::AudioIODevice* device, bool asInput) const override
        {
            // The wrapped type only recognises devices of its own making.
            if (auto* guarded = dynamic_cast<GuardedDevice*>(device))
                device = guarded->getDevice();

            return type->getIndexOfDevice(device, asInput);
        }

        juce::AudioIODevice* createDevice(const juce::String& output, const juce::String& input) override
        {
            std::unique_ptr<juce::AudioIODevice> device(type->createDevice(output, input));
            return device != nullptr ? new GuardedDevice(std::move(device)) : nullptr;
        }

    private:
        void audioDeviceListChanged() override { callDeviceChangeListeners(); }

        std::unique_ptr<juce::AudioIODeviceType> type;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GuardedDeviceType)
    };
}

std::unique_ptr<juce::AudioIODeviceType> BlockSizeGuard::wrap(std::unique_ptr<juce::AudioIODeviceType> type)
{
    return std::make_unique<GuardedDeviceType>(std::move(type));
}

void BlockSizeGuard::DeviceManager::createAudioDeviceTypes(juce::OwnedArray<juce::AudioIODeviceType>& types)
{
    AudioDeviceManager::createAudioDeviceTypes(types);

    for (int i = 0; i < types.size(); ++i)
        if (types[i]->getTypeName() == "JACK")
        {
            std::unique_ptr<juce::AudioIODeviceType> jack(types.removeAndReturn(i));
            types.insert(i, wrap(std::move(jack)).release());
        }
}

} // namespace djr
