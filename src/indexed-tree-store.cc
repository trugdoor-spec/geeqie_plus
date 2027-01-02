/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "indexed-tree-store.h"

#include <initializer_list>
#include <unordered_map>
#include <vector>

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif

namespace
{

/** Forgotten when rows are added, removed, or moved */
struct RowIndex
{
	std::vector<GtkTreeIter> rows; /**< top level only */
	std::unordered_map<gpointer, gint> positions; /**< of the top level rows, by GtkTreeIter::user_data */

	gint value_column = -1;
	std::unordered_map<gconstpointer, GtkTreeIter> values; /**< rows of all levels */

	gsize n_rows = 0;
	gsize counted = 0; /**< rows that GtkTreeStore counted since the last change */
};

struct IndexedTreeStore
{
	GtkTreeStore parent;
	GtkTreeIter last_iter;
	GtkTreePath *last_path; /**< path of last_iter, or nullptr if the rows have changed */
	RowIndex *index;
};

struct IndexedTreeStoreClass
{
	GtkTreeStoreClass parent_class;
};

GtkTreeModelIface *parent_model;

void indexed_tree_store_model_init(GtkTreeModelIface *iface);

G_DEFINE_TYPE_WITH_CODE(IndexedTreeStore, indexed_tree_store, GTK_TYPE_TREE_STORE,
                        G_IMPLEMENT_INTERFACE(GTK_TYPE_TREE_MODEL, indexed_tree_store_model_init))

/** Remember the positions of all rows once counting them has taken longer than that. */
void indexed_tree_store_counted(IndexedTreeStore *store, gint position)
{
	constexpr gint min_position = 64;
	if (position < min_position) return;

	auto *model = reinterpret_cast<GtkTreeModel *>(store);
	if (!store->index) store->index = new RowIndex;
	RowIndex &index = *store->index;
	if (!index.rows.empty()) return;

	if (index.n_rows == 0) index.n_rows = parent_model->iter_n_children(model, nullptr);
	index.counted += position;
	if (index.counted < 3 * index.n_rows) return;

	index.rows.reserve(index.n_rows);
	index.positions.reserve(index.n_rows);
	GtkTreeIter iter;
	for (gboolean valid = parent_model->iter_children(model, &iter, nullptr); valid; valid = parent_model->iter_next(model, &iter))
		{
		index.positions.emplace(iter.user_data, static_cast<gint>(index.rows.size()));
		index.rows.push_back(iter);
		}
}

gboolean indexed_tree_store_get_iter(GtkTreeModel *model, GtkTreeIter *iter, GtkTreePath *path)
{
	auto *store = reinterpret_cast<IndexedTreeStore *>(model);
	const gint *indices = gtk_tree_path_get_indices(path);
	if (gtk_tree_path_get_depth(path) != 1 || indices[0] < 0) return parent_model->get_iter(model, iter, path);

	if (store->index && static_cast<gsize>(indices[0]) < store->index->rows.size())
		{
		*iter = store->index->rows[indices[0]];
		return TRUE;
		}

	const gboolean found = parent_model->get_iter(model, iter, path);
	if (found) indexed_tree_store_counted(store, indices[0]);
	return found;
}

gboolean indexed_tree_store_iter_nth_child(GtkTreeModel *model, GtkTreeIter *iter, GtkTreeIter *parent, gint n)
{
	auto *store = reinterpret_cast<IndexedTreeStore *>(model);
	if (parent || n < 0) return parent_model->iter_nth_child(model, iter, parent, n);

	if (store->index && static_cast<gsize>(n) < store->index->rows.size())
		{
		*iter = store->index->rows[n];
		return TRUE;
		}

	const gboolean found = parent_model->iter_nth_child(model, iter, nullptr, n);
	if (found) indexed_tree_store_counted(store, n);
	return found;
}

GtkTreePath *indexed_tree_store_get_path(GtkTreeModel *model, GtkTreeIter *iter)
{
	auto *store = reinterpret_cast<IndexedTreeStore *>(model);

	if (store->last_path && store->last_iter.stamp == iter->stamp)
		{
		if (store->last_iter.user_data == iter->user_data) return gtk_tree_path_copy(store->last_path);

		GtkTreeIter next = store->last_iter;
		if (parent_model->iter_next(model, &next) && next.user_data == iter->user_data)
			{
			store->last_iter = *iter;
			gtk_tree_path_next(store->last_path);
			return gtk_tree_path_copy(store->last_path);
			}
		}

	GtkTreePath *path = nullptr;
	if (store->index)
		{
		const auto found = store->index->positions.find(iter->user_data);
		if (found != store->index->positions.end()) path = gtk_tree_path_new_from_indices(found->second, -1);
		}
	if (!path)
		{
		path = parent_model->get_path(model, iter);
		if (path && gtk_tree_path_get_depth(path) == 1) indexed_tree_store_counted(store, gtk_tree_path_get_indices(path)[0]);
		}
	g_clear_pointer(&store->last_path, gtk_tree_path_free);
	if (path)
		{
		store->last_iter = *iter;
		store->last_path = gtk_tree_path_copy(path);
		}
	return path;
}

void indexed_tree_store_model_init(GtkTreeModelIface *iface)
{
	parent_model = static_cast<GtkTreeModelIface *>(g_type_interface_peek_parent(iface));
	iface->get_path = indexed_tree_store_get_path;
	iface->get_iter = indexed_tree_store_get_iter;
	iface->iter_nth_child = indexed_tree_store_iter_nth_child;
}

void indexed_tree_store_forget(IndexedTreeStore *store)
{
	g_clear_pointer(&store->last_path, gtk_tree_path_free);
	delete store->index;
	store->index = nullptr;
}

void indexed_tree_store_add_values(GtkTreeModel *model, GtkTreeIter *parent, RowIndex &index)
{
	GtkTreeIter iter;
	for (gboolean valid = parent_model->iter_children(model, &iter, parent); valid; valid = parent_model->iter_next(model, &iter))
		{
		gpointer value = nullptr;
		gtk_tree_model_get(model, &iter, index.value_column, &value, -1);
		index.values.emplace(value, iter);
		indexed_tree_store_add_values(model, &iter, index);
		}
}

void indexed_tree_store_finalize(GObject *object)
{
	indexed_tree_store_forget(reinterpret_cast<IndexedTreeStore *>(object));
	G_OBJECT_CLASS(indexed_tree_store_parent_class)->finalize(object);
}

void indexed_tree_store_class_init(IndexedTreeStoreClass *klass)
{
	G_OBJECT_CLASS(klass)->finalize = indexed_tree_store_finalize;
}

void indexed_tree_store_init(IndexedTreeStore *store)
{
	// Connected first, so that the other handlers get correct paths.
	for (const gchar *signal : {"row-inserted", "row-deleted", "rows-reordered"})
		{
		g_signal_connect(store, signal, G_CALLBACK(indexed_tree_store_forget), nullptr);
		}
}

} // namespace

GtkTreeStore *indexed_tree_store_new(gint n_columns, GType *types)
{
	auto *store = GTK_TREE_STORE(g_object_new(indexed_tree_store_get_type(), nullptr));
	gtk_tree_store_set_column_types(store, n_columns, types);
	return store;
}

bool indexed_tree_store_find(GtkTreeModel *model, gint column, gconstpointer value, GtkTreeIter *iter)
{
	auto *store = reinterpret_cast<IndexedTreeStore *>(model);
	// Read the rows again when a value is unknown, because it can be set after its row was added.
	for (const bool read : {false, true})
		{
		if (read)
			{
			if (!store->index) store->index = new RowIndex;
			store->index->value_column = column;
			store->index->values.clear();
			indexed_tree_store_add_values(model, nullptr, *store->index);
			}
		if (!store->index || store->index->value_column != column) continue;

		const auto found = store->index->values.find(value);
		if (found == store->index->values.end()) continue;

		*iter = found->second;
		return true;
		}
	return false;
}

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
