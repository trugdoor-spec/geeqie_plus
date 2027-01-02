/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "view-file-subfolders.h"

#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "filedata.h"
#include "layout-image.h"
#include "layout.h"
#include "options.h"
#include "sort-type.h"
#include "ui-fileops.h"
#include "view-dir.h"
#include "view-file.h"
#include "win32-compat.h"

namespace
{

/** Each monitored folder is checked every few seconds. */
constexpr size_t max_monitored_folders = 1000;

/** Folders that are read at the same time. More would make a hard disk slower. */
constexpr gint max_threads = 4;
constexpr size_t max_scans = 16;

/** Tells the threads whether their results are still wanted. */
struct ScanOwner
{
	std::atomic<bool> wanted{true};
	ViewFileSubfolders *subfolders; /**< used only in the main thread while the results are wanted */
};

/** A folder that is read in a thread */
struct Scan
{
	std::shared_ptr<ScanOwner> owner;
	std::string path;
	gint64 start_time = 0;

	std::string real_path; /**< empty if the folder does not exist */
	struct stat attributes{};
	FileData::FileList::Listing listing;

	void run()
	{
		start_time = g_get_monotonic_time();
		g_autofree gchar *local_path = path_from_utf8(path.c_str());
		g_autofree gchar *resolved = local_path ? realpath(local_path, nullptr) : nullptr;
		// The attributes must be older than the listing, or changes between them would stay unnoticed.
		if (!resolved || !stat_utf8(path.c_str(), &attributes)) return;

		listing = FileData::FileList::scan(path.c_str());
		real_path = resolved;
	}
};

struct Folder
{
	FileData *fd = nullptr;
	GList *files = nullptr;
	std::vector<std::string> children;
	std::string real_path;
	guint scan = 0;
	gint64 read_time = 0; /**< when the last reading started */
	bool monitored = false;
	bool changed = false; /**< read again before the next use */
};

gint compare_names(gconstpointer a, gconstpointer b)
{
	return g_strcmp0(static_cast<const FileData *>(a)->path, static_cast<const FileData *>(b)->path);
}

} // namespace

struct ViewFileSubfolders
{
	explicit ViewFileSubfolders(ViewFile *vf) : vf(vf) {}

	~ViewFileSubfolders()
	{
		clear();
	}

	void clear()
	{
		if (owner) owner->wanted = false;
		owner.reset();
		scanning = 0;
		scanned.clear();
		active = false;
		root_listing.reset();
		g_clear_handle_id(&idle_id, g_source_remove);
		while (!folders.empty()) erase(folders.begin());
		queue.clear();
		visited.clear();
		root.clear();
	}

	std::map<std::string, Folder>::iterator erase(std::map<std::string, Folder>::iterator folder)
	{
		if (folder->second.monitored)
			{
			file_data_unregister_real_time_monitor(folder->second.fd);
			monitored--;
			}
		visited.erase(folder->second.real_path);
		file_data_list_free(folder->second.files);
		file_data_unref(folder->second.fd);
		return folders.erase(folder);
	}

	void erase_tree(const std::string &path)
	{
		const auto folder = folders.find(path);
		if (folder == folders.end()) return;

		const std::vector<std::string> children = folder->second.children;
		erase(folder);
		for (const std::string &child : children) erase_tree(child);
	}

	void scan_start()
	{
		scan++;
		visited.clear();
		queue.assign(1, root);
		refresh_interval = 250 * G_TIME_SPAN_MILLISECOND;
		last_refresh = g_get_monotonic_time();
		idle_start();
	}

	void idle_start()
	{
		active = true;
		if (idle_id) return;

		idle_id = g_idle_add([](gpointer data) -> gboolean
			{
			return static_cast<ViewFileSubfolders *>(data)->step();
			}, this);
	}

	/** Let threads read the folders in the queue, because waiting for a slow drive would block the window. */
	void scans_start()
	{
		static GThreadPool *pool = g_thread_pool_new([](gpointer data, gpointer)
			{
			auto *scan = static_cast<Scan *>(data);
			if (scan->owner->wanted) scan->run();
			g_idle_add([](gpointer data) -> gboolean
				{
				std::unique_ptr<Scan> scan(static_cast<Scan *>(data));
				if (!scan->owner->wanted) return G_SOURCE_REMOVE;

				ViewFileSubfolders *subfolders = scan->owner->subfolders;
				subfolders->scanning--;
				subfolders->scanned.push_back(std::move(scan));
				subfolders->idle_start();
				return G_SOURCE_REMOVE;
				}, scan);
			}, nullptr, max_threads, FALSE, nullptr);

		while (!queue.empty() && scanning + scanned.size() < max_scans)
			{
			if (!owner)
				{
				owner = std::make_shared<ScanOwner>();
				owner->subfolders = this;
				}
			auto *scan = new Scan;
			scan->owner = owner;
			scan->path = std::move(queue.front());
			queue.pop_front();
			scanning++;
			g_thread_pool_push(pool, scan, nullptr);
			}
	}

	/** Read one folder now. */
	void read(const std::string &path)
	{
		Scan scan;
		scan.path = path;
		scan.run();
		add(scan);
	}

	/** Use the contents of one folder, and queue its subfolders. */
	void add(Scan &scanned_folder)
	{
		const std::string &path = scanned_folder.path;
		const std::string &real_path = scanned_folder.real_path;
		auto known = folders.find(path);
		// The folder can have been read again in the meantime.
		if (known != folders.end() && known->second.scan == scan && known->second.read_time > scanned_folder.start_time) return;
		if (real_path.empty())
			{
			if (known != folders.end())
				{
				erase_tree(path);
				list_changed = true;
				}
			return;
			}
		// Links can lead to a folder that contains them.
		const bool is_new = visited.insert(real_path).second;
		if (!is_new && (known == folders.end() || known->second.real_path != real_path)) return;

		if (known == folders.end())
			{
			known = folders.emplace(path, Folder{}).first;
			known->second.fd = FileData::new_from_stat(path.c_str(), scanned_folder.attributes).release();
			if (path != root && monitored < max_monitored_folders)
				{
				file_data_register_real_time_monitor(known->second.fd);
				known->second.monitored = true;
				monitored++;
				}
			}
		Folder &folder = known->second;
		folder.real_path = real_path;
		folder.scan = scan;
		folder.read_time = scanned_folder.start_time;
		folder.changed = false;

		GList *files = nullptr;
		GList *dirs = nullptr;
		reading = true;
		// The list itself reads the files in its own folder.
		FileData::FileList::read_list(folder.fd, path == root ? nullptr : &files, &dirs, &scanned_folder.listing);
		reading = false;
		if (path == root) root_listing = std::make_unique<FileData::FileList::Listing>(std::move(scanned_folder.listing));

		for (GList *work = files; work;)
			{
			GList *next = work->next;
			auto *fd = static_cast<FileData *>(work->data);
			if (vd_is_collection(fd))
				{
				files = g_list_delete_link(files, work);
				file_data_unref(fd);
				}
			work = next;
			}
		files = g_list_sort(files, compare_names);

		GList *old = folder.files;
		GList *work = files;
		while (old && work && old->data == work->data)
			{
			old = old->next;
			work = work->next;
			}
		if (old || work) list_changed = true;
		file_data_list_free(folder.files);
		folder.files = files;

		std::vector<std::string> children;
		dirs = filelist_filter(dirs, TRUE);
		for (GList *work = dirs; work; work = work->next)
			{
			children.emplace_back(static_cast<FileData *>(work->data)->path);
			}
		file_data_list_free(dirs);

		const std::vector<std::string> old_children = std::move(folder.children);
		folder.children = children;
		for (const std::string &child : old_children)
			{
			if (std::find(children.begin(), children.end(), child) != children.end()) continue;
			erase_tree(child);
			list_changed = true;
			}
		for (const std::string &child : children)
			{
			const auto found = folders.find(child);
			if (found == folders.end() || found->second.scan != scan) queue.push_back(child);
			}
	}

	gboolean step()
	{
		const gint64 end = g_get_monotonic_time() + (10 * G_TIME_SPAN_MILLISECOND);
		while (!scanned.empty() && g_get_monotonic_time() < end)
			{
			const std::unique_ptr<Scan> scan = std::move(scanned.front());
			scanned.pop_front();
			add(*scan);
			}
		scans_start();

		if (!scanned.empty() || scanning > 0)
			{
			// Show what was found so far, less and less often because each update takes longer.
			if (list_changed && g_get_monotonic_time() - last_refresh > refresh_interval)
				{
				refresh();
				refresh_interval *= 3;
				last_refresh = g_get_monotonic_time();
				}
			if (!scanned.empty()) return G_SOURCE_CONTINUE;

			idle_id = 0; // The next result starts it again.
			return G_SOURCE_REMOVE;
			}

		idle_id = 0;
		active = false;
		for (auto folder = folders.begin(); folder != folders.end();)
			{
			if (folder->second.scan == scan)
				{
				++folder;
				continue;
				}
			folder = erase(folder);
			list_changed = true;
			}
		if (list_changed) refresh();
		else vf_send_update(vf);
		root_listing.reset();
		return G_SOURCE_REMOVE;
	}

	void refresh()
	{
		list_changed = false;
		vf_refresh(vf);

		LayoutWindow *lw = vf->layout;
		if (!lw) return;

		if (!options->lazy_image_sync && !layout_image_get_fd(lw)) layout_image_set_index(lw, 0);
		if (!active && (options->read_metadata_in_idle || sort_type_requires_metadata(vf->sort.method))) vf_read_metadata_in_idle(vf);
	}

	ViewFile *vf;
	bool enabled = false;
	bool reading = false;
	bool list_changed = false;
	std::string root;
	std::map<std::string, Folder> folders;
	std::deque<std::string> queue;
	std::shared_ptr<ScanOwner> owner;
	size_t scanning = 0; /**< folders that threads are reading or going to read */
	std::deque<std::unique_ptr<Scan>> scanned;
	std::unique_ptr<FileData::FileList::Listing> root_listing; /**< only while subfolders are being read */
	bool active = false; /**< subfolders are being read */
	std::unordered_set<std::string> visited; /**< real paths */
	size_t monitored = 0;
	guint scan = 0;
	guint idle_id = 0;
	gint64 refresh_interval = 0;
	gint64 last_refresh = 0;
};

void vf_subfolders_set(ViewFile *vf, gboolean enable)
{
	if (enable == vf_subfolders_shown(vf)) return;

	if (enable)
		{
		vf->subfolders = new ViewFileSubfolders(vf);
		vf_subfolders_start(vf, vf->dir_fd);
		return;
		}

	delete vf->subfolders;
	vf->subfolders = nullptr;
}

gboolean vf_subfolders_shown(const ViewFile *vf)
{
	return vf->subfolders != nullptr;
}

gboolean vf_subfolders_reading(const ViewFile *vf)
{
	return vf->subfolders && vf->subfolders->active;
}

void vf_subfolders_start(ViewFile *vf, FileData *dir_fd)
{
	auto *subfolders = vf->subfolders;
	if (!subfolders) return;
	if (dir_fd && subfolders->root == dir_fd->path) return;

	subfolders->clear();
	if (!dir_fd) return;

	subfolders->root = dir_fd->path;
	subfolders->scan_start();
}

void vf_subfolders_rescan(ViewFile *vf)
{
	auto *subfolders = vf->subfolders;
	// Do not start over while reading, or repeated refreshes would prevent it from finishing.
	if (!subfolders || subfolders->root.empty() || subfolders->active) return;

	subfolders->scan_start();
}

const FileData::FileList::Listing *vf_subfolders_root_listing(const ViewFile *vf)
{
	return vf->subfolders ? vf->subfolders->root_listing.get() : nullptr;
}

void vf_subfolders_append(ViewFile *vf, GList **list)
{
	auto *subfolders = vf->subfolders;
	if (!subfolders) return;

	std::vector<std::string> changed;
	for (const auto &[path, folder] : subfolders->folders)
		{
		if (folder.changed) changed.push_back(path);
		}
	for (const std::string &path : changed)
		{
		if (subfolders->folders.count(path)) subfolders->read(path);
		}
	if (!subfolders->queue.empty()) subfolders->idle_start();

	for (const auto &[path, folder] : subfolders->folders)
		{
		for (GList *work = folder.files; work; work = work->next)
			{
			*list = g_list_prepend(*list, file_data_ref(static_cast<FileData *>(work->data)));
			}
		}
}

gboolean vf_subfolders_changed(ViewFile *vf, const gchar *path)
{
	auto *subfolders = vf->subfolders;
	if (!subfolders || !path) return FALSE;
	if (subfolders->reading)
		{
		// The new state of the file is being read already.
		subfolders->list_changed = true;
		return FALSE;
		}

	g_autofree gchar *parent = remove_level_from_path(path);
	gboolean found = FALSE;
	for (const gchar *folder_path : {path, static_cast<const gchar *>(parent)})
		{
		const auto folder = folder_path ? subfolders->folders.find(folder_path) : subfolders->folders.end();
		if (folder == subfolders->folders.end()) continue;
		folder->second.changed = true;
		if (folder->first == subfolders->root) subfolders->root_listing.reset();
		found = TRUE;
		}
	return found;
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
