/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "ui-file-chooser.h"

#include <algorithm>
#include <config.h>
#include <string>
#include <vector>

#if HAVE_ARCHIVE
#include <archive.h>
#include <archive_entry.h>
#endif
#if HAVE_PDF
#include <poppler.h>
#endif

#include "cache.h"
#include "filefilter.h"
#include "history-list.h"
#include "intl.h"
#include "layout.h"
#include "log.h"
#include "main-defines.h"
#include "options.h"
#include "pixbuf-util.h"
#include "ui-fileops.h"
#include "ui-misc.h"
#include "ui-tabcomp.h"

namespace {

constexpr gint FILE_DIALOG_RESPONSE_ALTERNATE = 1;

struct PendingFileDialog
{
	FileDialogAction action;
	FileDialogCallback callback;
	FileDialogCallback alternate_callback;
	gpointer data;
	GtkWidget *dialog;
	GtkWidget *chooser;
	GtkWidget *checkbox;
	gboolean *checkbox_value;
	GtkWidget *preview_scroller;
	gchar *preview_path;
	GCancellable *preview_cancellable;
	guint preview_timer_id;
	gboolean finished;
	gboolean accept_existing;
	GtkWidget *destination_label;
	GFile *navigation_child;
	GList *selection_models;
};

void finish_file_dialog(PendingFileDialog *pending, gint response_id);
GFile *get_selected_file(PendingFileDialog *pending);
void update_destination(PendingFileDialog *pending);

gboolean file_dialog_key_pressed_cb(GtkEventControllerKey *controller, guint keyval, guint,
	                                GdkModifierType state, gpointer)
{
	if (keyval != GDK_KEY_Tab || state & GDK_CONTROL_MASK) return FALSE;

	GtkWidget *dialog = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(dialog));
	if (!GTK_IS_ENTRY(focus)) return FALSE;

	const gchar *text = gtk_editable_get_text(GTK_EDITABLE(focus));
	if (text[0] != G_DIR_SEPARATOR && text[0] != '~') return FALSE;

	tab_completion_complete(focus, TRUE);
	return TRUE;
}

gboolean is_image_file(const gchar *path)
{
	g_autoptr(GFile) file = g_file_new_for_path(path);
	g_autoptr(GError) error = nullptr;
	g_autoptr(GFileInfo) info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE, G_FILE_QUERY_INFO_NONE, nullptr, &error);

	if (!info)
		{
		return FALSE;
		}

	const gchar *content_type = g_file_info_get_content_type(info);
	return content_type && g_str_has_prefix(content_type, "image/");
}

gboolean is_text_file(const gchar *filename)
{
	gboolean result_uncertain = TRUE;

	g_autofree gchar *content_type = g_content_type_guess(filename, nullptr, 0, &result_uncertain);

	return !result_uncertain && content_type && g_str_has_prefix(content_type, "text/plain");
}

#if HAVE_ARCHIVE
gboolean is_archive_file(const gchar *filename)
{
	gboolean result_uncertain = TRUE;

	g_autofree gchar *content_type = g_content_type_guess(filename, nullptr, 0, &result_uncertain);

	return !result_uncertain && content_type &&
	       (g_str_has_prefix(content_type, "application/zip") ||
	        g_str_has_prefix(content_type, "application/x-tar") ||
	        g_str_has_prefix(content_type, "application/x-7z-compressed") ||
	        g_str_has_prefix(content_type, "application/x-bzip2") ||
	        g_str_has_prefix(content_type, "application/gzip") ||
	        g_str_has_prefix(content_type, "application/vnd.rar"));
}

GtkWidget *create_archive_preview(const gchar *filename)
{
	struct archive *archive = archive_read_new();
	archive_read_support_filter_all(archive);
	archive_read_support_format_all(archive);

	if (archive_read_open_filename(archive, filename, 10240) != ARCHIVE_OK)
		{
		archive_read_close(archive);
		archive_read_free(archive);
		return nullptr;
		}

	g_autoptr(GString) output = g_string_new(nullptr);
	struct archive_entry *entry;
	gint result;

	while ((result = archive_read_next_header(archive, &entry)) == ARCHIVE_OK)
		{
		const gchar *pathname = archive_entry_pathname(entry);
		if (pathname)
			{
			g_string_append(output, pathname);
			g_string_append_c(output, '\n');
			}

		result = archive_read_data_skip(archive);
		if (result != ARCHIVE_OK)
			{
			log_printf("Error skipping archive data: %s\n", archive_error_string(archive)); // NOTRANSLATE: Diagnostic message.
			break;
			}
		}

	if (result != ARCHIVE_EOF && result != ARCHIVE_OK)
		{
		log_printf("Error reading archive: %s\n", archive_error_string(archive)); // NOTRANSLATE: Diagnostic message.
		}

	archive_read_close(archive);
	archive_read_free(archive);

	GtkWidget *textview = gtk_text_view_new();
	gtk_text_view_set_editable(GTK_TEXT_VIEW(textview), FALSE);
	gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(textview), FALSE);
	gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(textview)), output->str, -1);

	return textview;
}
#endif

/** @brief Choose an icon from the name alone, because reading each file would block the dialog */
const gchar *file_entry_icon_name(const gchar *name)
{
	switch (filter_file_get_class(name))
		{
		case FORMAT_CLASS_IMAGE:
		case FORMAT_CLASS_RAWIMAGE:
			return GQ_ICON_IMAGE;
		case FORMAT_CLASS_COLLECTION:
			return GQ_ICON_FILE_FILTER;
		default:
			break;
		}
#if HAVE_ARCHIVE
	if (is_archive_file(name))
		{
		return GQ_ICON_ARCHIVE;
		}
#endif
	if (g_str_has_suffix(name, ".pdf"))
		{
		return GQ_ICON_PDF;
		}
	if (g_str_has_suffix(name, ".icc"))
		{
		return GQ_ICON_GRAPHICS;
		}

	return GQ_ICON_FILE;
}

GtkWidget *create_text_preview(const gchar *filename)
{
	GtkWidget *textview = gtk_text_view_new();
	gtk_text_view_set_editable(GTK_TEXT_VIEW(textview), FALSE);
	gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(textview), FALSE);
	gtk_text_view_set_monospace(GTK_TEXT_VIEW(textview), TRUE);

	g_autoptr(GError) error = nullptr;
	GIOChannel *channel = g_io_channel_new_file(filename, "r", &error);
	if (!channel)
		{
		log_printf("Error opening file %s: %s\n", filename, error->message); // NOTRANSLATE: Diagnostic message.
		return textview;
		}

	g_autoptr(GString) content = g_string_new(nullptr);
	gchar *line = nullptr;
	gsize len;
	GIOStatus status = G_IO_STATUS_NORMAL;
	gint line_count = 0;

	while (line_count < 100 &&
	       (status = g_io_channel_read_line(channel, &line, &len, nullptr, &error)) == G_IO_STATUS_NORMAL)
		{
		g_string_append(content, line);
		g_free(line);
		line = nullptr;
		line_count++;
		}

	if (status == G_IO_STATUS_ERROR && error)
		{
		log_printf("Error reading file: %s\n", error->message); // NOTRANSLATE: Diagnostic message.
		}

	g_io_channel_shutdown(channel, TRUE, nullptr);
	g_io_channel_unref(channel);

	gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(textview)), content->str, -1);

	return textview;
}

GtkWidget *create_icc_preview(const gchar *filename)
{
	GtkWidget *textview = gtk_text_view_new();
	gtk_text_view_set_editable(GTK_TEXT_VIEW(textview), FALSE);
	gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(textview), FALSE);
	gtk_text_view_set_monospace(GTK_TEXT_VIEW(textview), TRUE);

	g_autofree gchar *stdout_data = nullptr;
	g_autofree gchar *stderr_data = nullptr;
	gint exit_status = 0;
	g_autoptr(GError) error = nullptr;

	g_autofree gchar *quoted_filename = g_shell_quote(filename);
	g_autofree gchar *cmd_line = g_strdup_printf("iccdump %s", quoted_filename);

	gboolean success = g_spawn_command_line_sync(cmd_line, &stdout_data, &stderr_data, &exit_status, &error);
	GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(textview));

	if (!success)
		{
		log_printf("iccdump is not installed. Install argyll package: %s\n", error->message);
		gtk_text_buffer_set_text(buffer, _("iccdump is not installed.\nInstall argyll package"), -1);
		}
	else
		{
		gtk_text_buffer_set_text(buffer, stdout_data, -1);
		}

	return textview;
}

#if HAVE_PDF
GtkWidget *create_pdf_preview(const gchar *filename)
{
	g_autofree gchar *uri = g_filename_to_uri(filename, nullptr, nullptr);
	if (!uri)
		{
		return nullptr;
		}

	g_autoptr(GError) error = nullptr;
	PopplerDocument *doc = poppler_document_new_from_file(uri, nullptr, &error);
	if (!doc)
		{
		log_error(_("Could not load PDF: %s"), error->message);
		return nullptr;
		}

	PopplerPage *page = poppler_document_get_page(doc, 0);
	if (!page)
		{
		log_printf(_("Failed to get page 0\n"));
		g_object_unref(doc);
		return nullptr;
		}

	double page_width;
	double page_height;
	poppler_page_get_size(page, &page_width, &page_height);

	const double scale_x = options->thumbnails.size.width / page_width;
	const double scale_y = options->thumbnails.size.height / page_height;
	const double scale = std::min(scale_x, scale_y);
	const auto target_width = static_cast<gint>(page_width * scale);
	const auto target_height = static_cast<gint>(page_height * scale);

	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, target_width, target_height);
	cairo_t *cr = cairo_create(surface);

	cairo_scale(cr, scale, scale);
	poppler_page_render(page, cr);

	cairo_destroy(cr);

	g_autoptr(GdkPixbuf) pixbuf = pixbuf_from_cairo_surface(surface);
	cairo_surface_destroy(surface);
	g_object_unref(page);
	g_object_unref(doc);

	if (!pixbuf)
		{
		return nullptr;
		}

	g_autoptr(GdkTexture) texture = pixbuf_to_texture(pixbuf);
	GtkWidget *picture = gtk_picture_new_for_paintable(GDK_PAINTABLE(texture));
	gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_CONTAIN);
	gtk_picture_set_can_shrink(GTK_PICTURE(picture), TRUE);
	gtk_widget_set_size_request(picture, options->thumbnails.size.width, options->thumbnails.size.height);

	return picture;
}
#endif

/** @brief Input and output of the thread that reads a folder or an image */
struct PreviewLoad
{
	std::string path;
	std::string thumb_path;
	gint width;
	gint height;
	bool is_dir;
	std::vector<std::string> dirs;
	std::vector<std::string> files;
	GdkPixbuf *pixbuf;
};

void preview_load_free(gpointer data)
{
	auto *load = static_cast<PreviewLoad *>(data);
	g_clear_object(&load->pixbuf);
	delete load;
}

void preview_load_dir(PreviewLoad *load, GCancellable *cancellable)
{
	g_autoptr(GFile) dir = g_file_new_for_path(load->path.c_str());
	g_autoptr(GFileEnumerator) entries = g_file_enumerate_children(dir, G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME "," G_FILE_ATTRIBUTE_STANDARD_TYPE,
	                                                               G_FILE_QUERY_INFO_NONE, cancellable, nullptr);
	if (!entries) return;

	while (true)
		{
		g_autoptr(GFileInfo) info = g_file_enumerator_next_file(entries, cancellable, nullptr);
		if (!info) break;
		auto &names = g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY ? load->dirs : load->files;
		names.emplace_back(g_file_info_get_display_name(info));
		}

	std::sort(load->dirs.begin(), load->dirs.end());
	std::sort(load->files.begin(), load->files.end());
}

void preview_load_thread(GTask *task, gpointer, gpointer data, GCancellable *cancellable)
{
	auto *load = static_cast<PreviewLoad *>(data);
	if (load->is_dir)
		{
		preview_load_dir(load, cancellable);
		}
	else
		{
		if (!load->thumb_path.empty()) load->pixbuf = gdk_pixbuf_new_from_file(load->thumb_path.c_str(), nullptr);
		if (!load->pixbuf && !g_cancellable_is_cancelled(cancellable))
			{
			load->pixbuf = gdk_pixbuf_new_from_file_at_scale(load->path.c_str(), load->width, load->height, TRUE, nullptr);
			}
		}
	g_task_return_boolean(task, TRUE);
}

/** @brief List the entries of a folder, with widgets only for the rows that are visible */
GtkWidget *create_dir_preview(const PreviewLoad *load)
{
	auto *names = gtk_string_list_new(nullptr);
	// The first character tells folders from files.
	for (const std::string &name : load->dirs) gtk_string_list_append(names, ("/" + name).c_str());
	for (const std::string &name : load->files) gtk_string_list_append(names, (" " + name).c_str());

	auto *factory = gtk_signal_list_item_factory_new();
	g_signal_connect(factory, "setup", G_CALLBACK(+[](GtkSignalListItemFactory *, GtkListItem *item, gpointer)
		{
		GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		GtkWidget *icon = gtk_image_new();
		gtk_image_set_pixel_size(GTK_IMAGE(icon), 16);
		gtk_box_append(GTK_BOX(box), icon);

		GtkWidget *label = gtk_label_new(nullptr);
		gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
		gtk_label_set_xalign(GTK_LABEL(label), 0.0);
		gtk_widget_set_hexpand(label, TRUE);
		gtk_box_append(GTK_BOX(box), label);

		gtk_list_item_set_activatable(item, FALSE);
		gtk_list_item_set_child(item, box);
		}), nullptr);
	g_signal_connect(factory, "bind", G_CALLBACK(+[](GtkSignalListItemFactory *, GtkListItem *item, gpointer)
		{
		const gchar *entry = gtk_string_object_get_string(GTK_STRING_OBJECT(gtk_list_item_get_item(item)));
		GtkWidget *icon = gtk_widget_get_first_child(gtk_list_item_get_child(item));
		ui_image_set_from_icon_name(GTK_IMAGE(icon), entry[0] == '/' ? GQ_ICON_DIRECTORY : file_entry_icon_name(entry + 1));
		gtk_label_set_text(GTK_LABEL(gtk_widget_get_next_sibling(icon)), entry + 1);
		}), nullptr);

	return gtk_list_view_new(GTK_SELECTION_MODEL(gtk_no_selection_new(G_LIST_MODEL(names))), factory);
}

GtkWidget *create_image_preview(GdkPixbuf *pixbuf)
{
	g_autoptr(GdkTexture) texture = pixbuf_to_texture(pixbuf);
	GtkWidget *picture = gtk_picture_new_for_paintable(GDK_PAINTABLE(texture));
	gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_CONTAIN);
	gtk_picture_set_can_shrink(GTK_PICTURE(picture), TRUE);
	gtk_widget_set_size_request(picture, options->thumbnails.size.width, options->thumbnails.size.height);

	return picture;
}

GtkWidget *create_placeholder_preview()
{
	GtkWidget *label = gtk_label_new(_("No preview"));
	gtk_widget_set_halign(label, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(label, GTK_ALIGN_CENTER);
	gtk_widget_set_hexpand(label, TRUE);
	gtk_widget_set_vexpand(label, TRUE);

	return label;
}

GtkWidget *create_preview_for_file(const gchar *file_name)
{
	if (isfile(file_name) && g_str_has_suffix(file_name, ".icc"))
		{
		return create_icc_preview(file_name);
		}
#if HAVE_PDF
	if (isfile(file_name) && g_str_has_suffix(file_name, ".pdf"))
		{
		return create_pdf_preview(file_name);
		}
#endif
#if HAVE_ARCHIVE
	if (is_archive_file(file_name))
		{
		return create_archive_preview(file_name);
		}
#endif
	if (is_text_file(file_name))
		{
		return create_text_preview(file_name);
		}

	return nullptr;
}

void preview_loaded_cb(GObject *, GAsyncResult *result, gpointer data)
{
	// The dialog may be gone if the task was cancelled.
	if (!g_task_propagate_boolean(G_TASK(result), nullptr)) return;

	auto *pending = static_cast<PendingFileDialog *>(data);
	const auto *load = static_cast<const PreviewLoad *>(g_task_get_task_data(G_TASK(result)));
	GtkWidget *preview = nullptr;
	if (load->is_dir) preview = create_dir_preview(load);
	else if (load->pixbuf) preview = create_image_preview(load->pixbuf);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(pending->preview_scroller), preview ? preview : create_placeholder_preview());
}

void preview_cancel(PendingFileDialog *pending)
{
	if (pending->preview_cancellable) g_cancellable_cancel(pending->preview_cancellable);
	g_clear_object(&pending->preview_cancellable);
}

/** @brief Read a folder or an image in another thread, and show it when it is complete */
void preview_load_start(PendingFileDialog *pending, const gchar *path, bool is_dir)
{
	auto *load = new PreviewLoad{};
	load->path = path;
	load->is_dir = is_dir;
	load->width = options->thumbnails.size.width;
	load->height = options->thumbnails.size.height;
	if (!is_dir)
		{
		g_autofree gchar *thumb_path = cache_find_location(CacheType::THUMB, path);
		if (thumb_path) load->thumb_path = thumb_path;
		}

	pending->preview_cancellable = g_cancellable_new();
	g_autoptr(GTask) task = g_task_new(nullptr, pending->preview_cancellable, preview_loaded_cb, pending);
	g_task_set_task_data(task, load, preview_load_free);
	g_task_run_in_thread(task, preview_load_thread);
}

void update_preview(PendingFileDialog *pending)
{
	update_destination(pending);
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
	g_autoptr(GFile) file = gtk_file_chooser_get_file(GTK_FILE_CHOOSER(pending->chooser));
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_END_IGNORE_DEPRECATIONS
#endif
	g_autofree gchar *file_name = file ? g_file_get_path(file) : nullptr;

	if (g_strcmp0(file_name, pending->preview_path) == 0)
		{
		return;
		}

	g_free(pending->preview_path);
	pending->preview_path = g_strdup(file_name);

	preview_cancel(pending);
	GtkWidget *new_preview = nullptr;
	if (file_name && isdir(file_name))
		{
		preview_load_start(pending, file_name, true);
		new_preview = gtk_label_new(nullptr);
		}
	else if (file_name)
		{
		new_preview = create_preview_for_file(file_name);
		if (!new_preview && is_image_file(file_name))
			{
			preview_load_start(pending, file_name, false);
			new_preview = gtk_label_new(nullptr);
			}
		}
	if (!new_preview)
		{
		new_preview = create_placeholder_preview();
		}

	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(pending->preview_scroller), new_preview);
}

gboolean preview_timer_cb(gpointer data)
{
	auto *pending = static_cast<PendingFileDialog *>(data);

	if (pending->finished)
		{
		return G_SOURCE_REMOVE;
		}

	update_preview(pending);
	return G_SOURCE_CONTINUE;
}

GtkFileChooserAction to_gtk_file_chooser_action(FileDialogAction action)
{
	switch (action)
		{
		case FileDialogAction::OPEN:
			return GTK_FILE_CHOOSER_ACTION_OPEN;
		case FileDialogAction::SAVE:
			return GTK_FILE_CHOOSER_ACTION_SAVE;
		case FileDialogAction::SELECT_FOLDER:
			return GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER;
		}

	return GTK_FILE_CHOOSER_ACTION_OPEN;
}

GtkWidget *find_file_list(GtkWidget *widget)
{
	/* GtkFileChooserWidget does not expose its file view directly. */
	if (GTK_IS_COLUMN_VIEW(widget) || GTK_IS_GRID_VIEW(widget)) return widget;

	for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		{
			if (GtkWidget *file_list = find_file_list(child)) return file_list;
		}

	return nullptr;
}

void update_destination(PendingFileDialog *pending)
{
	if (!pending->destination_label) return;
	g_autoptr(GFile) file = get_selected_file(pending);
	g_autofree gchar *path = file ? g_file_get_parse_name(file) : nullptr;
	g_autofree gchar *text = g_strdup_printf(_("Destination: %s"), path ? path : "");
	gtk_label_set_text(GTK_LABEL(pending->destination_label), text);
}

void folder_selection_changed_cb(GtkSelectionModel *model, guint, guint, gpointer data)
{
	auto *pending = static_cast<PendingFileDialog *>(data);
	if (pending->navigation_child)
		{
		auto *selected = gtk_selection_model_get_selection(model);
		GtkBitsetIter iter;
		guint index;
		for (gboolean valid = gtk_bitset_iter_init_first(&iter, selected, &index); valid;
		     valid = gtk_bitset_iter_next(&iter, &index))
			{
			g_autoptr(GObject) item = G_OBJECT(g_list_model_get_item(G_LIST_MODEL(model), index));
			if (!G_IS_FILE_INFO(item)) continue;
			auto *file = g_file_info_get_attribute_object(G_FILE_INFO(item), "standard::file");
			if (G_IS_FILE(file) && g_file_equal(G_FILE(file), pending->navigation_child))
				{
				// GTK selects the child we came from after breadcrumb navigation.
				g_clear_object(&pending->navigation_child);
				gtk_selection_model_unselect_all(model);
				break;
				}
			}
		gtk_bitset_unref(selected);
		}
	update_destination(pending);
}

void folder_path_clicked_cb(GtkWidget *, GFile *, GFile *child, gboolean, gpointer data)
{
	auto *pending = static_cast<PendingFileDialog *>(data);
	g_set_object(&pending->navigation_child, child);
	update_destination(pending);
}

void folder_list_pressed_cb(GtkGestureClick *, gint, gdouble, gdouble, gpointer data)
{
	auto *pending = static_cast<PendingFileDialog *>(data);
	// An explicit selection takes precedence over a pending navigation selection.
	g_clear_object(&pending->navigation_child);
}

void connect_folder_navigation(GtkWidget *widget, PendingFileDialog *pending)
{
	if (g_signal_lookup("path-clicked", G_OBJECT_TYPE(widget)))
		{
		g_signal_connect_after(widget, "path-clicked", G_CALLBACK(folder_path_clicked_cb), pending);
		}
	GtkSelectionModel *model = nullptr;
	if (GTK_IS_COLUMN_VIEW(widget)) model = gtk_column_view_get_model(GTK_COLUMN_VIEW(widget));
	if (GTK_IS_GRID_VIEW(widget)) model = gtk_grid_view_get_model(GTK_GRID_VIEW(widget));
	if (model)
		{
		g_signal_connect(model, "selection-changed", G_CALLBACK(folder_selection_changed_cb), pending);
		pending->selection_models = g_list_prepend(pending->selection_models, g_object_ref(model));
		auto *gesture = gtk_gesture_click_new();
		gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture), GTK_PHASE_CAPTURE);
		g_signal_connect(gesture, "pressed", G_CALLBACK(folder_list_pressed_cb), pending);
		gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(gesture));
		}
	for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		connect_folder_navigation(child, pending);
}


GFile *get_selected_file(PendingFileDialog *pending)
{
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
	GFile *file = gtk_file_chooser_get_file(GTK_FILE_CHOOSER(pending->chooser));
	if (file)
		{
		return file;
		}

	g_autoptr(GFile) folder = gtk_file_chooser_get_current_folder(GTK_FILE_CHOOSER(pending->chooser));
	if (pending->action == FileDialogAction::SELECT_FOLDER)
		{
		return G_FILE(g_steal_pointer(&folder));
		}
	g_autofree gchar *name = gtk_file_chooser_get_current_name(GTK_FILE_CHOOSER(pending->chooser));
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_END_IGNORE_DEPRECATIONS
#endif
	if (!name || name[0] == '\0')
		{
		return nullptr;
		}

	if (g_path_is_absolute(name))
		{
		return g_file_new_for_path(name);
		}

	if (!folder)
		{
		return nullptr;
		}

	return g_file_get_child(folder, name);
}

gboolean set_chooser_folder(PendingFileDialog *pending, GFile *folder)
{
	g_autoptr(GError) error = nullptr;
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
	if (!gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(pending->chooser), folder, &error))
		{
		if (error)
			{
			log_printf("Unable to change folder: %s\n", error->message); // NOTRANSLATE: Diagnostic message.
			}
		return FALSE;
		}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_END_IGNORE_DEPRECATIONS
#endif

	update_preview(pending);

	return TRUE;
}

void finish_file_dialog(PendingFileDialog *pending, gint response_id)
{
	if (pending->finished)
		{
		return;
		}

	pending->finished = TRUE;
	g_clear_handle_id(&pending->preview_timer_id, g_source_remove);

	g_autoptr(GFile) file = nullptr;
	if (response_id == GTK_RESPONSE_ACCEPT || response_id == FILE_DIALOG_RESPONSE_ALTERNATE)
		{
		file = get_selected_file(pending);
		}

	FileDialogCallback callback = response_id == FILE_DIALOG_RESPONSE_ALTERNATE && pending->alternate_callback
	                            ? pending->alternate_callback : pending->callback;
	if (file && pending->checkbox_value)
		*pending->checkbox_value = gtk_check_button_get_active(GTK_CHECK_BUTTON(pending->checkbox));
	callback(file, pending->data);
	gtk_window_destroy(GTK_WINDOW(pending->dialog));
}

void overwrite_confirm_response_cb(GObject *source_object, GAsyncResult *result, gpointer data)
{
	auto *pending = static_cast<PendingFileDialog *>(data);
	g_autoptr(GError) error = nullptr;
	const gint response_id = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source_object), result, &error);

	if (response_id == 1)
		{
		finish_file_dialog(pending, GTK_RESPONSE_ACCEPT);
		}
}

void show_overwrite_confirmation(PendingFileDialog *pending, const gchar *path)
{
	g_autoptr(GtkAlertDialog) dialog = gtk_alert_dialog_new(_("A file named \"%s\" already exists. Do you want to replace it?"), path);
	const char *buttons[] = {_("_Cancel"), _("_Replace"), nullptr};

	gtk_alert_dialog_set_buttons(dialog, buttons);
	gtk_alert_dialog_set_cancel_button(dialog, 0);
	gtk_alert_dialog_set_default_button(dialog, 1);
	gtk_alert_dialog_set_modal(dialog, TRUE);
	gtk_alert_dialog_choose(dialog, GTK_WINDOW(pending->dialog), nullptr, overwrite_confirm_response_cb, pending);
}

void file_dialog_response_cb(GtkDialog *, gint response_id, gpointer data)
{
	auto *pending = static_cast<PendingFileDialog *>(data);

	if (response_id == GTK_RESPONSE_ACCEPT && pending->action == FileDialogAction::OPEN)
		{
		g_autoptr(GFile) file = get_selected_file(pending);
		g_autofree gchar *path = file ? g_file_get_path(file) : nullptr;

		if (path && isdir(path))
			{
			set_chooser_folder(pending, file);
			return;
			}
		}

	if (response_id == GTK_RESPONSE_ACCEPT && pending->action == FileDialogAction::SAVE && !pending->accept_existing)
		{
		g_autoptr(GFile) file = get_selected_file(pending);
		g_autofree gchar *path = file ? g_file_get_path(file) : nullptr;

		if (path && isfile(path))
			{
			show_overwrite_confirmation(pending, path);
			return;
			}
		}

	finish_file_dialog(pending, response_id);
}

void file_dialog_destroy_cb(GtkWidget *, gpointer data)
{
	auto *pending = static_cast<PendingFileDialog *>(data);

	if (!pending->finished)
		{
		pending->finished = TRUE;
		pending->callback(nullptr, pending->data);
		}

	if (pending->preview_timer_id) g_source_remove(pending->preview_timer_id);
	preview_cancel(pending);

	g_free(pending->preview_path);
	g_clear_object(&pending->navigation_child);
	for (GList *work = pending->selection_models; work; work = work->next)
		g_signal_handlers_disconnect_by_data(work->data, pending);
	g_list_free_full(pending->selection_models, g_object_unref);
	g_free(pending);
}

void add_filters(GtkFileChooser *chooser, const FileDialogData &fdd)
{
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
	if (fdd.action == FileDialogAction::SELECT_FOLDER)
		{
		// Files cannot be selected, and preparing thousands of them takes long. The preview lists them.
		GtkFileFilter *folder_filter = gtk_file_filter_new();
		gtk_file_filter_set_name(folder_filter, _("Folders"));
		gtk_file_filter_add_mime_type(folder_filter, "inode/directory"); // NOTRANSLATE: MIME type.
		gtk_file_chooser_add_filter(chooser, folder_filter);
		gtk_file_chooser_set_filter(chooser, folder_filter);
		return;
		}

	GtkFileFilter *all_filter = gtk_file_filter_new();
	gtk_file_filter_set_name(all_filter, _("All files"));
	gtk_file_filter_add_pattern(all_filter, "*");
	gtk_file_chooser_add_filter(chooser, all_filter);
	gtk_file_chooser_set_filter(chooser, all_filter);

	if (!fdd.filter)
		{
		return;
		}

	g_auto(GStrv) extension_list = g_strsplit(fdd.filter, ";", -1);
	GtkFileFilter *sub_filter = gtk_file_filter_new();
	gtk_file_filter_set_name(sub_filter, fdd.filter_description ? fdd.filter_description : fdd.filter);

	for (gint i = 0; extension_list[i] != nullptr; i++)
		{
		g_autofree gchar *ext_pattern = g_strconcat("*", extension_list[i], nullptr);
		gtk_file_filter_add_pattern(sub_filter, ext_pattern);
		}

	gtk_file_chooser_add_filter(chooser, sub_filter);
	gtk_file_chooser_set_filter(chooser, sub_filter);
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_END_IGNORE_DEPRECATIONS
#endif
}

void set_initial_location(GtkFileChooser *chooser, const FileDialogData &fdd)
{
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
	const gchar *initial_folder = nullptr;
	if (fdd.history_key)
		{
		initial_folder = history_list_find_last_path_by_key(fdd.history_key);
		}

	if (fdd.filename && isfile(fdd.filename))
		{
		g_autoptr(GFile) file = g_file_new_for_path(fdd.filename);
		gtk_file_chooser_set_file(chooser, file, nullptr);
		}
	else if (fdd.filename && isdir(fdd.filename))
		{
		g_autoptr(GFile) folder = g_file_new_for_path(fdd.filename);
		gtk_file_chooser_set_current_folder(chooser, folder, nullptr);
		}
	else if (initial_folder && isdir(initial_folder))
		{
		g_autoptr(GFile) folder = g_file_new_for_path(initial_folder);
		gtk_file_chooser_set_current_folder(chooser, folder, nullptr);
		}
	else
		{
		g_autoptr(GFile) folder = g_file_new_for_path(layout_get_path(get_current_layout()));
		gtk_file_chooser_set_current_folder(chooser, folder, nullptr);
		}

	if (fdd.action == FileDialogAction::SAVE && fdd.suggested_name)
		{
		gtk_file_chooser_set_current_name(chooser, fdd.suggested_name);
		}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_END_IGNORE_DEPRECATIONS
#endif
}

void add_shortcut_folder(GtkFileChooser *chooser, const gchar *path)
{
	if (!path || !isdir(path))
		{
		return;
		}

	g_autoptr(GFile) folder = g_file_new_for_path(path);
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
	gtk_file_chooser_add_shortcut_folder(chooser, folder, nullptr);
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_END_IGNORE_DEPRECATIONS
#endif
}

void current_folder_clicked_cb(GtkButton *button, gpointer data)
{
	auto *pending = static_cast<PendingFileDialog *>(data);
	auto *folder = G_FILE(g_object_get_data(G_OBJECT(button), "current-folder"));
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
	auto *chooser = GTK_FILE_CHOOSER(pending->chooser);
	g_autofree gchar *name = pending->action == FileDialogAction::SAVE ? gtk_file_chooser_get_current_name(chooser) : nullptr;
	gtk_file_chooser_set_current_folder(chooser, folder, nullptr);
	if (name) gtk_file_chooser_set_current_name(chooser, name);
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_END_IGNORE_DEPRECATIONS
#endif
}

GtkWidget *create_dialog_content(PendingFileDialog *pending)
{
	GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
	gtk_widget_set_hexpand(paned, TRUE);
	gtk_widget_set_vexpand(paned, TRUE);

	gtk_paned_set_start_child(GTK_PANED(paned), pending->chooser);
	gtk_paned_set_resize_start_child(GTK_PANED(paned), TRUE);
	gtk_paned_set_shrink_start_child(GTK_PANED(paned), FALSE);

	GtkWidget *preview_frame = gtk_frame_new(_("Preview"));
	gtk_widget_set_size_request(preview_frame, 240, -1);

	pending->preview_scroller = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(pending->preview_scroller), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_widget_set_hexpand(pending->preview_scroller, TRUE);
	gtk_widget_set_vexpand(pending->preview_scroller, TRUE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(pending->preview_scroller), create_placeholder_preview());
	gtk_frame_set_child(GTK_FRAME(preview_frame), pending->preview_scroller);

	gtk_paned_set_end_child(GTK_PANED(paned), preview_frame);
	gtk_paned_set_resize_end_child(GTK_PANED(paned), FALSE);
	gtk_paned_set_shrink_end_child(GTK_PANED(paned), FALSE);
	gtk_paned_set_position(GTK_PANED(paned), 760);

	return paned;
}

} // namespace

void file_dialog_show(const FileDialogData &fdd)
{
	GtkWindow *parent = fdd.parent;
	if (!parent)
		{
		parent = gtk_application_get_active_window(GTK_APPLICATION(g_application_get_default()));
		}

	const gchar *title = fdd.title ? fdd.title : _("Select path");
	const gchar *accept_text = fdd.accept_text ? fdd.accept_text : _("Open");

	auto *pending = g_new0(PendingFileDialog, 1);
	pending->action = fdd.action;
	pending->accept_existing = fdd.accept_existing;
	pending->callback = fdd.callback;
	pending->alternate_callback = fdd.alternate_callback;
	pending->data = fdd.data;

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
	pending->dialog = gtk_dialog_new_with_buttons(title, parent, GTK_DIALOG_MODAL, _("_Cancel"), GTK_RESPONSE_CANCEL, accept_text, GTK_RESPONSE_ACCEPT, nullptr);
	gtk_window_set_destroy_with_parent(GTK_WINDOW(pending->dialog), fdd.destroy_with_parent);
	GtkWidget *accept_button = gtk_dialog_get_widget_for_response(GTK_DIALOG(pending->dialog), GTK_RESPONSE_ACCEPT);
	if (fdd.alternate_callback && fdd.alternate_text)
		{
		gtk_dialog_add_button(GTK_DIALOG(pending->dialog), fdd.alternate_text, FILE_DIALOG_RESPONSE_ALTERNATE);
		}
	gtk_dialog_set_default_response(GTK_DIALOG(pending->dialog), fdd.alternate_default && fdd.alternate_callback && fdd.alternate_text
	                                ? FILE_DIALOG_RESPONSE_ALTERNATE : GTK_RESPONSE_ACCEPT);
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_END_IGNORE_DEPRECATIONS
#endif
	gtk_window_set_default_size(GTK_WINDOW(pending->dialog), 1040, 640);

	GtkEventController *key_controller = gtk_event_controller_key_new();
	gtk_event_controller_set_propagation_phase(key_controller, GTK_PHASE_CAPTURE);
	g_signal_connect(key_controller, "key-pressed", G_CALLBACK(file_dialog_key_pressed_cb), nullptr);
	gtk_widget_add_controller(pending->dialog, key_controller);

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
	pending->chooser = gtk_file_chooser_widget_new(to_gtk_file_chooser_action(fdd.action));
	gtk_widget_set_size_request(pending->chooser, 720, 520);
	gtk_widget_set_hexpand(pending->chooser, TRUE);
	gtk_widget_set_vexpand(pending->chooser, TRUE);

	GtkFileChooser *chooser = GTK_FILE_CHOOSER(pending->chooser);
	gtk_file_chooser_set_create_folders(chooser, TRUE);
	add_filters(chooser, fdd);
	add_shortcut_folder(chooser, layout_get_path(get_current_layout()));

	set_initial_location(chooser, fdd);
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_END_IGNORE_DEPRECATIONS
#endif

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
	GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(pending->dialog));
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
	G_GNUC_END_IGNORE_DEPRECATIONS
#endif
	gtk_widget_set_margin_top(content, 6);
	gtk_widget_set_margin_bottom(content, 6);
	gtk_widget_set_margin_start(content, 6);
	gtk_widget_set_margin_end(content, 6);
	const gchar *current_path = layout_get_path(get_current_layout());
	if (current_path && isdir(current_path))
		{
		GtkWidget *button = gtk_button_new_with_mnemonic(_("_Current folder"));
		gtk_widget_set_halign(button, GTK_ALIGN_START);
		gtk_widget_set_margin_bottom(button, 6);
		gtk_widget_set_tooltip_text(button, current_path);
		g_object_set_data_full(G_OBJECT(button), "current-folder", g_file_new_for_path(current_path), g_object_unref);
		g_signal_connect(button, "clicked", G_CALLBACK(current_folder_clicked_cb), pending);
		gtk_box_append(GTK_BOX(content), button);
		}
	gtk_box_append(GTK_BOX(content), create_dialog_content(pending));
	if (fdd.action == FileDialogAction::SELECT_FOLDER)
		{
		pending->destination_label = gtk_label_new(nullptr);
		gtk_label_set_xalign(GTK_LABEL(pending->destination_label), 0.0);
		gtk_label_set_ellipsize(GTK_LABEL(pending->destination_label), PANGO_ELLIPSIZE_MIDDLE);
		gtk_box_append(GTK_BOX(content), pending->destination_label);
		connect_folder_navigation(pending->chooser, pending);
		}
	if (fdd.checkbox_text && fdd.checkbox_value)
		{
		pending->checkbox_value = fdd.checkbox_value;
		pending->checkbox = gtk_check_button_new_with_label(fdd.checkbox_text);
		gtk_check_button_set_active(GTK_CHECK_BUTTON(pending->checkbox), *fdd.checkbox_value);
		gtk_box_append(GTK_BOX(content), pending->checkbox);
		}

	g_signal_connect(pending->dialog, "response", G_CALLBACK(file_dialog_response_cb), pending);
	g_signal_connect(pending->dialog, "destroy", G_CALLBACK(file_dialog_destroy_cb), pending);

	update_preview(pending);
	pending->preview_timer_id = g_timeout_add(250, preview_timer_cb, pending);

	gtk_window_present(GTK_WINDOW(pending->dialog));
	if (fdd.focus_accept)
		{
		gtk_widget_grab_focus(accept_button);
		}
	else if (fdd.action == FileDialogAction::OPEN)
		{
		if (GtkWidget *file_list = find_file_list(pending->chooser)) gtk_widget_grab_focus(file_list);
		}
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
