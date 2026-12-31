/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "indexed-tree-store.h"

#include <initializer_list>

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif

namespace
{

struct IndexedTreeStore
{
	GtkTreeStore parent;
	GtkTreeIter last_iter;
	GtkTreePath *last_path; /**< path of last_iter, or nullptr if the rows have changed */
};

struct IndexedTreeStoreClass
{
	GtkTreeStoreClass parent_class;
};

GtkTreeModelIface *parent_model;

void indexed_tree_store_model_init(GtkTreeModelIface *iface);

G_DEFINE_TYPE_WITH_CODE(IndexedTreeStore, indexed_tree_store, GTK_TYPE_TREE_STORE,
                        G_IMPLEMENT_INTERFACE(GTK_TYPE_TREE_MODEL, indexed_tree_store_model_init))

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

	GtkTreePath *path = parent_model->get_path(model, iter);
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
}

void indexed_tree_store_forget(IndexedTreeStore *store)
{
	g_clear_pointer(&store->last_path, gtk_tree_path_free);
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

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
