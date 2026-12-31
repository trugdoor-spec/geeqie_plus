/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <string>

#include <gtk/gtk.h>

#include "filedata.h"
#include "filefilter.h"
#include "options.h"
#include "view-file.h"
#include "view-file/view-file-subfolders.h"

namespace
{

namespace fs = std::filesystem;

class Subfolders : public testing::TestWithParam<FileViewType>
{
    protected:
	void SetUp() override
	{
		if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
		if (!options) options = conf_options_new();
		filter_add_defaults();
		filter_rebuild();

		g_autofree gchar *created = g_dir_make_tmp("geeqie-subfolders-XXXXXX", nullptr);
		ASSERT_NE(created, nullptr);
		directory = created;
		fs::create_directories(directory / "a" / "deep");
		fs::create_directories(directory / "b");
		fs::create_directories(directory / "empty");
		write("top.png");
		write("a/same.png");
		write("a/notes.txt");
		write("a/deep/deep.png");
		write("b/same.png");
	}

	void TearDown() override
	{
		if (window) gtk_window_destroy(GTK_WINDOW(window));
		if (!directory.empty()) fs::remove_all(directory);
	}

	void write(const std::string &name) const
	{
		std::ofstream(directory / name) << "not a real image";
	}

	void open(const std::string &name = {})
	{
		FileData *dir_fd = file_data_new_dir((name.empty() ? directory : directory / name).string().c_str());
		if (!vf)
			{
			vf = vf_new(GetParam(), nullptr);
			window = gtk_window_new();
			gtk_window_set_child(GTK_WINDOW(window), vf->widget);
			}
		vf_set_fd(vf, dir_fd);
		file_data_unref(dir_fd);
	}

	/** Wait until the list shows the expected files. */
	void expect_files(const std::set<std::string> &expected) const
	{
		const gint64 deadline = g_get_monotonic_time() + (10 * G_TIME_SPAN_SECOND);
		do
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			g_usleep(1000);
			}
		while ((files() != expected || vf_subfolders_reading(vf)) && g_get_monotonic_time() < deadline);
		EXPECT_EQ(files(), expected);
		EXPECT_EQ(g_list_length(vf->list), expected.size());
	}

	std::set<std::string> files() const
	{
		std::set<std::string> names;
		for (GList *work = vf->list; work; work = work->next)
			{
			names.insert(fs::path(static_cast<FileData *>(work->data)->path).lexically_relative(directory).generic_string());
			}
		return names;
	}

	fs::path directory;
	ViewFile *vf = nullptr;
	GtkWidget *window = nullptr;
};

const std::set<std::string> all_files{"top.png", "a/same.png", "a/deep/deep.png", "b/same.png"};

TEST_P(Subfolders, CanBeTurnedOnAndOff)
{
	open();
	expect_files({"top.png"});
	vf_include_subfolders_set(vf, TRUE);
	expect_files(all_files);
	vf_include_subfolders_set(vf, FALSE);
	expect_files({"top.png"});
}

TEST_P(Subfolders, FollowTheOpenFolder)
{
	open();
	vf_include_subfolders_set(vf, TRUE);
	expect_files(all_files);
	open("a");
	expect_files({"a/same.png", "a/deep/deep.png"});
	open("empty");
	expect_files({});
	open();
	expect_files(all_files);
}

TEST_P(Subfolders, CloseWhileReading)
{
	open();
	vf_include_subfolders_set(vf, TRUE);
	EXPECT_TRUE(vf_subfolders_reading(vf));
}

TEST_P(Subfolders, LinksToParentFoldersEnd)
{
	std::error_code error;
	fs::create_directory_symlink(directory, directory / "a" / "loop", error);
	if (error) GTEST_SKIP() << "Requires symbolic links";
	fs::create_directory_symlink(directory / "b", directory / "a" / "other-b", error);
	open();
	vf_include_subfolders_set(vf, TRUE);
	// A folder that can be reached in two ways is shown once.
	expect_files(all_files);
}

TEST_P(Subfolders, ChangedFoldersAreReadAgain)
{
	open();
	vf_include_subfolders_set(vf, TRUE);
	expect_files(all_files);

	const auto changed = [this](const std::string &name)
		{
		return vf_subfolders_changed(vf, (directory / name).string().c_str());
		};

	fs::remove(directory / "a" / "same.png");
	EXPECT_TRUE(changed("a/same.png"));
	vf_refresh(vf);
	expect_files({"top.png", "a/deep/deep.png", "b/same.png"});

	fs::create_directories(directory / "a" / "new" / "newer");
	write("a/new/newer/new.png");
	EXPECT_TRUE(changed("a/new"));
	vf_refresh(vf);
	expect_files({"top.png", "a/deep/deep.png", "b/same.png", "a/new/newer/new.png"});

	fs::remove_all(directory / "a" / "new");
	EXPECT_TRUE(changed("a"));
	vf_refresh(vf);
	expect_files({"top.png", "a/deep/deep.png", "b/same.png"});

	// Rename a folder and back.
	fs::rename(directory / "b", directory / "c");
	EXPECT_TRUE(changed("b"));
	vf_refresh(vf);
	expect_files({"top.png", "a/deep/deep.png", "c/same.png"});
	fs::rename(directory / "c", directory / "b");
	EXPECT_TRUE(changed("c"));
	vf_refresh(vf);
	expect_files({"top.png", "a/deep/deep.png", "b/same.png"});

	EXPECT_FALSE(changed("elsewhere/x/file.png"));
}

TEST_P(Subfolders, RescanFindsChangesWithoutNotification)
{
	open();
	vf_include_subfolders_set(vf, TRUE);
	expect_files(all_files);
	fs::remove_all(directory / "a");
	fs::create_directory(directory / "d");
	write("d/d.png");
	vf_subfolders_rescan(vf);
	expect_files({"top.png", "b/same.png", "d/d.png"});
}

INSTANTIATE_TEST_SUITE_P(Views, Subfolders, testing::Values(FILEVIEW_LIST, FILEVIEW_ICON),
                         [](const auto &info) { return info.param == FILEVIEW_LIST ? "List" : "Icon"; });

} // namespace
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
