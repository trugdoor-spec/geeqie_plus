/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <glib/gstdio.h>

#include "portable.h"

namespace
{

TEST(PortableTest, SettingsFolderNeedsMarker)
{
	g_autofree gchar *prefix = g_dir_make_tmp("geeqie portable XXXXXX", nullptr);
	ASSERT_NE(prefix, nullptr);
	g_autofree gchar *marker = g_build_filename(prefix, "portable.txt", nullptr);
	g_autofree gchar *expected = g_build_filename(prefix, "settings", nullptr);

	EXPECT_EQ(portable_settings_dir(nullptr), nullptr);
	EXPECT_EQ(portable_settings_dir(prefix), nullptr);
	EXPECT_FALSE(portable_mode_init(prefix));
	EXPECT_FALSE(g_file_test(expected, G_FILE_TEST_EXISTS));

	ASSERT_TRUE(g_file_set_contents(marker, "", 0, nullptr));
	g_autofree gchar *settings = portable_settings_dir(prefix);
	EXPECT_STREQ(settings, expected);
	for (const gchar *name : {"config", "data", "cache"})
		{
		g_autofree gchar *path = g_build_filename(expected, name, nullptr);
		EXPECT_TRUE(g_file_test(path, G_FILE_TEST_IS_DIR)) << name;
		g_rmdir(path);
		}
	g_rmdir(expected);
	g_unlink(marker);
	g_rmdir(prefix);
}

} // namespace
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
