/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "portable.h"

namespace
{

constexpr gchar PORTABLE_MARKER[] = "portable.txt";
constexpr gchar PORTABLE_SETTINGS[] = "settings";

struct UserDir
{
	const gchar *name;
	const gchar *variable;
	const gchar *(*get)();
};

constexpr UserDir user_dirs[] = {
	{ "config", "XDG_CONFIG_HOME", g_get_user_config_dir }, // NOTRANSLATE: Directory and environment variable names.
	{ "data", "XDG_DATA_HOME", g_get_user_data_dir }, // NOTRANSLATE: Directory and environment variable names.
	{ "cache", "XDG_CACHE_HOME", g_get_user_cache_dir }, // NOTRANSLATE: Directory and environment variable names.
};

} // namespace

gchar *portable_settings_dir(const gchar *prefix)
{
	if (!prefix) return nullptr;

	g_autofree gchar *marker = g_build_filename(prefix, PORTABLE_MARKER, nullptr);
	if (!g_file_test(marker, G_FILE_TEST_IS_REGULAR)) return nullptr;

	g_autofree gchar *settings = g_build_filename(prefix, PORTABLE_SETTINGS, nullptr);
	for (const auto &dir : user_dirs)
		{
		g_autofree gchar *path = g_build_filename(settings, dir.name, nullptr);
		if (g_mkdir_with_parents(path, 0700) != 0)
			{
			g_printerr("Cannot create %s; using the settings of the user profile\n", path); // NOTRANSLATE: Diagnostic message.
			return nullptr;
			}
		}

	return g_steal_pointer(&settings);
}

bool portable_mode_init(const gchar *prefix)
{
	g_autofree gchar *settings = portable_settings_dir(prefix);
	if (!settings) return false;

	for (const auto &dir : user_dirs)
		{
		g_autofree gchar *previous = g_strdup(g_getenv(dir.variable));
		g_autofree gchar *path = g_build_filename(settings, dir.name, nullptr);
		g_setenv(dir.variable, path, TRUE);
		dir.get();

		// GLib remembers the directory. Do not redirect the settings of other programs started from here.
		if (previous)
			{
			g_setenv(dir.variable, previous, TRUE);
			}
		else
			{
			g_unsetenv(dir.variable);
			}
		}

	return true;
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
