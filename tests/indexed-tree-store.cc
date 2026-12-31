/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <random>
#include <string>

#include "indexed-tree-store.h"

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif

namespace
{

/** Compare the path of every row, in order, with one counted independently. */
void check_paths(GtkTreeModel *model, GtkTreeIter *parent, const std::string &prefix)
{
	GtkTreeIter iter;
	int index = 0;
	for (gboolean valid = gtk_tree_model_iter_children(model, &iter, parent); valid; valid = gtk_tree_model_iter_next(model, &iter))
		{
		const std::string expected = prefix + std::to_string(index++);
		g_autofree gchar *path = gtk_tree_model_get_string_from_iter(model, &iter);
		ASSERT_EQ(path, expected);
		if (gtk_tree_model_iter_has_child(model, &iter)) check_paths(model, &iter, expected + ":");
		}
}

void check_path_cb(GtkTreeModel *model, GtkTreePath *path, GtkTreeIter *iter, gpointer)
{
	g_autoptr(GtkTreePath) found = gtk_tree_model_get_path(model, iter);
	EXPECT_EQ(gtk_tree_path_compare(path, found), 0);
}

TEST(IndexedTreeStoreTest, PathsStayCorrectWhenRowsChange)
{
	GType types[] = {G_TYPE_INT};
	g_autoptr(GtkTreeStore) store = indexed_tree_store_new(1, types);
	auto *model = GTK_TREE_MODEL(store);
	g_signal_connect(store, "row-inserted", G_CALLBACK(check_path_cb), nullptr);
	g_signal_connect(store, "row-changed", G_CALLBACK(check_path_cb), nullptr);

	std::mt19937 random(1);
	for (int step = 0; step < 600; ++step)
		{
		const int count = gtk_tree_model_iter_n_children(model, nullptr);
		GtkTreeIter iter;
		GtkTreeIter row;
		const bool found = count > 0 && gtk_tree_model_iter_nth_child(model, &row, nullptr, random() % count);
		if (found)
			{
			// Leave a position to continue from.
			g_autoptr(GtkTreePath) path = gtk_tree_model_get_path(model, &row);
			}
		switch (random() % 6)
			{
			case 0:
				gtk_tree_store_insert_before(store, &iter, nullptr, found ? &row : nullptr);
				break;
			case 1:
				gtk_tree_store_insert_after(store, &iter, nullptr, found ? &row : nullptr);
				break;
			case 2:
				gtk_tree_store_append(store, &iter, found ? &row : nullptr);
				break;
			case 3:
				if (found && step % 2) gtk_tree_store_remove(store, &row);
				break;
			case 4:
				if (found) gtk_tree_store_set(store, &row, 0, step, -1);
				break;
			default:
				if (found) gtk_tree_store_move_after(store, &row, nullptr);
				break;
			}
		ASSERT_NO_FATAL_FAILURE(check_paths(model, nullptr, ""));
		}
	EXPECT_GT(gtk_tree_model_iter_n_children(model, nullptr), 20);
	gtk_tree_store_clear(store);
	GtkTreeIter iter;
	gtk_tree_store_append(store, &iter, nullptr);
	check_paths(model, nullptr, "");
}

} // namespace

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
