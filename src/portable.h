/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file
 * @brief Keep settings beside the application instead of in the user profile
 */

#ifndef PORTABLE_H
#define PORTABLE_H

#include <glib.h>

/**
 * @brief Find and create the settings folder of a portable installation
 * @param prefix Installation directory
 * @returns nullptr if this is not a portable installation, or the folder cannot be created
 */
gchar *portable_settings_dir(const gchar *prefix);

/**
 * @brief Use the settings folder if this is a portable installation
 *
 * This must be called before anything asks GLib for a user directory.
 */
bool portable_mode_init(const gchar *prefix);

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
