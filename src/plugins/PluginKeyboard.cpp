#include "PluginKeyboard.h"

#include <xcb/xcb.h>

#include <atomic>
#include <cstdlib>
#include <vector>

namespace djr
{

namespace
{
    std::atomic<int> holders { 0 };
    constexpr int intervalMs = 100;
}

/** A connection of its own, for the same reason as PluginDialogGuard: a window
    that is gone by the time it is asked about is an answer here, not an error.
*/
struct PluginKeyboard::Connection
{
    Connection() : x(xcb_connect(nullptr, nullptr)) {}
    ~Connection() { xcb_disconnect(x); }

    bool isOpen() const { return xcb_connection_has_error(x) == 0; }

    xcb_window_t focused() const
    {
        std::unique_ptr<xcb_get_input_focus_reply_t, decltype(&std::free)> reply(
            xcb_get_input_focus_reply(x, xcb_get_input_focus(x), nullptr), &std::free);
        return reply != nullptr ? reply->focus : static_cast<xcb_window_t>(XCB_NONE);
    }

    /** The window above `window`, and the ones in it. */
    xcb_window_t parentOf(xcb_window_t window, std::vector<xcb_window_t>* children = nullptr) const
    {
        std::unique_ptr<xcb_query_tree_reply_t, decltype(&std::free)> reply(
            xcb_query_tree_reply(x, xcb_query_tree(x, window), nullptr), &std::free);

        if (reply == nullptr)
            return XCB_NONE;

        if (children != nullptr)
        {
            const auto* first = xcb_query_tree_children(reply.get());
            children->assign(first, first + xcb_query_tree_children_length(reply.get()));
        }

        return reply->parent;
    }

    bool contains(xcb_window_t outer, xcb_window_t inner) const
    {
        for (int depth = 0; inner > 1 && depth < 64; ++depth)
        {
            if (inner == outer)
                return true;

            inner = parentOf(inner);
        }

        return false;
    }

    /** The plugin's own window inside `window`: the first one that was not made
        over the connection `top` was made over.
    */
    xcb_window_t pluginWindowIn(xcb_window_t window, xcb_window_t top, int depth = 0) const
    {
        const auto mask = xcb_get_setup(x)->resource_id_mask;
        std::vector<xcb_window_t> children;
        parentOf(window, &children);

        for (const auto child : children)
        {
            std::unique_ptr<xcb_get_window_attributes_reply_t, decltype(&std::free)> attributes(
                xcb_get_window_attributes_reply(x, xcb_get_window_attributes(x, child), nullptr), &std::free);

            // Only a viewable window can be given the focus.
            if (attributes == nullptr || attributes->map_state != XCB_MAP_STATE_VIEWABLE)
                continue;

            if ((child & ~mask) != (top & ~mask))
                return child;

            if (depth < 8)
                if (const auto found = pluginWindowIn(child, top, depth + 1); found != XCB_NONE)
                    return found;
        }

        return XCB_NONE;
    }

    void focus(xcb_window_t window)
    {
        xcb_set_input_focus(x, XCB_INPUT_FOCUS_PARENT, window, XCB_CURRENT_TIME);
        xcb_flush(x);

        // Errors (the window went away just now) are of no interest, but they
        // pile up unless somebody takes them.
        while (auto* event = xcb_poll_for_event(x))
            std::free(event);
    }

    xcb_connection_t* x;
};

PluginKeyboard::PluginKeyboard(std::function<juce::Component*()> editorToUse) : getEditor(std::move(editorToUse)) {}

PluginKeyboard::~PluginKeyboard()
{
    stopTimer();
    setInUse(false);
}

bool PluginKeyboard::isInUse() noexcept
{
    return holders.load(std::memory_order_relaxed) > 0;
}

PluginKeyboard::Step PluginKeyboard::nextStep(bool inWindow, bool inPlugin, bool typingHere) noexcept
{
    if (inPlugin)
        return Step::pluginHasIt;

    return inWindow && ! typingHere ? Step::giveToPlugin : Step::nothing;
}

bool PluginKeyboard::ownPanelHasKeys(bool panelFocused, bool typingHere) noexcept
{
    return panelFocused && ! typingHere;
}

void PluginKeyboard::setInUse(bool nowInUse)
{
    if (nowInUse != inUse)
    {
        inUse = nowInUse;
        holders.fetch_add(inUse ? 1 : -1, std::memory_order_relaxed);
    }
}

void PluginKeyboard::setEnabled(bool shouldBeEnabled)
{
    if (shouldBeEnabled == isEnabled())
        return;

    if (shouldBeEnabled)
    {
        startTimer(intervalMs);
        return;
    }

    stopTimer();

    // Back to where JUCE would have it, or the keys would stay with the plugin
    // until another window is clicked.
    if (inUse && connection != nullptr)
        if (auto* editor = getEditor())
            if (auto* peer = editor->getPeer())
                connection->focus(static_cast<xcb_window_t>(reinterpret_cast<juce::pointer_sized_uint>(peer->getNativeHandle())));

    setInUse(false);
}

void PluginKeyboard::timerCallback()
{
    if (connection == nullptr)
        connection = std::make_unique<Connection>();

    auto* editor = getEditor();
    auto* peer = editor != nullptr ? editor->getPeer() : nullptr;

    if (peer == nullptr || ! connection->isOpen())
    {
        setInUse(false);
        return;
    }

    const auto top = static_cast<xcb_window_t>(reinterpret_cast<juce::pointer_sized_uint>(peer->getNativeHandle()));
    const auto focused = connection->focused();
    const auto inWindow = connection->contains(top, focused);

    if (! inWindow)
    {
        setInUse(false);
        return;
    }

    const auto plugin = connection->pluginWindowIn(top, top);
    const auto inPlugin = plugin != XCB_NONE && connection->contains(plugin, focused);
    const auto typingHere = dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr;

    // A panel this app draws itself - a built-in instrument's - has no window
    // of its own to hand the keys to: it reads them as any component does,
    // while it has the focus.
    if (plugin == XCB_NONE)
    {
        setInUse(ownPanelHasKeys(editor->hasKeyboardFocus(true), typingHere));
        return;
    }

    const auto step = nextStep(inWindow, inPlugin, typingHere);

    if (step == Step::giveToPlugin)
        connection->focus(plugin);

    setInUse(step != Step::nothing);
}

} // namespace djr
