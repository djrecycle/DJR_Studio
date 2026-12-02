#include "PluginDialogGuard.h"

#include <poll.h>
#include <unistd.h>
#include <xcb/xcb.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace djr
{

namespace
{
    // xcb rather than Xlib: a window can be gone by the time it is asked about,
    // and Xlib reports that to a process-wide error handler that GTK plugins
    // replace with one that aborts. xcb just hands the error back.
    template <typename T>
    using Reply = std::unique_ptr<T, decltype(&std::free)>;

    xcb_atom_t atom(xcb_connection_t* x, const char* name)
    {
        const auto cookie = xcb_intern_atom(x, 0, static_cast<std::uint16_t>(std::strlen(name)), name);
        Reply<xcb_intern_atom_reply_t> reply(xcb_intern_atom_reply(x, cookie, nullptr), &std::free);
        return reply != nullptr ? reply->atom : static_cast<xcb_atom_t>(XCB_ATOM_NONE);
    }

    std::vector<std::uint32_t> property(xcb_connection_t* x, xcb_window_t window, xcb_atom_t name)
    {
        const auto cookie = xcb_get_property(x, 0, window, name, XCB_GET_PROPERTY_TYPE_ANY, 0, 4096);
        Reply<xcb_get_property_reply_t> reply(xcb_get_property_reply(x, cookie, nullptr), &std::free);

        if (reply == nullptr || reply->format != 32)
            return {};

        const auto* values = static_cast<const std::uint32_t*>(xcb_get_property_value(reply.get()));
        return { values, values + reply->value_len };
    }
}

std::uint32_t PluginDialogGuard::dialogToRaise(const std::vector<Window>& windows, std::uint32_t active)
{
    std::uint32_t dialog = 0;
    bool activeIsOurs = false;

    for (const auto& window : windows)
    {
        if (! window.ours)
            continue;

        // Any dialog will do: a question asked by the first one ("replace this
        // file?") is a dialog too, and the plugin decides which may be used.
        if (window.id == active && window.modal)
            return 0;

        activeIsOurs = activeIsOurs || window.id == active;

        if (window.modal)
            dialog = window.id;
    }

    return activeIsOurs ? dialog : 0;
}

PluginDialogGuard::PluginDialogGuard() : juce::Thread("Plugin dialog guard")
{
    startThread(juce::Thread::Priority::low);
}

PluginDialogGuard::~PluginDialogGuard()
{
    stopThread(2000);
}

void PluginDialogGuard::run()
{
    int screenNumber = 0;
    const std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)> connection(
        xcb_connect(nullptr, &screenNumber), &xcb_disconnect);
    auto* x = connection.get();

    if (xcb_connection_has_error(x) != 0)
        return;

    auto screens = xcb_setup_roots_iterator(xcb_get_setup(x));

    while (screenNumber-- > 0 && screens.rem > 1)
        xcb_screen_next(&screens);

    const auto root = screens.data->root;
    const auto clientList = atom(x, "_NET_CLIENT_LIST");
    const auto activeWindow = atom(x, "_NET_ACTIVE_WINDOW");
    const auto processId = atom(x, "_NET_WM_PID");
    const auto windowState = atom(x, "_NET_WM_STATE");
    const auto modalState = atom(x, "_NET_WM_STATE_MODAL");
    const auto ourProcess = static_cast<std::uint32_t>(getpid());

    const std::uint32_t events = XCB_EVENT_MASK_PROPERTY_CHANGE;
    xcb_change_window_attributes(x, root, XCB_CW_EVENT_MASK, &events);
    xcb_flush(x);

    // Both properties are the window manager's: the list changes when a dialog
    // opens, the other when the user goes to another window.
    while (! threadShouldExit() && xcb_connection_has_error(x) == 0)
    {
        pollfd waiting { xcb_get_file_descriptor(x), POLLIN, 0 };
        poll(&waiting, 1, 250);

        bool changed = false;

        while (auto* raw = xcb_poll_for_event(x))
        {
            const Reply<xcb_generic_event_t> event(raw, &std::free);

            if ((event->response_type & 0x7f) != XCB_PROPERTY_NOTIFY)
                continue;

            const auto name = reinterpret_cast<const xcb_property_notify_event_t*>(raw)->atom;
            changed = changed || name == clientList || name == activeWindow;
        }

        if (! changed)
            continue;

        const auto active = property(x, root, activeWindow);

        if (active.empty())
            continue;

        std::vector<Window> windows;

        for (const auto id : property(x, root, clientList))
        {
            const auto owner = property(x, id, processId);

            if (owner.empty() || owner.front() != ourProcess)
                continue;

            const auto state = property(x, id, windowState);
            windows.push_back({ id, true,
                                std::find(state.begin(), state.end(), modalState) != state.end() });
        }

        const auto dialog = dialogToRaise(windows, active.front());

        if (dialog == 0)
            continue;

        xcb_client_message_event_t request {};
        request.response_type = XCB_CLIENT_MESSAGE;
        request.format = 32;
        request.window = dialog;
        request.type = activeWindow;
        // As a pager would: the user just clicked another of our windows, so
        // there is no focus being stolen for the window manager to prevent.
        request.data.data32[0] = 2;
        request.data.data32[1] = XCB_CURRENT_TIME;

        xcb_send_event(x, 0, root,
                       XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                       reinterpret_cast<const char*>(&request));
        xcb_flush(x);
    }
}

} // namespace djr
