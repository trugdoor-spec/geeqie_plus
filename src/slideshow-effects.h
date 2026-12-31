/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file
 * @brief Window that adjusts the movement and transitions of a slideshow while it runs
 */

#ifndef SLIDESHOW_EFFECTS_H
#define SLIDESHOW_EFFECTS_H

struct LayoutWindow;

/** Show the effects window, or bring it to the front. */
void slideshow_effects_show(LayoutWindow *lw);

/** Keep the window above the main or fullscreen window that is now in use. */
void slideshow_effects_update_parent(LayoutWindow *lw);

/** @brief Translated names in the order of GtkStackTransitionType; nullptr-terminated */
const char *const *slideshow_transition_names();

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
