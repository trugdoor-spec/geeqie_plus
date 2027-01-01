/* SPDX-License-Identifier: GPL-2.0-or-later */

/* Start bin/geeqie.exe from the top folder of the portable version. */

#include <windows.h>
#include <wchar.h>

static int fail(const wchar_t *message)
{
	MessageBoxW(NULL, message, L"Geeqie", MB_OK | MB_ICONERROR);
	return 1;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR arguments, int show)
{
	static wchar_t program[32768];
	static wchar_t command[32768];
	STARTUPINFOW startup = { .cb = sizeof(startup) };
	PROCESS_INFORMATION process;
	const DWORD length = GetModuleFileNameW(NULL, program, 32000);
	wchar_t *separator;

	(void)instance;
	(void)previous;
	(void)show;

	if (length == 0 || length >= 32000 || !(separator = wcsrchr(program, L'\\'))) return fail(L"Cannot find the Geeqie folder.");
	wcscpy(separator + 1, L"bin\\geeqie.exe");

	if (wcslen(program) + wcslen(arguments) + 4 > 32767) return fail(L"The command line is too long.");
	wcscpy(command, L"\"");
	wcscat(command, program);
	wcscat(command, L"\" ");
	wcscat(command, arguments);

	if (!CreateProcessW(program, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup, &process))
		{
		return fail(L"Cannot start bin\\geeqie.exe. Extract the whole ZIP file before starting Geeqie.");
		}
	/* The window may belong to a copy that is already running. Any input, such as releasing Shift after
	 * Shift+click on the taskbar, ends the permission, so renew it until the command has been sent. */
	for (int i = 0; i < 60; i++)
		{
		AllowSetForegroundWindow(ASFW_ANY);
		if (WaitForSingleObject(process.hProcess, 50) != WAIT_TIMEOUT) break;
		}
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	return 0;
}
