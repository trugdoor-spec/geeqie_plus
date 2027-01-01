/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file
 * @brief Tell the Windows taskbar how to start another copy of the application
 *
 * By default the taskbar starts the program that owns the window, which is a
 * console program here. The launcher starts it without a console window.
 */

#include "taskbar.h"

#include <windows.h>

#include <propsys.h>
#include <shellapi.h>
#include <shobjidl.h>

// The property keys are defined, not only declared, after this.
#include <initguid.h>

#include <propkey.h>

#include <string>

#include <gdk/win32/gdkwin32.h>

namespace
{

std::wstring taskbar_id;
std::wstring launcher;

std::wstring to_wide(const gchar *text)
{
	g_autofree auto *wide = reinterpret_cast<wchar_t *>(g_utf8_to_utf16(text, -1, nullptr, nullptr, nullptr));
	return wide ? wide : L"";
}

void set_property(IPropertyStore *store, const PROPERTYKEY &key, std::wstring value)
{
	PROPVARIANT variant{};
	variant.vt = VT_LPWSTR;
	variant.pwszVal = value.data();
	store->SetValue(key, variant);
}

HWND window_get_handle(GtkWidget *widget)
{
	GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(widget));
	return surface && GDK_IS_WIN32_SURFACE(surface) ? gdk_win32_surface_get_handle(surface) : nullptr;
}

void window_realize_cb(GtkWidget *widget, gpointer)
{
	HWND handle = window_get_handle(widget);
	IPropertyStore *store = nullptr;
	if (!handle || FAILED(SHGetPropertyStoreForWindow(handle, IID_PPV_ARGS(&store)))) return;

	// The identifier applies the other properties, so it must be the last one.
	set_property(store, PKEY_AppUserModel_RelaunchCommand, L"\"" + launcher + L"\"");
	set_property(store, PKEY_AppUserModel_RelaunchDisplayNameResource, L"Geeqie"); // NOTRANSLATE: Application name.
	set_property(store, PKEY_AppUserModel_RelaunchIconResource, launcher + L",0");
	set_property(store, PKEY_AppUserModel_ID, taskbar_id);
	store->Release();
}

} // namespace

void taskbar_init(const gchar *application_id, const gchar *prefix)
{
	if (!prefix) return;

	g_autofree gchar *path = g_build_filename(prefix, "Geeqie.exe", nullptr); // NOTRANSLATE: File name.
	if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) return;

	taskbar_id = to_wide(application_id);
	launcher = to_wide(path);
	SetCurrentProcessExplicitAppUserModelID(taskbar_id.c_str());
}

void taskbar_add_window(GtkWindow *window)
{
	if (!launcher.empty()) g_signal_connect(window, "realize", G_CALLBACK(window_realize_cb), nullptr);
}

void taskbar_activate_window(GtkWindow *window)
{
	if (HWND handle = window_get_handle(GTK_WIDGET(window))) SetForegroundWindow(handle);
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
