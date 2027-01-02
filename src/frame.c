// frame.c (part of mintty)
// Licensed under the terms of the GNU General Public License v3 or later.

/*
 * The process that owns a window with tabs. See frame.h for the overview.
 */

#include "frame.h"
#include "charset.h"
#include "child.h"
#include "appinfo.h"

#include <windowsx.h>  // GET_X_LPARAM, GET_Y_LPARAM
#include <argz.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/wait.h>

// sizes in pixels at 96 dpi
#define MIN_LIST_WIDTH      40
#define MIN_TERMINAL_WIDTH  80

// How long to wait for a tab to answer, in ms.
#define TAB_TIMEOUT  500

// How long to wait for the tabs to end before showing those that don't, in ms.
#define CLOSING_TIMEOUT  3000

// How often to check whether the tabs respond, in ms.
#define WATCH_INTERVAL  1000

// How long to wait at most until a tab has left for a window of its own, in ms.
// The tab also draws that window meanwhile.
#define LEAVING_TIMEOUT  5000

// How long a new window waits for the tab that it was opened for, in ms.
#define FETCH_TIMEOUT  10000

enum {
  TIMER_CLOSING = 1,
  TIMER_WATCH = 2,
  TIMER_FETCH = 3,
};

// How many closed tabs can be opened again.
#define MAX_CLOSED  100

struct frame_tab * * frame_tabs = null;
int frame_tab_count = 0;
struct frame_tab * frame_current = null;
struct frame_tab * frame_candidate = null;

// tabs that are not ready to be shown yet
static struct frame_tab * * new_tabs = null;
static int new_tab_count = 0;

// what Ctrl+Shift+T opens again, latest last
static struct {
  char * origin;       // see COPY_ORIGIN
  size_t origin_size;
  int position;        // where it was in the list
} closed[MAX_CLOSED];
static int closed_count = 0;

static bool was_shown = false;        // whether the window has ever been shown
static bool first_tab_ended = false;  // whether the first tab's process has ended
static int first_tab_status = 0;      // if so, how (see waitpid)
static ulong use_count = 0;   // for frame_tab.last_used
static HWND note_wnd;         // covers the place of a terminal that can't be drawn
static bool active = false;   // whether the frame is the active window
static bool closing = false;  // whether all tabs were told to end
static bool dragging_grip = false;
static int old_width;         // the setting TabsWidth before that
static int grip_offset;       // from the line beside the list to the mouse pointer


static void place_tab(struct frame_tab * tab);
static void cover_terminal(bool cover);


/* Talking to tabs */

/*
 * Tell the current tab whether the window is active.
 */
static void
tell_activation(void)
{
  PostMessageW(frame_current->wnd, WM_ACTIVATE, active ? WA_ACTIVE : WA_INACTIVE, 0);
}

/*
 * Go on without a tab that hangs, until it answers WMT_PING.
 */
static void
tab_hangs(struct frame_tab * tab)
{
  tab->hung = true;
  // Otherwise, the keyboard would wait for this tab, too.
  AttachThreadInput(GetWindowThreadProcessId(tab->wnd, null),
                    GetCurrentThreadId(), false);
  // So would dialogs and tooltips, if the search bar of the tab has the focus;
  // see keep_ime_window.
  HWND ime = ImmGetDefaultIMEWnd(tab->wnd);
  if (ime) {
    SetWindowLongPtrW(ime, GWLP_HWNDPARENT, 0);
  }
  PostMessageW(tab->wnd, WMT_PING, 0, 0);
  if (active) {
    // The frame has got the keys now that were waiting for this tab. But
    // Windows only delivers them after another event, such as the release
    // of a key that doesn't exist.
    keybd_event(VK_NONAME, 0, KEYEVENTF_KEYUP, 0);
  }
  if (tab == frame_current) {
    frame_focus_terminal();
  }
  list_update();
}

/*
 * Go on with a tab that hung, but has answered WMT_PING now.
 */
static void
tab_goes_on(struct frame_tab * tab)
{
  tab->hung = false;
  if (tab == frame_current) {
    // It may have missed something, and was perhaps still hidden when it
    // learnt that it is the current tab.
    SendNotifyMessageW(tab->wnd, WMT_DPI, dpi, 0);
    place_tab(tab);
    tell_activation();
    cover_terminal(tab->hung);
    frame_focus_terminal();
  }
  list_update();
}

/*
 * Send a message to a tab, and wait until it is handled, but not for long if
 * the tab hangs. The frame must not use any functions that wait for a tab
 * without a limit, such as SendMessage, and SetWindowPos for a tab's window.
 *
 * A tab that is known to hang isn't sent the message, because the limit isn't
 * reliable then: SendMessageTimeout may never return.
 *
 *   returns whether the tab has handled the message; if not, tab->hung is set
 */
static bool
tell(struct frame_tab * tab, UINT message, WPARAM wp, LPARAM lp)
{
  if (tab->hung) {
    return false;
  }
  if (SendMessageTimeoutW(tab->wnd, message, wp, lp, SMTO_ABORTIFHUNG, TAB_TIMEOUT, null)) {
    return true;
  }
  tab_hangs(tab);
  return false;
}

static bool
responds(struct frame_tab * tab)
{
  return tell(tab, WM_NULL, 0, 0);
}

/*
 * Notice when a tab begins to hang. This also finds one that waits for another
 * program, e.g. for the clipboard: it still handles messages that are sent, but
 * doesn't take its input, and so the frame doesn't get any either.
 */
static void
watch_tabs(void)
{
  for (int i = 0; i < frame_tab_count; i++) {
    if (!frame_tabs[i]->hung && IsHungAppWindow(frame_tabs[i]->wnd)) {
      tab_hangs(frame_tabs[i]);
    }
  }
}


/* Sizes */

static int
scale(int pixels)
{
  return MulDiv(pixels, dpi, 96);
}

/*
 * Return the width of the line between the list and the terminal.
 */
static int
line_width(void)
{
  return max(1, scale(1));
}

/*
 * Return the width of the list, without the line beside it.
 *
 *   client_width: width of the frame's client area, or 0 if not known yet
 */
static int
list_width(int client_width)
{
  int width = max(scale(cfg.tabs_width), scale(MIN_LIST_WIDTH));
  if (client_width) {
    width = min(width, client_width - scale(MIN_TERMINAL_WIDTH));
  }
  return max(width, 0);
}

/*
 * Return the place of the terminal in the frame's client area.
 */
static RECT
terminal_rect(void)
{
  RECT r;
  GetClientRect(top_wnd, &r);
  r.left = list_width(r.right) + line_width();
  r.right = max(r.left, r.right);
  return r;
}

/*
 * Give a tab its place, and show it if it is the current one.
 */
static void
place_tab(struct frame_tab * tab)
{
  RECT r = terminal_rect();
  tell(tab, WMT_PLACE, r.left | (tab == frame_current ? TAB_VISIBLE : 0),
       MAKELPARAM(r.right - r.left, r.bottom));
}

/*
 * Show or hide the note that stands where the terminal would be. A tab that
 * hangs can't draw, so that another tab would remain on the screen there.
 */
static void
cover_terminal(bool cover)
{
  RECT r = terminal_rect();
  SetWindowPos(note_wnd, HWND_TOP, r.left, 0, r.right - r.left, r.bottom,
               SWP_NOACTIVATE | (cover ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
}

/*
 * Give the list and the current tab their places. Hidden tabs only get a new
 * size when they are shown, so that their programs don't redraw needlessly.
 */
static void
layout(void)
{
  if (IsIconic(top_wnd)) {
    return;
  }

  RECT cr;
  GetClientRect(top_wnd, &cr);
  int width = list_width(cr.right);
  list_place(width, cr.bottom);
  if (frame_current) {
    place_tab(frame_current);
  }
  for (int i = 0; i < new_tab_count; i++) {
    place_tab(new_tabs[i]);
  }
  if (IsWindowVisible(note_wnd)) {
    cover_terminal(true);
  }
  InvalidateRect(top_wnd, &(RECT){width, 0, width + line_width(), cr.bottom}, false);
}


/* Finding tabs */

/*
 * Return the position of a tab, or -1 if it is null or not in the list (any
 * more).
 */
int
frame_position_of(struct frame_tab * tab)
{
  for (int i = 0; tab && i < frame_tab_count; i++) {
    if (frame_tabs[i] == tab) {
      return i;
    }
  }
  return -1;
}

/*
 * Return the tab with a window, or null if there is none (any more).
 */
static struct frame_tab *
tab_of(HWND wnd)
{
  for (int i = 0; i < frame_tab_count; i++) {
    if (frame_tabs[i]->wnd == wnd) {
      return frame_tabs[i];
    }
  }
  for (int i = 0; i < new_tab_count; i++) {
    if (new_tabs[i]->wnd == wnd) {
      return new_tabs[i];
    }
  }
  return null;
}

/*
 * Put a tab into an array of tabs.
 *
 *   tabs, count: the array and its length
 */
static void
insert_tab(struct frame_tab * * * tabs, int * count, struct frame_tab * tab, int position)
{
  assert(position >= 0 && position <= *count);
  *tabs = renewn(*tabs, *count + 1);
  memmove(*tabs + position + 1, *tabs + position,
          (*count - position) * sizeof **tabs);
  (*tabs)[position] = tab;
  (*count)++;
}

/*
 * Take a tab out of an array of tabs.
 *
 *   returns the position where it was, or -1 if it wasn't there
 */
static int
take_tab(struct frame_tab * * tabs, int * count, struct frame_tab * tab)
{
  for (int i = 0; i < *count; i++) {
    if (tabs[i] == tab) {
      (*count)--;
      memmove(tabs + i, tabs + i + 1, (*count - i) * sizeof *tabs);
      return i;
    }
  }
  return -1;
}


/* Showing a tab */

/*
 * Return the title that a tab's window has now, to be freed.
 */
static wchar *
window_title(struct frame_tab * tab)
{
  wchar title[1024];
  // For a window of another process, this doesn't wait for that process.
  int len = GetWindowTextW(tab->wnd, title, lengthof(title));
  title[len] = 0;
  return wcsdup(title);
}

/*
 * Let the list show the title that a tab's window has now.
 */
static void
update_title(struct frame_tab * tab)
{
  free(tab->title);
  tab->title = window_title(tab);
  strip_title(tab->title);
}

static void
show_title(void)
{
  if (frame_current) {
    wchar * title = window_title(frame_current);
    SetWindowTextW(top_wnd, title);
    free(title);
  }
}

/*
 * Let the current tab have the keyboard, unless another window is active.
 * While that tab hangs, the frame has it.
 */
void
frame_focus_terminal(void)
{
  if (!active || !frame_current) {
    return;
  }
  if (frame_current->hung) {
    SetFocus(top_wnd);
    return;
  }
  if (GetFocus() != frame_current->wnd
      && tell(frame_current, WMT_FOCUS, 0, 0)
      && GetFocus() != frame_current->wnd)
  {
    // Windows makes the threads of a parent and its child windows share the
    // focus. But it ends that when the tab closes a dialog.
    AttachThreadInput(GetCurrentThreadId(),
                      GetWindowThreadProcessId(frame_current->wnd, null), true);
    tell(frame_current, WMT_FOCUS, 0, 0);
  }
}

/*
 * Make a tab the current one.
 */
void
frame_show_tab(struct frame_tab * tab)
{
  assert(frame_position_of(tab) >= 0);
  frame_candidate = null;
  if (tab == frame_current) {
    list_scroll_to(tab);
    list_update();
    return;
  }

  struct frame_tab * old = frame_current;
  if (old) {
    old->last_used = ++use_count;
    responds(old);  // if it doesn't, it must not keep the keyboard
  }
  frame_current = tab;
  tab->last_used = ++use_count;
  tab->unread = false;

  // The old tab stays visible until the new one has its size, and what it
  // has drawn remains on the screen until the new one has drawn.
  place_tab(tab);
  cover_terminal(tab->hung);
  frame_focus_terminal();
  if (old) {
    SendNotifyMessageW(old->wnd, WMT_HIDE, 0, 0);
    PostMessageW(old->wnd, WM_ACTIVATE, WA_INACTIVE, 0);
  }
  tell_activation();

  show_title();
  list_scroll_to(tab);
  list_update();
}

/*
 * Show the tab that is some rows further down in the list, or start again at
 * the other end.
 *
 *   step: 1 for the next tab, -1 for the previous one
 */
static void
show_neighbour(int step)
{
  int n = frame_tab_count;
  int position = frame_position_of(frame_current);
  if (position >= 0) {
    frame_show_tab(frame_tabs[(position + step + n) % n]);
  }
}

/*
 * Move the highlight to another tab, in the order of their last use.
 *
 *   step: 1 for the tab used before the highlighted one, -1 for the other way
 */
static void
highlight_recent(int step)
{
  int compare(const void * a, const void * b)
  {
    ulong use_a = (*(struct frame_tab * *)a)->last_used;
    ulong use_b = (*(struct frame_tab * *)b)->last_used;
    return use_a < use_b ? 1 : use_a > use_b ? -1 : 0;
  }

  int n = frame_tab_count;
  if (!frame_current || n < 2) {
    return;
  }
  struct frame_tab * tabs[n];
  memcpy(tabs, frame_tabs, sizeof tabs);
  qsort(tabs, n, sizeof *tabs, compare);
  struct frame_tab * from = frame_candidate ?: frame_current;
  for (int i = 0; i < n; i++) {
    if (tabs[i] == from) {
      frame_candidate = tabs[(i + step + n) % n];
      break;
    }
  }
  list_scroll_to(frame_candidate);
  list_update();
}

static void
cancel_highlight(void)
{
  if (frame_candidate) {
    frame_candidate = null;
    list_scroll_to(frame_current);
    list_update();
  }
}

/*
 * Move a tab within the list.
 *
 *   position: the position that it shall have afterwards; beyond the ends of
 *     the list, it stays at that end
 */
void
frame_move_tab(struct frame_tab * tab, int position)
{
  if (take_tab(frame_tabs, &frame_tab_count, tab) < 0) {
    return;
  }
  position = max(0, min(position, frame_tab_count));
  insert_tab(&frame_tabs, &frame_tab_count, tab, position);
  list_scroll_to(tab);
  list_update();
}


/* Opening and closing tabs */

/*
 * Open a tab in the directory of the current one.
 */
void
frame_new_tab(void)
{
  if (frame_current) {
    PostMessageW(frame_current->wnd, WM_SYSCOMMAND, IDM_TAB_CWD, 0);
  }
}

static void
reopen_tab(void)
{
  if (!closed_count || !frame_current) {
    return;
  }
  int last = closed_count - 1;
  char * what = null;
  size_t size = 0;
  char position[12];
  sprintf(position, "%d", closed[last].position);
  argz_add(&what, &size, position);
  argz_append(&what, &size, closed[last].origin, closed[last].origin_size);
  if (tell(frame_current, WM_COPYDATA, (WPARAM)top_wnd,
           (LPARAM)&(COPYDATASTRUCT){COPY_REOPEN, size, what})
     )
  {
    free(closed[last].origin);
    closed_count = last;
  }
  free(what);
}

static void
remember_closed(struct frame_tab * tab, int position)
{
  if (!tab->origin) {
    return;  // it crashed before it told
  }
  if (closed_count == MAX_CLOSED) {
    free(closed[0].origin);
    closed_count--;
    memmove(closed, closed + 1, closed_count * sizeof *closed);
  }
  closed[closed_count].origin      = tab->origin;
  closed[closed_count].origin_size = tab->origin_size;
  closed[closed_count].position    = position;
  closed_count++;
  tab->origin = null;
}

/*
 * Notice whether the current tab hangs, before the frame opens a dialog or a
 * tooltip: if the search bar of that tab has the focus, this would wait for the
 * tab otherwise (see keep_ime_window).
 */
static void
check_current_tab(void)
{
  if (frame_current) {
    responds(frame_current);
  }
}

/*
 * Ask the user a question, with Cancel as the default.
 *
 *   returns IDOK, IDCANCEL, or 0 if the dialog couldn't be opened
 */
static int
ask(wstring question)
{
  check_current_tab();
  return message_box_w(top_wnd, (wchar *)question, W(APPNAME),
                       MB_ICONWARNING | MB_OKCANCEL | MB_DEFBUTTON2, null);
}

/*
 * Before the tooltip of a tab is shown, let the tab update its origin.
 */
void
frame_prepare_tip(struct frame_tab * tab)
{
  check_current_tab();
  tell(tab, WMT_TELL_ORIGIN, 0, 0);
}

/*
 * Ask a tab to close itself. It may ask the user first. If it hangs, ask the
 * user whether to end its process.
 */
void
frame_close_tab(struct frame_tab * tab)
{
  if (responds(tab)) {
    PostMessageW(tab->wnd, WM_CLOSE, 0, 0);
    return;
  }

  HWND tab_wnd = tab->wnd;
  //__ Question when closing a tab whose mintty hangs
  int answer = ask(_W("This tab does not respond. End its process?"));
  tab = tab_of(tab_wnd);  // it may have ended meanwhile
  if (tab && answer == IDOK) {
    TerminateProcess(tab->process, 1);
  }
}

static void CALLBACK
process_ended(PVOID tab_wnd, BOOLEAN unused(timed_out))
{
  // This runs in a thread that Windows made, so it can't do more.
  PostMessageW(top_wnd, WMF_EXITED, (WPARAM)tab_wnd, 0);
}

/*
 * Let a tab join the frame. It isn't in the list until it is ready.
 *
 *   tab_wnd: its window, which is a child of the frame already
 *   position: where to put it in the list, or TAB_BELOW
 */
static void
add_tab_window(HWND tab_wnd, int position)
{
  struct frame_tab * tab = newn(struct frame_tab, 1);
  tab->wnd = tab_wnd;
  tab->title = wcsdup(W(""));
  tab->position = position;

  DWORD pid = 0;
  GetWindowThreadProcessId(tab_wnd, &pid);
  tab->process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, false, pid);
  if (tab->process) {
    RegisterWaitForSingleObject(&tab->wait, tab->process, process_ended, tab_wnd,
                                INFINITE, WT_EXECUTEONLYONCE);
  }

  insert_tab(&new_tabs, &new_tab_count, tab, new_tab_count);
  place_tab(tab);
}

/*
 * Put a new tab into the list and show it, unless all tabs were told to end.
 *
 *   show_cmd: how to show the frame if this is its first tab
 */
static void
tab_ready(struct frame_tab * tab, int show_cmd)
{
  if (take_tab(new_tabs, &new_tab_count, tab) < 0) {
    return;
  }
  bool first = !was_shown;
  int position = tab->position >= 0 ? tab->position : frame_position_of(frame_current) + 1;
  insert_tab(&frame_tabs, &frame_tab_count, tab, min(position, frame_tab_count));
  update_title(tab);
  tab->last_output = GetTickCount64();
  if (closing) {
    PostMessageW(tab->wnd, WMT_CLOSE, 0, 0);
    list_update();
    return;
  }
  if (first) {
    layout();
  }
  frame_show_tab(tab);
  if (first) {
    ShowWindow(top_wnd, show_cmd);
    SetForegroundWindow(top_wnd);
    was_shown = true;
  }
}

/*
 * Note whether the process of the first tab has ended. It is the only tab that
 * is a child of this process, because a tab opens the next one.
 */
static void
check_first_tab(void)
{
  // waitpid fails if the status got lost, because SIGCHLD was ignored at first
  if (!first_tab_ended && waitpid(first_tab_pid, &first_tab_status, WNOHANG)) {
    first_tab_ended = true;
  }
}

/*
 * End this process if there are no tabs anymore. If the first tab failed
 * before the window was shown, tell the user, who wouldn't see anything
 * otherwise.
 */
static void
exit_without_tabs(void)
{
  static bool exiting = false;
  if (exiting || frame_tab_count || new_tab_count) {
    return;
  }
  if (!was_shown && !first_tab_ended) {
    return;  // it hasn't joined yet, or its process is about to end
  }
  exiting = true;  // because the message box handles further messages
  if (!was_shown && !closing && first_tab_status) {
    char * reason = WIFSIGNALED(first_tab_status)
                    ? strsignal(WTERMSIG(first_tab_status))
                    : asform(_("Exit %i"), WEXITSTATUS(first_tab_status));
    //__ Error when no window appears; %s: the reason, e.g. "Segmentation fault"
    show_message(asform(_("Mintty ended before it could show its window: %s"), reason),
                 MB_ICONERROR);
    exit(1);
  }
  exit(0);
}

/*
 * Remove a tab that isn't in this window anymore, and free it.
 */
static void
forget_tab(struct frame_tab * tab)
{
  take_tab(new_tabs, &new_tab_count, tab);
  int position = take_tab(frame_tabs, &frame_tab_count, tab);
  if (tab->wait) {
    UnregisterWait(tab->wait);
  }
  if (tab->process) {
    CloseHandle(tab->process);
  }

  exit_without_tabs();

  if (tab == frame_candidate) {
    frame_candidate = null;
  }
  if (tab == frame_current) {
    frame_current = null;
    // If it ended while it asked something, nobody else will do this.
    EnableWindow(top_wnd, true);
    if (frame_tab_count && !closing) {
      frame_show_tab(frame_tabs[min(position, frame_tab_count - 1)]);
    }
  }
  free(tab->title);
  free(tab->origin);
  free(tab);
  list_update();
}

/*
 * Remember a tab whose window or process has ended as closed, and forget it.
 */
static void
tab_ended(HWND tab_wnd)
{
  struct frame_tab * tab = tab_of(tab_wnd);
  if (tab) {
    int position = frame_position_of(tab);
    if (position >= 0) {
      remember_closed(tab, position);
    }
    forget_tab(tab);
  }
}

/*
 * Tell all tabs to end, without asking.
 */
static void
end_all(void)
{
  closing = true;
  for (int i = 0; i < frame_tab_count; i++) {
    if (responds(frame_tabs[i])) {
      PostMessageW(frame_tabs[i]->wnd, WMT_CLOSE, 0, 0);
    }
    else {
      TerminateProcess(frame_tabs[i]->process, 1);
    }
  }
  SetTimer(top_wnd, TIMER_CLOSING, CLOSING_TIMEOUT, null);
}

/*
 * Go on with the tabs whose programs didn't end.
 */
static void
closing_failed(void)
{
  KillTimer(top_wnd, TIMER_CLOSING);
  closing = false;
  if (!frame_current && frame_tab_count) {
    frame_show_tab(frame_tabs[0]);
  }
}

/*
 * Close the window with all its tabs, after asking if there are several. A new
 * window whose tab hasn't come has none yet.
 */
static void
close_all(void)
{
  if (closing) {
    return;
  }
  if (frame_tab_count == 1) {
    frame_close_tab(frame_tabs[0]);
    return;
  }
  if (!frame_tab_count && !new_tab_count) {
    exit(0);
  }

  if (cfg.confirm_exit) {
    //__ Question when closing a window with several tabs; %d: their number
    wstring format = _W("Close all %d tabs?");
    wchar question[wcslen(format) + 12];
    swprintf(question, lengthof(question), format, frame_tab_count);
    int answer = ask(question);
    if (answer && answer != IDOK) {
      return;
    }
  }
  end_all();
}


/* Moving a tab to another window */

/*
 * Return whether a tab of another window can move to this one.
 *
 *   tab_wnd: the tab's window
 */
bool
frame_accepts(HWND tab_wnd)
{
  // If the tab runs as administrator, but this process doesn't, Windows
  // wouldn't deliver messages to the tab. Then it doesn't grant this right
  // either (but it does grant PROCESS_TERMINATE).
  DWORD pid = 0;
  GetWindowThreadProcessId(tab_wnd, &pid);
  HANDLE process = OpenProcess(PROCESS_SET_INFORMATION, false, pid);
  if (!process) {
    return false;
  }
  CloseHandle(process);
  // While the window is disabled, it asks the user something, such as whether
  // to close all of its tabs.
  return !closing && IsWindowEnabled(top_wnd);
}

/*
 * Tell a tab of another window the options that it needs in this one, unless
 * it can't move here.
 *
 *   tab_wnd: the tab's window
 */
static void
tell_options(HWND tab_wnd)
{
  if (!frame_accepts(tab_wnd)) {
    return;
  }
  char * text = frame_options();
  SendMessageTimeoutW(tab_wnd, WM_COPYDATA, (WPARAM)top_wnd,
                      (LPARAM)&(COPYDATASTRUCT){COPY_WINDOW_OPTIONS, strlen(text) + 1, text},
                      SMTO_ABORTIFHUNG, TAB_TIMEOUT, null);
  free(text);
}

/*
 * Move a tab to another window with tabs, where it becomes the current one.
 *
 *   frame: that window, which should be active already, or new
 *   position: where to put the tab in the list there
 */
void
frame_give_tab(struct frame_tab * tab, HWND frame, int position)
{
  if (!responds(tab)) {
    return;
  }
  if (tab == frame_current) {
    // If the tab can't move, it asks to be shown again.
    int row = frame_position_of(tab);
    if (frame_tab_count > 1) {
      frame_show_tab(frame_tabs[row + 1 < frame_tab_count ? row + 1 : row - 1]);
    }
    else {
      frame_current = null;
      SendNotifyMessageW(tab->wnd, WMT_HIDE, 0, 0);
    }
  }
  PostMessageW(tab->wnd, WMT_MOVE, (WPARAM)frame, position);
}

/*
 * Let this window, which is new, have a tab of another one, or replace a window
 * without a list. A window for a tab stays invisible until the tab is here.
 *
 *   tab_wnd: the window of the tab, or the one to replace
 */
static void
fetch_tab(HWND tab_wnd)
{
  HWND frame = GetAncestor(tab_wnd, GA_ROOT);
  if (!frame) {
    exit(0);  // the tab has ended just now
  }
  win_set_border_style();
  SetTimer(top_wnd, TIMER_FETCH, FETCH_TIMEOUT, null);
  if (frame == tab_wnd) {
    // Show this window behind the other one already, so that the user doesn't
    // see what is behind both while the terminal moves.
    win_place_near(tab_wnd, -(list_width(0) + line_width()), true);
    win_show_drawn(tab_wnd, null);
    PostMessageW(tab_wnd, WMT_MOVE, (WPARAM)top_wnd, 0);
  }
  else {
    win_place_near(frame, 0, false);
    PostMessageW(frame, WMF_FETCH, (WPARAM)tab_wnd, (LPARAM)top_wnd);
  }
}

/*
 * Forget a tab that has moved to another window, after telling that window
 * what is known about the tab here.
 *
 *   frame: the other window, or null if it has no list
 */
static void
tab_left(struct frame_tab * tab, HWND frame)
{
  void tell_frame(int type, void * data, size_t size)
  {
    SendMessageTimeoutW(frame, WM_COPYDATA, (WPARAM)tab->wnd,
                        (LPARAM)&(COPYDATASTRUCT){type, size, data},
                        SMTO_ABORTIFHUNG, TAB_TIMEOUT, null);
  }

  if (frame) {
    struct tab_history history = {tab->last_output, tab->muted};
    tell_frame(COPY_HISTORY, &history, sizeof history);
    if (tab->origin) {
      tell_frame(COPY_ORIGIN, tab->origin, tab->origin_size);
    }
  }
  forget_tab(tab);
}


/*
 * Let a tab go on in a window of its own, without a list, if it responds and
 * can leave. This must not be called while something waits for a tab.
 *
 *   tab: it must be in the list
 *   activate: whether that becomes the active window
 *   returns whether the tab has left, and is freed
 */
static bool
release_tab(struct frame_tab * tab, bool activate)
{
  if (!responds(tab)) {
    return false;
  }
  SendMessageTimeoutW(tab->wnd, WMT_LEAVE, terminal_rect().left, activate,
                      SMTO_ABORTIFHUNG, LEAVING_TIMEOUT, null);
  if (GetAncestor(tab->wnd, GA_PARENT) == top_wnd) {
    return false;  // if it is only slow, WMF_LEFT will come
  }
  forget_tab(tab);
  return true;
}

/*
 * Let each tab go on in a window of its own. This window ends then, unless
 * there are tabs that can't leave.
 */
static void
become_tabless(void)
{
  struct frame_tab * last = frame_current;
  if (!last || closing) {
    return;
  }
  if (IsIconic(top_wnd)) {
    ShowWindow(top_wnd, SW_RESTORE);  // the tabs take its place on the screen
  }
  // So that it isn't told anymore whether this window is active.
  frame_current = null;

  // One after the other, because each tab chooses a place and a colour that the
  // previous ones don't have. The current one goes last, and so on top.
  for (int i = 0; i < frame_tab_count;) {
    if (frame_tabs[i] == last || !release_tab(frame_tabs[i], false)) {
      i++;
    }
  }
  if (release_tab(last, active)) {
    last = null;
  }
  if (frame_tab_count) {
    win_publish_background();  // a tab that left has published its new colour
    frame_show_tab(last ?: frame_tabs[0]);
  }
}


/* Requests */

/*
 * Do what a tab or the user asks for.
 *
 *   tab: the tab that it comes from, or that the menu was opened for
 */
static void
handle_command(struct frame_tab * tab, enum tab_command command)
{
  int position = frame_position_of(tab);
  if (position < 0) {
    return;
  }
  switch (command) {
    when TAB_SELECT:         frame_show_tab(tab);
    when TAB_NEXT:           show_neighbour(1);
    when TAB_PREV:           show_neighbour(-1);
    when TAB_RECENT_NEXT:    highlight_recent(1);
    when TAB_RECENT_PREV:    highlight_recent(-1);
    when TAB_RECENT_DONE:
      if (frame_candidate) {
        frame_show_tab(frame_candidate);
      }
    when TAB_MOVE_UP:        frame_move_tab(tab, position - 1);
    when TAB_MOVE_DOWN:      frame_move_tab(tab, position + 1);
    when TAB_MOVE_TOP:       frame_move_tab(tab, 0);
    when TAB_MOVE_BOTTOM:    frame_move_tab(tab, frame_tab_count - 1);
    when TAB_MOVE_WINDOW:
      if (frame_tab_count > 1 && responds(tab)) {
        PostMessageW(tab->wnd, WMT_MOVE_OUT, 0, 0);
      }
    when TAB_MUTE:
      tab->muted = !tab->muted;
      tab->unread = false;
      list_update();
    when TAB_REOPEN:         reopen_tab();
    when TAB_BECOME_TABLESS:
      // later, because a tab may wait for this, or this process for a tab
      PostMessageW(top_wnd, WMF_TABLESS, 0, 0);
    when TAB_CLOSE:          frame_close_tab(tab);
  }
}

/*
 * Open the context menu of the list.
 *
 *   tab: the tab that it is for, or null for the space below the tabs
 *   pos: where, in screen coordinates
 */
void
frame_open_menu(struct frame_tab * tab, POINT pos)
{
  enum { MENU_NEW = 0x100 };  // beyond enum tab_command
  HMENU menu = CreatePopupMenu();

  void item(UINT id, wstring label, char * function, UINT state)
  {
    wchar * key = tab_key_label(function);
    wchar text[wcslen(label) + wcslen(key) + 2];
    wcscpy(text, label);
    if (*key) {
      wcscat(text, W("\t"));
      wcscat(text, key);
    }
    free(key);
    AppendMenuW(menu, MF_STRING | state, id, text);
  }
  void separator(void)
  {
    AppendMenuW(menu, MF_SEPARATOR, 0, 0);
  }

  //__ Context menu of the list of tabs:
  item(MENU_NEW, _W("&New tab"), "new-tab-cwd", MF_ENABLED);
  //__ Context menu of the list of tabs:
  item(TAB_REOPEN, _W("Reopen closed &tab"), "reopen-tab",
       closed_count ? MF_ENABLED : MF_GRAYED);
  //__ Context menu of the list of tabs: give each tab a window without a list
  item(TAB_BECOME_TABLESS, _W("Become tab&less"), "become-tabless", MF_ENABLED);
  if (tab) {
    bool first = tab == frame_tabs[0];
    bool last = tab == frame_tabs[frame_tab_count - 1];
    separator();
    //__ Context menu of the list of tabs: don't show new output in this tab
    item(TAB_MUTE, _W("&Mute"), "tab-mute", tab->muted ? MF_CHECKED : MF_UNCHECKED);
    separator();
    //__ Context menu of the list of tabs:
    item(TAB_MOVE_TOP, _W("Move to to&p"), "tab-move-top", first ? MF_GRAYED : MF_ENABLED);
    //__ Context menu of the list of tabs:
    item(TAB_MOVE_BOTTOM, _W("Move to &bottom"), "tab-move-bottom", last ? MF_GRAYED : MF_ENABLED);
    //__ Context menu of the list of tabs:
    item(TAB_MOVE_WINDOW, _W("Move tab to new &window"), "tab-move-window",
         frame_tab_count > 1 ? MF_ENABLED : MF_GRAYED);
    separator();
    //__ Context menu of the list of tabs:
    item(TAB_CLOSE, _W("&Close tab"), "close-tab", MF_ENABLED);
  }

  HWND tab_wnd = tab ? tab->wnd : null;
  UINT id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                           pos.x, pos.y, 0, top_wnd, null);
  DestroyMenu(menu);
  frame_focus_terminal();

  tab = tab_wnd ? tab_of(tab_wnd) : null;  // it may have ended meanwhile
  if (id == MENU_NEW) {
    frame_new_tab();
  }
  else if (id == TAB_REOPEN) {
    reopen_tab();
  }
  else if (id == TAB_BECOME_TABLESS) {
    become_tabless();
  }
  else if (tab && id) {
    handle_command(tab, id);
  }
}


/* The line between the list and the terminal */

/*
 * Follow the mouse with the width of the list.
 *
 *   x: position of the mouse in the client area
 */
static void
drag_grip(int x)
{
  RECT cr;
  GetClientRect(top_wnd, &cr);
  int width = max(scale(MIN_LIST_WIDTH),
                  min(x - grip_offset, cr.right - scale(MIN_TERMINAL_WIDTH)));
  int setting = MulDiv(width, 96, dpi);
  if (setting != cfg.tabs_width) {
    cfg.tabs_width = setting;
    layout();
    UpdateWindow(top_wnd);
  }
}

/*
 * Start or end changing the width of the list. In between, the terminal
 * keeps its number of columns, as while the window is resized.
 */
static void
hold_grip(bool hold, int x)
{
  if (hold == dragging_grip) {
    return;
  }
  dragging_grip = hold;
  if (hold) {
    RECT cr;
    GetClientRect(top_wnd, &cr);
    grip_offset = x - list_width(cr.right);
    old_width = cfg.tabs_width;
    SetCapture(top_wnd);
  }
  else {
    ReleaseCapture();
    if (cfg.tabs_width != old_width) {
      save_int_option("TabsWidth", cfg.tabs_width);
    }
  }
  if (frame_current) {
    PostMessageW(frame_current->wnd, hold ? WM_ENTERSIZEMOVE : WM_EXITSIZEMOVE, 0, 0);
  }
}


/* Window messages */

static void
receive_data(struct frame_tab * tab, COPYDATASTRUCT * data)
{
  if (tab && data->dwData == COPY_ORIGIN) {
    free(tab->origin);
    tab->origin_size = data->cbData;
    tab->origin = newn(char, data->cbData);
    memcpy(tab->origin, data->lpData, data->cbData);
  }
  else if (tab && data->dwData == COPY_HISTORY) {
    struct tab_history * history = data->lpData;
    tab->last_output = history->last_output;
    tab->muted       = history->muted;
    list_update();
  }
  else if (data->dwData == COPY_OPTIONS || data->dwData == COPY_SAVED_OPTIONS) {
    for (int i = 0; i < frame_tab_count; i++) {
      if (frame_tabs[i] != tab) {
        tell(frame_tabs[i], WM_COPYDATA, (WPARAM)top_wnd, (LPARAM)data);
      }
    }
    tab_remember_options(data->lpData, data->cbData);
    preset_changes(data->lpData, data->cbData, data->dwData == COPY_SAVED_OPTIONS);
    load_configured_theme();
    win_publish_background();
    list_reconfig();
    layout();
  }
}

static void
paint(void)
{
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(top_wnd, &ps);
  RECT r;
  GetClientRect(top_wnd, &r);
  r.left = list_width(r.right);
  r.right = r.left + line_width();
  SetDCBrushColor(dc, list_border_colour());
  FillRect(dc, &r, GetStockObject(DC_BRUSH));
  r = terminal_rect();  // visible only while there isn't a tab
  SetDCBrushColor(dc, cfg.bg_colour);
  FillRect(dc, &r, GetStockObject(DC_BRUSH));
  EndPaint(top_wnd, &ps);
}

/*
 * Tell all tabs whether the frame is in full screen, if that has changed.
 */
static void
announce_fullscreen(void)
{
  static bool announced = false;
  if (win_is_fullscreen != announced) {
    announced = win_is_fullscreen;
    for (int i = 0; i < frame_tab_count; i++) {
      PostMessageW(frame_tabs[i]->wnd, WMT_FULLSCREEN, announced, 0);
    }
  }
}

static void
resolution_changed(WPARAM wp, LPARAM lp)
{
  dpi = LOWORD(wp);
  list_set_dpi(dpi);
  for (int i = 0; i < frame_tab_count; i++) {
    if (frame_tabs[i] != frame_current) {
      PostMessageW(frame_tabs[i]->wnd, WMT_DPI, dpi, 0);
    }
  }
  // The current tab also moves the frame to where Windows suggests (lp).
  if (frame_current) {
    tell(frame_current, WM_DPICHANGED, wp, lp);
  }
  layout();
}

static LRESULT CALLBACK
frame_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
  switch (message) {
    when WMF_ADD:
      add_tab_window((HWND)wp, (int)lp);
      return win_is_fullscreen;
    when WMF_SHOW: {
      struct frame_tab * tab = tab_of((HWND)wp);
      if (tab) {
        tab_ready(tab, lp);
      }
      return 0;
    }
    when WMF_COMMAND: {
      // A tab that didn't respond may send these for keys from long ago.
      struct frame_tab * tab = tab_of((HWND)wp);
      if (tab == frame_current || lp == TAB_SELECT) {
        handle_command(tab, lp);
      }
      return 0;
    }
    when WMF_TITLE: {
      struct frame_tab * tab = tab_of((HWND)wp);
      if (tab) {
        update_title(tab);
        if (tab == frame_current) {
          show_title();
        }
        list_update();
      }
      return 0;
    }
    when WMF_OUTPUT: {
      struct frame_tab * tab = tab_of((HWND)wp);
      if (tab) {
        tab->last_output = GetTickCount64();
        tab->unread |= lp && tab != frame_current && !tab->muted;
        list_update();
      }
      return 0;
    }
    when WMF_MAXIMISE:
      win_maximise(lp);
      announce_fullscreen();
      return 0;
    when WMF_BACKDROP:
      win_update_backdrop(lp & 1, lp & 2);
      return 0;
    when WMF_TRANSPARENCY:
      cfg.transparency = lp;
      for (int i = 0; i < frame_tab_count; i++) {
        PostMessageW(frame_tabs[i]->wnd, WMT_TRANSPARENCY, lp, 0);
      }
      return 0;
    when WMF_SIDE_WIDTH: {
      RECT cr;
      GetClientRect(hwnd, &cr);
      return list_width(frame_current ? cr.right : 0) + line_width();
    }
    when WMF_EXITED:
      check_first_tab();
      if (wp) {
        tab_ended((HWND)wp);
      }
      else {
        exit_without_tabs();  // the first one may have ended before it joined
      }
      return 0;
    when WMF_CLOSE:
      end_all();
      return 0;
    when WMF_TABLESS:
      become_tabless();
      return 0;
    when WMF_LEFT: {
      struct frame_tab * tab = tab_of((HWND)wp);
      if (tab) {
        tab_left(tab, (HWND)lp);
      }
      return 0;
    }
    when WMF_FETCH: {
      struct frame_tab * tab = tab_of((HWND)wp);
      if (tab && frame_tab_count > 1) {
        frame_give_tab(tab, (HWND)lp, 0);
      }
      return 0;
    }
    when WMF_TELL_OPTIONS:
      tell_options((HWND)wp);
      return 0;
    when WM_PARENTNOTIFY:
      if (LOWORD(wp) == WM_DESTROY) {
        // later, because this can come while something waits for a tab
        PostMessageW(hwnd, WMF_EXITED, lp, 0);
      }
      return 0;
    when WM_COPYDATA:
      receive_data(tab_of((HWND)wp), (COPYDATASTRUCT *)lp);
      return true;

    when WM_ACTIVATE:
      active = LOWORD(wp) != WA_INACTIVE;
      if (active) {
        SetTimer(hwnd, TIMER_WATCH, WATCH_INTERVAL, null);
      }
      else {
        KillTimer(hwnd, TIMER_WATCH);
        cancel_highlight();
      }
      if (frame_current) {
        tell_activation();
      }
    when WM_SETFOCUS:
      // later, because Windows may be about to close a dialog of the tab
      PostMessageW(hwnd, WMF_FOCUS, 0, 0);
      return 0;
    when WMF_FOCUS:
      frame_focus_terminal();
      return 0;
    when WMF_PONG: {
      struct frame_tab * tab = tab_of((HWND)wp);
      if (tab && tab->hung) {
        tab_goes_on(tab);
      }
      return 0;
    }
    when WM_KEYDOWN or WM_KEYUP or WM_SYSKEYDOWN or WM_SYSKEYUP:
      // The frame only gets a key if the terminal doesn't have the focus yet,
      // or hangs.
      frame_focus_terminal();
      if (frame_current && !frame_current->hung) {
        PostMessageW(frame_current->wnd, message, wp, lp);
        return 0;
      }
      if (win_tab_key(message, wp, lp)) {
        return 0;
      }

    when WM_ENTERSIZEMOVE or WM_EXITSIZEMOVE:
      // A tab that is only slow must get these, too, or it would go on as if
      // the window was still being resized.
      if (frame_current) {
        SendNotifyMessageW(frame_current->wnd, message, 0, 0);
      }
    when WM_SIZING:
      // The size of the frame follows from that of the terminal.
      if (frame_current) {
        tell(frame_current, message, wp, lp);
        return true;
      }
    when WM_GETMINMAXINFO:
      ((MINMAXINFO *)lp)->ptMinTrackSize.x = scale(MIN_LIST_WIDTH + 2 * MIN_TERMINAL_WIDTH);
    when WM_SIZE:
      if (wp == SIZE_RESTORED && win_is_fullscreen) {
        win_leave_fullscreen();
        announce_fullscreen();
      }
      layout();
      list_update();
      return 0;
    when WM_DPICHANGED:
      if (per_monitor_dpi_aware && cfg.handle_dpichanged) {
        resolution_changed(wp, lp);
        return 0;
      }

    when WM_PAINT:
      paint();
      return 0;
    when WM_ERASEBKGND:
      return 1;
    when WM_CTLCOLORSTATIC:
      return (LRESULT)list_note_colours((HDC)wp);
    when WM_SETCURSOR:
      // Everything of the client area that belongs to the frame is the grip.
      if ((HWND)wp == hwnd && LOWORD(lp) == HTCLIENT) {
        SetCursor(LoadCursor(null, IDC_SIZEWE));
        return true;
      }
    when WM_LBUTTONDOWN:
      hold_grip(true, GET_X_LPARAM(lp));
      return 0;
    when WM_MOUSEMOVE:
      if (dragging_grip) {
        drag_grip(GET_X_LPARAM(lp));
      }
      return 0;
    when WM_LBUTTONUP or WM_CAPTURECHANGED:
      hold_grip(false, 0);
      return 0;

    when WM_NCLBUTTONDOWN or WM_NCRBUTTONDOWN:
      // A click on the title bar with Ctrl opens a menu of the terminal.
      if (wp == HTCAPTION && GetKeyState(VK_CONTROL) < 0 && frame_current) {
        PostMessageW(frame_current->wnd, message, wp, lp);
        return 0;
      }

    when WM_CLOSE:
      close_all();
      return 0;
    when WM_TIMER:
      if (wp == TIMER_CLOSING) {
        closing_failed();
      }
      else if (wp == TIMER_FETCH) {
        KillTimer(hwnd, TIMER_FETCH);
        if (!frame_tab_count && !new_tab_count) {
          exit(0);  // the tab has ended, or stays where it is
        }
      }
      else {
        watch_tabs();
      }
      return 0;
    when WM_INITMENU:
      win_update_menus(true);
      return 0;
    when WM_UNINITMENUPOPUP:
      if (HIWORD(lp) & MF_SYSMENU) {
        PostMessageW(hwnd, WMF_MENU_CLOSED, 0, 0);
      }
    when WMF_MENU_CLOSED:
      // If the menu was closed with Esc, Windows would swallow the next key.
      EndMenu();
      return 0;
    when WM_COMMAND or WM_SYSCOMMAND:
      if ((wp & ~0xF) < 0xF000) {  // mintty's items in the system menu
        if (frame_current) {
          PostMessageW(frame_current->wnd, message, wp, lp);
        }
        return 0;
      }
    when WM_SETTINGCHANGE or WM_SYSCOLORCHANGE or WM_FONTCHANGE:
      for (int i = 0; i < frame_tab_count; i++) {
        PostMessageW(frame_tabs[i]->wnd, WMT_SYSTEM, message, 0);
      }
      if (message == WM_SETTINGCHANGE) {
        win_dark_mode(hwnd);
        list_reconfig();
      }
  }
  return DefWindowProcW(hwnd, message, wp, lp);
}


/* Life of the process */

static void
told_to_end(int unused(sig))
{
  PostMessageW(top_wnd, WMF_CLOSE, 0, 0);
}

static void
child_ended(int unused(sig))
{
  PostMessageW(top_wnd, WMF_EXITED, 0, 0);
}

/*
 * Run the process that owns the window.
 *
 *   window_class: name for the frame's window class
 *   large_icon, small_icon: for the frame
 *   app_id: see configure_taskbar
 *   returns the exit status of mintty
 */
int
frame_main(wstring window_class, HICON large_icon, HICON small_icon, wchar * app_id)
{
  class_atom = RegisterClassExW(&(WNDCLASSEXW){
    .cbSize        = sizeof(WNDCLASSEXW),
    .lpfnWndProc   = frame_proc,
    .hInstance     = inst,
    .hIcon         = large_icon,
    .hIconSm       = small_icon,
    .hCursor       = LoadCursor(null, IDC_ARROW),
    .lpszClassName = window_class,
  });
  // The first tab, or fetch_tab, gives it a size and a position.
  wnd = top_wnd = CreateWindowExW(0, window_class, W(APPNAME),
                                  WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                  CW_USEDEFAULT, 0, 0, 0,
                                  null, null, inst, null);
  win_note_opening();
  win_publish_background();
  dpi = win_get_dpi(tab_to_fetch ?: top_wnd);  // which it will be near
  list_create(top_wnd);
  note_wnd = CreateWindowExW(0, W("STATIC"),
                             //__ Shown instead of the terminal of a tab whose mintty hangs
                             _W("This tab does not respond."),
                             WS_CHILD | WS_CLIPSIBLINGS | SS_CENTER | SS_CENTERIMAGE | SS_NOPREFIX,
                             0, 0, 0, 0, top_wnd, null, inst, null);
  list_set_dpi(dpi);
  win_dark_mode(top_wnd);
  win_init_menus(true);
  configure_taskbar(app_id);

  signal(SIGHUP, SIG_IGN);
  signal(SIGINT, told_to_end);
  signal(SIGTERM, told_to_end);
  signal(SIGQUIT, told_to_end);
  catch_sigchld(child_ended);
  signal(SIGPIPE, SIG_IGN);  // else frame_announce would end this process if
                             // the first tab has ended already
  if (tab_to_fetch) {
    fetch_tab(tab_to_fetch);
  }
  else {
    frame_announce(top_wnd);
    child_ended(0);  // it may have ended before there was a signal handler
  }

  // Wait with select instead of GetMessage, because Cygwin can't deliver any
  // signals to the process, not even SIGKILL, while it is in GetMessage.
  int fd = open("/dev/windows", O_RDONLY);
  for (;;) {
    MSG msg;
    while (PeekMessageW(&msg, null, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) {
        return msg.wParam;
      }
      DispatchMessageW(&msg);
    }
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(fd, &fds);
    select(fd + 1, &fds, 0, 0, 0);
  }
}
