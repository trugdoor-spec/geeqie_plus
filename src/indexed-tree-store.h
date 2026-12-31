/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file
 * @brief GtkTreeStore that finds the paths of consecutive rows quickly
 */

#ifndef INDEXED_TREE_STORE_H
#define INDEXED_TREE_STORE_H

#include <gtk/gtk.h>

/**
 * @brief Create a tree store
 *
 * GtkTreeView asks for the path of a row whenever it prepares a cell. GtkTreeStore
 * counts all preceding rows each time, so showing a list takes time proportional to
 * the square of its length. This store continues from the previous row instead.
 */
GtkTreeStore *indexed_tree_store_new(gint n_columns, GType *types);

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
