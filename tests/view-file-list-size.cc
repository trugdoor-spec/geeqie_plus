/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <filesystem>
#include <fstream>
#include <string>

#include <gtk/gtk.h>

#include "filedata.h"
#include "filefilter.h"
#include "options.h"
#include "view-file.h"
#include "view-file/view-file-list.h"

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif

namespace
{

namespace fs = std::filesystem;

class ListRowSize : public testing::Test
{
    protected:
	void SetUp() override
	{
		if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
		if (!options) options = conf_options_new();
		filter_add_defaults();
		filter_rebuild();
		saved = options->thumbnails.size;
		saved_stars = options->show_star_rating;
		g_autofree gchar *created = g_dir_make_tmp("geeqie-row-size-XXXXXX", nullptr);
		ASSERT_NE(created, nullptr);
		directory = created;
		for (int i = 0; i < 40; i++) write(std::to_string(1000 + i) + ".png");
		write("a considerably longer name than all of the other files have.png");
		write("\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e.png");
	}

	void TearDown() override
	{
		if (window) gtk_window_destroy(GTK_WINDOW(window));
		if (directory.empty()) return;
		options->thumbnails.size = saved;
		options->show_star_rating = saved_stars;
		sidecar_ext_parse(options->sidecar.ext);
		fs::remove_all(directory);
	}

	void write(const std::string &name) const
	{
		std::ofstream(directory / fs::u8path(name)) << "not a real image";
	}

	void open()
	{
		vf = vf_new(FILEVIEW_LIST, nullptr);
		window = gtk_window_new();
		gtk_window_set_default_size(GTK_WINDOW(window), 900, 700);
		gtk_window_set_child(GTK_WINDOW(window), vf->widget);
		FileData *dir_fd = file_data_new_dir(directory.string().c_str());
		vf_set_fd(vf, dir_fd);
		file_data_unref(dir_fd);
		gtk_window_present(GTK_WINDOW(window));
		settle();
	}

	static void settle()
	{
		for (int i = 0; i < 200; i++)
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			g_usleep(1000);
			}
	}

	static int row_height(GtkWidget *view, int row)
	{
		g_autoptr(GtkTreePath) path = gtk_tree_path_new_from_indices(row, -1);
		GdkRectangle area;
		gtk_tree_view_get_background_area(GTK_TREE_VIEW(view), path, nullptr, &area);
		return area.height;
	}

	/** Compare the space given to each row with the space that its texts need. */
	void check_view(GtkWidget *widget) const
	{
		auto *view = GTK_TREE_VIEW(widget);
		EXPECT_TRUE(gtk_tree_view_get_fixed_height_mode(view));
		auto *model = gtk_tree_view_get_model(view);
		g_autoptr(GList) columns = gtk_tree_view_get_columns(view);
		GtkTreeIter iter;
		int row = 0;
		for (gboolean valid = gtk_tree_model_get_iter_first(model, &iter); valid; valid = gtk_tree_model_iter_next(model, &iter), row++)
			{
			SCOPED_TRACE(row);
			EXPECT_EQ(row_height(widget, row), row_height(widget, 0));
			for (GList *work = columns; work; work = work->next)
				{
				auto *column = GTK_TREE_VIEW_COLUMN(work->data);
				if (!gtk_tree_view_column_get_visible(column)) continue;
				gtk_tree_view_column_cell_set_cell_data(column, model, &iter, FALSE, FALSE);
				g_autoptr(GList) cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(column));
				if (!GTK_IS_CELL_RENDERER_TEXT(cells->data)) continue;
				GtkRequisition natural;
				gtk_cell_renderer_get_preferred_size(GTK_CELL_RENDERER(cells->data), widget, nullptr, &natural);
				EXPECT_LE(natural.height, row_height(widget, row));
				EXPECT_LE(natural.width, gtk_tree_view_column_get_width(column));
				}
			}
		EXPECT_EQ(row, 42);
	}

	fs::path directory;
	ViewFile *vf = nullptr;
	GtkWidget *window = nullptr;
	decltype(options->thumbnails.size) saved{};
	gboolean saved_stars = FALSE;
};

TEST_F(ListRowSize, TextFitsInBothViews)
{
	open();
	check_view(vf->listview);
	check_view(VFLIST(vf)->details_view);
	EXPECT_EQ(row_height(vf->listview, 0), row_height(VFLIST(vf)->details_view, 0));
}

TEST_F(ListRowSize, FollowsThumbnailSizeAndStars)
{
	open();
	const int text_height = row_height(vf->listview, 0);
	for (const bool stars : {false, true})
		{
		options->show_star_rating = stars;
		for (const int size : {24, 128, 48, 256})
			{
			SCOPED_TRACE(size);
			options->thumbnails.size.width = size;
			options->thumbnails.size.height = size;
			vf_thumb_set(vf, TRUE);
			vf_refresh(vf);
			settle();
			check_view(vf->listview);
			EXPECT_GE(row_height(vf->listview, 0), size);
			// A tall thumbnail leaves no unused space.
			if (size == 256)
				{
				EXPECT_LE(row_height(vf->listview, 0), size + 8);
				}
			}
		}
	vf_thumb_set(vf, FALSE);
	// Without a layout, the texts are updated only when the size changes.
	options->thumbnails.size.width++;
	vf_refresh(vf);
	settle();
	EXPECT_EQ(row_height(vf->listview, 0), text_height);
}

TEST_F(ListRowSize, WidthFollowsNewFiles)
{
	open();
	const std::string name = "an even longer name than the longest of the names that were there before.png";
	write(name);
	vf_refresh(vf);
	settle();
	auto *column = gtk_tree_view_get_column(GTK_TREE_VIEW(vf->listview), 12);
	g_autoptr(PangoLayout) layout = gtk_widget_create_pango_layout(vf->listview, name.c_str());
	int width;
	pango_layout_get_pixel_size(layout, &width, nullptr);
	EXPECT_GE(gtk_tree_view_column_get_width(column), width);
}

TEST_F(ListRowSize, ExpandedSidecarsAreIndented)
{
	sidecar_ext_parse(".jpg;.xmp");
	write("photo.jpg");
	write("photo.xmp");
	open();
	auto *view = GTK_TREE_VIEW(vf->listview);
	auto *model = gtk_tree_view_get_model(view);
	GtkTreeIter iter;
	gboolean valid = gtk_tree_model_get_iter_first(model, &iter);
	while (valid && !gtk_tree_model_iter_has_child(model, &iter)) valid = gtk_tree_model_iter_next(model, &iter);
	ASSERT_TRUE(valid);
	g_autoptr(GtkTreePath) path = gtk_tree_model_get_path(model, &iter);
	auto *column = gtk_tree_view_get_column(view, 0);
	const int collapsed = gtk_tree_view_column_get_width(column);
	gtk_tree_view_expand_row(view, path, FALSE);
	settle();
	EXPECT_GT(gtk_tree_view_column_get_width(column), collapsed);
	g_autoptr(GtkTreePath) child = gtk_tree_path_copy(path);
	gtk_tree_path_down(child);
	GdkRectangle area;
	gtk_tree_view_get_cell_area(view, child, column, &area);
	EXPECT_GT(area.width, 0);
	EXPECT_EQ(row_height(vf->listview, 0), row_height(VFLIST(vf)->details_view, 0));
	gtk_tree_view_collapse_row(view, path);
	settle();
	EXPECT_EQ(gtk_tree_view_column_get_width(column), collapsed);
}

} // namespace

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
