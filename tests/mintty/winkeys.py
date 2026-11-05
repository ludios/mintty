"""Pressing keys in Windows with SendInput, from Cygwin's Python.

SendInput injects key events into Windows' input stream as if they came
from the keyboard, so they go to the foreground window. Cygwin's ctypes can
load user32.dll, because Cygwin on x86_64 uses Windows' calling convention.
"""

import ctypes

INPUT_KEYBOARD = 1
KEYEVENTF_EXTENDEDKEY = 0x0001
KEYEVENTF_KEYUP = 0x0002
MAPVK_VK_TO_VSC = 0

# Virtual-key codes, by the key names that press() takes.
VIRTUAL_KEYS = {
    "backspace": 0x08, "tab": 0x09, "enter": 0x0D, "escape": 0x1B, "space": 0x20,
    "shift": 0x10, "ctrl": 0x11, "alt": 0x12,
    "pageup": 0x21, "pagedown": 0x22, "end": 0x23, "home": 0x24,
    "left": 0x25, "up": 0x26, "right": 0x27, "down": 0x28,
    "insert": 0x2D, "delete": 0x2E,
    "kpmultiply": 0x6A, "kpplus": 0x6B, "kpminus": 0x6D, "kpdivide": 0x6F, "kpenter": 0x0D,
    "/": 0xBF, "\\": 0xDC, "]": 0xDD,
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


user32 = ctypes.CDLL("user32.dll")
user32.SendInput.argtypes = [ctypes.c_uint, ctypes.POINTER(INPUT), ctypes.c_int]
user32.SendInput.restype = ctypes.c_uint
user32.MapVirtualKeyW.argtypes = [ctypes.c_uint, ctypes.c_uint]
user32.MapVirtualKeyW.restype = ctypes.c_uint
user32.GetForegroundWindow.argtypes = []
user32.GetForegroundWindow.restype = ctypes.c_void_p
user32.GetWindowTextW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_int]
user32.GetWindowTextW.restype = ctypes.c_int


def foreground_window_title():
    """Return the title of the foreground window.

    mintty pads its title with no-break spaces; they are removed.
    """
    buffer = ctypes.create_unicode_buffer(512)
    user32.GetWindowTextW(user32.GetForegroundWindow(), buffer, len(buffer))
    return buffer.value.rstrip("\xa0")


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
