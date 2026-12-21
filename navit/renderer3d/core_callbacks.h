#pragma once

#include <deque>
#include <functional>

#include <QPointer>

#include "navitinstance.h"

/**
 * @brief Callbacks of Navit and the route that are removed with this object
 *
 * The functions may be called from the thread of the core.
 */
class CoreCallbacks {
   public:
    CoreCallbacks() = default;
    CoreCallbacks(const CoreCallbacks &) = delete;
    CoreCallbacks &operator=(const CoreCallbacks &) = delete;
    ~CoreCallbacks() { clear(); }

    void add(NavitInstance *navit, enum attr_type type, std::function<void()> function);
    void addRoute(NavitInstance *navit, enum attr_type type, std::function<void()> function);
    /** Remove all callbacks. None of the functions is running or called again afterwards. */
    void clear();

   private:
    struct Entry {
        std::function<void()> function;
        struct callback *callback;
        bool route;
    };
    QPointer<NavitInstance> m_navit;
    std::deque<Entry> m_entries; /**< The callbacks refer to the entries, their addresses have to stay the same */

    void add(NavitInstance *navit, enum attr_type type, std::function<void()> function, bool route);
};
