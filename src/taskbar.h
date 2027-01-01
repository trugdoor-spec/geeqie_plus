/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file
 * @brief Tell the Windows taskbar how to start another copy of the application
 */

#ifndef TASKBAR_H
#define TASKBAR_H

#include <gtk/gtk.h>

/**
 * @brief Identify the application to the taskbar
 * @param application_id Identifier shared by all windows of this installation
 * @param prefix Installation directory, which contains the launcher
 */
void taskbar_init(const gchar *application_id, const gchar *prefix);

/** @brief Make the taskbar button of a window start the launcher. Call this before the window is realized. */
void taskbar_add_window(GtkWindow *window);

/** @brief Give the keyboard focus to a window that was opened from the taskbar. GTK does this only if the application is active. */
void taskbar_activate_window(GtkWindow *window);

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
