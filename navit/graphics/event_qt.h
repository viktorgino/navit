/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2017 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#pragma once

#include <functional>

void qt_event_init(void);

/**
 * @brief Run a task on the event thread. All events and drawing are handled on this thread.
 *
 * The task is run right away if this is called from the event thread or if the thread isn't running.
 *
 * @param task The task to run
 * @param wait Return only after the task has finished
 */
void qt_event_run(std::function<void()> task, bool wait);

/**
 * @brief Queue a task on the event thread. It is dropped if the thread isn't running.
 */
void qt_event_post(std::function<void()> task);

/**
 * @brief Finish the current event and stop the event thread. No further events are handled afterwards.
 */
void qt_event_stop();
