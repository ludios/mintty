#ifndef FRAME_H
#define FRAME_H

/*
  Windows with a vertical list of tabs (setting Tabs).

  Several mintty processes work together in such a window:
  - The frame process owns the top-level window ("the frame"), which has the
    list of tabs on its left side. This process doesn't have a terminal.
  - Each tab is a mintty process with a terminal. Its window is a child of
    the frame, and is visible only while it is the current tab.
  So if the mintty of a tab crashes or hangs, the other tabs go on.

  Usually, a frame and its tabs share their keyboard input, because Windows
  makes the threads of a window and its child windows do that. A tab that
  hangs is separated from that until it goes on (see frame_tab.hung).

  A tab can move to another frame. The list that it is dragged from finds the
  list below the mouse pointer (see LIST_DRAG_OVER). Then the frame that has
  the tab sends it WMT_MOVE, and the tab does the rest (see move_to_frame).
  To move to a new window, the tab starts a process that opens a frame, and that
  frame then fetches the tab (see fetch_tab).

  The user can also do without the list: then each tab makes its window a
  top-level one (see become_tabless), and the frame's process ends. The other
  way round, a window without a list starts a process that opens a frame around
  it (see fetch_tab).

  In all of these processes, top_wnd is the frame. In a tab, wnd is the
  tab's own window; in the frame process, wnd is the frame, too.
*/

#include "winpriv.h"

// Messages between the frame and its tabs. (WM_APP itself is used already.)
enum {
  // To the frame. WPARAM is the tab's window.
  WMF_ADD = WM_APP + 0x100,
    // sent: join the frame, without being shown yet;
    // LPARAM: position in the list, or TAB_BELOW;
    // returns whether the frame is in full screen
  WMF_SHOW,        // sent: ready to be shown; LPARAM: how to show a new frame
  WMF_COMMAND,     // LPARAM: one of enum tab_command
  WMF_TITLE,       // posted: the title has changed
  WMF_OUTPUT,      // posted: a program has written something;
                   // LPARAM: whether that was while the tab was hidden
  WMF_MAXIMISE,    // sent: LPARAM: argument for win_maximise
  WMF_BACKDROP,    // sent: LPARAM: arguments for win_update_backdrop, as bits
  WMF_TRANSPARENCY,// posted: LPARAM: new transparency for all tabs
  WMF_SIDE_WIDTH,  // sent: returns the width of everything beside the terminal
  WMF_TELL_OPTIONS,// sent by a tab of another frame: if it can move to this one
                   // now, tell it the options of this window, with
                   // COPY_WINDOW_OPTIONS
  WMF_LEFT,        // posted: the tab has moved to another window;
                   // LPARAM: that frame, or null for a window of its own
  WMF_FETCH,       // posted by a new frame to the one that has the tab: give it
                   // that tab; LPARAM: the new frame
  WMF_PONG,        // posted: the answer to WMT_PING
  WMF_EXITED,      // posted by the frame to itself: the tab's window or process
                   // has ended
  WMF_CLOSE,       // likewise: end all tabs without asking
  WMF_TABLESS,     // likewise: let each tab have a window of its own
  WMF_FOCUS,       // likewise: give the keyboard to the current tab
  WMF_MENU_CLOSED, // likewise: the system menu isn't shown anymore

  // To a tab.
  WMT_PLACE,       // sent: take a place within the frame:
                   // WPARAM: its left side, and TAB_VISIBLE if it shall appear;
                   // LPARAM: its width and height
  WMT_HIDE,        // sent, without waiting: disappear; so this can't overtake a
                   // WMT_PLACE, nor the other way round
  WMT_FOCUS,       // sent: take the keyboard
  WMT_FULLSCREEN,  // posted: WPARAM: whether the frame is in full screen
  WMT_DPI,         // posted to hidden tabs: WPARAM: the new resolution
  WMT_PING,        // posted to a tab that hangs: answer with WMF_PONG as soon as
                   // this tab takes posted messages, and thus input, again
  WMT_CLOSE,       // posted: end without asking
  WMT_TELL_ORIGIN, // sent: tell how to open such a tab again, with COPY_ORIGIN
  WMT_TRANSPARENCY,// posted: WPARAM: new transparency
  WMT_SYSTEM,      // posted: handle a message that Windows only sends to
                   // top-level windows; WPARAM: its number
  WMT_OPTIONS,     // posted by a tab to itself: apply the options it got
  WMT_REOPEN,      // likewise: open another tab; LPARAM: a copy of the data of
                   // COPY_REOPEN, to be freed; WPARAM: its length
  WMT_MOVE,        // posted, also to a window without a list: move to another
                   // frame; WPARAM: that frame; LPARAM: position in the list
  WMT_MOVE_OUT,    // posted: open a new frame, which then fetches this tab
  WMT_LEAVE,       // sent: go on in a window of its own, without a list;
                   // WPARAM: the width of everything beside the terminal here;
                   // LPARAM: whether to make that the active window
};

#define TAB_VISIBLE  0x10000

// What WM_COPYDATA carries (dwData). Unless noted otherwise, it is strings that
// end in a null byte, one after the other (see argz_add).
enum {
  COPY_ORIGIN = 0x6D746164,
    // from a tab to the frame, how to open such a tab again:
    // its working directory, and each argument of its command line
  COPY_REOPEN,
    // from the frame to a tab: open another tab;
    // its position in the list, as a decimal number, and its origin
  COPY_OPTIONS,
    // from a tab to the frame, and from there to all other tabs:
    // options that the user has changed, each as name=value
  COPY_SAVED_OPTIONS,
    // likewise, if they are also in the config file now
  COPY_WINDOW_OPTIONS,
    // from a frame to a tab that is about to come from another one:
    // the options of the window, as in the environment of a new tab
  COPY_HISTORY,
    // from the frame that a tab has left to the one where it is now:
    // a struct tab_history
};

// What a frame knows about a tab, besides its origin (see struct frame_tab).
struct tab_history {
  uint64_t last_output;
  bool muted;
};

// What a tab can ask the frame to do.
enum tab_command {
  TAB_SELECT,         // show the tab that asks
  TAB_NEXT,           // show the tab below the current one, or the first one
  TAB_PREV,           // show the tab above the current one, or the last one
  TAB_RECENT_NEXT,    // highlight the tab used before the highlighted one
  TAB_RECENT_PREV,    // highlight the tab used after the highlighted one
  TAB_RECENT_DONE,    // show the highlighted tab
  TAB_MOVE_UP,
  TAB_MOVE_DOWN,
  TAB_MOVE_TOP,
  TAB_MOVE_BOTTOM,
  TAB_MOVE_WINDOW,    // move the tab to a new window
  TAB_MUTE,           // don't show new output of the current tab, or do so again
  TAB_REOPEN,         // open the last closed tab again
  TAB_BECOME_TABLESS, // give each tab a window of its own, without a list
  TAB_CLOSE,
};


/* The tab's side (frametab.c) */

extern bool in_frame;  // whether this process is a tab

extern bool tab_is_new;  // whether this tab joins a frame that has tabs already

extern pid_t first_tab_pid;  // in the frame's process: that of its first tab

extern HWND tab_to_fetch;  // in the process of a new frame: the terminal of
                           // another window that it is opened for, or null

// Where a new tab can go in the list, other than at a position (from 0).
enum {
  TAB_BELOW = -1,      // below the current one
  TAB_NOWHERE = -2,    // into a window of its own
  TAB_FETCHED = -3,    // not a new tab, but a window that this one moves to
};

extern bool fork_frame(void);
extern void frame_announce(HWND frame);
extern char * frame_options(void);
extern bool tab_find_frame(void);
extern bool tab_is_shown(void);
extern bool tab_may_resize_frame(void);
extern void tab_set_environment(int at);
extern void tab_load_options(void);
extern void tab_choose_background(void);
extern void tab_remember_options(string changes, size_t size);
extern void tab_become_tabbed(void);
extern void tab_share_options(string changes, size_t size, bool saved);
extern void tab_share_transparency(void);
extern void tab_add(void);
extern void tab_show(int show_cmd);
extern void tab_command(enum tab_command command);
extern void tab_expect_redraw(void);
extern void tab_note_output(void);
extern void tab_tell_origin(void);
extern bool tab_proc(UINT message, WPARAM wp, LPARAM lp, LRESULT * result);


/* The frame's side (frame.c) */

struct frame_tab {
  HWND wnd;              // its window, a child of the frame
  HANDLE process;        // the process that owns the window
  HANDLE wait;           // the registered wait for the end of that process
  wchar * title;         // what the list shows
  char * origin;         // how to open such a tab again (see COPY_ORIGIN), or
  size_t origin_size;    // null; it starts with the working directory
  ulong last_used;       // when it was last left or shown, as a running number
  uint64_t last_output;  // when a program last wrote something, in ms
  int position;          // where it wants to be in the list, or TAB_BELOW;
                         // only used until it is there
  bool unread;           // whether there is output that hasn't been shown
  bool muted;            // whether to ignore new output
  bool hung;             // whether it didn't respond, and hasn't answered WMT_PING yet
};

extern struct frame_tab * * frame_tabs;    // in the order of the list
extern int frame_tab_count;
extern struct frame_tab * frame_current;   // the tab that is shown, or null
extern struct frame_tab * frame_candidate; // highlighted with Ctrl+Tab, or null

extern int frame_main(wstring window_class, HICON large_icon, HICON small_icon, wchar * app_id);
extern void frame_show_tab(struct frame_tab * tab);
extern void frame_move_tab(struct frame_tab * tab, int position);
extern void frame_close_tab(struct frame_tab * tab);
extern void frame_prepare_tip(struct frame_tab * tab);
extern bool frame_accepts(HWND tab_wnd);
extern void frame_give_tab(struct frame_tab * tab, HWND frame, int position);
extern int frame_position_of(struct frame_tab * tab);
extern void frame_new_tab(void);
extern void frame_open_menu(struct frame_tab * tab, POINT pos);
extern void frame_focus_terminal(void);


/* The list of tabs (framelist.c) */

extern void list_create(HWND frame);
extern void list_place(int width, int height);
extern void list_set_dpi(int dpi);
extern void list_reconfig(void);
extern void list_update(void);
extern void list_scroll_to(struct frame_tab * tab);
extern colour list_border_colour(void);
extern HBRUSH list_note_colours(HDC dc);

#endif
