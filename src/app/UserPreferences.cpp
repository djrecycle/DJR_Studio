#include "UserPreferences.h"

#include <atomic>

#include "Settings.h"
#include "UiScale.h"

namespace djr
{

namespace
{
    struct ThemeName
    {
        ThemeVariant variant;
        const char* name;
    };

    // Names rather than numbers: reordering the enum must not change what a
    // saved file means.
    constexpr ThemeName themeNames[] = {
        { ThemeVariant::neonDark,    "neonDark" },
        { ThemeVariant::amberStudio, "amberStudio" },
        { ThemeVariant::iceGrey,     "iceGrey" }
    };
}

bool UserPreferences::operator== (const UserPreferences& other) const noexcept
{
    return theme == other.theme && tooltips == other.tooltips && autoScroll == other.autoScroll
        && autoOpenEditor == other.autoOpenEditor && scaleChoice == other.scaleChoice
        && indonesian == other.indonesian && typingKeyboard == other.typingKeyboard
        && simpleKeymap == other.simpleKeymap && typingOctave == other.typingOctave;
}

juce::StringPairArray UserPreferences::toValues() const
{
    juce::StringPairArray values;

    for (const auto& entry : themeNames)
        if (entry.variant == theme)
            values.set("theme", entry.name);

    const auto setFlag = [&values] (const char* key, bool value) { values.set(key, value ? "1" : "0"); };

    setFlag("tooltips", tooltips);
    setFlag("autoScroll", autoScroll);
    setFlag("autoOpenEditor", autoOpenEditor);
    values.set("uiScale", scaleChoice == UiScale::autoChoice ? juce::String("auto") : juce::String(scaleChoice));
    values.set("language", indonesian ? "id" : "en");
    setFlag("typingKeyboard", typingKeyboard);
    values.set("typingKeymap", simpleKeymap ? "simple" : "fl");
    values.set("typingOctave", juce::String(typingOctave));
    return values;
}

UserPreferences UserPreferences::fromValues(const juce::StringPairArray& values)
{
    const UserPreferences defaults;
    UserPreferences preferences;

    for (const auto& entry : themeNames)
        if (values.getValue("theme", {}) == entry.name)
            preferences.theme = entry.variant;

    const auto flag = [&values] (const char* key, bool fallback)
    {
        const auto text = values.getValue(key, {});
        return text == "1" ? true : text == "0" ? false : fallback;
    };

    preferences.tooltips = flag("tooltips", defaults.tooltips);
    preferences.autoScroll = flag("autoScroll", defaults.autoScroll);
    preferences.autoOpenEditor = flag("autoOpenEditor", defaults.autoOpenEditor);

    const auto scale = values.getValue("uiScale", "auto").getIntValue();
    preferences.scaleChoice = UiScale::getChoices().contains(scale) ? scale : UiScale::autoChoice;

    preferences.indonesian = values.getValue("language", {}).equalsIgnoreCase("id");
    preferences.typingKeyboard = flag("typingKeyboard", defaults.typingKeyboard);
    preferences.simpleKeymap = values.getValue("typingKeymap", {}) == "simple";

    if (const auto octave = values.getValue("typingOctave", {}); octave.isNotEmpty() && octave.containsOnly("0123456789"))
        preferences.typingOctave = juce::jlimit(0, 8, octave.getIntValue());

    return preferences;
}

UserPreferences UserPreferences::load()
{
    juce::StringPairArray values;

    // Held in a variable: getAllKeys() refers into it, and a temporary in the
    // loop's own header would be gone before the first key is read.
    const auto defaults = UserPreferences().toValues();

    for (const auto& key : defaults.getAllKeys())
        if (const auto value = Settings::get(key); value.isNotEmpty())
            values.set(key, value);

    return fromValues(values);
}

UserPreferences UserPreferences::forSession(const juce::StringPairArray& sessionSettings)
{
    auto values = load().toValues();

    // Copied, as adding to `values` would move its own list of keys along.
    const auto keys = values.getAllKeys();

    for (const auto& key : keys)
        if (const auto value = sessionSettings.getValue(key, {}); value.isNotEmpty())
            values.set(key, value);

    return fromValues(values);
}

void UserPreferences::save() const
{
    Settings::setAll(toValues());
}

namespace Tooltips
{
    namespace
    {
        std::atomic<bool> shown { true };
    }

    bool areOn() noexcept
    {
        return shown.load();
    }

    void setOn(bool shouldShow) noexcept
    {
        shown.store(shouldShow);
    }
}

} // namespace djr
