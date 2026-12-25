// ptypipe.c (part of mintty)
// Licensed under the terms of the GNU General Public License v3 or later.

/*
 * Get a larger pipe for the output of programs in a pty.
 *
 * Cygwin gives it 128 KB. A program that finds the pipe full sleeps, usually
 * until the next tick of the system timer (up to 15.6 ms), and doesn't notice
 * when there is space again. Large output such as images fills the pipe many
 * times, and then most of the time is spent asleep.
 *
 * Cygwin doesn't have a setting for the size. But the process that opens the
 * pty creates the pipe, and that is us. So replace the Windows function that
 * creates pipes in the import table of the Cygwin DLL, in this process only.
 * If that isn't possible, the pipe just isn't enlarged.
 */

#include "ptypipe.h"

// Before Cygwin 3.2, the pipe had a different name.
#if CYGWIN_VERSION_DLL_MAJOR >= 3002

#include <winbase.h>

// Size of the pipe for output, in bytes. What is in it is still shown after a
// program was interrupted; for 512 KB of text, that takes about 0.1 s.
#define PTY_PIPE_SIZE (512 * 1024)

// the original function
static typeof(CreateNamedPipeA) * create_pipe;

/*
 * Like CreateNamedPipeA, but the pipe for the output of programs is large.
 * Its name ends in "pty%d-to-master" (see fhandler_pty_master::setup).
 */
static HANDLE WINAPI
create_large_pipe(LPCSTR name, DWORD open_mode, DWORD pipe_mode,
                  DWORD max_instances, DWORD out_size, DWORD in_size,
                  DWORD timeout, LPSECURITY_ATTRIBUTES security)
{
  static const char suffix[] = "-to-master";
  int prefix_len = strlen(name) - strlen(suffix);
  if (prefix_len >= 0 && !strcmp(name + prefix_len, suffix)) {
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
 * Give the ptys that this process opens from now on a larger pipe, if possible.
 * A process created by fork() doesn't inherit this, because it loads the DLL
 * afresh.
 */
void
enlarge_pty_pipes(void)
{
  HMODULE dll = GetModuleHandleA("cygwin1.dll");
  if (!dll) {
    dll = GetModuleHandleA("msys-2.0.dll");
  }
  if (dll && !create_pipe) {  // else it is replaced already
    replace_import(dll, "CreateNamedPipeA", create_large_pipe, &create_pipe);
  }
}

#else

void
enlarge_pty_pipes(void)
{
}

#endif
