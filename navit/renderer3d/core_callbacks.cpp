#include "core_callbacks.h"

#include "event_qt.h"

extern "C" {
#include "callback.h"
#include "route.h"
}

static void call_function(std::function<void()> *function) { (*function)(); }

void CoreCallbacks::add(NavitInstance *navit, enum attr_type type, std::function<void()> function) {
    add(navit, type, std::move(function), false);
}

void CoreCallbacks::addRoute(NavitInstance *navit, enum attr_type type, std::function<void()> function) {
    add(navit, type, std::move(function), true);
}

void CoreCallbacks::add(NavitInstance *navit, enum attr_type type, std::function<void()> function, bool route) {
    m_navit = navit;
    Entry &entry = m_entries.emplace_back(std::move(function), nullptr, route);
    entry.callback = callback_new_attr_1(callback_cast(call_function), type, &entry.function);
    qt_event_run(
        [navit, &entry] {
            if (!entry.route) {
                navit->getNavit().add_callback(entry.callback);
            }
            else if (struct route *route = navit->getNavit().get_route()) {
                struct attr attr;
                attr.type = attr_callback;
                attr.u.callback = entry.callback;
                route_add_attr(route, &attr);
            }
        },
        true);
}

void CoreCallbacks::clear() {
    if (m_navit && !m_entries.empty()) {
        qt_event_run(
            [this] {
                for (Entry &entry : m_entries) {
                    if (!entry.route) {
                        m_navit->getNavit().remove_callback(entry.callback);
                    }
                    else if (struct route *route = m_navit->getNavit().get_route()) {
                        struct attr attr;
                        attr.type = attr_callback;
                        attr.u.callback = entry.callback;
                        route_remove_attr(route, &attr);
                    }
                }
            },
            true);
    }
    for (Entry &entry : m_entries) callback_destroy(entry.callback);
    m_entries.clear();
}
