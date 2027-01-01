// winplace.c (part of mintty)
// Licensed under the terms of the GNU General Public License v3 or later.

/*
 * Choosing the place of a window for a terminal that comes from another one.
 */

#include "winpriv.h"

// How far the new window is from the other one, to the right and down, in
// pixels at 96 dpi; further if there is a window already.
#define CASCADE  32

static int
scaled_cascade(void)
{
  return MulDiv(CASCADE, dpi, 96);
}

/*
 * Return where a window is on the screen. For a maximized one, this is where it
 * goes when the user restores it.
 */
static RECT
normal_rect(HWND window)
{
  WINDOWPLACEMENT place = {.length = sizeof place};
  RECT r = {0, 0, 0, 0};
  if (IsZoomed(window) && GetWindowPlacement(window, &place)) {
    return place.rcNormalPosition;
  }
  // A window that was snapped to a side of the screen has a normal position,
  // too, but isn't there.
  GetWindowRect(window, &r);
  return r;
}

/*
 * Return whether the top left corner of any visible window is at a position on
 * the screen, or so close to it that the windows would look like one.
 *
 *   ignored: a window that doesn't count, or null
 */
static bool
is_window_at(int x, int y, HWND ignored)
{
  int distance = scaled_cascade() / 2;
  HWND window = null;
  while ((window = FindWindowExW(null, window, null, null))) {
    if (IsWindowVisible(window) && window != ignored) {
      RECT r = normal_rect(window);
      if (abs(r.left - x) < distance && abs(r.top - y) < distance) {
        return true;
      }
    }
  }
  return false;
}

/*
 * Return a place for a window that isn't that of another one: if necessary,
 * further to the right and down; where the screen ends, the other way.
 *
 *   r: where the window would be otherwise
 *   replaced: a window that will vanish, so that its place counts as free, even
 *     if a part of it is beyond the end of the screen; or null
 *   may_cover: whether another window may be at that place, too. Then this only
 *     makes sure that the window is on the screen.
 */
static RECT
free_place(RECT r, HWND replaced, bool may_cover)
{
  MONITORINFO monitor = {.cbSize = sizeof monitor};
  GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &monitor);
  RECT area = monitor.rcWork;
  if (replaced) {
    RECT old = normal_rect(replaced);
    UnionRect(&area, &area, &old);
    // With the list beside it, the terminal may be too wide for the screen.
    r.left = max(r.left, r.right - (area.right - area.left));
  }

  void move(int distance)
  {
    OffsetRect(&r, distance, distance);
    // If the window is larger than the screen, its top left corner is visible.
    OffsetRect(&r, min(0, area.right - r.right), min(0, area.bottom - r.bottom));
    OffsetRect(&r, max(0, area.left - r.left), max(0, area.top - r.top));
  }

  int step = scaled_cascade();
  move(0);
  while (!may_cover && is_window_at(r.left, r.top, replaced)) {
    RECT previous = r;
    move(step);
    if (EqualRect(&r, &previous)) {
      if (step < 0) {
        break;  // the window is as large as the screen
      }
      step = -step;
    }
  }
  return r;
}

/*
 * Give the top-level window, which is invisible, the size of another window,
 * and a place near that.
 *
 *   narrower: how much to leave out of it on the left, for example the list of
 *     tabs; or if negative, how much to add there. If the other window is
 *     maximized, this is only for when the user restores the new one.
 *   replace: whether the other window will vanish, so that its place is free
 */
void
win_place_near(HWND other, int narrower, bool replace)
{
  void set_rect(RECT r)
  {
    SetWindowPos(top_wnd, null, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
  }

  RECT normal = normal_rect(other);
  normal.left += narrower;
  // A window that only gets a list stays where it is.
  normal = free_place(normal, replace ? other : null, narrower < 0);
  if (!IsZoomed(other)) {
    set_rect(normal);
    return;
  }

  // The window is as large as a maximized one before it is shown, so that the
  // terminal doesn't shrink and grow again, which can cut off lines below the
  // cursor.
  RECT maximized = normal;
  GetWindowRect(other, &maximized);
  SetWindowLong(top_wnd, GWL_STYLE, GetWindowLong(top_wnd, GWL_STYLE) | WS_MAXIMIZE);
  set_rect(maximized);
  WINDOWPLACEMENT place = {.length = sizeof place};
  GetWindowPlacement(top_wnd, &place);
  place.showCmd = SW_HIDE;
  place.rcNormalPosition = normal;  // for when the user restores it
  SetWindowPlacement(top_wnd, &place);
}
