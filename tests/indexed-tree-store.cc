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
		GtkTreeIter found;
		ASSERT_TRUE(gtk_tree_model_get_iter_from_string(model, &found, path));
		ASSERT_EQ(found.user_data, iter.user_data);
		ASSERT_TRUE(gtk_tree_model_iter_nth_child(model, &found, parent, index - 1));
		ASSERT_EQ(found.user_data, iter.user_data);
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

TEST(IndexedTreeStoreTest, FindsRowsByValue)
{
	GType types[] = {G_TYPE_INT, G_TYPE_POINTER};
	g_autoptr(GtkTreeStore) store = indexed_tree_store_new(2, types);
	auto *model = GTK_TREE_MODEL(store);
	static gint values[500];
	GtkTreeIter iter;
	EXPECT_FALSE(indexed_tree_store_find(model, 1, &values[0], &iter));
	for (gint &value : values)
		{
		GtkTreeIter row;
		gtk_tree_store_prepend(store, &row, nullptr);
		// The row exists before it has its value.
		EXPECT_FALSE(indexed_tree_store_find(model, 1, &value, &iter));
		gtk_tree_store_set(store, &row, 1, &value, -1);
		ASSERT_TRUE(indexed_tree_store_find(model, 1, &value, &iter));
		ASSERT_EQ(iter.user_data, row.user_data);
		}
	ASSERT_TRUE(indexed_tree_store_find(model, 1, &values[100], &iter));
	static gint child_value;
	GtkTreeIter child;
	gtk_tree_store_append(store, &child, &iter);
	gtk_tree_store_set(store, &child, 1, &child_value, -1);
	ASSERT_TRUE(indexed_tree_store_find(model, 1, &child_value, &iter));
	EXPECT_EQ(iter.user_data, child.user_data);

	check_paths(model, nullptr, "");
	ASSERT_TRUE(indexed_tree_store_find(model, 1, &values[100], &iter));
	gtk_tree_store_remove(store, &iter);
	EXPECT_FALSE(indexed_tree_store_find(model, 1, &values[100], &iter));
	EXPECT_FALSE(indexed_tree_store_find(model, 1, &child_value, &iter));
	ASSERT_TRUE(indexed_tree_store_find(model, 1, &values[101], &iter));
	check_paths(model, nullptr, "");
}

} // namespace

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
