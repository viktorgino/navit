/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2008 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public
 * License along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#ifndef NAVIT_EVENT_H
#define NAVIT_EVENT_H

#ifdef __cplusplus
extern "C" {
#endif

    struct event_idle;
    struct event_timeout;
    struct callback;

    /* Everything is called from the core thread, see core/core_thread.h. C++ code uses the class CoreTimer instead. */

    /**
     * @brief Call a callback after some time
     *
     * @param timeout Time in milliseconds
     * @param multi Whether to call it again and again. The timeout is removed after the first call otherwise.
     * @param cb The callback, it is not freed
     */
    struct event_timeout *event_add_timeout(int timeout, int multi, struct callback *cb);
    /** The callback isn't called any more after this has returned */
    void event_remove_timeout(struct event_timeout *ev);

    /** Call a callback each time there is nothing else to do. The priority isn't used. */
    struct event_idle *event_add_idle(int priority, struct callback *cb);
    void event_remove_idle(struct event_idle *ev);
#ifdef __cplusplus
}
#endif
#endif
