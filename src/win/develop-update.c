/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <wchar.h>

static BOOL _launch(const wchar_t *exe, const wchar_t *root)
{
  SHELLEXECUTEINFOW info = { .cbSize = sizeof(info), .fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC,
                             .lpVerb = L"open", .lpFile = exe, .lpDirectory = root, .nShow = SW_SHOWNORMAL };
  if(!ShellExecuteExW(&info) || !info.hProcess) return FALSE;
  const DWORD wait = WaitForSingleObject(info.hProcess, 10000);
  DWORD code = 0;
  const BOOL ok = wait == WAIT_TIMEOUT
    || (wait == WAIT_OBJECT_0 && GetExitCodeProcess(info.hProcess, &code) && !code);
  CloseHandle(info.hProcess);
  return ok;
}

static int _error(const wchar_t *message)
{
  wchar_t stage[MAX_PATH], text[1024];
  if(!GetCurrentDirectoryW(MAX_PATH, stage)) return 1;
  swprintf(text, 1024, L"%ls\n\n%ls", message, stage);
  MessageBoxW(NULL, text, L"Develop", MB_OK | MB_ICONWARNING);
  return 1;
}

int wmain(int argc, wchar_t **argv)
{
  if(argc != 4 || (wcscmp(argv[3], L"Develop.exe") && wcscmp(argv[3], L"darktable.exe"))) return 1;
  const wchar_t *root = argv[2];
  wchar_t exe[MAX_PATH], next[MAX_PATH];
  if(swprintf(exe, MAX_PATH, L"%ls\\bin\\%ls", root, argv[3]) < 0
     || swprintf(next, MAX_PATH, L"Develop\\bin\\%ls", argv[3]) < 0
     || GetFileAttributesW(next) == INVALID_FILE_ATTRIBUTES
     || GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) return 1;

  HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, wcstoul(argv[1], NULL, 10));
  if(parent)
  {
    const DWORD wait = WaitForSingleObject(parent, 120000);
    CloseHandle(parent);
    if(wait != WAIT_OBJECT_0) return _error(L"Develop is still running. Reopen it to retry.");
  }
  else if(GetLastError() != ERROR_INVALID_PARAMETER)
    return _error(L"Could not confirm shutdown. Reopen Develop to retry.");

  if(!MoveFileW(root, L"previous"))
    return _error(L"Windows could not move Develop. Close other copies or install manually in a writable folder.");
  if(MoveFileW(L"Develop", root))
  {
    if(_launch(exe, root)) return 0;
    if(!MoveFileW(root, L"Develop"))
      return _error(L"Could not restore Develop. Recover your original folder from 'previous' in:");
  }
  if(!MoveFileW(L"previous", root))
    return _error(L"Could not restore Develop. Recover your original folder from 'previous' in:");
  _error(L"Update blocked. Your original version was restored. Install manually from GitHub Releases.");
  _launch(exe, root);
  return 1;
}
