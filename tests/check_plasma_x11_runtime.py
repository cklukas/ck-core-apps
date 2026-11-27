#!/usr/bin/env python3
"""Verify that the dual-runtime ck-plasma-1 binary runs cleanly on pure X11.

Unsets WAYLAND_DISPLAY, starts a dedicated Xvfb server, launches ck-plasma-1,
and confirms:
  1. Runtime detection selects the X11 Pixmap presenter (wayland_runtime == 0).
  2. Window frames advance in NormalState.
  3. Transitioning WM_STATE to IconicState (3) switches worker generation to
     icon frames and publishes IconPixmapHint in WM_HINTS.
  4. Restoring WM_STATE to NormalState (1) resumes window frame presentation.
"""

from __future__ import annotations

import argparse
import ctypes
import json
import os
import shutil
import subprocess
import sys
import time


class XWMHints(ctypes.Structure):
    _fields_ = [
        ("flags", ctypes.c_long),
        ("input", ctypes.c_int),
        ("initial_state", ctypes.c_int),
        ("icon_pixmap", ctypes.c_ulong),
        ("icon_window", ctypes.c_ulong),
        ("icon_x", ctypes.c_int),
        ("icon_y", ctypes.c_int),
        ("icon_mask", ctypes.c_ulong),
        ("window_group", ctypes.c_ulong),
    ]


ICON_PIXMAP_HINT = 1 << 2


def pick_free_display() -> str:
    for num in range(94, 140):
        if not os.path.exists(f"/tmp/.X{num}-lock") and not os.path.exists(
            f"/tmp/.X11-unix/X{num}"
        ):
            return f":{num}"
    return ":141"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--binary",
        default="build/bin/ck-plasma-1",
        help="Path to the built ck-plasma-1 executable",
    )
    args = parser.parse_args()

    if not shutil.which("Xvfb"):
        print("check_plasma_x11_runtime: SKIP (Xvfb not installed)")
        return 0

    binary = os.path.abspath(args.binary)
    if not os.path.isfile(binary) or not os.access(binary, os.X_OK):
        print(f"check_plasma_x11_runtime: missing executable {binary}", file=sys.stderr)
        return 1

    disp = pick_free_display()
    env_x = os.environ.copy()
    env_x.pop("WAYLAND_DISPLAY", None)
    env_x.pop("GDK_BACKEND", None)
    env_x["DISPLAY"] = disp

    xvfb = subprocess.Popen(
        ["Xvfb", disp, "-screen", "0", "1024x768x24", "-nolisten", "tcp"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        env=env_x,
    )
    app = None
    dpy = None
    x11 = ctypes.CDLL("libX11.so.6")
    x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
    x11.XOpenDisplay.restype = ctypes.c_void_p
    x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
    x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
    x11.XDefaultRootWindow.restype = ctypes.c_ulong
    x11.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
    x11.XInternAtom.restype = ctypes.c_ulong
    x11.XQueryTree.argtypes = [
        ctypes.c_void_p,
        ctypes.c_ulong,
        ctypes.POINTER(ctypes.c_ulong),
        ctypes.POINTER(ctypes.c_ulong),
        ctypes.POINTER(ctypes.POINTER(ctypes.c_ulong)),
        ctypes.POINTER(ctypes.c_uint),
    ]
    x11.XQueryTree.restype = ctypes.c_int
    x11.XGetWindowProperty.argtypes = [
        ctypes.c_void_p,
        ctypes.c_ulong,
        ctypes.c_ulong,
        ctypes.c_long,
        ctypes.c_long,
        ctypes.c_int,
        ctypes.c_ulong,
        ctypes.POINTER(ctypes.c_ulong),
        ctypes.POINTER(ctypes.c_int),
        ctypes.POINTER(ctypes.c_ulong),
        ctypes.POINTER(ctypes.c_ulong),
        ctypes.POINTER(ctypes.POINTER(ctypes.c_ubyte)),
    ]
    x11.XGetWindowProperty.restype = ctypes.c_int
    x11.XChangeProperty.argtypes = [
        ctypes.c_void_p,
        ctypes.c_ulong,
        ctypes.c_ulong,
        ctypes.c_ulong,
        ctypes.c_int,
        ctypes.c_int,
        ctypes.c_void_p,
        ctypes.c_int,
    ]
    x11.XFree.argtypes = [ctypes.c_void_p]
    x11.XFlush.argtypes = [ctypes.c_void_p]
    x11.XGetWMHints.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
    x11.XGetWMHints.restype = ctypes.POINTER(XWMHints)

    try:
        for _ in range(50):
            dpy = x11.XOpenDisplay(disp.encode("ascii"))
            if dpy:
                break
            time.sleep(0.1)
        if not dpy:
            raise RuntimeError(f"Failed to open Xvfb display {disp}")

        app = subprocess.Popen([binary], env=env_x)
        root = x11.XDefaultRootWindow(dpy)
        state_atom = x11.XInternAtom(dpy, b"_CK_PLASMA_STATE", 0)
        wm_state_atom = x11.XInternAtom(dpy, b"WM_STATE", 0)

        def get_prop_str(win: int, atom: int) -> str | None:
            actual_type = ctypes.c_ulong()
            actual_fmt = ctypes.c_int()
            nitems = ctypes.c_ulong()
            bytes_after = ctypes.c_ulong()
            prop = ctypes.POINTER(ctypes.c_ubyte)()
            rc = x11.XGetWindowProperty(
                dpy,
                win,
                atom,
                0,
                1024,
                0,
                0,
                ctypes.byref(actual_type),
                ctypes.byref(actual_fmt),
                ctypes.byref(nitems),
                ctypes.byref(bytes_after),
                ctypes.byref(prop),
            )
            if rc == 0 and prop and nitems.value > 0:
                raw = bytes(prop[: nitems.value])
                x11.XFree(prop)
                return raw.decode("utf-8", errors="replace")
            if prop:
                x11.XFree(prop)
            return None

        def find_plasma_win(win: int) -> tuple[int, dict] | None:
            raw = get_prop_str(win, state_atom)
            if raw:
                return win, json.loads(raw)
            r_ret = ctypes.c_ulong()
            p_ret = ctypes.c_ulong()
            children = ctypes.POINTER(ctypes.c_ulong)()
            nchild = ctypes.c_uint()
            if x11.XQueryTree(
                dpy,
                win,
                ctypes.byref(r_ret),
                ctypes.byref(p_ret),
                ctypes.byref(children),
                ctypes.byref(nchild),
            ):
                wins = (
                    [children[i] for i in range(nchild.value)]
                    if children and nchild.value > 0
                    else []
                )
                if children:
                    x11.XFree(children)
                for child in wins:
                    found = find_plasma_win(child)
                    if found:
                        return found
            return None

        target_win = 0
        state = None
        deadline = time.time() + 10.0
        while time.time() < deadline:
            if app.poll() is not None:
                raise RuntimeError(f"ck-plasma-1 exited early with {app.returncode}")
            found = find_plasma_win(root)
            if found and found[1].get("window_frames", 0) >= 5:
                target_win, state = found
                break
            time.sleep(0.1)

        if not target_win or not state:
            raise RuntimeError(f"Timed out waiting for X11 window_frames >= 5 ({state})")
        if state.get("presenter") != "x11" or state.get("wayland_runtime") != 0:
            raise RuntimeError(f"Expected X11 presenter, got {state}")
        if state.get("shm_zero_copy") != 0:
            raise RuntimeError(f"Unexpected shm_zero_copy on X11: {state}")

        # Switch WM_STATE to IconicState (3) and verify icon frames + IconPixmapHint
        wm_vals = (ctypes.c_long * 2)(3, 0)
        x11.XChangeProperty(
            dpy, target_win, wm_state_atom, wm_state_atom, 32, 0, wm_vals, 2
        )
        x11.XFlush(dpy)

        icon_state = None
        icon_pixmap = 0
        deadline = time.time() + 10.0
        while time.time() < deadline:
            raw = get_prop_str(target_win, state_atom)
            if raw:
                icon_state = json.loads(raw)
                hints_p = x11.XGetWMHints(dpy, target_win)
                if hints_p:
                    flags = hints_p.contents.flags
                    ipix = hints_p.contents.icon_pixmap
                    x11.XFree(hints_p)
                    if (
                        icon_state.get("icon_frames", 0) >= 3
                        and (flags & ICON_PIXMAP_HINT)
                        and ipix != 0
                    ):
                        icon_pixmap = ipix
                        break
            time.sleep(0.1)

        if not icon_state or icon_pixmap == 0:
            raise RuntimeError(
                f"Timed out waiting for X11 IconicState icon_frames ({icon_state})"
            )

        # Restore NormalState (1) and confirm window frame updates resume
        prev_window_frames = icon_state["window_frames"]
        wm_vals = (ctypes.c_long * 2)(1, 0)
        x11.XChangeProperty(
            dpy, target_win, wm_state_atom, wm_state_atom, 32, 0, wm_vals, 2
        )
        x11.XFlush(dpy)

        resumed = None
        deadline = time.time() + 10.0
        while time.time() < deadline:
            raw = get_prop_str(target_win, state_atom)
            if raw:
                resumed = json.loads(raw)
                if resumed.get("window_frames", 0) >= prev_window_frames + 5:
                    break
            time.sleep(0.1)

        if not resumed or resumed.get("window_frames", 0) < prev_window_frames + 5:
            raise RuntimeError(f"Window frames did not resume: {resumed}")

        print(
            f"check_plasma_x11_runtime: PASS "
            f"(normal={state['window_frames']}, icon={icon_state['icon_frames']}, "
            f"pixmap=0x{icon_pixmap:x}, resumed={resumed['window_frames']})"
        )
        return 0
    finally:
        if dpy:
            x11.XCloseDisplay(dpy)
        for proc in (app, xvfb):
            if proc and proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill()


if __name__ == "__main__":
    sys.exit(main())
