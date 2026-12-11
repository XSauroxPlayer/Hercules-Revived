r"""Builds the game folder from the original disc images, read directly (no mounting, no installer).

    python tools/build.py [--out game] [--quality 6]

Discs (BIN/CUE, MODE1/2352 data track + one CD audio track, see NOTES.md):
    Disney_Hercules_Action_Game_ITA.bin/.cue   Italian
    HERCULES_ENG.bin/.cue                      English
Each disc holds the game in DATA\DATA32.Z (InstallShield 3 archive: HERCULES.EXE, HERCULES.FS, ENG1.DLL, ENG3.DLL,
TITLE.DLL, HERCULES.HLP) and the films in DATA\*.ETV, read from the CD while playing. The CD audio track (the music,
34 minutes, the same on both discs) becomes music\track02.ogg.

Layout of the game folder:
    it\, en\           the installed game of each language (what the installer copies) and its own films;
                       help\ = HERCULES.HLP as HTML pages (Windows 11 has no WinHelp; F1 opens them)
    data\              the films that are the same on both discs
    music\track02.ogg  the CD audio
The port's files (ddraw.dll, launcher, ini) are copied by build.bat. A disc that is missing is skipped.
"""
import argparse
import hashlib
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hlp2html  # noqa: E402
import isz  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
RAW = 2352
DISCS = {"it": "Disney_Hercules_Action_Game_ITA.cue", "en": "HERCULES_ENG.cue"}
GAME_FILES = {"HERCULES.EXE", "HERCULES.FS", "ENG1.DLL", "ENG3.DLL", "TITLE.DLL", "HERCULES.HLP"}


class Disc:
    """A BIN/CUE image: the files of track 1 (ISO 9660 in MODE1/2352 sectors) and the CD audio of track 2."""

    def __init__(self, cue):
        text = cue.read_text(errors="replace")
        self.bin = cue.parent / re.search(r'FILE "([^"]+)"', text).group(1)
        m = re.search(r"TRACK 02 AUDIO\s+(?:INDEX 00 [\d:]+\s+)?INDEX 01 (\d+):(\d+):(\d+)", text)
        if "MODE1/2352" not in text or not m:
            raise ValueError(f"{cue}: expected a MODE1/2352 data track and an audio track 2")
        self.audio_lba = (int(m[1]) * 60 + int(m[2])) * 75 + int(m[3])
        self.f = open(self.bin, "rb")
        self.files = {}
        vd = self.read(16, 2048)
        if vd[1:6] != b"CD001":
            raise ValueError(f"{self.bin}: no ISO 9660 volume")
        root = vd[156:190]
        self._walk(struct.unpack_from("<I", root, 2)[0], struct.unpack_from("<I", root, 10)[0], "")

    def read(self, lba, size):
        out = bytearray()
        for i in range((size + 2047) // 2048):
            self.f.seek((lba + i) * RAW + 16)
            out += self.f.read(2048)
        return bytes(out[:size])

    def file(self, path):
        lba, size = self.files[path]
        return self.read(lba, size)

    def _walk(self, lba, size, prefix):
        data = self.read(lba, size)
        pos = 0
        while pos < len(data):
            n = data[pos]
            if n == 0:  # records do not cross sectors
                pos = (pos // 2048 + 1) * 2048
                continue
            rec = data[pos:pos + n]
            pos += n
            extent, length, flags, name_len = (struct.unpack_from("<I", rec, 2)[0], struct.unpack_from("<I", rec, 10)[0],
                                               rec[25], rec[32])
            raw = rec[33:33 + name_len]
            if raw in (b"\0", b"\1"):
                continue
            name = raw.decode("latin-1").split(";")[0].rstrip(".")
            if flags & 2:
                self._walk(extent, length, prefix + name + "/")
            else:
                self.files[prefix + name] = (extent, length)

    def pcm(self):
        """track 2: raw 44.1 kHz 16-bit stereo PCM"""
        self.f.seek(self.audio_lba * RAW)
        return self.f.read()


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists() or path.stat().st_size != len(data) or path.read_bytes() != data:
        path.write_bytes(data)
        return True
    return False


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", type=Path, default=ROOT / "game")
    ap.add_argument("--quality", type=int, default=6, help="Ogg Vorbis quality of the music, 0-10 (default 6)")
    args = ap.parse_args()
    out = args.out

    discs = {lang: Disc(ROOT / cue) for lang, cue in DISCS.items() if (ROOT / cue).exists()}
    if not discs:
        print("no disc image found (see the list at the top of tools/build.py)", file=sys.stderr)
        return 1

    for lang, disc in discs.items():
        n = 0
        for path, size, packed in isz.entries(disc.file("DATA/DATA32.Z")):
            if path.upper() not in GAME_FILES:
                continue
            dst = out / lang / path.upper()
            if dst.exists() and dst.stat().st_size == size:
                continue
            raw = isz.explode(packed)
            if len(raw) != size:
                raise ValueError(f"{lang}: {path} unpacked to {len(raw)} bytes, expected {size}")
            write(dst, raw)
            n += 1
        missing = GAME_FILES - {p.name.upper() for p in (out / lang).iterdir()}
        if missing:
            print(f"{lang}: missing from DATA32.Z: {', '.join(sorted(missing))}", file=sys.stderr)
            return 1
        print(f"{out / lang}: {n} files unpacked from DATA32.Z")
        hlp2html.LANG = lang
        hlp2html.convert(str(out / lang / "HERCULES.HLP"), str(out / lang / "help"))

    # films: the same bytes on every disc -> data\, else <lang>\data\
    films = {}
    for lang, disc in discs.items():
        for path in disc.files:
            if path.startswith("DATA/") and path.endswith(".ETV"):
                films.setdefault(path[5:].lower(), {})[lang] = hashlib.md5(disc.file(path)).hexdigest()
    for name, by_lang in sorted(films.items()):
        shared = len(by_lang) == len(discs) and len(set(by_lang.values())) == 1
        for lang in by_lang:
            dst = out / "data" / name if shared else out / lang / "data" / name
            write(dst, discs[lang].file("DATA/" + name.upper()))
            if shared:
                break
    print(f"{len(films)} films")

    ffmpeg = shutil.which("ffmpeg")
    dst = out / "music" / "track02.ogg"
    if not dst.exists():
        if not ffmpeg:
            print("ffmpeg not found: the music (CD audio) was not converted", file=sys.stderr)
            return 1
        pcm = next(iter(discs.values())).pcm()
        dst.parent.mkdir(parents=True, exist_ok=True)
        part = dst.with_suffix(".part.ogg")
        subprocess.run([ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-f", "s16le", "-ar", "44100", "-ac", "2",
                        "-i", "-", "-c:a", "libvorbis", "-q:a", str(args.quality), str(part)], input=pcm, check=True)
        part.replace(dst)
        print(f"{dst.name}: {len(pcm) / 176400:.1f} s, {dst.stat().st_size // 1024} KB")
    return 0


if __name__ == "__main__":
    sys.exit(main())
