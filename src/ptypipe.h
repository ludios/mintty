#ifndef PTYPIPE_H
#define PTYPIPE_H

#include <windef.h>

extern void improve_pty_pipes(void);
extern bool await_pty_output(HANDLE pipe, HWND wnd);

#endif
