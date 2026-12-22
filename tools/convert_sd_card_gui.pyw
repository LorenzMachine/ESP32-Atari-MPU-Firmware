"""
LMW SD Card Converter - window version of convert_sd_card.py.

Double-click to run (Python 3 with Tk, plus ffmpeg). Pick the game and a sound
profile, browse for a sound beside each event, pick the SD card, press Convert.
The games come from the games folder next to this file: one .json per title.
"""
import ctypes
import json
import os
import queue
import string
import sys
import threading
import tkinter as tk
import tkinter.font as tkfont
from tkinter import filedialog, ttk

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import convert_sd_card as conv  # noqa: E402

# ---------------------------------------------------------------- look
BG = "#000000"
CARD = "#111111"
FIELD = "#1b1b1b"
LINE = "#2c2c2c"
TEXT = "#ffffff"
MUTED = "#9a9a9a"
OK = "#3ddc84"
WARN = "#ffb020"
BAD = "#ff5a5a"

LOGO_PNG = (
    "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"
)   # the LMW + flippers logo, white on transparent (android/logo/LMW-logo-white.png, from make_logo.py)


BRAND_FONT_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "LMW-Regular.ttf")


def load_brand_font():
    """Makes LMW's own font (shipped next to this script) usable by this window only,
    so it works without installing it. Windows only; elsewhere it's used if installed."""
    try:
        gdi = ctypes.windll.gdi32
        gdi.AddFontResourceExW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_void_p]
        return gdi.AddFontResourceExW(BRAND_FONT_FILE, 0x10, None) > 0     # FR_PRIVATE
    except (AttributeError, OSError):
        return False


def pick_font(root):
    load_brand_font()
    fams = set(tkfont.families(root))
    ui = "Segoe UI" if "Segoe UI" in fams else "TkDefaultFont"
    brand = "LMW" if "LMW" in fams else ui
    return ui, brand


# ---------------------------------------------------------------- drives
def removable_drives():
    """[(root, label text)] for removable drives (SD card readers, USB sticks)."""
    out = []
    try:
        k32 = ctypes.windll.kernel32
    except AttributeError:
        return out
    mask = k32.GetLogicalDrives()
    for i, letter in enumerate(string.ascii_uppercase):
        if not mask & (1 << i):
            continue
        root = letter + ":\\"
        if k32.GetDriveTypeW(root) != 2:           # DRIVE_REMOVABLE
            continue
        out.append((root, describe_drive(root)))
    return out


def is_removable(root):
    try:
        return ctypes.windll.kernel32.GetDriveTypeW(root) == 2
    except AttributeError:
        return False


def drive_info(root):
    """(label, filesystem, total bytes) or None when there is no card in it."""
    try:
        k32 = ctypes.windll.kernel32
    except AttributeError:
        return None
    label = ctypes.create_unicode_buffer(261)
    fs = ctypes.create_unicode_buffer(261)
    if not k32.GetVolumeInformationW(root, label, 261, None, None, None, fs, 261):
        return None
    total = ctypes.c_ulonglong(0)
    k32.GetDiskFreeSpaceExW(root, None, ctypes.byref(total), None)
    return label.value, fs.value, total.value


def describe_drive(root):
    info = drive_info(root)
    if not info:
        return "%s  (no card)" % root
    label, fs, total = info
    return "%s  %s  (%s, %.1f GB)" % (root, label or "SD card", fs, total / 1e9)


# ---------------------------------------------------------------- widgets
class Pill(tk.Canvas):
    """A rounded button drawn on a canvas: white filled (primary) or outlined."""

    def __init__(self, master, text, command, font, primary=True, width=120, height=36):
        super().__init__(master, width=width, height=height, bg=master["bg"], highlightthickness=0, cursor="hand2")
        self.text, self.command, self.font, self.primary = text, command, font, primary
        self.w, self.h = width, height
        self.enabled = True
        self.hover = False
        self.bind("<Enter>", lambda e: self._set_hover(True))
        self.bind("<Leave>", lambda e: self._set_hover(False))
        self.bind("<ButtonRelease-1>", self._click)
        self.draw()

    def _set_hover(self, on):
        self.hover = on
        self.draw()

    def _click(self, _e):
        if self.enabled and self.command:
            self.command()

    def set_enabled(self, on, text=None):
        self.enabled = on
        if text:
            self.text = text
        self.config(cursor="hand2" if on else "arrow")
        self.draw()

    def draw(self):
        self.delete("all")
        w, h, r = self.w, self.h, self.h / 2
        if self.primary:
            fill = (TEXT if not self.hover else "#dddddd") if self.enabled else "#3a3a3a"
            outline, fg = fill, (BG if self.enabled else "#777777")
        else:
            fill = "#1f1f1f" if self.hover and self.enabled else self["bg"]
            outline, fg = (TEXT if self.enabled else "#444444"), (TEXT if self.enabled else "#666666")
        pts = [r, 0, w - r, 0, w, 0, w, r, w, h - r, w, h, w - r, h, r, h, 0, h, 0, h - r, 0, r, 0, 0]
        # smooth polygon gives the rounded ends; a second inset one draws the outline
        self.create_polygon(pts, smooth=True, fill=outline, outline="")
        if not self.primary:
            i = 1.5
            inner = [r, i, w - r, i, w - i, i, w - i, r, w - i, h - r, w - i, h - i, w - r, h - i, r, h - i,
                     i, h - i, i, h - r, i, r, i, i]
            self.create_polygon(inner, smooth=True, fill=fill, outline="")
        self.create_text(w / 2, h / 2, text=self.text, fill=fg, font=self.font)


def card(parent, title, font_title):
    outer = tk.Frame(parent, bg=LINE, padx=1, pady=1)
    inner = tk.Frame(outer, bg=CARD, padx=16, pady=12)
    inner.pack(fill="both", expand=True)
    tk.Label(inner, text=title.upper(), bg=CARD, fg=MUTED, font=font_title, anchor="w").pack(fill="x", pady=(0, 6))
    return outer, inner


# ---------------------------------------------------------------- saved choices
SAVE_FILE = os.path.join(os.environ.get("APPDATA") or os.path.expanduser("~"), "LMW SD Card Converter", "choices.json")


def load_choices():
    """{"game": id, "dir": last folder, "picks": {game id: {folder: {file: path}}}}"""
    try:
        with open(SAVE_FILE, encoding="utf-8") as f:
            data = json.load(f)
        picks = {str(g): {str(p): {str(n): str(path) for n, path in files.items()} for p, files in profiles.items()}
                 for g, profiles in data["picks"].items()}
        return {"game": data.get("game"), "dir": str(data.get("dir") or ""), "picks": picks}
    except (OSError, ValueError, KeyError, AttributeError, TypeError):
        return {"game": None, "dir": "", "picks": {}}


def save_choices(data):
    try:
        os.makedirs(os.path.dirname(SAVE_FILE), exist_ok=True)
        with open(SAVE_FILE + ".new", "w", encoding="utf-8") as f:
            json.dump(data, f, indent=1)
        os.replace(SAVE_FILE + ".new", SAVE_FILE)
    except OSError:
        pass                                        # only a convenience: carry on without it


def on_card(root, folder):
    """The file numbers that already have a WAV in this folder of the card."""
    found = set()
    try:
        for name in os.listdir(os.path.join(root, "%02d" % folder)):
            digits = name[:3]
            if name.lower().endswith(".wav") and digits.isdigit() and not name[3:4].isdigit():
                found.add(int(digits))
    except (OSError, ValueError):
        pass
    return found


# ---------------------------------------------------------------- app
class App:
    def __init__(self, root):
        self.root = root
        self.q = queue.Queue()
        self.busy = False
        self.drive_names = {}
        self.games, problems = conv.load_games()
        self.saved = load_choices()
        self.game = next((g for g in self.games if g["id"] == self.saved["game"]), self.games[0] if self.games else None)
        self.folder = 0                             # the chosen profile's folder on the card
        self.tab = {}                               # profile folder -> its button
        self.rows = {}                              # file number -> widgets of that event's row
        self.present = set()                        # file numbers already on the card for this profile
        self.results = {}                           # (folder, file) -> None written, or the error text
        self.converting = []
        ui, brand = pick_font(root)
        self.f_body = (ui, 10)
        self.f_small = (ui, 9)
        self.f_label = (ui, 8, "bold")
        self.f_button = (ui, 9, "bold")
        self.f_big = (ui, 12, "bold")
        self.f_brand = (brand, 15)

        root.title("LMW SD Card Converter")
        root.configure(bg=BG)
        room = root.winfo_screenheight() - 90       # what the taskbar and title bar leave
        root.minsize(760, min(720, room))
        root.geometry("840x%d" % min(940, room))
        self._style()

        wrap = tk.Frame(root, bg=BG, padx=24, pady=14)
        wrap.pack(fill="both", expand=True)

        # header
        head = tk.Frame(wrap, bg=BG)
        head.pack(fill="x", pady=(0, 12))
        try:
            self.logo = tk.PhotoImage(data=LOGO_PNG)
            self.logo_small = self.logo.subsample(3, 3)
            root.iconphoto(True, self.logo.subsample(4, 4))
            tk.Label(head, image=self.logo_small, bg=BG).pack(side="left", padx=(0, 16))
        except tk.TclError:
            self.logo = None
        words = tk.Frame(head, bg=BG)
        words.pack(side="left")
        tk.Label(words, text="SD CARD CONVERTER", bg=BG, fg=TEXT, font=self.f_brand).pack(anchor="w")
        tk.Label(words, text="Pick a sound for each event, then make a card the LMW board can play", bg=BG, fg=MUTED,
                 font=self.f_body).pack(anchor="w", pady=(2, 0))

        # bottom first, so a small window shrinks the event list and never hides Convert
        bottom = tk.Frame(wrap, bg=BG)
        bottom.pack(side="bottom", fill="x")
        self.go = Pill(bottom, "Convert", self.start, self.f_big, primary=True, width=150, height=42)
        self.go.pack(side="right")
        self.status = tk.Label(bottom, text="", bg=BG, fg=MUTED, font=self.f_body, anchor="w", justify="left", wraplength=540)
        self.status.pack(side="left", fill="x", expand=True)
        self.progress = ttk.Progressbar(wrap, style="Dark.Horizontal.TProgressbar", mode="determinate")
        self.progress.pack(side="bottom", fill="x", pady=(0, 10))

        # card
        box, inner = card(wrap, "3  SD card", self.f_label)
        box.pack(side="bottom", fill="x", pady=(0, 10))
        row = tk.Frame(inner, bg=CARD)
        row.pack(fill="x")
        self.dst = tk.StringVar()
        self.dst_box = ttk.Combobox(row, textvariable=self.dst, style="Dark.TCombobox", font=self.f_body)
        self.dst_box.pack(side="left", fill="x", expand=True, ipady=2)
        for event in ("<<ComboboxSelected>>", "<FocusOut>", "<Return>"):
            self.dst_box.bind(event, lambda e: self.check_dest())
        Pill(row, "Refresh", self.refresh_drives, self.f_button, primary=False, width=90, height=32).pack(side="left", padx=(10, 0))
        self.dst_note = tk.Label(inner, text="", bg=CARD, fg=MUTED, font=self.f_small, anchor="w", justify="left", wraplength=680)
        self.dst_note.pack(fill="x", pady=(6, 0))

        # game + profile
        box, inner = card(wrap, "1  Game and sound profile", self.f_label)
        box.pack(fill="x", pady=(0, 10))
        self.game_box = ttk.Combobox(inner, state="readonly", style="Dark.TCombobox", font=self.f_body,
                                     values=[g["name"] for g in self.games])
        self.game_box.pack(fill="x", ipady=2)
        self.game_box.bind("<<ComboboxSelected>>", lambda e: self.pick_game(self.games[self.game_box.current()]))
        self.tabs = tk.Frame(inner, bg=CARD)
        self.tabs.pack(fill="x", pady=(10, 0))
        self.profile_note = tk.Label(inner, text="", bg=CARD, fg=MUTED, font=self.f_small, anchor="w", justify="left", wraplength=680)
        self.profile_note.pack(fill="x", pady=(6, 0))

        # events
        box, inner = card(wrap, "2  Sounds", self.f_label)
        box.pack(fill="both", expand=True, pady=(0, 10))
        tools = tk.Frame(inner, bg=CARD)
        tools.pack(side="bottom", fill="x", pady=(8, 0))
        self.fill_btn = Pill(tools, "Fill from numbered folder", self.fill_from_folder, self.f_button, primary=False, width=190, height=30)
        self.fill_btn.pack(side="left")
        tk.Label(tools, text="For an old music card, or files named 001, 002...", bg=CARD, fg=MUTED,
                 font=self.f_small).pack(side="left", padx=(10, 0))
        self.canvas = tk.Canvas(inner, bg=CARD, highlightthickness=0, height=150)
        sb = ttk.Scrollbar(inner, orient="vertical", command=self.canvas.yview, style="Dark.Vertical.TScrollbar")
        self.canvas.configure(yscrollcommand=sb.set)
        sb.pack(side="right", fill="y")
        self.canvas.pack(side="left", fill="both", expand=True)
        self.list = tk.Frame(self.canvas, bg=CARD)
        win = self.canvas.create_window(0, 0, window=self.list, anchor="nw")
        self.list.bind("<Configure>", lambda e: self.canvas.configure(scrollregion=(0, 0, e.width, e.height)))
        self.canvas.bind("<Configure>", lambda e: self.canvas.itemconfigure(win, width=e.width - 8))
        root.bind("<MouseWheel>", self._wheel)

        self.ffmpeg = conv.find_ffmpeg()
        self.refresh_drives()
        if self.game:
            self.pick_game(self.game)
        if not self.ffmpeg:
            self.set_status("ffmpeg isn't installed. Install it (winget install ffmpeg), then restart this.", BAD)
        elif problems:
            self.set_status("Game file skipped: " + "; ".join(problems), BAD)
        elif not self.games:
            self.set_status("No game files found in " + conv.GAMES_DIR, BAD)

    # ------------------------------------------------------------ styling
    def _style(self):
        s = ttk.Style(self.root)
        s.theme_use("clam")
        s.configure("Dark.Horizontal.TProgressbar", troughcolor=FIELD, background=TEXT, bordercolor=BG,
                    lightcolor=TEXT, darkcolor=TEXT, thickness=6)
        # a thin thumb with no arrows
        s.layout("Dark.Vertical.TScrollbar", [("Vertical.Scrollbar.trough", {"sticky": "ns", "children": [
            ("Vertical.Scrollbar.thumb", {"expand": "1", "sticky": "nswe"})]})])
        s.configure("Dark.Vertical.TScrollbar", background="#3a3a3a", troughcolor=FIELD, bordercolor=FIELD,
                    lightcolor="#3a3a3a", darkcolor="#3a3a3a", gripcount=0, width=8)
        s.map("Dark.Vertical.TScrollbar", background=[("active", "#555555")])
        s.configure("Dark.TCombobox", fieldbackground=FIELD, background=FIELD, foreground=TEXT, arrowcolor=TEXT,
                    bordercolor=LINE, lightcolor=FIELD, darkcolor=FIELD, insertcolor=TEXT, padding=6)
        s.map("Dark.TCombobox", fieldbackground=[("disabled", FIELD), ("readonly", FIELD)],
              foreground=[("disabled", MUTED), ("readonly", TEXT)],
              selectbackground=[("readonly", FIELD), ("!focus", FIELD)], selectforeground=[("readonly", TEXT), ("!focus", TEXT)])
        self.root.option_add("*TCombobox*Listbox.background", FIELD)
        self.root.option_add("*TCombobox*Listbox.foreground", TEXT)
        self.root.option_add("*TCombobox*Listbox.selectBackground", "#333333")
        self.root.option_add("*TCombobox*Listbox.font", self.f_body)

    def _wheel(self, e):
        # only over the event list, and only when it doesn't all fit
        over = self.root.winfo_containing(e.x_root, e.y_root)
        if over and str(over).startswith(str(self.canvas)) and self.canvas.yview() != (0.0, 1.0):
            self.canvas.yview_scroll(-1 if e.delta > 0 else 1, "units")

    def set_status(self, text, color=MUTED):
        self.status.config(text=text, fg=color)

    # ------------------------------------------------------------ game, profile, sounds
    def picks(self, folder=None):
        """{file number as text: source path} of one profile of the chosen game."""
        return self.saved["picks"].setdefault(self.game["id"], {}).setdefault(str(folder or self.folder), {})

    def pick_game(self, game):
        if self.busy:
            return
        self.game = game
        if self.saved["game"] != game["id"]:
            self.saved["game"] = game["id"]
            save_choices(self.saved)
        self.results = {}
        self.game_box.current(self.games.index(game))
        self.game_box.selection_clear()
        self.set_status("")

        for w in self.tabs.winfo_children() + self.list.winfo_children():
            w.destroy()
        self.tab, self.rows = {}, {}
        for i, p in enumerate(game["profiles"]):
            t = Pill(self.tabs, p["name"], lambda f=p["folder"]: self.pick_profile(f), self.f_button, primary=False, width=164, height=32)
            t.grid(row=i // 4, column=i % 4, padx=(0, 8), pady=(0, 4))
            self.tab[p["folder"]] = t
        group = None
        for ev in game["events"]:
            if ev.get("group") != group:
                group = ev.get("group")
                if group:
                    tk.Label(self.list, text=group, bg=CARD, fg=TEXT, font=self.f_big, anchor="w").pack(fill="x", pady=(8, 2))
            self._event_row(ev)
        self.canvas.yview_moveto(0)
        self.pick_profile(game["profiles"][0]["folder"])

    def _event_row(self, ev):
        n = ev["file"]
        row = tk.Frame(self.list, bg=CARD)
        row.pack(fill="x", pady=3)
        row.columnconfigure(0, minsize=330)
        row.columnconfigure(1, weight=1)
        left = tk.Frame(row, bg=CARD)
        left.grid(row=0, column=0, sticky="w")
        tk.Label(left, text=ev["name"], bg=CARD, fg=TEXT, font=self.f_body, anchor="w").pack(anchor="w")
        if ev.get("hint"):
            tk.Label(left, text=ev["hint"], bg=CARD, fg=MUTED, font=self.f_small, anchor="w", justify="left", wraplength=310).pack(anchor="w")
        name = tk.Label(row, bg=FIELD, font=self.f_small, anchor="w", padx=8, pady=6, width=10)
        name.grid(row=0, column=1, sticky="ew", padx=(0, 8))
        browse = Pill(row, "Browse", lambda: self.browse(ev), self.f_button, primary=False, width=80, height=30)
        browse.grid(row=0, column=2)
        clear = Pill(row, "Clear", lambda: self.set_pick(n, None), self.f_button, primary=False, width=64, height=30)
        clear.grid(row=0, column=3, padx=(6, 0))
        self.rows[n] = {"frame": row, "name": name, "browse": browse, "clear": clear}

    def pick_profile(self, folder):
        self.folder = folder
        self.look_at_card()
        self.show()

    def look_at_card(self):
        self.present = on_card(self.dest_root(), self.folder) if self.dest_ok() else set()

    def show(self):
        """Redraws the tabs and every event's file for the chosen profile."""
        if not self.tab:                            # nothing loaded (yet)
            self.update_state()
            return
        for p in self.game["profiles"]:
            t, count = self.tab[p["folder"]], len(self._tracks_of(p["folder"]))
            t.primary = p["folder"] == self.folder
            t.text = "%s  (%d)" % (p["name"], count) if count else p["name"]
            t.draw()
        profile = next(p for p in self.game["profiles"] if p["folder"] == self.folder)
        text = "On the board's page this is %s." % profile["mode"] if profile.get("mode") else ""
        self.profile_note.config(text=profile.get("note") or text, fg=WARN if profile.get("note") else MUTED)
        for n in self.rows:
            self.show_row(n)
        self.update_state()

    def show_row(self, n):
        w = self.rows[n]
        path, result = self.picks().get(str(n)), self.results.get((self.folder, n), "")
        if path and not os.path.isfile(path):
            text, color = "Not found: " + os.path.basename(path), BAD
        elif path and result:
            text, color = "Failed: " + result, BAD
        elif path:
            text, color = os.path.basename(path), (OK if result is None else TEXT)
        elif n in self.present:
            text, color = "Keeps the sound already on the card", MUTED
        else:
            text, color = "No sound", "#777777"
        w["name"].config(text=text, fg=color)
        w["browse"].set_enabled(not self.busy)
        w["clear"].set_enabled(bool(path) and not self.busy)

    def browse(self, ev):
        current = self.picks().get(str(ev["file"]))
        start = os.path.dirname(current) if current else self.saved["dir"]
        path = filedialog.askopenfilename(
            title="Sound for: " + ev["name"], initialdir=start if os.path.isdir(start) else None,
            filetypes=[("Music and sounds", " ".join("*" + e for e in sorted(conv.AUDIO_EXT))), ("All files", "*.*")])
        if path:
            self.set_pick(ev["file"], os.path.normpath(path))

    def set_pick(self, number, path):
        if self.busy:
            return
        if path:
            self.picks()[str(number)] = path
            self.saved["dir"] = os.path.dirname(path)
        else:
            self.picks().pop(str(number), None)
        self.results.pop((self.folder, number), None)
        save_choices(self.saved)
        self.set_status("")
        self.show()

    def fill_from_folder(self):
        if self.busy or not self.game:
            return
        src = filedialog.askdirectory(title="Folder with numbered music (or the old music card)")
        if src:
            self.fill_from(os.path.normpath(src))

    def fill_from(self, src):
        """Takes files named 001..., either loose (this profile) or in the card's numbered folders (each its own profile)."""
        tracks, _dupes = conv.find_tracks(src)
        loose = [(self.folder, n, p) for _f, n, p in tracks if os.path.dirname(p) == src]
        used = 0
        for folder, number, path in loose or tracks:
            if folder in self.tab and number in self.rows:
                self.picks(folder)[str(number)] = path
                self.results.pop((folder, number), None)
                used += 1
        if used:
            self.saved["dir"] = src
            save_choices(self.saved)
            self.set_status("%d sound(s) filled in." % used)
        else:
            self.set_status("Nothing in that folder matches this game's events (names must start with a number, like 001.mp3).", WARN)
        self.show()

    def _tracks_of(self, folder):
        picks = self.picks(folder)
        return [(folder, n, picks[str(n)]) for n in self.rows if str(n) in picks]

    def tracks(self):
        """[(folder, file number, source path)] for every profile of the chosen game."""
        return [t for folder in self.tab for t in self._tracks_of(folder)]

    # ------------------------------------------------------------ destination
    def refresh_drives(self):
        if self.busy:
            return
        drives = removable_drives()
        current = self.dst.get()
        picked = self.drive_names.get(current)      # a drive from the list: its card may have changed
        self.drive_names = {d: r for r, d in drives}
        self.dst_box["values"] = [d for _r, d in drives]
        if picked or not current:
            same = [d for r, d in drives if r == picked]
            self.dst.set((same or [d for _r, d in drives] or [""])[0])
        self.check_dest()

    def dest_root(self):
        """The drive picked from the list ("E:\\"), a bare "E:" typed in, or else the text as a folder path."""
        text = self.dst.get().strip()
        if text in self.drive_names:
            return self.drive_names[text]
        if len(text) == 2 and text[1] == ":" or len(text) == 3 and text[1:] in (":\\", ":/"):
            return text[0].upper() + ":\\"
        return os.path.normpath(text) if text else ""

    def check_dest(self):
        if self.busy:
            return
        root = self.dest_root()
        if not root:
            self.dst_note.config(text="Put the SD card in the PC's card reader, then press Refresh.", fg=WARN)
        elif len(root) == 3 and root[1] == ":":
            info = drive_info(root)
            if not is_removable(root):
                self.dst_note.config(text="%s isn't a removable drive. Pick the SD card, or a folder." % root, fg=BAD)
            elif not info:
                self.dst_note.config(text="No card in %s." % root, fg=WARN)
            elif info[1].upper() != "FAT32":
                self.dst_note.config(text="This card is %s. The board needs FAT32: format it first (Windows only offers FAT32 for cards up to 32 GB)." % info[1], fg=WARN)
            else:
                self.dst_note.config(text="FAT32: ready. The sounds you picked replace the ones on the card; nothing else is touched.", fg=OK)
        elif os.path.isdir(root):
            self.dst_note.config(text="Writing to a folder; copy its contents to the card's top level afterwards.", fg=MUTED)
        else:
            self.dst_note.config(text="That place doesn't exist.", fg=BAD)
        self.look_at_card()
        self.show()

    def dest_ok(self):
        root = self.dest_root()
        if len(root) == 3 and root[1] == ":":
            return is_removable(root) and drive_info(root) is not None
        return bool(root) and os.path.isdir(root)

    # ------------------------------------------------------------ convert
    def update_state(self):
        ready = not self.busy and bool(self.tracks()) and bool(self.ffmpeg) and self.dest_ok()
        self.go.set_enabled(ready, "Converting..." if self.busy else "Convert")
        self.fill_btn.set_enabled(not self.busy)
        self.game_box.config(state="disabled" if self.busy else "readonly")
        self.dst_box.config(state="disabled" if self.busy else "normal")

    def start(self):
        tracks = self.tracks()
        if self.busy or not tracks or not self.dest_ok():
            self.show()
            return
        missing = [t for t in tracks if not os.path.isfile(t[2])]
        if missing:
            self.pick_profile(missing[0][0])
            self.canvas.yview_moveto(self.rows[missing[0][1]]["frame"].winfo_y() / max(1, self.list.winfo_height()))
            self.set_status("%d sound file(s) can't be found. Browse for them again, or press Clear." % len(missing), BAD)
            return
        dst = self.dest_root()
        self.busy = True
        self.converting, self.results = tracks, {}
        self.progress.configure(maximum=len(tracks), value=0)
        self.set_status("Converting 1 of %d..." % len(tracks))
        self.show()
        threading.Thread(target=self.worker, args=(tracks, dst), daemon=True).start()
        self.root.after(100, self.poll)

    def worker(self, tracks, dst):
        problem = None
        try:
            for i, err in conv.convert_tracks(self.ffmpeg, tracks, dst):
                self.q.put(("done", i, err))
        except Exception as e:                      # never leave the window stuck on "Converting..."
            problem = str(e) or type(e).__name__
        self.q.put(("finished", problem))

    def poll(self):
        try:
            while True:
                msg = self.q.get_nowait()
                total = len(self.converting)
                if msg[0] == "done":
                    folder, number, _path = self.converting[msg[1]]
                    self.results[(folder, number)] = msg[2]
                    self.progress.configure(value=msg[1] + 1)
                    self.set_status("Converting %d of %d..." % (min(msg[1] + 2, total), total))
                    if folder == self.folder:
                        self.show_row(number)
                else:
                    self.finished(msg[1])
                    return
        except queue.Empty:
            pass
        self.root.after(100, self.poll)

    def finished(self, problem):
        self.busy = False
        total = len(self.converting)
        ok = sum(1 for err in self.results.values() if err is None)
        failed = [folder for (folder, _n), err in self.results.items() if err]
        if failed:
            self.folder = failed[0]
        self.check_dest()
        if problem:
            self.set_status("Stopped after %d of %d: %s" % (ok, total, problem), BAD)
        elif failed:
            self.set_status("%d of %d written; the red ones failed." % (ok, total), WARN)
        else:
            self.set_status("Done: %d sound(s) written. Put the card in the board, then pick the mode on its page." % ok, OK)


def main():
    try:
        ctypes.windll.shcore.SetProcessDpiAwareness(1)   # sharp text on high-DPI screens
    except (AttributeError, OSError):
        pass
    root = tk.Tk()
    App(root)
    root.mainloop()


if __name__ == "__main__":
    main()
