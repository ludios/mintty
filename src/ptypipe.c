// ptypipe.c (part of mintty)
// Licensed under the terms of the GNU General Public License v3 or later.

/*
 * Get a better pipe for the output of programs in a pty: a larger one, and one
 * that tells when there is output.
 *
 * Cygwin gives it 128 KB. A program that finds the pipe full sleeps, usually
 * until the next tick of the system timer (up to 15.6 ms), and doesn't notice
 * when there is space again. Large output such as images fills the pipe many
 * times, and then most of the time is spent asleep.
 *
 * Cygwin's select() looks for output about 64 times per second. That takes CPU
 * time as long as the window is open, and notices output up to 15.6 ms late.
 * Windows can tell when there is output, but only for a pipe that was opened
 * for overlapped operations, and Cygwin doesn't do that.
 *
 * Cygwin doesn't have settings for these. But the process that opens the
 * pty creates the pipe, and that is us. So replace the Windows function that
 * creates pipes in the import table of the Cygwin DLL, in this process only.
 * If that isn't possible, the pipe just isn't better.
 */

#include "ptypipe.h"

// Before Cygwin 3.2, the pipe had a different name.
#if CYGWIN_VERSION_DLL_MAJOR >= 3002

#include <winbase.h>
#include <winuser.h>
#include <io.h>  // get_osfhandle

// Size of the pipe for output, in bytes. What is in it is still shown after a
// program was interrupted; for 512 KB of text, that takes about 0.1 s.
#define PTY_PIPE_SIZE (512 * 1024)

// the original function
static typeof(CreateNamedPipeA) * create_pipe;

// whether the pipe for the output of programs is open for overlapped operations
static bool overlapped = false;

/*
 * Like CreateNamedPipeA, but the pipe for the output of programs is large, and
 * open for overlapped operations. Cygwin only reads from it when there is
 * output, so these reads still end at once.
 * Its name ends in "pty%d-to-master" (see fhandler_pty_master::setup).
 */
static HANDLE WINAPI
create_better_pipe(LPCSTR name, DWORD open_mode, DWORD pipe_mode,
                   DWORD max_instances, DWORD out_size, DWORD in_size,
                   DWORD timeout, LPSECURITY_ATTRIBUTES security)
{
  static const char suffix[] = "-to-master";
  int prefix_len = strlen(name) - strlen(suffix);
  if (prefix_len >= 0 && !strcmp(name + prefix_len, suffix)) {
    open_mode |= FILE_FLAG_OVERLAPPED;
    overlapped = true;
    HANDLE pipe = create_pipe(name, open_mode, pipe_mode, max_instances,
                              max(out_size, PTY_PIPE_SIZE),
                              max(in_size, PTY_PIPE_SIZE), timeout, security);
    if (pipe != INVALID_HANDLE_VALUE) {
      return pipe;
    }
    // Windows may not have enough memory for this size, so try the original one
  }
  return create_pipe(name, open_mode, pipe_mode, max_instances,
                     out_size, in_size, timeout, security);
}

/*
 * Replace a function that a DLL imports.
 *
 *   dll: the DLL that calls the function
 *   name: name of the function
 *   replacement: the function to call instead
 *   original: where to store the address of the original function, before
 *     another thread can call the replacement
 *   returns whether the function was replaced
 */
static bool
replace_import(HMODULE dll, const char * name, void * replacement, void * original)
{
  char * base = (char *)dll;
  IMAGE_NT_HEADERS * header = (void *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
  IMAGE_DATA_DIRECTORY * directory =
    &header->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!directory->VirtualAddress) {
    return false;
  }

  IMAGE_IMPORT_DESCRIPTOR * from = (void *)(base + directory->VirtualAddress);
  for (; from->Name; from++) {
    if (!from->OriginalFirstThunk) {
      continue;  // without names
    }
    // two parallel arrays: the names of the functions, and their addresses
    IMAGE_THUNK_DATA * names = (void *)(base + from->OriginalFirstThunk);
    IMAGE_THUNK_DATA * functions = (void *)(base + from->FirstThunk);
    for (int i = 0; names[i].u1.AddressOfData; i++) {
      if (IMAGE_SNAP_BY_ORDINAL(names[i].u1.Ordinal)) {
        continue;
      }
      IMAGE_IMPORT_BY_NAME * import = (void *)(base + names[i].u1.AddressOfData);
      if (strcmp((char *)import->Name, name)) {
        continue;
      }

      void ** slot = (void **)&functions[i].u1.Function;
      DWORD protection;
      if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &protection)) {
        return false;
      }
      *(void **)original = *slot;
      *(void * volatile *)slot = replacement;
      VirtualProtect(slot, sizeof *slot, protection, &protection);
      return true;
    }
  }
  return false;
}

/*
 * Give the ptys that this process opens from now on a better pipe, if possible.
 * A process created by fork() doesn't inherit this, because it loads the DLL
 * afresh.
 */
void
improve_pty_pipes(void)
{
  HMODULE dll = GetModuleHandleA("cygwin1.dll");
  if (!dll) {
    dll = GetModuleHandleA("msys-2.0.dll");
  }
  if (dll && !create_pipe) {  // else it is replaced already
    replace_import(dll, "CreateNamedPipeA", create_better_pipe, &create_pipe);
  }
}

/*
 * Wake up the thread of a window, which waits for messages.
 */
static void CALLBACK
wake_up(void * wnd, BOOLEAN timed_out)
{
  (void)timed_out;
  PostMessage(wnd, WM_NULL, 0, 0);
}

/*
 * Have a window get a message (WM_NULL) once there is output in the pipe, or at
 * once if there is some already. Each call asks for one message; until that has
 * come, more calls don't do anything.
 *
 *   pty_fd: the master of our only pty
 *   wnd: the window, always the same one
 *   returns whether the message will come; if not, look for output regularly
 */
bool
await_pty_output(int pty_fd, HWND wnd)
{
  // A read of 0 bytes ends once there is output, and leaves it in the pipe.
  static OVERLAPPED zero_read;
  static char none;

  if (!overlapped) {
    return false;
  }
  if (!zero_read.hEvent) {
    HANDLE event = CreateEvent(0, false, false, 0);
    HANDLE wait;
    if (!event || !RegisterWaitForSingleObject(&wait, event, wake_up, wnd,
                                               INFINITE, WT_EXECUTEINWAITTHREAD)
       )
    {
      overlapped = false;
      return false;
    }
    zero_read.hEvent = event;
  }
  if (!HasOverlappedIoCompleted(&zero_read)) {
    return true;
  }
  DWORD got;  // Windows 7 requires it
  if (!ReadFile((HANDLE)get_osfhandle(pty_fd), &none, 0, &got, &zero_read)
      && GetLastError() != ERROR_IO_PENDING
     )
  {
    overlapped = false;  // because zero_read looks like it is still pending
  }
  return overlapped;
}

#else

void
improve_pty_pipes(void)
{
}

bool
await_pty_output(int pty_fd, HWND wnd)
{
  (void)pty_fd;
  (void)wnd;
  return false;
}

#endif
