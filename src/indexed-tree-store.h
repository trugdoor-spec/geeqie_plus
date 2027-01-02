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
 * the square of its length. This store continues from the previous row instead, and
 * remembers the positions of all rows when other rows are requested repeatedly.
 */
GtkTreeStore *indexed_tree_store_new(gint n_columns, GType *types);

/**
 * @brief Find the first row with a value in a pointer column
 *
 * The rows are read once after rows were added or removed, so the value of a row must not change later.
 */
bool indexed_tree_store_find(GtkTreeModel *model, gint column, gconstpointer value, GtkTreeIter *iter);

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
