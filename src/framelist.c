// framelist.c (part of mintty)
// Licensed under the terms of the GNU General Public License v3 or later.

/*
 * The list of tabs, on the left side of the frame (see frame.h).
 *
 * Each row shows the title of a tab, and how long no program has written
 * anything there, or that the tab hangs. The title is red if there is output
 * that wasn't shown yet.
 */

#include "frame.h"
#include "charset.h"
#include "appinfo.h"

#include <windowsx.h>  // GET_X_LPARAM, GET_Y_LPARAM
#include <commctrl.h>

// sizes in pixels at 96 dpi
#define ROW_PADDING   1  // above and below the text
#define SIDE_PADDING  8  // left and right of the text
#define TEXT_GAP      8  // between the title and what is right of it
#define TITLE_WIDTH  40  // at least; if the list is narrower, show only titles
#define GRIP_WIDTH    4  // at the right edge, for changing the width of the list

#define WHEEL_ROWS    3  // how many rows a step of the mouse wheel scrolls

enum {
  TIMER_AGE = 1,     // some row will show another duration
  TIMER_SCROLL = 2,  // scroll while a tab is dragged beyond the edge
};
#define SCROLL_INTERVAL  60  // in ms

static const wchar class_name[] = W(APPNAME) W("-tabs");

// Messages from the list of another window, from which a tab is dragged.
enum {
  LIST_DRAG_OVER = WM_APP,
    // the mouse pointer is over this list; WPARAM: the tab's window;
    // LPARAM: whether to scroll, if the pointer is above or below the list;
    // returns where the tab would go: 1 for the top, and so on, or 0 if it
    // can't move here
  LIST_DRAG_LEAVE,  // the pointer isn't there anymore, or the dragging ended
};

// How long to wait for the list of another window, in ms.
#define LIST_TIMEOUT  100

// The "Mute" symbol of the font that Windows 10 and 11 use for symbols.
#define SYMBOL_FONT  W("Segoe MDL2 Assets")
#define SYMBOL_MUTE  W("\xE74F")

static HWND list_wnd;
static HWND tip_wnd;

static int list_dpi = 96;
static HFONT text_font;
static HFONT symbol_font;
static int row_height = 1;

static int first_row = 0;  // the row at the top, if scrolled

static struct frame_tab * hovered;  // the tab under the mouse pointer, or null
static struct frame_tab * pressed;  // the tab that the left button went down on
static struct frame_tab * middle_pressed;  // likewise for the middle button
static struct frame_tab * with_menu;       // the tab whose menu is open
static POINT press_pos;
static bool dragging = false;
static int drop_gap = -1;  // where a dragged tab, which can be one of another
                           // window, would go: above this row, or -1 if not here
static HWND other_list;    // the list of another window that a tab dragged from
                           // here is over, or null
static int other_gap;      // if so, above which row there the tab would go, or
                           // -1 if that window doesn't take it

static struct {
  bool dark;
  colour row[2];          // even and odd rows
  colour hovered;
  colour selected;
  colour outline;         // of the highlighted row, and the mark for dropping
  colour border;          // the line between list and terminal
  colour text;
  colour text_selected;
  colour text_unread;
  colour text_unread_selected;
  colour age;             // text of the duration
  colour age_selected;
} colours_of_list;
#define look colours_of_list

// What each visible row shows now, as a hash value.
static uint * shown_rows;
static int shown_row_count = 0;


/* Colours and sizes */

static int
scale(int pixels)
{
  return MulDiv(pixels, list_dpi, 96);
}

/*
 * Mix two colours.
 *
 *   part: how much of b to take, in percent
 */
static colour
mix(colour a, colour b, int part)
{
  int channel(int ca, int cb)
  {
    return (ca * (100 - part) + cb * part + 50) / 100;
  }
  return make_colour(channel(red(a), red(b)),
                     channel(green(a), green(b)),
                     channel(blue(a), blue(b)));
}

/*
 * Derive the colours of the list from those of the terminal, so that both
 * look like one window, and windows with different backgrounds look different.
 */
static void
choose_colours(void)
{
  colour bg = cfg.bg_colour;
  look.dark = red(bg) * 299 + green(bg) * 587 + blue(bg) * 114 < 128000;

  colour white = make_colour(255, 255, 255);
  colour black = make_colour(0, 0, 0);
  colour front = look.dark ? white : black;

  look.row[0]  = mix(bg, front, 4);
  look.row[1]  = mix(bg, front, 6);
  look.hovered = mix(bg, front, 13);
  look.border  = mix(bg, front, 16);
  look.text    = mix(bg, front, 72);
  look.age     = mix(bg, front, 58);
  look.text_selected = front;
  if (look.dark) {
    look.selected     = make_colour(54, 89, 126);
    look.outline      = make_colour(120, 170, 225);
    look.age_selected = make_colour(178, 200, 224);
    look.text_unread          = make_colour(238, 68, 68);
    look.text_unread_selected = make_colour(255, 150, 150);
  }
  else {
    look.selected     = make_colour(188, 216, 244);
    look.outline      = make_colour(0, 95, 184);
    look.age_selected = make_colour(60, 80, 100);
    look.text_unread          = make_colour(196, 20, 20);
    look.text_unread_selected = make_colour(170, 0, 0);
  }
}

colour
list_border_colour(void)
{
  return look.border;
}

/*
 * Prepare for text on the terminal's background, in the style of the list.
 *
 *   dc: what will be drawn into
 *   returns the brush for the background
 */
HBRUSH
list_note_colours(HDC dc)
{
  SelectObject(dc, text_font);
  SetTextColor(dc, look.text);
  SetBkColor(dc, cfg.bg_colour);
  SetDCBrushColor(dc, cfg.bg_colour);
  return GetStockObject(DC_BRUSH);
}

static void
choose_fonts(void)
{
  if (text_font) {
    DeleteObject(text_font);
    DeleteObject(symbol_font);
  }

  // the font of message boxes, which most programs also use for lists
  BOOL (WINAPI * get_info_for_dpi)(UINT, UINT, PVOID, UINT, UINT) =
    load_library_func("user32.dll", "SystemParametersInfoForDpi");
  NONCLIENTMETRICSW metrics = {.cbSize = sizeof metrics};
  if (!get_info_for_dpi ||
      !get_info_for_dpi(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0, list_dpi)
     )
  {
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0);
  }
  LOGFONTW font = metrics.lfMessageFont;
  text_font = CreateFontIndirectW(&font);

  wcscpy(font.lfFaceName, SYMBOL_FONT);
  symbol_font = CreateFontIndirectW(&font);

  HDC dc = GetDC(list_wnd);
  HFONT old_font = SelectObject(dc, text_font);
  TEXTMETRICW tm;
  GetTextMetricsW(dc, &tm);
  SelectObject(dc, old_font);
  ReleaseDC(list_wnd, dc);
  row_height = tm.tmHeight + 2 * scale(ROW_PADDING);
}


/* Rows */

static int
client_height(void)
{
  RECT cr;
  GetClientRect(list_wnd, &cr);
  return cr.bottom;
}

/*
 * Return how many rows are visible completely, at least 1.
 */
static int
full_rows(void)
{
  return max(1, client_height() / row_height);
}

/*
 * Return the tab at a height within the list, or null if there is none.
 */
static struct frame_tab *
tab_at(int y)
{
  int row = first_row + y / row_height;
  return y >= 0 && row < frame_tab_count ? frame_tabs[row] : null;
}

static RECT
row_rect(int row)
{
  RECT r;
  GetClientRect(list_wnd, &r);
  r.top = (row - first_row) * row_height;
  r.bottom = r.top + row_height;
  return r;
}

/*
 * Write a duration in a short way, such as 40s, 12m, 4h3m or 2d4h.
 *
 *   buf: where to store it; 24 characters are enough
 *   ms: the duration in milliseconds
 *   returns after how many ms it will look different
 */
static uint
format_duration(wchar * buf, uint64_t ms)
{
  uint64_t s = ms / 1000;
  uint64_t m = s / 60, h = m / 60, d = h / 24;
  uint unit;
  if (s < 60) {
    swprintf(buf, 24, W("%us"), (uint)s);
    unit = 1000;
  }
  else if (m < 60) {
    swprintf(buf, 24, W("%um"), (uint)m);
    unit = 60 * 1000;
  }
  else if (h < 24) {
    swprintf(buf, 24, W("%uh%um"), (uint)h, (uint)(m % 60));
    unit = 60 * 1000;
  }
  else {
    swprintf(buf, 24, W("%ud%uh"), (uint)d, (uint)(h % 24));
    unit = 60 * 60 * 1000;
  }
  return unit - ms % unit;
}

/*
 * Write what the right side of a tab's row says: how long there hasn't been
 * any output, or that the tab hangs.
 *
 *   buf: where to store it; 24 characters are enough
 *   returns after how many ms it will look different
 */
static uint
format_state(wchar * buf, struct frame_tab * tab)
{
  uint change = format_duration(buf, GetTickCount64() - tab->last_output);
  if (tab->hung) {
    //__ In the list of tabs: this tab does not respond (keep it very short)
    wcsncpy(buf, _W("hung"), 23);
    buf[23] = 0;
  }
  return change;
}

/*
 * Return a hash value of everything that a row shows.
 *
 *   state: the text on the right side
 */
static uint
row_hash(int row, wstring state)
{
  uint hash = 5381;
  void add(uint value)
  {
    hash = hash * 33 ^ value;
  }

  struct frame_tab * tab = frame_tabs[row];
  for (wstring p = tab->title; *p; p++) {
    add(*p);
  }
  for (wstring p = state; *p; p++) {
    add(*p);
  }
  add(tab == frame_current);
  add(tab == frame_candidate);
  add(frame_candidate != 0);
  add(tab == hovered);
  add(tab == with_menu);
  add(tab->unread);
  add(tab->muted);
  add(row);
  return hash;
}


/* Drawing */

static int
text_width(HDC dc, wstring text)
{
  SIZE size;
  GetTextExtentPoint32W(dc, text, wcslen(text), &size);
  return size.cx;
}

static void
fill(HDC dc, RECT * r, colour c)
{
  SetDCBrushColor(dc, c);
  FillRect(dc, r, GetStockObject(DC_BRUSH));
}

/*
 * Draw text at the right end of a rectangle, and take its space away from it.
 *
 *   r: where there is space; its right end moves to the left
 *   sample: another text; the space is wide enough for either, so that what
 *     is beside it doesn't move whenever the text changes
 */
static void
draw_at_right(HDC dc, RECT * r, HFONT font, colour c, wstring text, wstring sample)
{
  SelectObject(dc, font);
  SetTextColor(dc, c);
  int left = r->right - max(text_width(dc, text), text_width(dc, sample));
  if (left < r->left + scale(TITLE_WIDTH)) {
    return;
  }
  RECT here = {left, r->top, r->right, r->bottom};
  DrawTextW(dc, text, -1, &here, DT_SINGLELINE | DT_NOPREFIX | DT_VCENTER | DT_RIGHT);
  r->right = left - scale(TEXT_GAP);
}

static void
draw_row(HDC dc, int row)
{
  struct frame_tab * tab = frame_tabs[row];
  RECT r = row_rect(row);

  // While Ctrl+Tab moves the highlight, that is what stands out.
  bool selected = tab == (frame_candidate ?: frame_current);
  bool hover = tab == hovered || tab == with_menu
               || (frame_candidate && tab == frame_current);
  fill(dc, &r, selected ? look.selected : hover ? look.hovered : look.row[row & 1]);
  if (tab == frame_candidate || (tab == with_menu && !selected)) {
    SetDCBrushColor(dc, look.outline);
    RECT outline = r;
    for (int i = 0; i < scale(1); i++) {
      FrameRect(dc, &outline, GetStockObject(DC_BRUSH));
      InflateRect(&outline, -1, -1);
    }
  }

  InflateRect(&r, -scale(SIDE_PADDING), 0);
  wchar state[24];
  format_state(state, tab);
  colour quiet = selected ? look.age_selected : look.age;
  draw_at_right(dc, &r, text_font, quiet, state, W("59m"));
  if (tab->muted) {
    draw_at_right(dc, &r, symbol_font, quiet, SYMBOL_MUTE, SYMBOL_MUTE);
  }

  SelectObject(dc, text_font);
  SetTextColor(dc,
    tab->unread ? (selected ? look.text_unread_selected : look.text_unread)
                : (selected ? look.text_selected : look.text));
  DrawTextW(dc, tab->title, -1, &r,
            DT_SINGLELINE | DT_NOPREFIX | DT_VCENTER | DT_END_ELLIPSIS);
}

static void
draw_drop_mark(HDC dc)
{
  RECT r;
  GetClientRect(list_wnd, &r);
  int thickness = max(2, scale(2));
  int y = (drop_gap - first_row) * row_height - thickness / 2;
  y = max(0, min(y, r.bottom - thickness));
  r.top = y;
  r.bottom = y + thickness;
  fill(dc, &r, look.outline);
}

static void
paint(void)
{
  PAINTSTRUCT ps;
  HDC paint_dc = BeginPaint(list_wnd, &ps);
  RECT cr;
  GetClientRect(list_wnd, &cr);

  // Draw into a bitmap first, so that nothing flickers.
  HDC dc = CreateCompatibleDC(paint_dc);
  HBITMAP bitmap = CreateCompatibleBitmap(paint_dc, cr.right, cr.bottom);
  HBITMAP old_bitmap = SelectObject(dc, bitmap);
  HFONT old_font = SelectObject(dc, text_font);
  SetBkMode(dc, TRANSPARENT);
  int rows = (cr.bottom + row_height - 1) / row_height;
  for (int i = 0; i < rows; i++) {
    int row = first_row + i;
    if (row < frame_tab_count) {
      draw_row(dc, row);
    }
    else {
      RECT r = row_rect(row);
      fill(dc, &r, look.row[row & 1]);
    }
  }
  if (drop_gap >= 0) {
    draw_drop_mark(dc);
  }

  BitBlt(paint_dc, ps.rcPaint.left, ps.rcPaint.top,
         ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top,
         dc, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
  SelectObject(dc, old_font);
  SelectObject(dc, old_bitmap);
  DeleteObject(bitmap);
  DeleteDC(dc);
  EndPaint(list_wnd, &ps);
}


/* Scrolling and updating */

static void
scroll_to_row(int row)
{
  int last = max(0, frame_tab_count - full_rows());
  row = max(0, min(row, last));
  if (row != first_row) {
    first_row = row;
    InvalidateRect(list_wnd, null, false);
  }
  SetScrollInfo(list_wnd, SB_VERT,
    &(SCROLLINFO){
      .cbSize = sizeof(SCROLLINFO),
      .fMask  = SIF_RANGE | SIF_PAGE | SIF_POS,
      .nMin   = 0,
      .nMax   = frame_tab_count - 1,
      .nPage  = full_rows(),
      .nPos   = first_row,
    }, true);
}

/*
 * Scroll as little as needed to make a tab visible.
 */
void
list_scroll_to(struct frame_tab * tab)
{
  int row = frame_position_of(tab);
  if (row < 0) {
    return;
  }
  if (row < first_row) {
    scroll_to_row(row);
  }
  else if (row >= first_row + full_rows()) {
    scroll_to_row(row - full_rows() + 1);
  }
}

/*
 * Redraw the rows that have to show something else than they do now, and wait
 * for the next time when a duration changes. To be called after any change.
 */
void
list_update(void)
{
  KillTimer(list_wnd, TIMER_AGE);
  if (IsIconic(top_wnd)) {
    return;  // called again when the window is restored
  }

  scroll_to_row(first_row);
  int rows = min(frame_tab_count - first_row, full_rows() + 1);
  if (rows != shown_row_count) {
    shown_rows = renewn(shown_rows, max(rows, 1));
    shown_row_count = rows;
    memset(shown_rows, 0, rows * sizeof *shown_rows);
    InvalidateRect(list_wnd, null, false);
  }

  uint wait = 0;
  for (int i = 0; i < rows; i++) {
    int row = first_row + i;
    wchar state[24];
    uint change = format_state(state, frame_tabs[row]);
    wait = wait ? min(wait, change) : change;
    uint hash = row_hash(row, state);
    if (hash != shown_rows[i]) {
      shown_rows[i] = hash;
      RECT r = row_rect(row);
      InvalidateRect(list_wnd, &r, false);
    }
  }
  if (wait) {
    SetTimer(list_wnd, TIMER_AGE, wait + 10, null);
  }
}


/* Mouse */

/*
 * Remember which tab the mouse points at, and prepare its tooltip.
 */
static void
hover(struct frame_tab * tab)
{
  if (tab == hovered) {
    return;
  }
  hovered = tab;
  TOOLINFOW tool = {.cbSize = sizeof tool, .hwnd = list_wnd, .uId = 1};
  if (tab) {
    tool.rect = row_rect(frame_position_of(tab));
  }
  SendMessageW(tip_wnd, TTM_NEWTOOLRECTW, 0, (LPARAM)&tool);
  list_update();
}

/*
 * Return what the tooltip says about the hovered tab.
 */
static wchar *
tip_text(void)
{
  static wchar * text = null;
  if (frame_position_of(hovered) < 0) {
    return W("");
  }

  delete(text);
  if (!hovered->hung) {
    SendMessageTimeoutW(hovered->wnd, WMT_TELL_ORIGIN, 0, 0, SMTO_ABORTIFHUNG, 200, null);
  }
  wchar * dir = cs__mbstowcs(hovered->origin ?: "");
  if (!wcscmp(dir, hovered->title)) {
    *dir = 0;
  }
  int len = wcslen(hovered->title) + wcslen(dir) + 2;
  text = newn(wchar, len);
  swprintf(text, len, W("%ls%ls%ls"), hovered->title, *dir ? W("\n") : W(""), dir);
  free(dir);
  return text;
}

/*
 * Put the tooltip beside the row that it is for, so that it doesn't cover
 * other rows.
 */
static void
place_tip(void)
{
  RECT row = row_rect(frame_position_of(hovered));
  POINT pos = {row.right + scale(4), row.top};
  ClientToScreen(list_wnd, &pos);
  RECT tip;
  GetWindowRect(tip_wnd, &tip);
  MONITORINFO monitor = {.cbSize = sizeof monitor};
  GetMonitorInfo(MonitorFromPoint(pos, MONITOR_DEFAULTTONEAREST), &monitor);
  pos.x = min(pos.x, monitor.rcWork.right - (tip.right - tip.left));
  pos.y = min(pos.y, monitor.rcWork.bottom - (tip.bottom - tip.top));
  SetWindowPos(tip_wnd, HWND_TOPMOST, pos.x, pos.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
}

static void
set_drop_gap(int gap)
{
  if (gap != drop_gap) {
    drop_gap = gap;
    InvalidateRect(list_wnd, null, false);
  }
}

/*
 * Mark the place in this list where a dragged tab would go now.
 *
 *   scroll: whether to scroll, if the mouse pointer is above or below the list
 */
static void
drag_here(bool scroll)
{
  POINT pos;
  GetCursorPos(&pos);
  ScreenToClient(list_wnd, &pos);
  if (scroll && pos.y < 0) {
    scroll_to_row(first_row - 1);
  }
  else if (scroll && pos.y >= client_height()) {
    scroll_to_row(first_row + 1);
  }
  int gap = pos.y < 0 ? first_row : first_row + (pos.y + row_height / 2) / row_height;
  set_drop_gap(max(0, min(gap, frame_tab_count)));
}

/*
 * Return the list of another window that the mouse pointer is over, or null.
 * The title bar above it counts, too, so that a long list can scroll.
 */
static HWND
other_list_at_pointer(void)
{
  POINT pos;
  GetCursorPos(&pos);
  HWND window = GetAncestor(WindowFromPoint(pos), GA_ROOT);
  if (!window || window == top_wnd) {
    return null;
  }
  HWND list = FindWindowExW(window, null, class_name, null);
  RECT r;
  return list && GetWindowRect(list, &r) && pos.x >= r.left && pos.x < r.right ? list : null;
}

/*
 * Choose the list of another window, or none, for the tab that is dragged.
 */
static void
set_other_list(HWND list)
{
  if (other_list && other_list != list) {
    // Unlike PostMessage, this can't be overtaken by a later LIST_DRAG_OVER.
    SendNotifyMessageW(other_list, LIST_DRAG_LEAVE, 0, 0);
  }
  other_list = list;
}

/*
 * Follow the mouse with the tab that is dragged.
 *
 *   scroll: whether to scroll, if the mouse pointer is above or below a list
 */
static void
drag(bool scroll)
{
  // Before asking that list, because it may mark a place even if its answer
  // comes too late.
  set_other_list(other_list_at_pointer());
  if (!other_list) {
    drag_here(scroll);
    return;
  }
  set_drop_gap(-1);
  DWORD_PTR place = 0;
  if (frame_position_of(pressed) >= 0 && !pressed->hung) {
    SendMessageTimeoutW(other_list, LIST_DRAG_OVER, (WPARAM)pressed->wnd, scroll,
                        SMTO_ABORTIFHUNG, LIST_TIMEOUT, &place);
  }
  other_gap = place - 1;
}

static void
stop_dragging(void)
{
  KillTimer(list_wnd, TIMER_SCROLL);
  bool was_dragging = dragging;
  dragging = false;
  pressed = null;
  if (GetCapture() == list_wnd) {
    ReleaseCapture();
  }
  if (was_dragging) {
    set_other_list(null);
    set_drop_gap(-1);
    frame_focus_terminal();
  }
}

/*
 * Put the tab that is dragged where the mark is. If there isn't any, because
 * another window doesn't take the tab, it stays where it is.
 */
static void
drop(void)
{
  struct frame_tab * tab = pressed;
  int row = frame_position_of(tab);
  int gap = drop_gap;
  HWND frame = other_list && other_gap >= 0 ? GetParent(other_list) : null;
  if (frame) {
    // Now, because stop_dragging gives the keyboard to a terminal, and Windows
    // only lets the process that has the keyboard activate another window.
    SetForegroundWindow(frame);
  }
  stop_dragging();
  if (row >= 0 && frame) {
    frame_give_tab(tab, frame, other_gap);
  }
  else if (row >= 0 && gap >= 0) {
    frame_move_tab(tab, gap > row ? gap - 1 : gap);
  }
}

static void
mouse_moved(POINT pos)
{
  if (pressed && !dragging
      && (abs(pos.x - press_pos.x) > GetSystemMetrics(SM_CXDRAG) + scale(2)
          || abs(pos.y - press_pos.y) > GetSystemMetrics(SM_CYDRAG) + scale(2)))
  {
    dragging = true;
    hover(null);
    SetFocus(list_wnd);  // to notice Esc
    SetTimer(list_wnd, TIMER_SCROLL, SCROLL_INTERVAL, null);
  }
  if (dragging) {
    drag(false);
  }
  else {
    set_drop_gap(-1);  // in case another window crashed while dragging a tab here
    hover(tab_at(pos.y));
    TrackMouseEvent(&(TRACKMOUSEEVENT){
      .cbSize = sizeof(TRACKMOUSEEVENT), .dwFlags = TME_LEAVE, .hwndTrack = list_wnd,
    });
  }
}

static void
wheel_turned(int delta)
{
  static int rest = 0;
  rest += delta * WHEEL_ROWS;
  scroll_to_row(first_row - rest / WHEEL_DELTA);
  rest %= WHEEL_DELTA;
  list_update();
}

static void
scrollbar_used(int action)
{
  SCROLLINFO info = {.cbSize = sizeof info, .fMask = SIF_TRACKPOS};
  GetScrollInfo(list_wnd, SB_VERT, &info);
  int row = first_row;
  switch (action) {
    when SB_LINEUP:                       row--;
    when SB_LINEDOWN:                     row++;
    when SB_PAGEUP:                       row -= full_rows();
    when SB_PAGEDOWN:                     row += full_rows();
    when SB_TOP:                          row = 0;
    when SB_BOTTOM:                       row = frame_tab_count;
    when SB_THUMBTRACK or SB_THUMBPOSITION: row = info.nTrackPos;
  }
  scroll_to_row(row);
  list_update();
}

static LRESULT CALLBACK
list_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
  POINT pos = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
  switch (message) {
    when WM_PAINT:
      paint();
      return 0;
    when WM_ERASEBKGND:
      return 1;
    when WM_SIZE:
      if (tip_wnd) {
        InvalidateRect(hwnd, null, false);
        list_update();
      }
      return 0;
    when WM_TIMER:
      if (wp == TIMER_AGE) {
        list_update();
      }
      else {
        drag(true);
      }
      return 0;

    when WM_NCHITTEST: {
      // Leave the right edge to the frame, which changes the width there.
      RECT wr;
      GetWindowRect(hwnd, &wr);
      if (pos.x >= wr.right - scale(GRIP_WIDTH)) {
        return HTTRANSPARENT;
      }
    }

    when WM_MOUSEMOVE:
      mouse_moved(pos);
      return 0;
    when WM_MOUSELEAVE:
      hover(null);
      return 0;
    when WM_LBUTTONDOWN:
      pressed = tab_at(pos.y);
      if (pressed) {
        press_pos = pos;
        SetCapture(hwnd);
        frame_show_tab(pressed);
      }
      return 0;
    when WM_LBUTTONUP:
      if (dragging) {
        drop();
      }
      else {
        stop_dragging();
      }
      return 0;
    when WM_LBUTTONDBLCLK:
      if (!tab_at(pos.y)) {
        frame_new_tab();
        return 0;
      }
      return list_proc(hwnd, WM_LBUTTONDOWN, wp, lp);
    when WM_MBUTTONDOWN:
      middle_pressed = tab_at(pos.y);
      return 0;
    when WM_MBUTTONUP:
      if (middle_pressed && middle_pressed == tab_at(pos.y)) {
        frame_close_tab(middle_pressed);
      }
      middle_pressed = null;
      return 0;
    when WM_RBUTTONUP:
      if (!dragging) {
        with_menu = tab_at(pos.y);
        list_update();
        ClientToScreen(hwnd, &pos);
        frame_open_menu(with_menu, pos);
        with_menu = null;
        list_update();
      }
      return 0;
    when WM_CAPTURECHANGED:
      stop_dragging();
      return 0;
    when LIST_DRAG_OVER:
      if (!frame_accepts((HWND)wp)) {
        return 0;
      }
      drag_here(lp);
      return drop_gap + 1;
    when LIST_DRAG_LEAVE:
      set_drop_gap(-1);
      return 0;
    when WM_KEYDOWN:
      if (wp == VK_ESCAPE) {
        stop_dragging();
      }
      return 0;
    when WM_MOUSEWHEEL:
      wheel_turned(GET_WHEEL_DELTA_WPARAM(wp));
      return 0;
    when WM_VSCROLL:
      scrollbar_used(LOWORD(wp));
      return 0;

    when WM_NOTIFY: {
      NMHDR * header = (NMHDR *)lp;
      if (header->code == TTN_GETDISPINFOW) {
        ((NMTTDISPINFOW *)lp)->lpszText = tip_text();
        return 0;
      }
      if (header->code == TTN_SHOW) {
        place_tip();
        return true;
      }
    }
  }
  return DefWindowProcW(hwnd, message, wp, lp);
}


/* Used by the frame */

/*
 * Set the position in the frame's client area.
 */
void
list_place(int width, int height)
{
  SetWindowPos(list_wnd, null, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
}

/*
 * Adapt to other colours, or to another font that Windows uses.
 */
void
list_reconfig(void)
{
  choose_colours();
  choose_fonts();
  win_set_window_theme(list_wnd, look.dark);
  win_set_window_theme(tip_wnd, look.dark);
  InvalidateRect(list_wnd, null, false);
  list_update();
}

void
list_set_dpi(int dpi)
{
  list_dpi = dpi;
  list_reconfig();
}

/*
 * Create the list.
 *
 *   frame: the window to show it in
 */
void
list_create(HWND frame)
{
  RegisterClassExW(&(WNDCLASSEXW){
    .cbSize        = sizeof(WNDCLASSEXW),
    .style         = CS_DBLCLKS,
    .lpfnWndProc   = list_proc,
    .hInstance     = inst,
    .hCursor       = LoadCursor(null, IDC_ARROW),
    .lpszClassName = class_name,
  });
  list_wnd = CreateWindowExW(0, class_name, null,
                             WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_VSCROLL,
                             0, 0, 0, 0, frame, null, inst, null);
  tip_wnd = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, null,
                            WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                            0, 0, 0, 0, list_wnd, null, inst, null);
  SendMessageW(tip_wnd, TTM_ADDTOOLW, 0, (LPARAM)&(TOOLINFOW){
    .cbSize   = sizeof(TOOLINFOW),
    .uFlags   = TTF_SUBCLASS,
    .hwnd     = list_wnd,
    .uId      = 1,
    .lpszText = LPSTR_TEXTCALLBACKW,
  });
  SendMessageW(tip_wnd, TTM_SETMAXTIPWIDTH, 0, 600);
}
