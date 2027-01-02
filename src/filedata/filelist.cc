/*
 * Copyright (C) 2024 The Geeqie Team
 *
 * Author: Omari Stephens
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 *
 * FileList functionality for FileData.
 *
 */


#include "filedata.h"

#include "debug-operation.h"

#include <dirent.h>
#include <sys/stat.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

#include <glib.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include "cache.h"
#include "filefilter.h"
#include "main.h"
#include "options.h"
#include "thumb-standard.h"
#include "ui-fileops.h"


/*
 *-----------------------------------------------------------------------------
 * handling sidecars in filelist
 *-----------------------------------------------------------------------------
 */

namespace
{

#ifdef _WIN32
/** @returns The attributes of a file, or 0 if it can not be read */
DWORD file_attributes(const gchar *path)
{
	g_autofree gunichar2 *wide_path = g_utf8_to_utf16(path, -1, nullptr, nullptr, nullptr);
	if (!wide_path) return 0;

	const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(wide_path));
	return attributes == INVALID_FILE_ATTRIBUTES ? 0 : attributes;
}
#endif

bool file_data_is_metadata_sidecar(const FileData *fd)
{
	return g_ascii_strcasecmp(fd->extension, ".xmp") == 0 || g_ascii_strcasecmp(fd->extension, ".pp3") == 0 ||
	       g_ascii_strcasecmp(fd->extension, ".arp") == 0;
}

} // namespace

GList *FileData::FileList::group_sidecars(GList *list)
{
	auto *hash = file_data_basename_hash_new();
	for (bool metadata : {false, true})
		for (auto *work = list; work; work = work->next)
			{
			auto *fd = static_cast<FileData *>(work->data);
			if (fd->sidecar_priority && !fd->disable_grouping && file_data_is_metadata_sidecar(fd) == metadata)
				file_data_basename_hash_insert(hash, fd);
			}
	g_hash_table_foreach(hash, file_data_basename_hash_to_sidecars, nullptr);
	file_data_basename_hash_free(hash);
	return filter_out_sidecars(list);
}

GList *FileData::FileList::filter_out_sidecars(GList *flist)
{
	GList *work = flist;
	GList *flist_filtered = nullptr;

	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);

		work = work->next;
		if (fd->parent) /* remove fd's that are children */
			::file_data_unref(fd);
		else
			flist_filtered = g_list_prepend(flist_filtered, fd);
		}
	g_list_free(flist);

	return flist_filtered;
}

/*
 *-----------------------------------------------------------------------------
 * the main filelist function
 *-----------------------------------------------------------------------------
 */
/**
 * @brief File hidden status
 * @param filepath Full path to file
 * @returns
 *
 * Takes into account the contents of a .hidden file
 * unless the dot_prefix_hidden_files override is selected,
 * in which case only the file dot_prefix is checked.
 *
 * The Preferences/File Filters/Show Hidden Files Or Folders
 * option will ultimately determine if the file is displayed.
 */
gboolean FileData::FileList::is_hidden_file(const gchar *filepath)
{
	GFile *file;
	GFileInfo *info;
	gboolean res = FALSE;

	if (filepath == nullptr)
		{
		return FALSE;
		}

	if (options->file_filter.dot_prefix_hidden_files)
		{
		const gchar *base = strrchr(filepath, G_DIR_SEPARATOR);
		base = base ? base + 1 : filepath;

		if (base[0] != '.')
			{
			return FALSE;
			}

		if (base[1] == '\0' || (base[1] == '.' && base[2] == '\0'))
			{
			return FALSE;
			}

		return TRUE;
		}

	file = g_file_new_for_path(filepath);
	info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_IS_HIDDEN, G_FILE_QUERY_INFO_NONE, nullptr, nullptr);

	if (info)
		{
		res = g_file_info_get_is_hidden(info);

		g_object_unref(info);
		}

	g_object_unref(file);

	return res;
}

#ifdef _WIN32
/** Convert a time the same way as stat(), or files would look changed when they are checked later. */
static time_t time_from_filetime(const FILETIME &filetime, time_t fallback)
{
	SYSTEMTIME utc;
	SYSTEMTIME local;
	if (filetime.dwLowDateTime == 0 && filetime.dwHighDateTime == 0) return fallback;
	if (!FileTimeToSystemTime(&filetime, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) return fallback;

	std::tm value{};
	value.tm_year = local.wYear - 1900;
	value.tm_mon = local.wMonth - 1;
	value.tm_mday = local.wDay;
	value.tm_hour = local.wHour;
	value.tm_min = local.wMinute;
	value.tm_sec = local.wSecond;
	value.tm_isdst = -1;
	return mktime(&value);
}

/**
 * @brief Read a folder with the details of its files
 *
 * stat() opens each file, which takes long for thousands of files, and much longer on a network drive.
 * Windows can send the same details together with the names.
 */
static bool scan_windows(const gchar *dir_path, FileData::FileList::Listing &listing)
{
	struct stat folder;
	if (stat(dir_path, &folder) != 0) return false;

	g_autofree gchar *pattern = g_build_filename(dir_path, "*", NULL);
	g_autofree gunichar2 *wide_pattern = g_utf8_to_utf16(pattern, -1, nullptr, nullptr, nullptr);
	if (!wide_pattern) return false;

	WIN32_FIND_DATAW data;
	HANDLE find = FindFirstFileExW(reinterpret_cast<LPCWSTR>(wide_pattern), FindExInfoBasic, &data,
	                               FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
	if (find == INVALID_HANDLE_VALUE) return false;

	const bool show_hidden = options->file_filter.show_hidden_files;
	const bool dot_prefix = options->file_filter.dot_prefix_hidden_files;
	do
		{
		g_autofree gchar *name = g_utf16_to_utf8(reinterpret_cast<gunichar2 *>(data.cFileName), -1, nullptr, nullptr, nullptr);
		if (!name || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
		if (!show_hidden && (dot_prefix ? name[0] == '.' : (data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0)) continue;

		g_autofree gchar *path = g_build_filename(dir_path, name, NULL);
		FileData::FileList::Listing::Entry entry{path, {}, false, false};
		const gchar *extension = strrchr(name, '.');
		bool is_program = false;
		for (const gchar *program : {".exe", ".cmd", ".bat", ".com"}) is_program |= extension && g_ascii_strcasecmp(extension, program) == 0;
		const DWORD special = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE;
		if ((data.dwFileAttributes & special) || is_program)
			{
			if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) entry.is_link = g_file_test(path, G_FILE_TEST_IS_SYMLINK);
			if (stat(path, &entry.attributes) != 0) continue;
			}
		else
			{
			entry.attributes = folder;
			entry.attributes.st_mode = S_IFREG | 0444 | ((data.dwFileAttributes & FILE_ATTRIBUTE_READONLY) ? 0 : 0222);
			entry.attributes.st_nlink = 1;
			entry.attributes.st_size = (static_cast<gint64>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
			entry.attributes.st_mtime = time_from_filetime(data.ftLastWriteTime, 0);
			entry.attributes.st_atime = time_from_filetime(data.ftLastAccessTime, entry.attributes.st_mtime);
			entry.attributes.st_ctime = time_from_filetime(data.ftCreationTime, entry.attributes.st_mtime);
			}
		listing.entries.push_back(std::move(entry));
		}
	while (FindNextFileW(find, &data));
	const bool complete = GetLastError() == ERROR_NO_MORE_FILES;
	FindClose(find);

	if (!complete) listing.entries.clear();
	return complete;
}
#endif

FileData::FileList::Listing FileData::FileList::scan(const gchar *dir_path, gboolean follow_symlinks)
{
	Listing listing;
	g_autofree gchar *pathl = path_from_utf8(dir_path);
	if (!pathl)
		{
		listing.error = EILSEQ;
		return listing;
		}

#ifdef _WIN32
	if (follow_symlinks && scan_windows(pathl, listing)) return listing;
#endif

	DIR *dp = opendir(pathl);
	if (dp == nullptr)
		{
		listing.error = errno;
		return listing;
		}

#ifndef _WIN32
	g_autofree gchar *hidden_list = g_build_filename(pathl, ".hidden", NULL); // NOTRANSLATE: File name.
	const gboolean has_hidden_list = g_file_test(hidden_list, G_FILE_TEST_EXISTS);
#endif

	struct dirent *dir;
	while ((dir = readdir(dp)) != nullptr)
		{
		const gchar *name = dir->d_name;
		if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;

		g_autofree gchar *filepath = g_build_filename(pathl, name, NULL);

#ifdef _WIN32
		// Opening each file several times is slow on Windows, so get what is needed at once.
		const DWORD attributes = file_attributes(filepath);
		if (!options->file_filter.show_hidden_files &&
		    (options->file_filter.dot_prefix_hidden_files ? is_hidden_file(filepath) : (attributes & FILE_ATTRIBUTE_HIDDEN) != 0))
#else
		// Other files are hidden only if the folder has a list of them.
		if (!options->file_filter.show_hidden_files && (name[0] == '.' || has_hidden_list) && is_hidden_file(filepath))
#endif
			{
			continue;
			}

		Listing::Entry entry{filepath, {}, false, false};
#ifdef _WIN32
		entry.is_link = (attributes & FILE_ATTRIBUTE_REPARSE_POINT) && g_file_test(filepath, G_FILE_TEST_IS_SYMLINK);
		if (!follow_symlinks && entry.is_link) continue;
		const bool found = stat(filepath, &entry.attributes) >= 0;
#else
		const bool found = (follow_symlinks ? stat(filepath, &entry.attributes) : lstat(filepath, &entry.attributes)) >= 0;
#endif
		if (!found)
			{
			if (errno != EOVERFLOW) continue;
			entry.too_large = true;
			}
#ifndef _WIN32
		struct stat link;
		if (dir->d_type == DT_LNK) entry.is_link = true;
		else if (dir->d_type == DT_UNKNOWN) entry.is_link = lstat(filepath, &link) == 0 && S_ISLNK(link.st_mode);
#endif
		listing.entries.push_back(std::move(entry));
		}

	closedir(dp);
	return listing;
}

gboolean FileData::FileList::read_list_real(const gchar *dir_path, GList **files, GList **dirs, gboolean follow_symlinks, const Listing *listing)
{
	[[maybe_unused]] DebugOperation operation{};
	DEBUG_OPERATION_START(operation, DebugCategory::FILES, 2, "Directory scan", "path=%s, all_files=%d, follow_symlinks=%d", dir_path, 0, follow_symlinks); // NOTRANSLATE: Diagnostic message.
	GList *dlist = nullptr;
	GList *flist = nullptr;
	GList *metadata_files = nullptr;
	GHashTable *basename_hash = nullptr;

	g_assert(files || dirs);

	if (files) *files = nullptr;
	if (dirs) *dirs = nullptr;

	Listing own_listing;
	if (!listing)
		{
		own_listing = scan(dir_path, follow_symlinks);
		listing = &own_listing;
		}
	if (listing->error)
		{
		DEBUG_OPERATION_FINISH(operation, DebugOperationResult::FAILED, "path=%s, reason=%s", dir_path, g_strerror(listing->error)); // NOTRANSLATE: Diagnostic message.
		errno = listing->error;
		return FALSE;
		}

	if (files) basename_hash = file_data_basename_hash_new();

	for (const Listing::Entry &entry : listing->entries)
		{
		const gchar *filepath = entry.path.c_str();
		if (entry.too_large)
			{
			log_printf("stat(): EOVERFLOW, skip '%s'", filepath);
			continue;
			}

		struct stat ent_sbuf = entry.attributes;
		g_autofree gchar *name = g_path_get_basename(filepath);
		const FileLinkState link_state = entry.is_link ? FileLinkState::YES : FileLinkState::NO;
		if (S_ISDIR(ent_sbuf.st_mode))
			{
			/* we ignore the .thumbnails dir for cleanliness */
			if (dirs &&
			    (name[0] != '.' || (name[1] != '\0' && (name[1] != '.' || name[2] != '\0'))) &&
			    strcmp(name, GQ_CACHE_LOCAL_THUMB) != 0 &&
			    strcmp(name, GQ_CACHE_LOCAL_METADATA) != 0 &&
			    strcmp(name, THUMB_FOLDER_LOCAL) != 0)
				{
				FileData *fd = FileData::make_new_local(filepath, &ent_sbuf, TRUE).release();
				fd->link_state = link_state;
				dlist = g_list_prepend(dlist, fd);
				}
			}
		else
			{
			if (files && filter_name_exists(name))
				{
				g_autofree gchar *path_utf8 = path_to_utf8(filepath);
				const auto *known = static_cast<FileData *>(g_hash_table_lookup(FileData::DefaultFileDataContext()->file_data_pool, path_utf8));
				/* A listing can be older than what is known, and Windows updates it late for hard links
				   and for files that are being written. Trusting it would show the file as changed again and again. */
				if (known && follow_symlinks && (known->size != ent_sbuf.st_size || known->date != ent_sbuf.st_mtime) &&
				    stat(filepath, &ent_sbuf) != 0)
					{
					continue;
					}

				FileData *fd = FileData::make_new(path_utf8, &ent_sbuf, FALSE).release();
				fd->link_state = link_state;
				flist = g_list_prepend(flist, fd);
				if (fd->sidecar_priority && !fd->disable_grouping)
					{
					if (!file_data_is_metadata_sidecar(fd))
						file_data_basename_hash_insert(basename_hash, fd);
					else
						metadata_files = g_list_prepend(metadata_files, fd);
					}
				}
			}
		}

	if (metadata_files)
		{
		metadata_files = g_list_reverse(metadata_files);
		g_list_foreach(metadata_files,file_data_basename_hash_insert_cb,basename_hash);
		g_list_free(metadata_files);
		}

	if (dirs) *dirs = dlist;

	if (files)
		{
		g_hash_table_foreach(basename_hash, file_data_basename_hash_to_sidecars, nullptr);

		*files = filter_out_sidecars(flist);
		}
	if (basename_hash) file_data_basename_hash_free(basename_hash);

	DEBUG_OPERATION_FINISH(operation, DebugOperationResult::COMPLETED, "path=%s, files=%u, directories=%u", dir_path, files ? g_list_length(*files) : 0, dirs ? g_list_length(*dirs) : 0); // NOTRANSLATE: Diagnostic message.

	return TRUE;
}

gboolean FileData::FileList::read_list_real_all(const gchar *dir_path, GList **files, GList **dirs, gboolean follow_symlinks)
{
	[[maybe_unused]] DebugOperation operation{};
	DEBUG_OPERATION_START(operation, DebugCategory::FILES, 2, "Directory scan", "path=%s, all_files=%d, follow_symlinks=%d", dir_path, 1, follow_symlinks); // NOTRANSLATE: Diagnostic message.
	DIR *dp;
	struct dirent *dir;
	GList *dlist = nullptr;
	GList *flist = nullptr;
	GList *metadata_files = nullptr;
	gint (*stat_func)(const gchar *path, struct stat *buf);
	GHashTable *basename_hash = nullptr;

	g_assert(files || dirs);

	if (files) *files = nullptr;
	if (dirs) *dirs = nullptr;

	g_autofree gchar *pathl = path_from_utf8(dir_path);
	if (!pathl)
		{
		DEBUG_OPERATION_FINISH(operation, DebugOperationResult::FAILED, "path=%s, reason=path encoding conversion failed", dir_path); // NOTRANSLATE: Diagnostic message.
		return FALSE;
		}

	dp = opendir(pathl);
	if (dp == nullptr)
		{
		const int directory_errno = errno;
		DEBUG_OPERATION_FINISH(operation, DebugOperationResult::FAILED, "path=%s, reason=%s", dir_path, g_strerror(directory_errno)); // NOTRANSLATE: Diagnostic message.
		errno = directory_errno;
		return FALSE;
		}

	if (files) basename_hash = file_data_basename_hash_new();

#ifdef _WIN32
	stat_func = stat;
#else
	if (follow_symlinks)
		stat_func = stat;
	else
		stat_func = lstat;
#endif

	while ((dir = readdir(dp)) != nullptr)
		{
		const gchar *name = dir->d_name;
		g_autofree gchar *filepath = g_build_filename(pathl, name, NULL);

		// Don't filter hidden files - include all directories
		// Only skip . and .. directories
		if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0')))
			{
			continue;
			}

		struct stat ent_sbuf;
#ifdef _WIN32
		if (!follow_symlinks && (file_attributes(filepath) & FILE_ATTRIBUTE_REPARSE_POINT) && g_file_test(filepath, G_FILE_TEST_IS_SYMLINK)) continue;
#endif
		if (stat_func(filepath, &ent_sbuf) >= 0)
			{
			if (S_ISDIR(ent_sbuf.st_mode))
				{
				/* we ignore the .thumbnails dir for cleanliness */
				if (dirs &&
				    strcmp(name, GQ_CACHE_LOCAL_THUMB) != 0 &&
				    strcmp(name, GQ_CACHE_LOCAL_METADATA) != 0 &&
				    strcmp(name, THUMB_FOLDER_LOCAL) != 0)
					{
					dlist = g_list_prepend(dlist, FileData::make_new_local(filepath, &ent_sbuf, TRUE).release());
					}
				}
			else
				{
				if (files && filter_name_exists(name))
					{
					FileData *fd = FileData::make_new_local(filepath, &ent_sbuf, FALSE).release();
					flist = g_list_prepend(flist, fd);
					if (fd->sidecar_priority && !fd->disable_grouping)
						{
						if (!file_data_is_metadata_sidecar(fd))
							file_data_basename_hash_insert(basename_hash, fd);
						else
							metadata_files = g_list_prepend(metadata_files, fd);
						}
					}
				}
			}
		else
			{
			if (errno == EOVERFLOW)
				{
				log_printf("stat(): EOVERFLOW, skip '%s'", filepath);
				}
			}
		}

	closedir(dp);

	if (metadata_files)
		{
		metadata_files = g_list_reverse(metadata_files);
		g_list_foreach(metadata_files,file_data_basename_hash_insert_cb,basename_hash);
		g_list_free(metadata_files);
		}

	if (dirs) *dirs = dlist;

	if (files)
		{
		g_hash_table_foreach(basename_hash, file_data_basename_hash_to_sidecars, nullptr);

		*files = filter_out_sidecars(flist);
		}
	if (basename_hash) file_data_basename_hash_free(basename_hash);

	DEBUG_OPERATION_FINISH(operation, DebugOperationResult::COMPLETED, "path=%s, files=%u, directories=%u", dir_path, files ? g_list_length(*files) : 0, dirs ? g_list_length(*dirs) : 0); // NOTRANSLATE: Diagnostic message.

	return TRUE;
}

/*
 *-----------------------------------------------------------------------------
 * filelist sorting
 *-----------------------------------------------------------------------------
 */


guint64 FileData::FileList::random_sort_key(const FileData *fd, guint32 seed)
{
	guint64 key = (static_cast<guint64>(seed) << 32) | g_str_hash(fd->original_path);

	// SplitMix64 finalizer: similar paths must not get similar keys.
	key += G_GUINT64_CONSTANT(0x9e3779b97f4a7c15);
	key = (key ^ (key >> 30)) * G_GUINT64_CONSTANT(0xbf58476d1ce4e5b9);
	key = (key ^ (key >> 27)) * G_GUINT64_CONSTANT(0x94d049bb133111eb);
	return key ^ (key >> 31);
}

gint FileData::FileList::sort_compare_filedata(
	const FileData *fa, const FileData *fb, SortSettings *settings)
{
	gint ret;
	if (!settings->ascending)
		{
		std::swap(fa, fb);
		}

	switch (settings->method)
		{
		case SORT_NAME:
			break;
		case SORT_SIZE:
			if (fa->size < fb->size) return -1;
			if (fa->size > fb->size) return 1;
			/* fall back to name */
			break;
		case SORT_TIME:
			if (fa->date < fb->date) return -1;
			if (fa->date > fb->date) return 1;
			/* fall back to name */
			break;
		case SORT_CTIME:
			if (fa->cdate < fb->cdate) return -1;
			if (fa->cdate > fb->cdate) return 1;
			/* fall back to name */
			break;
		case SORT_EXIFTIME:
			if (fa->exifdate < fb->exifdate) return -1;
			if (fa->exifdate > fb->exifdate) return 1;
			/* fall back to name */
			break;
		case SORT_EXIFTIMEDIGITIZED:
			if (fa->exifdate_digitized < fb->exifdate_digitized) return -1;
			if (fa->exifdate_digitized > fb->exifdate_digitized) return 1;
			/* fall back to name */
			break;
		case SORT_MEDIA_TIME:
			if (fa->media_date < fb->media_date) return -1;
			if (fa->media_date > fb->media_date) return 1;
			/* fall back to name */
			break;
		case SORT_RATING:
			if (fa->rating < fb->rating) return -1;
			if (fa->rating > fb->rating) return 1;
			/* fall back to name */
			break;
		case SORT_CLASS:
			if (fa->format_class < fb->format_class) return -1;
			if (fa->format_class > fb->format_class) return 1;
			/* fall back to name */
			break;
		case SORT_RANDOM:
			{
			const guint64 key_a = random_sort_key(fa, settings->random_seed);
			const guint64 key_b = random_sort_key(fb, settings->random_seed);
			if (key_a < key_b) return -1;
			if (key_a > key_b) return 1;
			/* fall back to name */
			break;
			}
		case SORT_NUMBER:
			if (settings->case_sensitive)
				{
				ret = strcmp(fa->collate_key_name_natural,
					     fb->collate_key_name_natural);
			} else {
				ret = strcmp(fa->collate_key_name_nocase_natural,
					     fb->collate_key_name_nocase_natural);
			}

			if (ret != 0) return ret;
			/* fall back to name */
			break;
		default:
			break;
		}

	if (settings->case_sensitive)
		ret = strcmp(fa->collate_key_name, fb->collate_key_name);
	else
		ret = strcmp(fa->collate_key_name_nocase, fb->collate_key_name_nocase);

	if (ret != 0) return ret;

	/* do not return 0 unless the files are really the same
	   file_data_pool ensures that original_path is unique
	*/
	return strcmp(fa->original_path, fb->original_path);
}

gint FileData::FileList::sort_compare_filedata_full(const FileData *fa, const FileData *fb, SortType method, gboolean ascending)
{
	SortSettings settings = {method, ascending, /*case_sensitive=*/TRUE};
	return sort_compare_filedata(fa, fb, &settings);
}

gint FileData::FileList::sort_file_cb(gconstpointer a, gconstpointer b, gpointer data)
{
	return FileData::FileList::sort_compare_filedata(
                static_cast<const FileData *>(a),
                static_cast<const FileData *>(b),
                static_cast<SortSettings *>(data));
}

GList *FileData::FileList::sort(GList *list, SortSettings settings)
{
	return g_list_sort_with_data(list, sort_file_cb, &settings);
}

gboolean FileData::FileList::read_list(FileData *dir_fd, GList **files, GList **dirs, const Listing *listing)
{
	return read_list_real(dir_fd->path, files, dirs, TRUE, listing);
}

gboolean FileData::FileList::read_list_lstat(FileData *dir_fd, GList **files, GList **dirs)
{
	return read_list_real(dir_fd->path, files, dirs, FALSE);
}

gboolean FileData::FileList::read_list_lstat_all(FileData *dir_fd, GList **files, GList **dirs)
{
	return read_list_real_all(dir_fd->path, files, dirs, FALSE);
}

void FileData::FileList::free_list(GList *list)
{
	GList *work;

	work = list;
	while (work)
		{
		::file_data_unref((FileData *)work->data);
		work = work->next;
		}

	g_list_free(list);
}


GList *FileData::FileList::copy(GList *list)
{
	GList *new_list = nullptr;

	for (GList *work = list; work; work = work->next)
		{
		auto fd = static_cast<FileData *>(work->data);

		new_list = g_list_prepend(new_list, ::file_data_ref(fd));
		}

	return g_list_reverse(new_list);
}

GList *FileData::FileList::from_path_list(GList *list)
{
	GList *new_list = nullptr;
	GList *work;

	work = list;
	while (work)
		{
		gchar *path;

		path = static_cast<gchar *>(work->data);
		work = work->next;

		new_list = g_list_prepend(new_list, file_data_new_group(path));
		}

	return g_list_reverse(new_list);
}

GList *FileData::FileList::to_path_list(GList *list)
{
	GList *new_list = nullptr;
	GList *work;

	work = list;
	while (work)
		{
		FileData *fd;

		fd = static_cast<FileData *>(work->data);
		work = work->next;

		new_list = g_list_prepend(new_list, g_strdup(fd->path));
		}

	return g_list_reverse(new_list);
}

bool FileData::FileList::has_dir(GList *list)
{
	static const auto fd_path_is_dir = [](gconstpointer data, gconstpointer)
	{
		const auto *fd = static_cast<const FileData *>(data);
		return isdir(fd->path) ? 0 : 1;
	};

	return g_list_find_custom(list, nullptr, fd_path_is_dir) != nullptr;
}

GList *FileData::FileList::filter(GList *list, gboolean is_dir_list)
{
	GList *work;

	if (!is_dir_list && options->file_filter.disable && options->file_filter.show_hidden_files) return list;

	work = list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		const gchar *name = fd->name;
		const gchar *filepath = fd->path;
		GList *link = work;
		work = work->next;

		if ((!options->file_filter.show_hidden_files && is_hidden_file(filepath)) ||
		    (!is_dir_list && !filter_name_exists(name)) ||
		    (is_dir_list && name[0] == '.' && (strcmp(name, GQ_CACHE_LOCAL_THUMB) == 0 ||
						       strcmp(name, GQ_CACHE_LOCAL_METADATA) == 0)) )
			{
			list = g_list_remove_link(list, link);
			::file_data_unref(fd);
			g_list_free(link);
			}
		}

	return list;
}

/*
 *-----------------------------------------------------------------------------
 * filelist recursive
 *-----------------------------------------------------------------------------
 */

gint FileData::FileList::sort_path_cb(gconstpointer a, gconstpointer b)
{
	return CASE_SORT(((FileData *)a)->path, ((FileData *)b)->path);
}

GList *FileData::FileList::sort_path(GList *list)
{
	return g_list_sort(list, sort_path_cb);
}

void FileData::FileList::recursive_append(GList **list, GList *dirs)
{
	GList *work;

	work = dirs;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		GList *f;
		GList *d;

		if (read_list(fd, &f, &d))
			{
			f = filter(f, FALSE);
			f = sort_path(f);
			*list = g_list_concat(*list, f);

			d = filter(d, TRUE);
			d = sort_path(d);
			recursive_append(list, d);
			free_list(d);
			}

		work = work->next;
		}
}

void FileData::FileList::recursive_append_full(GList **list, GList *dirs, SortSettings settings)
{
	GList *work;

	work = dirs;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		GList *f;
		GList *d;

		if (read_list(fd, &f, &d))
			{
			f = filter(f, FALSE);
			f = sort(f, settings);
			*list = g_list_concat(*list, f);

			d = filter(d, TRUE);
			d = sort_path(d);
			recursive_append_full(list, d, settings);
			free_list(d);
			}

		work = work->next;
		}
}

GList *FileData::FileList::recursive(FileData *dir_fd)
{
	GList *list;
	GList *d;

	if (!read_list(dir_fd, &list, &d)) return nullptr;
	list = filter(list, FALSE);
	list = sort_path(list);

	d = filter(d, TRUE);
	d = sort_path(d);
	recursive_append(&list, d);
	free_list(d);

	return list;
}

GList *FileData::FileList::recursive_full(FileData *dir_fd, SortSettings settings)
{
	GList *list;
	GList *d;

	if (!read_list(dir_fd, &list, &d)) return nullptr;
	list = filter(list, FALSE);
	list = sort(list, settings);

	d = filter(d, TRUE);
	d = sort_path(d);
	recursive_append_full(&list, d, settings);
	free_list(d);

	return list;
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
