"""
convert_sd_card.py - makes a music card for the S3 MPU board.

The board plays WAV files only (16-bit PCM). This turns a folder of music
(MP3, WAV, FLAC, OGG, M4A... anything ffmpeg reads) into the card layout
the firmware looks for:

    /<profile>/<event>.wav, e.g. /01/001.wav

The profiles and events of each game are listed in games/<game>.json; the
window version picks from that list, so nothing needs a number in its name.

This command-line version matches source files by the number at the start of their name, so an
old music card's "/01/001.mp3" or "/01/001 Theme.mp3" becomes "/01/001.wav".
Files loose in the source folder (not in a numbered folder) go to /01.

Usage (ffmpeg must be installed):
    python convert_sd_card.py <source folder or old card> <new card, e.g. E:\\>
or double-click convert_sd_card_gui.pyw for the window version.

Format the new card FAT32 first. Existing WAVs with the same name are
overwritten; nothing else on the card is touched.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

AUDIO_EXT = {".mp3", ".wav", ".flac", ".ogg", ".m4a", ".aac", ".wma"}

GAMES_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "games")


def check_game(game):
    """Raises ValueError when a game file can't be used."""
    if not isinstance(game, dict):
        raise ValueError("not a game file")
    for key in ("id", "name", "profiles", "events"):
        if not game.get(key):
            raise ValueError('"%s" is missing' % key)
    if not isinstance(game["id"], str) or not isinstance(game["name"], str):
        raise ValueError("id and name must be text in quotes")
    for items, key, top in ((game["profiles"], "folder", 99), (game["events"], "file", 255)):
        if not isinstance(items, list) or not all(isinstance(i, dict) for i in items):
            raise ValueError("profiles and events must be lists of { } entries")
        seen = set()
        for item in items:
            n = item.get(key)
            if type(n) is not int or not 1 <= n <= top:
                raise ValueError('"%s" must be a number from 1 to %d' % (key, top))
            if n in seen:
                raise ValueError('"%s" %d is used twice' % (key, n))
            if not item.get("name"):
                raise ValueError('"%s" %d has no name' % (key, n))
            seen.add(n)


def load_games(folder=GAMES_DIR):
    """([game, ...] sorted by name, [problem text, ...]) from the .json files in the games folder."""
    games, problems, ids = [], [], set()
    for name in sorted(os.listdir(folder)) if os.path.isdir(folder) else []:
        if not name.lower().endswith(".json"):
            continue
        try:
            with open(os.path.join(folder, name), encoding="utf-8-sig") as f:
                game = json.load(f)
            check_game(game)
            if game["id"] in ids:
                raise ValueError('another game already uses the id "%s"' % game["id"])
        except (OSError, ValueError) as e:
            problems.append("%s: %s" % (name, e))
            continue
        ids.add(game["id"])
        games.append(game)
    return sorted(games, key=lambda g: g["name"].lower()), problems


def find_ffmpeg():
    """Path to ffmpeg, or None."""
    exe = shutil.which("ffmpeg")
    if exe:
        return exe
    winget = os.path.expandvars(r"%LOCALAPPDATA%\Microsoft\WinGet\Packages")
    if os.path.isdir(winget):
        for root, _dirs, files in os.walk(winget):
            if "ffmpeg.exe" in files:
                return os.path.join(root, "ffmpeg.exe")
    return None


def find_tracks(src):
    """[(folder number, file number, source path)], first of each number only, plus skipped duplicates."""
    found, dupes, seen = [], [], set()
    for root, dirs, files in os.walk(src):
        dirs.sort()
        rel = os.path.relpath(root, src)
        if rel == ".":
            folder = 1
        else:
            top = rel.split(os.sep)[0]
            if not re.fullmatch(r"\d{1,2}", top) or int(top) == 0:
                continue                    # not a numbered folder
            folder = int(top)
        for name in sorted(files):
            stem, ext = os.path.splitext(name)
            m = re.match(r"(\d{1,4})", stem)
            if ext.lower() not in AUDIO_EXT or not m:
                continue
            number = int(m.group(1))
            if not 1 <= number <= 255:
                continue
            path = os.path.join(root, name)
            if (folder, number) in seen:
                dupes.append(path)
            else:
                seen.add((folder, number))
                found.append((folder, number, path))
    return found, dupes


def target_path(dst, folder, number):
    return os.path.join(dst, "%02d" % folder, "%03d.wav" % number)


def convert_one(ffmpeg, path, out):
    """Converts one file to a 44.1 kHz 16-bit WAV with no tags. Returns an error text or None.

    Stereo stays stereo (anything with more channels is folded down to stereo):
    the board mixes to its one speaker itself, and the file still sounds right on
    a PC. The new file only replaces an old one once it is complete. Rate changes use the SoX resampler; the step down to 16 bits is dithered.
    """
    os.makedirs(os.path.dirname(out), exist_ok=True)
    part = out + ".part"
    cmd = [ffmpeg, "-v", "error", "-y", "-i", path, "-map", "0:a:0",
           "-af", "aresample=44100:resampler=soxr:precision=28:dither_method=triangular,"
                  "aformat=sample_fmts=s16:channel_layouts=mono|stereo",
           "-c:a", "pcm_s16le", "-map_metadata", "-1", "-fflags", "+bitexact", "-f", "wav", part]
    flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)   # no console flashing up from the GUI
    r = subprocess.run(cmd, capture_output=True, text=True, creationflags=flags)
    if r.returncode != 0:
        if os.path.exists(part):
            os.remove(part)
        return (r.stderr.strip() or "ffmpeg failed").splitlines()[-1]
    os.replace(part, out)
    return None


def _same(path):
    return os.path.normcase(os.path.realpath(path))


def convert_tracks(ffmpeg, tracks, dst):
    """Converts [(folder, number, source path)] to dst. Yields (index, error or None) after each.

    A source that is itself on the card under a name about to be written (two
    songs swapped, say) is copied aside first, so it can't be overwritten unread.
    """
    targets = {_same(target_path(dst, f, n)) for f, n, _ in tracks}
    with tempfile.TemporaryDirectory() as tmp:
        aside = {}
        for _f, _n, path in tracks:
            key = _same(path)
            if key in targets and key not in aside and os.path.isfile(path):
                aside[key] = shutil.copyfile(path, os.path.join(tmp, "%d.src" % len(aside)))
        for i, (folder, number, path) in enumerate(tracks):
            try:
                err = convert_one(ffmpeg, aside.get(_same(path), path), target_path(dst, folder, number))
            except OSError as e:
                err = str(e)
            yield i, err


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src, dst = sys.argv[1], sys.argv[2]
    if not os.path.isdir(src):
        sys.exit("Source folder not found: " + src)
    ffmpeg = find_ffmpeg()
    if not ffmpeg:
        sys.exit("ffmpeg not found. Install it (winget install ffmpeg) and try again.")
    tracks, dupes = find_tracks(src)
    for path in dupes:
        print("skipped %s (same number as another file)" % path)
    if not tracks:
        sys.exit("No numbered music files found in " + src)
    ok = 0
    for i, err in convert_tracks(ffmpeg, tracks, dst):
        folder, number, path = tracks[i]
        out = target_path(dst, folder, number)
        if err:
            print("FAILED  %s: %s" % (path, err))
        else:
            ok += 1
            print("%-40s -> %s" % (os.path.basename(path), os.path.relpath(out, dst)))
    print("\n%d file(s) written. On the board's page: Music tab, pick Mode 1." % ok)


if __name__ == "__main__":
    main()
