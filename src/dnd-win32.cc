/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file
 * @brief Offer dragged files to other programs on Windows
 *
 * GTK offers files only in formats of its own, and it cannot provide the
 * contents of CF_HDROP, the format in which other programs expect files.
 * Its call of DoDragDrop() is therefore redirected to a function that adds
 * this format to the dragged data. Everything else is still handled by GTK.
 */

#include "dnd.h"

#include <windows.h>

#include <cstring>
#include <ole2.h>
#include <shlobj.h>
#include <vector>

#include <gtk/gtk.h>

namespace
{

using DoDragDropFunction = HRESULT (WINAPI *)(IDataObject *, IDropSource *, DWORD, DWORD *);

DoDragDropFunction original_do_drag_drop = nullptr;
GMutex files_mutex;
GBytes *files = nullptr; /**< of the latest drag, protected by files_mutex; GTK drags in another thread */

/** Data dragged by GTK together with a list of files */
class FileDataObject final : public IDataObject
{
public:
	FileDataObject(IDataObject *data, GBytes *drop) : inner(data), file_drop(g_bytes_ref(drop)) { inner->AddRef(); }
	FileDataObject(const FileDataObject &) = delete;
	FileDataObject &operator=(const FileDataObject &) = delete;

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **object) override
	{
		if (!object) return E_POINTER;
		*object = nullptr;
		if (!IsEqualGUID(id, IID_IUnknown) && !IsEqualGUID(id, IID_IDataObject)) return E_NOINTERFACE;
		*object = static_cast<IDataObject *>(this);
		AddRef();
		return S_OK;
	}

	ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&references); }

	ULONG STDMETHODCALLTYPE Release() override
	{
		const ULONG remaining = InterlockedDecrement(&references);
		if (remaining == 0) delete this;
		return remaining;
	}

	HRESULT STDMETHODCALLTYPE GetData(FORMATETC *format, STGMEDIUM *medium) override
	{
		if (!format || !medium) return E_INVALIDARG;
		if (format->cfFormat != CF_HDROP) return inner->GetData(format, medium);
		if (const HRESULT result = check(*format); result != S_OK) return result;

		gsize size;
		const auto *data = g_bytes_get_data(file_drop, &size);
		HGLOBAL handle = GlobalAlloc(GMEM_MOVEABLE, size);
		if (!handle) return E_OUTOFMEMORY;
		memcpy(GlobalLock(handle), data, size);
		GlobalUnlock(handle);
		medium->tymed = TYMED_HGLOBAL;
		medium->hGlobal = handle;
		medium->pUnkForRelease = nullptr;
		return S_OK;
	}

	HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC *format, STGMEDIUM *medium) override { return inner->GetDataHere(format, medium); }

	HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC *format) override
	{
		if (!format) return E_INVALIDARG;
		return format->cfFormat == CF_HDROP ? check(*format) : inner->QueryGetData(format);
	}

	HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC *in, FORMATETC *out) override { return inner->GetCanonicalFormatEtc(in, out); }

	HRESULT STDMETHODCALLTYPE SetData(FORMATETC *format, STGMEDIUM *medium, WINBOOL release) override { return inner->SetData(format, medium, release); }

	HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC **enumerator) override
	{
		if (!enumerator) return E_POINTER;
		if (direction != DATADIR_GET) return inner->EnumFormatEtc(direction, enumerator);

		std::vector<FORMATETC> formats{{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}};
		IEnumFORMATETC *others = nullptr;
		if (SUCCEEDED(inner->EnumFormatEtc(direction, &others)) && others)
			{
			FORMATETC format;
			while (others->Next(1, &format, nullptr) == S_OK) formats.push_back(format);
			others->Release();
			}
		return SHCreateStdEnumFmtEtc(formats.size(), formats.data(), enumerator);
	}

	HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *) override { return OLE_E_ADVISENOTSUPPORTED; }
	HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
	HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA **) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
	~FileDataObject()
	{
		inner->Release();
		g_bytes_unref(file_drop);
	}

	static HRESULT check(const FORMATETC &format)
	{
		if (!(format.tymed & TYMED_HGLOBAL)) return DV_E_TYMED;
		if (format.dwAspect != DVASPECT_CONTENT) return DV_E_DVASPECT;
		return S_OK;
	}

	IDataObject *inner;
	GBytes *file_drop;
	LONG references = 1;
};

HRESULT WINAPI do_drag_drop(IDataObject *data, IDropSource *source, DWORD effects, DWORD *effect)
{
	// Only drags of files contain this format.
	FORMATETC uri_list{static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"text/uri-list")), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; // NOTRANSLATE: Clipboard format.
	g_autoptr(GBytes) drop = nullptr;
	if (data && data->QueryGetData(&uri_list) == S_OK)
		{
		g_mutex_lock(&files_mutex);
		drop = files ? g_bytes_ref(files) : nullptr;
		g_mutex_unlock(&files_mutex);
		}
	if (!drop) return original_do_drag_drop(data, source, effects, effect);

	auto *object = new FileDataObject(data, drop);
	const HRESULT result = original_do_drag_drop(object, source, effects, effect);
	object->Release();
	return result;
}

/** Replace the address of DoDragDrop() in the table of functions imported by GTK. */
bool redirect_do_drag_drop()
{
	HMODULE gtk = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                        reinterpret_cast<LPCWSTR>(gtk_get_major_version), &gtk)) return false;

	auto *base = reinterpret_cast<BYTE *>(gtk);
	const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
	const auto *headers = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
	const auto &directory = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if (!directory.VirtualAddress) return false;

	for (const auto *library = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + directory.VirtualAddress); library->Name; ++library)
		{
		if (g_ascii_strcasecmp(reinterpret_cast<const char *>(base + library->Name), "ole32.dll") != 0 || !library->OriginalFirstThunk) continue; // NOTRANSLATE: File name.
		const auto *names = reinterpret_cast<const IMAGE_THUNK_DATA *>(base + library->OriginalFirstThunk);
		auto *addresses = reinterpret_cast<IMAGE_THUNK_DATA *>(base + library->FirstThunk);
		for (; names->u1.AddressOfData; ++names, ++addresses)
			{
			if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
			const auto *import = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData);
			if (strcmp(reinterpret_cast<const char *>(import->Name), "DoDragDrop") != 0) continue; // NOTRANSLATE: Function name.

			DWORD protection;
			if (!VirtualProtect(&addresses->u1.Function, sizeof(addresses->u1.Function), PAGE_READWRITE, &protection)) return false;
			original_do_drag_drop = reinterpret_cast<DoDragDropFunction>(addresses->u1.Function);
			addresses->u1.Function = reinterpret_cast<ULONG_PTR>(do_drag_drop);
			VirtualProtect(&addresses->u1.Function, sizeof(addresses->u1.Function), protection, &protection);
			return true;
			}
		}
	return false;
}

} // namespace

void dnd_windows_offer_files(GBytes *drop)
{
	static const bool redirected = redirect_do_drag_drop();
	if (!redirected)
		{
		static gsize warned = 0;
		if (g_once_init_enter(&warned))
			{
			g_warning("Files cannot be dragged to other programs"); // NOTRANSLATE: Diagnostic message.
			g_once_init_leave(&warned, 1);
			}
		return;
		}

	g_mutex_lock(&files_mutex);
	g_clear_pointer(&files, g_bytes_unref);
	files = g_bytes_ref(drop);
	g_mutex_unlock(&files_mutex);
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
