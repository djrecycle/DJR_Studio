#include "PeakSummary.h"

namespace djr
{

void PeakSummary::update(const std::shared_ptr<const juce::AudioBuffer<float>>& newAudio)
{
    if (newAudio == audio)
        return;

    audio = newAudio;
    lows.clear();
    highs.clear();

    if (audio == nullptr)
        return;

    const auto total = audio->getNumSamples();
    const auto numBlocks = (total + blockSize - 1) / blockSize;

    for (int channel = 0; channel < audio->getNumChannels(); ++channel)
    {
        const auto* read = audio->getReadPointer(channel);
        auto& low = lows.emplace_back(static_cast<size_t>(numBlocks));
        auto& high = highs.emplace_back(static_cast<size_t>(numBlocks));

        for (int block = 0; block < numBlocks; ++block)
        {
            const auto first = block * blockSize;
            const auto range = juce::FloatVectorOperations::findMinAndMax(read + first, juce::jmin(blockSize, total - first));
            low[static_cast<size_t>(block)] = range.getStart();
            high[static_cast<size_t>(block)] = range.getEnd();
        }
    }

    ++builds;
}

bool PeakSummary::getRange(int channel, int firstSample, int numSamples, float& lowest, float& highest) const
{
    if (audio == nullptr || numSamples <= 0 || channel < 0 || channel >= audio->getNumChannels())
        return false;

    const auto total = audio->getNumSamples();
    const auto first = juce::jlimit(0, juce::jmax(0, total - 1), firstSample);
    const auto end = first + juce::jmin(numSamples, total - first);

    if (first >= total || end <= first)
        return false;

    const auto* read = audio->getReadPointer(channel);
    auto low = read[first];
    auto high = read[first];

    const auto scan = [&] (int from, int to)
    {
        if (to <= from)
            return;

        const auto range = juce::FloatVectorOperations::findMinAndMax(read + from, to - from);
        low = juce::jmin(low, range.getStart());
        high = juce::jmax(high, range.getEnd());
    };

    // The whole blocks inside the range, and the samples either side of them.
    const auto firstWhole = (first + blockSize - 1) / blockSize;
    const auto endWhole = end / blockSize;

    if (endWhole <= firstWhole)
    {
        scan(first, end);
    }
    else
    {
        scan(first, firstWhole * blockSize);

        const auto& blockLows = lows[static_cast<size_t>(channel)];
        const auto& blockHighs = highs[static_cast<size_t>(channel)];

        for (int block = firstWhole; block < endWhole; ++block)
        {
            low = juce::jmin(low, blockLows[static_cast<size_t>(block)]);
            high = juce::jmax(high, blockHighs[static_cast<size_t>(block)]);
        }

        scan(endWhole * blockSize, end);
    }

    lowest = low;
    highest = high;
    return true;
}

} // namespace djr
