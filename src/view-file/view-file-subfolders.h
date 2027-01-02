/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file
 * @brief Images from subfolders in a file list
 */

#ifndef VIEW_FILE_VIEW_FILE_SUBFOLDERS_H
#define VIEW_FILE_VIEW_FILE_SUBFOLDERS_H

#include <glib.h>

#include "filedata.h"

struct ViewFile;

/** Turn the images from subfolders on or off, without refreshing the list. */
void vf_subfolders_set(ViewFile *vf, gboolean enable);

/** @returns TRUE if the list shows images from subfolders */
gboolean vf_subfolders_shown(const ViewFile *vf);

/** @returns TRUE while subfolders are being read */
gboolean vf_subfolders_reading(const ViewFile *vf);

/** Read the subfolders of a folder in the background. nullptr forgets all subfolders. */
void vf_subfolders_start(ViewFile *vf, FileData *dir_fd);

/** Read all subfolders again in the background. The list keeps the known images until then. */
void vf_subfolders_rescan(ViewFile *vf);

/** @returns The contents of the folder itself if they have just been read, to avoid reading them again, or nullptr */
const FileData::FileList::Listing *vf_subfolders_root_listing(const ViewFile *vf);

/** Add the images found so far to a list. */
void vf_subfolders_append(ViewFile *vf, GList **list);

/**
 * @brief Tell that something changed at a path
 * @returns TRUE if the path is a subfolder of the list, or in one, so that the list needs a refresh
 */
gboolean vf_subfolders_changed(ViewFile *vf, const gchar *path);

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
