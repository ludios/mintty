"""Pressing keys, using the mouse, and looking at windows, from Cygwin's Python.

SendInput injects key events into Windows' input stream as if they came
from the keyboard, so they go to the foreground window. Cygwin's ctypes can
load user32.dll, because Cygwin on x86_64 uses Windows' calling convention.
"""

import ctypes
import time

INPUT_KEYBOARD = 1
KEYEVENTF_EXTENDEDKEY = 0x0001
KEYEVENTF_KEYUP = 0x0002
MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP = 0x0002, 0x0004
MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP = 0x0008, 0x0010
MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP = 0x0020, 0x0040
SRCCOPY = 0x00CC0020
SW_MAXIMIZE, SW_SHOWNOACTIVATE, SW_MINIMIZE, SW_RESTORE = 3, 4, 6, 9
MAPVK_VK_TO_VSC = 0
SB_VERT = 1
SIF_POS = 4
GW_OWNER = 4
WM_NULL = 0
WM_CLOSE = 0x10
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000

# Virtual-key codes, by the key names that press() takes.
VIRTUAL_KEYS = {
    "backspace": 0x08, "tab": 0x09, "enter": 0x0D, "escape": 0x1B, "space": 0x20,
    "shift": 0x10, "ctrl": 0x11, "alt": 0x12,
    "pageup": 0x21, "pagedown": 0x22, "end": 0x23, "home": 0x24,
    "left": 0x25, "up": 0x26, "right": 0x27, "down": 0x28,
    "insert": 0x2D, "delete": 0x2E,
    "kpmultiply": 0x6A, "kpplus": 0x6B, "kpminus": 0x6D, "kpdivide": 0x6F, "kpenter": 0x0D,
    "/": 0xBF, "\\": 0xDC, "]": 0xDD, ";": 0xBA, "-": 0xBD, ".": 0xBE,
}
VIRTUAL_KEYS.update({"f%d" % n: 0x6F + n for n in range(1, 13)})
VIRTUAL_KEYS.update({chr(c): c - 0x20 for c in range(ord("a"), ord("z") + 1)})
VIRTUAL_KEYS.update({chr(c): c for c in range(ord("0"), ord("9") + 1)})

# Keys whose scan codes have the E0 prefix: the cursor and editing keys
# outside the keypad, and the keypad's / and Enter.
EXTENDED_KEYS = {"pageup", "pagedown", "end", "home", "left", "up", "right", "down",
                 "insert", "delete", "kpdivide", "kpenter"}


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", ctypes.c_ushort), ("wScan", ctypes.c_ushort),
                ("dwFlags", ctypes.c_uint), ("time", ctypes.c_uint),
                ("dwExtraInfo", ctypes.c_void_p)]


class INPUT(ctypes.Structure):
    class _Union(ctypes.Union):
        # The mouse variant is the largest member, 32 bytes.
        _fields_ = [("ki", KEYBDINPUT), ("padding", ctypes.c_byte * 32)]
    _anonymous_ = ("u",)
    _fields_ = [("type", ctypes.c_uint), ("u", _Union)]


class RECT(ctypes.Structure):
    _fields_ = [("left", ctypes.c_int), ("top", ctypes.c_int),
                ("right", ctypes.c_int), ("bottom", ctypes.c_int)]


class SCROLLINFO(ctypes.Structure):
    _fields_ = [("cbSize", ctypes.c_uint), ("fMask", ctypes.c_uint), ("nMin", ctypes.c_int),
                ("nMax", ctypes.c_int), ("nPage", ctypes.c_uint), ("nPos", ctypes.c_int),
                ("nTrackPos", ctypes.c_int)]


user32 = ctypes.CDLL("user32.dll")
gdi32 = ctypes.CDLL("gdi32.dll")
kernel32 = ctypes.CDLL("kernel32.dll")
imm32 = ctypes.CDLL("imm32.dll")
# Without this, Windows would scale the positions of windows for this process,
# but not the positions of pixels on the screen.
user32.SetProcessDpiAwarenessContext.argtypes = [ctypes.c_void_p]
user32.SetProcessDpiAwarenessContext(-4)  # DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
DPI = user32.GetDpiForSystem()
user32.SendInput.argtypes = [ctypes.c_uint, ctypes.POINTER(INPUT), ctypes.c_int]
user32.SendInput.restype = ctypes.c_uint
user32.MapVirtualKeyW.argtypes = [ctypes.c_uint, ctypes.c_uint]
user32.MapVirtualKeyW.restype = ctypes.c_uint
user32.GetForegroundWindow.argtypes = []
user32.GetForegroundWindow.restype = ctypes.c_void_p
user32.GetWindowTextW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_int]
user32.GetWindowTextW.restype = ctypes.c_int
user32.FindWindowExW.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_wchar_p]
user32.FindWindowExW.restype = ctypes.c_void_p
user32.GetWindow.argtypes = [ctypes.c_void_p, ctypes.c_uint]
user32.GetWindow.restype = ctypes.c_void_p
user32.GetWindowRect.argtypes = [ctypes.c_void_p, ctypes.POINTER(RECT)]
user32.GetScrollInfo.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.POINTER(SCROLLINFO)]
user32.GetWindowThreadProcessId.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
user32.IsWindow.argtypes = [ctypes.c_void_p]
user32.IsWindowVisible.argtypes = [ctypes.c_void_p]
user32.IsIconic.argtypes = [ctypes.c_void_p]
user32.IsHungAppWindow.argtypes = [ctypes.c_void_p]
user32.PostMessageW.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_void_p, ctypes.c_void_p]
user32.SwitchToThisWindow.argtypes = [ctypes.c_void_p, ctypes.c_int]
user32.SetCursorPos.argtypes = [ctypes.c_int, ctypes.c_int]
user32.mouse_event.argtypes = [ctypes.c_uint] * 4 + [ctypes.c_void_p]
user32.GetLayeredWindowAttributes.argtypes = [ctypes.c_void_p] * 4
user32.GetDC.argtypes = [ctypes.c_void_p]
user32.GetDC.restype = ctypes.c_void_p
user32.ReleaseDC.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
gdi32.CreateCompatibleDC.argtypes = [ctypes.c_void_p]
gdi32.CreateCompatibleDC.restype = ctypes.c_void_p
gdi32.CreateCompatibleBitmap.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]
gdi32.CreateCompatibleBitmap.restype = ctypes.c_void_p
gdi32.SelectObject.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
gdi32.SelectObject.restype = ctypes.c_void_p
gdi32.BitBlt.argtypes = [ctypes.c_void_p] + [ctypes.c_int] * 4 + [ctypes.c_void_p] + [ctypes.c_int] * 2 + [ctypes.c_uint]
gdi32.GetBitmapBits.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p]
gdi32.DeleteObject.argtypes = [ctypes.c_void_p]
gdi32.DeleteDC.argtypes = [ctypes.c_void_p]
kernel32.OpenProcess.restype = ctypes.c_void_p
kernel32.QueryProcessCycleTime.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint64)]
kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
imm32.ImmGetDefaultIMEWnd.argtypes = [ctypes.c_void_p]
imm32.ImmGetDefaultIMEWnd.restype = ctypes.c_void_p


def scaled(pixels):
    """Return how many pixels of the screen mintty uses for a size that is given for 96 dpi."""
    return (pixels * DPI + 48) // 96


def foreground_window():
    """Return the handle of the foreground window, or None."""
    return user32.GetForegroundWindow()


def window_title(window):
    """Return the title of a window.

    mintty pads its title with no-break spaces; they are removed.
    """
    buffer = ctypes.create_unicode_buffer(512)
    user32.GetWindowTextW(window, buffer, len(buffer))
    return buffer.value.rstrip("\xa0")


def foreground_window_title():
    """Return the title of the foreground window, without mintty's padding."""
    return window_title(foreground_window())


def window_with_title(title, ignored=None):
    """Return a visible top-level window with a title, or None.

    ignored: a window that isn't meant, or None.
    """
    window = user32.FindWindowExW(None, None, None, None)
    while window and not (window != ignored and user32.IsWindowVisible(window)
                          and window_title(window) == title):
        window = user32.FindWindowExW(None, window, None, None)
    return window


def activate(window):
    """Make a window the foreground window, as Alt+Tab does."""
    user32.SwitchToThisWindow(window, True)


def post(window, message):
    """Post a message without parameters to a window, such as WM_CLOSE, which its close button sends, too."""
    user32.PostMessageW(window, message, None, None)


def is_hung(window):
    """Return whether Windows considers a window hung: for about 5 s, it hasn't looked for messages."""
    return bool(user32.IsHungAppWindow(window))


def process_id(window):
    """Return Windows' ID of the process that owns a window."""
    process = ctypes.c_uint(0)
    user32.GetWindowThreadProcessId(window, ctypes.byref(process))
    return process.value


def cycles_used(window):
    """Return how many CPU cycles the process that owns a window has used so far."""
    process = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, process_id(window))
    if not process:
        raise OSError("can't open the process of window %r" % window)
    cycles = ctypes.c_uint64(0)
    taken = kernel32.QueryProcessCycleTime(process, ctypes.byref(cycles))
    kernel32.CloseHandle(process)
    if not taken:
        raise OSError("can't tell how many cycles the process of window %r has used" % window)
    return cycles.value


def button(parent, label):
    """Return a push button of a dialog, or None."""
    return user32.FindWindowExW(parent, None, "Button", label)


def child_window(parent, class_name):
    """Return the first child window of a class, or None."""
    return user32.FindWindowExW(parent, None, class_name, None)


def window_rect(window):
    """Return where a window is on the screen, as a RECT."""
    rect = RECT()
    user32.GetWindowRect(window, ctypes.byref(rect))
    return rect


def is_on_top(window):
    """Return whether a window is always in front of normal ones."""
    return bool(user32.GetWindowLongW(window, -20) & 8)  # GWL_EXSTYLE, WS_EX_TOPMOST


def opacity(window):
    """Return how opaque a window is, from 0 to 255."""
    alpha, flags = ctypes.c_ubyte(255), ctypes.c_uint(0)
    user32.GetLayeredWindowAttributes(window, None, ctypes.byref(alpha), ctypes.byref(flags))
    return alpha.value


def colours(rect):
    """Return the set of the colours, as (red, green, blue), in a part of the screen.

    rect: the RECT of that part.
    """
    width, height = rect.right - rect.left, rect.bottom - rect.top
    screen = user32.GetDC(None)
    memory = gdi32.CreateCompatibleDC(screen)
    bitmap = gdi32.CreateCompatibleBitmap(screen, width, height)
    old = gdi32.SelectObject(memory, bitmap)
    gdi32.BitBlt(memory, 0, 0, width, height, screen, rect.left, rect.top, SRCCOPY)
    bits = ctypes.create_string_buffer(width * height * 4)
    gdi32.GetBitmapBits(bitmap, len(bits), bits)
    gdi32.SelectObject(memory, old)
    gdi32.DeleteObject(bitmap)
    gdi32.DeleteDC(memory)
    user32.ReleaseDC(None, screen)
    return {(r, g, b) for b, g, r in zip(bits.raw[0::4], bits.raw[1::4], bits.raw[2::4])}


def scroll_position(window):
    """Return the position of the vertical scrollbar of a window."""
    info = SCROLLINFO(cbSize=ctypes.sizeof(SCROLLINFO), fMask=SIF_POS)
    user32.GetScrollInfo(window, SB_VERT, ctypes.byref(info))
    return info.nPos


def move_pointer(x, y):
    """Move the mouse pointer to a position on the screen."""
    user32.SetCursorPos(x, y)


def double_click(x, y):
    """Click twice at a position on the screen."""
    click(x, y)
    click(x, y)


def click(x, y, button="left"):
    """Click at a position on the screen, with the "left", "middle" or "right" button."""
    down, up = {
        "left": (MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP),
        "middle": (MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP),
        "right": (MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP),
    }[button]
    user32.SetCursorPos(x, y)
    user32.mouse_event(down, 0, 0, 0, None)
    user32.mouse_event(up, 0, 0, 0, None)


def drag(start, end, modifiers=(), before_release=lambda: None):
    """Drag the mouse between two positions (x, y) on the screen, in 10 steps.

    modifiers: the names of the keys to hold meanwhile.
    before_release: a function to call at the end, while the button is still held.
    """
    send([key_event(name, False) for name in modifiers])
    try:
        user32.SetCursorPos(*start)
        time.sleep(0.05)
        user32.mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, None)
        for step in range(1, 11):
            time.sleep(0.02)
            user32.SetCursorPos(*(a + (b - a) * step // 10 for a, b in zip(start, end)))
        time.sleep(0.05)
        before_release()
    finally:
        user32.mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, None)
        time.sleep(0.05)
        send([key_event(name, True) for name in modifiers])


def key_event(name, up):
    """Make the input event of one key going down or up.

    name: a key name from VIRTUAL_KEYS.
    up: whether the key goes up (is released).

    Returns an INPUT.
    """
    vk = VIRTUAL_KEYS[name]
    flags = (KEYEVENTF_KEYUP if up else 0) | (KEYEVENTF_EXTENDEDKEY if name in EXTENDED_KEYS else 0)
    event = INPUT(type=INPUT_KEYBOARD)
    event.ki = KEYBDINPUT(wVk=vk, wScan=user32.MapVirtualKeyW(vk, MAPVK_VK_TO_VSC), dwFlags=flags)
    return event


def send(events):
    """Send input events with SendInput.

    events: a list of INPUTs.

    Returns how many of them Windows took.
    """
    array = (INPUT * len(events))(*events)
    return user32.SendInput(len(events), array, ctypes.sizeof(INPUT))


def press(combination):
    """Press and release a key combination in the foreground window.

    combination: key names from VIRTUAL_KEYS joined by "+": the modifiers,
      then the key, such as "ctrl+shift+up".

    The keys go down in order and up in reverse order, in one SendInput
    call, so other input can't come in between. Raises OSError if Windows
    doesn't take all events, after trying to release all the keys again.
    """
    names = combination.split("+")
    events = [key_event(name, False) for name in names]
    events += [key_event(name, True) for name in reversed(names)]
    sent = send(events)
    if sent != len(events):
        send([key_event(name, True) for name in reversed(names)])
        raise OSError("SendInput took %d of %d events of %s" % (sent, len(events), combination))


def type_line(text):
    """Type a line of text, and press Enter.

    text: characters that are among the keys of VIRTUAL_KEYS, or spaces.
    """
    for character in text:
        press("space" if character == " " else character)
    press("enter")
