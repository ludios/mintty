// frametab.c (part of mintty)
// Licensed under the terms of the GNU General Public License v3 or later.

/*
 * How a terminal behaves as a tab of a frame. See frame.h for the overview.
 */

#include "frame.h"
#include "charset.h"
#include "child.h"

#include <argz.h>
#include <fcntl.h>

// Tell the frame about output at most once in this time, in ms.
#define OUTPUT_INTERVAL  250

// For how long the output of a program doesn't count after something that lets
// it draw again what it shows, in ms.
#define REDRAW_TIME  500

// How long to wait for another frame to say that this tab can move there, in ms.
#define FRAME_TIMEOUT  500

// About how long Windows takes until a new window is completely visible, in ms.
#define OPENING_TIME  300

// The environment variable that tells a new process which frame to join, and
// where in the list: two numbers, for example "263458 3".
#define FRAME_VARIABLE  "MINTTY_FRAME"

// The environment variable that tells a new process to open a frame for an
// existing terminal: the terminal's window, as a number.
#define FETCH_VARIABLE  "MINTTY_FRAME_FETCH"

// The environment variable with the options that differ in this window from
// what a new process finds out itself, each written as name=value. Those that
// the user has applied, but not saved, have a mark in front.
#define OPTIONS_VARIABLE   "MINTTY_FRAME_OPTIONS"
#define OPTIONS_SEPARATOR  '\x1E'
#define UNSAVED_MARK       '*'

bool in_frame = false;
bool tab_is_new = false;
pid_t first_tab_pid = 0;
HWND tab_to_fetch = null;

static bool was_shown = false;   // whether this tab was the current one already
static int position = TAB_BELOW;  // where in the list to open
static int announce_pipe = -1;  // where the first tab learns the frame's window,
                                // or where the frame announces it
static uint64_t output_told = 0;   // when the frame was told last about output
static bool output_waits = false;   // whether there is more to tell later
static bool output_unseen = false;  // whether some of that came while hidden
static uint64_t redraw_until = 0;   // when output counts again

// Which options the user has changed since the frame was opened (see
// COPY_OPTIONS; the frame's process knows them, too), and those of them that
// this tab doesn't use yet.
static char * window_options = null;
static size_t window_options_size = 0;
static char * new_options = null;
static size_t new_options_size = 0;
static bool new_options_saved;

// What another frame told with COPY_WINDOW_OPTIONS, or null.
static char * told_options = null;


/* Coming together */

/*
 * Split this process in two: the one that owns the frame, and the first tab.
 *
 *   returns true in the process of the frame, and false in that of the tab;
 *   also false if it failed, in which case the terminal gets its own window
 */
bool
fork_frame(void)
{
  int fds[2];
  if (pipe2(fds, O_CLOEXEC) < 0) {
    return false;
  }
  pid_t pid = fork();
  if (pid <= 0) {
    close(fds[1]);
    announce_pipe = fds[0];
    return false;
  }
  close(fds[0]);
  announce_pipe = fds[1];
  first_tab_pid = pid;
  return true;
}

/*
 * Tell the first tab which window to join.
 */
void
frame_announce(HWND frame)
{
  write(announce_pipe, &frame, sizeof frame);
  close(announce_pipe);
}

/*
 * Find the frame that this process shall be a tab of, if any, and keep it
 * in top_wnd. Without a frame, the terminal gets a window of its own, unless
 * this process is only for the frame of an existing tab (see tab_to_fetch).
 *
 *   returns whether there is such a frame
 */
bool
tab_find_frame(void)
{
  char * fetch = getenv(FETCH_VARIABLE);
  if (fetch) {
    tab_to_fetch = (HWND)strtoul(fetch, null, 10);
    unsetenv(FETCH_VARIABLE);
  }
  char * variable = getenv(FRAME_VARIABLE);
  if (variable) {
    ulong handle;
    if (sscanf(variable, "%lu %d", &handle, &position) == 2 && IsWindow((HWND)handle)) {
      top_wnd = (HWND)handle;
      in_frame = tab_is_new = true;
    }
    unsetenv(FRAME_VARIABLE);
  }
  else if (announce_pipe >= 0) {
    HWND frame;
    if (read(announce_pipe, &frame, sizeof frame) == sizeof frame) {
      top_wnd = frame;
      in_frame = true;
    }
    close(announce_pipe);
  }
  return in_frame;
}

/*
 * Write the options that the user has changed, for a tab that is new here.
 *
 *   text, size: options to begin with, as in argz_add, or null and 0; this
 *     function changes them into the result
 *   returns the text, in the form of OPTIONS_VARIABLE, to be freed; null if
 *     there are no options
 */
static char *
write_options(char * text, size_t size)
{
  void add(char * line)
  {
    argz_add(&text, &size, line);
    free(line);
  }

  char * line = null;
  while ((line = argz_next(window_options, window_options_size, line))) {
    add(option_is_unsaved(line) ? asform("%c%s", UNSAVED_MARK, line) : strdup(line));
  }
  if (cfg.transparency != file_cfg.transparency) {  // which was set with keys
    add(asform("Transparency=%d", cfg.transparency));
  }
  if (text) {
    argz_stringify(text, size, OPTIONS_SEPARATOR);
  }
  return text;
}

/*
 * Use the options of a window that this terminal is new in, and pass them on
 * to tabs that will be opened from here.
 *
 *   text: these options, in the form of OPTIONS_VARIABLE
 */
static void
use_window_options(string text)
{
  free(window_options);
  window_options = null;
  window_options_size = 0;

  char * marked = null;
  size_t size = 0;
  argz_create_sep(text, OPTIONS_SEPARATOR, &marked, &size);
  char * line = null;
  while ((line = argz_next(marked, size, line))) {
    argz_add(&window_options, &window_options_size, line + (*line == UNSAVED_MARK));
  }
  if (wnd) {
    apply_changes(window_options, window_options_size, true);
  }
  else {
    preset_changes(window_options, window_options_size, true);
  }
  while ((line = argz_next(marked, size, line))) {
    if (*line == UNSAVED_MARK) {
      note_unsaved_option(line + 1);
    }
  }
  free(marked);
}

/*
 * Set the environment so that a new process becomes a tab of the same frame,
 * or a new frame for this tab, with the same options.
 *
 *   at: the position of the new tab in the list, TAB_BELOW or TAB_FETCHED
 */
void
tab_set_environment(int at)
{
  if (at == TAB_FETCHED) {
    setenv(FETCH_VARIABLE, asform("%lu", (ulong)wnd), true);
  }
  else {
    setenv(FRAME_VARIABLE, asform("%lu %d", (ulong)top_wnd, at), true);
  }

  char * text = write_options(null, 0);
  if (text) {
    setenv(OPTIONS_VARIABLE, text, true);
  }
}

/*
 * Take over the options from the environment, if this is a new tab.
 */
void
tab_load_options(void)
{
  char * text = getenv(OPTIONS_VARIABLE);
  if (text) {
    use_window_options(text);
    unsetenv(OPTIONS_VARIABLE);
  }
}

/*
 * Give this window the background colour that BackgroundColours has for it, if
 * any, and pass it on to tabs that will be opened from here. But a frame that
 * replaces a window without a list keeps the colour of that one.
 */
void
tab_choose_background(void)
{
  if (tab_to_fetch && GetAncestor(tab_to_fetch, GA_ROOT) == tab_to_fetch) {
    return;
  }
  char * line = win_choose_background();
  if (!line) {
    return;
  }
  tab_remember_options(line, strlen(line) + 1);
  free(line);
  char * text = write_options(null, 0);
  use_window_options(text);
  free(text);
}

/*
 * Tell the frame how to open a tab like this again.
 *
 *   dir: the directory to open it in, or null if unknown; then this does nothing
 */
static void
tell_origin(string dir)
{
  if (!dir) {
    return;
  }
  char * origin = null;
  size_t size = 0;
  argz_add(&origin, &size, dir);
  for (int i = 0; i < main_argc; i++) {
    argz_add(&origin, &size, main_argv[i]);
  }
  SendMessageW(top_wnd, WM_COPYDATA, (WPARAM)wnd,
               (LPARAM)&(COPYDATASTRUCT){COPY_ORIGIN, size, origin});
  free(origin);
}

/*
 * Join the frame, which gives this tab's window its size.
 */
void
tab_add(void)
{
  win_is_fullscreen = SendMessageW(top_wnd, WMF_ADD, (WPARAM)wnd, position);
}

/*
 * Appear in the list, and become the current tab.
 *
 *   show_cmd: how to show the frame, if it is a new one
 */
void
tab_show(int show_cmd)
{
  was_shown = true;
  SendMessageW(top_wnd, WMF_SHOW, (WPARAM)wnd, show_cmd);
  // The program starts in the same directory, and may have ended already.
  char * dir = getcwd(null, 0);
  tell_origin(dir);
  free(dir);
}


/* Telling the frame */

/*
 * Return whether the terminal is visible, unless its frame is minimized.
 */
bool
tab_is_shown(void)
{
  return !in_frame || GetWindowLong(wnd, GWL_STYLE) & WS_VISIBLE;
}

/*
 * Return whether a change of the terminal's size may change the frame's size.
 * That is up to the current tab. But a new frame gets its size from its first
 * tab, before it is shown.
 */
bool
tab_may_resize_frame(void)
{
  return tab_is_shown() || (!tab_is_new && !was_shown);
}

/*
 * Ask the frame for something. In the frame's process, this is for the
 * current tab. In a window without a list of tabs, it does nothing.
 *
 * This waits for the frame, but not for a tab that it opens or closes.
 */
void
tab_command(enum tab_command command)
{
  if (in_frame || frame_current) {
    SendMessageW(top_wnd, WMF_COMMAND, (WPARAM)(in_frame ? wnd : frame_current->wnd), command);
  }
}

static void
tell_output(void)
{
  PostMessageW(top_wnd, WMF_OUTPUT, (WPARAM)wnd, output_unseen);
  output_told = GetTickCount64();
  output_waits = output_unseen = false;
}

/*
 * Note that programs may draw again what they show, which isn't new output.
 */
void
tab_expect_redraw(void)
{
  redraw_until = GetTickCount64() + REDRAW_TIME;
}

/*
 * Note that a program has written something, and tell the frame about it,
 * now or soon.
 */
void
tab_note_output(void)
{
  uint64_t now = GetTickCount64();
  if (!in_frame || now < redraw_until) {
    return;
  }
  output_unseen |= !tab_is_shown();
  if (output_waits) {
    return;
  }
  uint64_t ago = now - output_told;
  if (ago >= OUTPUT_INTERVAL) {
    tell_output();
  }
  else {
    output_waits = true;
    win_set_timer(tell_output, OUTPUT_INTERVAL - ago);
  }
}

/*
 * Remember changed options for tabs that will be new in this window.
 *
 *   changes, size: the options (see COPY_OPTIONS)
 */
void
tab_remember_options(string changes, size_t size)
{
  argz_append(&window_options, &window_options_size, changes, size);
}

/*
 * Let all tabs of the frame use the options that were changed here.
 *
 *   changes, size: the options (see COPY_OPTIONS)
 *   saved: whether they are in the config file, too
 */
void
tab_share_options(string changes, size_t size, bool saved)
{
  tab_remember_options(changes, size);
  if (in_frame) {
    SendMessageW(top_wnd, WM_COPYDATA, (WPARAM)wnd,
                 (LPARAM)&(COPYDATASTRUCT){saved ? COPY_SAVED_OPTIONS : COPY_OPTIONS,
                                           size, (void *)changes});
  }
}

/*
 * Let all tabs of the frame have this tab's transparency.
 */
void
tab_share_transparency(void)
{
  if (in_frame) {
    PostMessageW(top_wnd, WMF_TRANSPARENCY, (WPARAM)wnd, cfg.transparency);
  }
}

/*
 * Tell the frame how to open a tab like this again. If the program has ended
 * already, what the frame knows from before remains.
 */
void
tab_tell_origin(void)
{
  char * dir = in_frame ? foreground_cwd() : null;
  tell_origin(dir);
  free(dir);
}

/*
 * Open another tab for the frame.
 *
 *   data: its position and origin (see COPY_REOPEN)
 *   size: the length of the data
 */
static void
reopen(char * data, size_t size)
{
  int argc = argz_count(data, size);
  if (argc < 3) {
    return;
  }
  char * args[argc + 1];
  argz_extract(data, size, args);  // which also adds a null
  child_fork_tab(argc - 2, args + 2, args[1], atoi(args[0]));
}


/* Moving to another window */

/*
 * Return whether this tab can leave its frame now. If so, it must close the
 * Options dialog, which belongs to that window.
 */
static bool
can_leave(void)
{
  // The dialog can't be closed while a dialog that it has opened, such as the
  // one for a colour, is open.
  return !config_wnd || IsWindowEnabled(config_wnd);
}

/*
 * In the frame's process, return which options a tab gets that comes from
 * another frame: what makes up the look of this window, and what the user has
 * changed here.
 *
 *   returns them in the form of OPTIONS_VARIABLE, to be freed
 */
char *
frame_options(void)
{
  static const string look[] = {
    "ForegroundColour", "BackgroundColour", "CursorColour",
    "ThemeFile", "ThemeDark", "ColourScheme", "Background",
    "Transparency", "OpaqueWhenFocused",
  };
  char * options = null;
  size_t size = 0;
  for (uint i = 0; i < lengthof(look); i++) {
    char * line = configured_option(look[i]);
    argz_add(&options, &size, line);
    free(line);
  }
  return write_options(options, size);
}

/*
 * Leave the frame, if any, for another one, and become the current tab there.
 * The previous frame, if any, has hidden this tab already. If the other one
 * doesn't take it, because it was closed just now, for example, it stays here.
 *
 *   frame: the other frame
 *   at: position in the list there
 */
static void
move_to_frame(HWND frame, int at)
{
  free(told_options);
  told_options = null;
  if (can_leave()) {
    SendMessageTimeoutW(frame, WMF_TELL_OPTIONS, (WPARAM)wnd, 0,
                        SMTO_ABORTIFHUNG, FRAME_TIMEOUT, null);
  }
  HWND old_frame = in_frame ? top_wnd : null;
  bool maximized = IsZoomed(top_wnd);
  HWND tab_wnd = wnd;  // which changes if the other frame's process ends now
  if (!told_options || !win_enter_frame(frame)) {
    if (in_frame) {
      tab_command(TAB_SELECT);
    }
    else {
      PostMessageW(frame, WM_CLOSE, 0, 0);  // it is new, and has no tabs
    }
    return;
  }

  if (config_wnd) {
    DestroyWindow(config_wnd);  // it shows, and would apply, the old options
  }
  colour old_background = win_end_fade();
  use_window_options(told_options);
  win_fade_background(old_background, IsWindowVisible(frame) ? 0 : OPENING_TIME);
  win_change_dpi(win_get_dpi(frame));

  position = at;
  tab_add();  // the window gets its size there
  win_adapt_term_size(false, false);  // to another font
  SendMessageW(frame, WMF_SHOW, (WPARAM)tab_wnd,
               maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
  UpdateWindow(wnd);
  was_shown = true;
  if (old_frame) {
    PostMessageW(old_frame, WMF_LEFT, (WPARAM)tab_wnd, (LPARAM)frame);
  }
  else {
    // tab_proc must know the title, in case that the frame's process dies.
    wchar title[GetWindowTextLengthW(wnd) + 1];
    GetWindowTextW(wnd, title, lengthof(title));
    SetWindowTextW(wnd, title);
    tab_tell_origin();
  }
}

/*
 * Give this window a list of tabs, unless it has one: another process opens a
 * frame, to which the terminal then moves.
 */
void
tab_become_tabbed(void)
{
  // While the key for this is held, don't start one process after the other.
  static ULONGLONG previous = 0;
  ULONGLONG now = GetTickCount64();
  bool repeated = now - previous < 1000;
  previous = now;
  if (in_frame || repeated || !can_leave()) {
    return;
  }

  if (IsIconic(top_wnd)) {
    ShowWindow(top_wnd, SW_RESTORE);  // the frame takes its place on the screen
  }
  child_fork_tab(main_argc, main_argv, null, TAB_FETCHED);
}

/*
 * Leave the frame for a window of its own, without a list. The terminal keeps
 * its size, unless the frame is maximized.
 *
 *   side: the width of everything beside the terminal in the frame
 *   activate: whether to make that the active window
 */
static void
leave_frame(int side, bool activate)
{
  if (!can_leave()) {
    return;
  }
  if (config_wnd) {
    DestroyWindow(config_wnd);
  }
  HWND frame = top_wnd;
  colour old_background = win_end_fade();
  tab_choose_background();
  win_fade_background(old_background, OPENING_TIME);

  win_leave_frame();
  win_place_near(frame, side, true);
  win_adapt_term_size(false, false);
  win_show_without_frame(activate);
  PostMessageW(frame, WMF_LEFT, (WPARAM)wnd, 0);
}

/*
 * Make the helper window the owner of this tab's IME window, which Windows has
 * made for input methods. Windows makes the frame its owner whenever the
 * terminal or its search bar gets the focus. If this tab hung then, the frame
 * would hang as well when it opens or closes a dialog or a tooltip, even if
 * another tab is shown.
 *
 * This separates the tab from the keyboard input of the frame, which then gives
 * the focus to the terminal. So it can't be done while the search bar has the
 * focus; see tell() in frame.c for that case.
 */
static void
keep_ime_window(void)
{
  HWND ime = ImmGetDefaultIMEWnd(wnd);
  SetWindowLongPtrW(ime, GWLP_HWNDPARENT, (LONG_PTR)win_helper_window());
  // Otherwise, a frame that is always on top would cover the composed text.
  SetWindowPos(ime, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}


/* Messages from the frame */

/*
 * Handle a message to the terminal's window that has to do with the frame, or
 * with moving to one.
 *
 *   result: where to store what the window procedure shall return
 *   returns whether the message is handled completely
 */
bool
tab_proc(UINT message, WPARAM wp, LPARAM lp, LRESULT * result)
{
  static wchar * title = null;  // Windows forgets it before WM_NCDESTROY
  // WMT_OPTIONS can still come from the time in a frame.
  if (!in_frame && message != WMT_MOVE && message != WMT_OPTIONS
      && !(message == WM_COPYDATA && ((COPYDATASTRUCT *)lp)->dwData == COPY_WINDOW_OPTIONS))
  {
    return false;
  }
  *result = 0;
  switch (message) {
    when WM_SIZE:
      // The size at creation doesn't matter, and the terminal can't draw yet.
      // Nor does the one that a top-level window has while it enters a frame:
      // with the title bar and the borders gone, the terminal would grow.
      return !wnd || wnd == top_wnd;
    when WM_NCDESTROY:
      // exit_mintty clears in_frame first, so the frame's process has ended,
      // and Windows destroys this window with the frame.
      win_replace_window(title ?: W(""));
      return true;
    when WM_SETTEXT:
      delete(title);
      title = wcsdup((wstring)lp);
      *result = DefWindowProcW(wnd, message, wp, lp);
      PostMessageW(top_wnd, WMF_TITLE, (WPARAM)wnd, 0);
      return true;
    when WM_ACTIVATE:
      if (tab_is_shown()) {
        taskbar_restore_progress();
      }
      else if (term.report_focus) {
        tab_expect_redraw();
      }
    when WM_SETFOCUS:
      keep_ime_window();
    when WMT_PLACE:
      SetWindowPos(wnd, wp & TAB_VISIBLE ? HWND_TOP : null,
                   LOWORD(wp), 0, LOWORD(lp), HIWORD(lp),
                   SWP_NOACTIVATE | (wp & TAB_VISIBLE ? SWP_SHOWWINDOW : SWP_NOZORDER));
      return true;
    when WMT_HIDE:
      ShowWindow(wnd, SW_HIDE);
      keep_ime_window();  // again, because the search bar may have had the focus
      return true;
    when WMT_FOCUS:
      SetFocus(wnd);
      return true;
    when WMT_FULLSCREEN:
      win_is_fullscreen = wp;
      return true;
    when WMT_DPI:
      win_change_dpi(wp);
      return true;
    when WMT_CLOSE:
      child_kill(false);
      return true;
    when WMT_PING:
      PostMessageW(top_wnd, WMF_PONG, (WPARAM)wnd, 0);
      return true;
    when WMT_TELL_ORIGIN:
      tab_tell_origin();
      return true;
    when WMT_TRANSPARENCY:
      cfg.transparency = wp;
      return true;
    when WMT_SYSTEM:
      SendMessageW(wnd, wp, 0, 0);
      if (wp == WM_FONTCHANGE && !tab_is_shown()) {
        win_adapt_term_size(false, false);  // the zoom of the font is reset
      }
      return true;
    when WMT_OPTIONS:
      apply_changes(new_options, new_options_size, new_options_saved);
      free(new_options);
      new_options = null;
      new_options_size = 0;
      if (!tab_is_shown()) {
        win_adapt_term_size(false, false);  // to another font
      }
      return true;
    when WMT_REOPEN:
      reopen((char *)lp, wp);
      free((char *)lp);
      return true;
    when WMT_MOVE:
      move_to_frame((HWND)wp, lp);
      return true;
    when WMT_MOVE_OUT:
      child_fork_tab(main_argc, main_argv, null, TAB_FETCHED);
      return true;
    when WMT_LEAVE:
      leave_frame(wp, lp);
      return true;
    when WM_COPYDATA: {
      COPYDATASTRUCT * data = (COPYDATASTRUCT *)lp;
      // Do it later, so that the frame and the other tabs needn't wait.
      if (data->dwData == COPY_REOPEN) {
        char * copy = newn(char, data->cbData);
        memcpy(copy, data->lpData, data->cbData);
        PostMessageW(wnd, WMT_REOPEN, data->cbData, (LPARAM)copy);
      }
      else if (data->dwData == COPY_WINDOW_OPTIONS) {
        free(told_options);
        told_options = strdup(data->lpData);
      }
      else {
        tab_remember_options(data->lpData, data->cbData);
        argz_append(&new_options, &new_options_size, data->lpData, data->cbData);
        new_options_saved = data->dwData == COPY_SAVED_OPTIONS;
        PostMessageW(wnd, WMT_OPTIONS, 0, 0);
      }
      *result = true;
      return true;
    }
  }
  return false;
}
