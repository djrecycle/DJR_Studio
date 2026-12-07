#include "DrumGrooves.h"

#include "DrumEngine.h"

#include <algorithm>

namespace djr::drums
{

namespace
{
    /** One drum's line of a groove, a character a step: X accent, x hit,
        o soft, g ghost, anything else a rest. Spaces only group the steps
        for reading and are skipped. */
    struct Lane
    {
        int voice;
        const char* steps;
    };

    float velocityFor(char c)
    {
        switch (c)
        {
            case 'X': return 1.0f;
            case 'x': return 0.8f;
            case 'o': return 0.55f;
            case 'g': return 0.32f;
            default:  return 0.0f;
        }
    }

    /** `stepsPerBeat` 4 is sixteenths, 3 triplets. `swing` is where the second
        sixteenth of each pair lands within it - 0.5 straight, 0.66 a full
        triplet feel - and applies to sixteenths only. */
    Groove make(const char* id, const char* name, const char* style, double bpm,
                int stepsPerBeat, double swing, std::initializer_list<Lane> lanes)
    {
        Groove groove;
        groove.id = id;
        groove.name = name;
        groove.style = style;
        groove.bpm = bpm;
        groove.lengthBeats = 0.0;

        const auto step = 1.0 / stepsPerBeat;

        for (const auto& lane : lanes)
        {
            auto index = 0;

            for (const auto* c = lane.steps; *c != 0; ++c)
            {
                if (*c == ' ')
                    continue;

                if (const auto velocity = velocityFor(*c); velocity > 0.0f)
                {
                    auto beat = index * step;

                    if (stepsPerBeat == 4 && index % 2 == 1)
                        beat += (swing - 0.5) * 2.0 * step;

                    groove.hits.push_back({ lane.voice, beat, velocity });
                }

                ++index;
            }

            groove.lengthBeats = std::max(groove.lengthBeats, index * step);
        }

        std::stable_sort(groove.hits.begin(), groove.hits.end(),
                         [] (const GrooveHit& a, const GrooveHit& b) { return a.beat < b.beat; });
        return groove;
    }

    std::vector<Groove> build()
    {
        // All two bars of 4/4. Written here for DJR Drums, as plain everyday
        // beats - none is taken from a record or another product.
        const char* lofi = "Lo-fi & Hip-hop";
        const char* house = "House & Electronic";
        const char* rock = "Rock & Pop";
        const char* funk = "Funk & Soul";

        return {
            make("lofi-dusty", "Dusty Loop", lofi, 82.0, 4, 0.60, {
                { kick,      "x... .... ..x. .... x... ...x ..x. ...." },
                { snare,     ".... x... .... x... .... x... .... x..g" },
                { closedHat, "x.o. x.o. x.o. x.o. x.o. x.o. x.o. x..." },
                { openHat,   ".... .... .... .... .... .... .... ..o." } }),

            make("lofi-boombap", "Boom Bap", lofi, 90.0, 4, 0.56, {
                { kick,      "x... .... ..x. ..x. x... ..x. ..x. ...." },
                { snare,     ".... x... .... x... .... x... ...g x..." },
                { closedHat, "X.o. x.o. X.o. x.o. X.o. x.o. X.o. x.o." } }),

            make("lofi-lazy-rim", "Lazy Rim", lofi, 76.0, 4, 0.62, {
                { kick,       "x... .... .x.. .... x... ..x. .x.. ...." },
                { rim,        ".... x... .... x... .... x... .... x.o." },
                { closedHat,  "x.o. x.o. x.o. x.oo x.o. x.o. x.o. x.o." },
                { percussion, ".... .... .... .... .... .... ..o. ...." } }),

            make("hiphop-head-nod", "Head Nod", lofi, 94.0, 4, 0.54, {
                { kick,      "x... ...x ..x. .... x..x .... ..x. .x.." },
                { snare,     ".... x... .... x... .... x..g .... x..." },
                { clap,      ".... o... .... o... .... o... .... o..." },
                { closedHat, "x.x. x.x. x.xx x.x. x.x. x.x. x.x. xxxx" } }),

            make("house-four-floor", "Four on the Floor", house, 124.0, 4, 0.50, {
                { kick,      "x... x... x... x... x... x... x... x..." },
                { clap,      ".... x... .... x... .... x... .... x..." },
                { closedHat, "x..o x..o x..o x..o x..o x..o x..o x..o" },
                { openHat,   "..x. ..x. ..x. ..x. ..x. ..x. ..x. ..x." },
                { crash,     "X... .... .... .... .... .... .... ...." } }),

            make("house-deep-shuffle", "Deep Shuffle", house, 120.0, 4, 0.60, {
                { kick,       "x... x... x... x... x... x... x... x..." },
                { clap,       ".... x... .... x... .... x... .... x..." },
                { rim,        ".... ..o. .... ..o. .... ..o. .... o.o." },
                { closedHat,  "..x. ..x. ..x. ..x. ..x. ..x. ..x. ..x." },
                { percussion, "...o .... ...o .... ...o .... ...o ...." } }),

            make("house-garage-skip", "Garage Skip", house, 130.0, 4, 0.58, {
                { kick,      "x... .... .x.. .... x... .... .x.. ..x." },
                { snare,     ".... x... .... x... .... x... .... x..." },
                { closedHat, "..x. ..x. ..x. ..x. ..x. ..x. ..x. .xx." } }),

            make("electro-pulse", "Electro Pulse", house, 128.0, 4, 0.50, {
                { kick,       "x... ..x. x... .... x... ..x. x... x.x." },
                { clap,       ".... x... .... x... .... x... .... x..." },
                { closedHat,  "Xoxo Xoxo Xoxo Xoxo Xoxo Xoxo Xoxo Xoxo" },
                { percussion, "..o. .... ..o. .... ..o. .... ..o. ...." } }),

            make("rock-straight", "Straight Rock", rock, 110.0, 4, 0.50, {
                { kick,      "x... .... x.x. .... x... .... x.x. ...." },
                { snare,     ".... x... .... x... .... x... .... x..." },
                { closedHat, "x.x. x.x. x.x. x.x. x.x. x.x. x.x. ...." },
                { tomHigh,   ".... .... .... .... .... .... .... .x.." },
                { tomMid,    ".... .... .... .... .... .... .... ..x." },
                { tomLow,    ".... .... .... .... .... .... .... ...x" },
                { crash,     "X... .... .... .... .... .... .... ...." } }),

            make("pop-ballad", "Pop Ballad", rock, 72.0, 4, 0.50, {
                { kick,  "x... .... ..x. .... x... ...x ..x. ...." },
                { rim,   ".... x... .... x... .... x... .... x..." },
                { ride,  "x.o. x.o. x.o. x.o. x.o. x.o. x.o. x.o." },
                { crash, "X... .... .... .... .... .... .... ...." } }),

            make("rock-driving", "Driving 16ths", rock, 118.0, 4, 0.50, {
                { kick,      "x... ..x. x... .... x... ..x. x.x. ...." },
                { snare,     ".... x... .... x... .... x... .... x..o" },
                { closedHat, "Xoxo Xoxo Xoxo Xoxo Xoxo Xoxo Xoxo Xoxo" } }),

            make("rock-half-time", "Half-time", rock, 140.0, 4, 0.50, {
                { kick,      "x... .... .... ..x. x..x .... .... ...." },
                { snare,     ".... .... x... .... .... .... x... ..g." },
                { closedHat, "x.x. x.x. x.x. x.x. x.x. x.x. x.x. x.x." } }),

            make("funk-ghosts", "Funky Ghosts", funk, 98.0, 4, 0.52, {
                { kick,      "x... ..x. ..x. .... x... ..x. ...x ..x." },
                { snare,     ".g.. x..g .g.. x.g. .g.. x..g .g.g x..." },
                { closedHat, "xoxo xoxo xoxo xoxo xoxo xoxo xoxo xo.." },
                { openHat,   ".... .... .... .... .... .... .... ..x." } }),

            make("funk-shuffle", "Shuffle", funk, 100.0, 3, 0.50, {
                { kick,      "x.. ... x.. ..x x.. ... x.. ..." },
                { snare,     "... x.. ... x.. ... x.. ... x.g" },
                { closedHat, "x.x x.x x.x x.x x.x x.x x.x x.x" } }),

            make("soul-pocket", "Soul Pocket", funk, 92.0, 4, 0.57, {
                { kick,      "x... .... .x.. .... x..x .... .x.. ...." },
                { snare,     ".... x..g .... x... .... x... ..g. x..." },
                { closedHat, "x.o. x.o. x.o. x.o. x.o. x.o. x.o. x.o." } }),
        };
    }
}

const std::vector<Groove>& grooves()
{
    static const std::vector<Groove> all = build();
    return all;
}

juce::StringArray grooveStyles()
{
    juce::StringArray styles;

    for (const auto& groove : grooves())
        styles.addIfNotAlreadyThere(groove.style);

    return styles;
}

const Groove* findGroove(const juce::String& id)
{
    for (const auto& groove : grooves())
        if (groove.id == id)
            return &groove;

    return nullptr;
}

juce::Array<MidiNote> grooveNotes(const Groove& groove, double startBeat)
{
    juce::Array<MidiNote> notes;

    for (const auto& hit : groove.hits)
    {
        MidiNote note;
        note.pitch = noteForVoice(hit.voice);
        note.velocity = hit.velocity;
        note.startBeat = startBeat + hit.beat;
        note.lengthBeats = 0.25;
        notes.add(note);
    }

    return notes;
}

} // namespace djr::drums
