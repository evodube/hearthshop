"""Reading and writing Skyrim SE plugins (.esm / .esp), just enough for make_esp.py.

Reading: every record of the types asked for, with its subrecords (compressed records unpacked), and the CELL
children groups (each cell's persistent and temporary references and its navmeshes).
Writing: records and groups, with form version 44 and a 1.70 header, so the plugin loads on 1.5.97 and up.
"""
import os
import struct
import zlib

COMPRESSED = 0x00040000


class Sub:
    __slots__ = ("tag", "data")

    def __init__(self, tag, data):
        self.tag = tag
        self.data = data

    def __repr__(self):
        return f"<{self.tag} {len(self.data)}b>"


class Record:
    __slots__ = ("tag", "flags", "formid", "vc", "version", "unk", "subs")

    def __init__(self, tag, flags, formid, subs, vc=0, version=44, unk=0):
        self.tag = tag
        self.flags = flags
        self.formid = formid
        self.subs = subs
        self.vc = vc
        self.version = version
        self.unk = unk

    def get(self, tag):
        for s in self.subs:
            if s.tag == tag:
                return s.data
        return None

    def all(self, tag):
        return [s.data for s in self.subs if s.tag == tag]

    @property
    def edid(self):
        d = self.get("EDID")
        return d.rstrip(b"\0").decode("cp1252", "replace") if d else ""

    @property
    def model(self):
        d = self.get("MODL")
        return d.rstrip(b"\0").decode("cp1252", "replace") if d else ""

    def obnd(self):
        d = self.get("OBND")
        return struct.unpack("<6h", d) if d and len(d) == 12 else (0, 0, 0, 0, 0, 0)

    def copy(self, formid=None):
        # the form version stays the original's: how the game reads some subrecords (MODT's texture hashes, among
        # others) depends on it
        return Record(self.tag, self.flags & ~COMPRESSED, self.formid if formid is None else formid,
                      [Sub(s.tag, bytes(s.data)) for s in self.subs], 0, self.version, 0)


def parse_subs(data):
    subs = []
    i = 0
    big = None
    while i + 6 <= len(data):
        tag = data[i:i + 4].decode("ascii", "replace")
        size = struct.unpack_from("<H", data, i + 4)[0]
        i += 6
        if tag == "XXXX":
            big = struct.unpack_from("<I", data, i)[0]
            i += size
            continue
        if big is not None:
            size = big
            big = None
        subs.append(Sub(tag, data[i:i + size]))
        i += size
    return subs


class Cell:
    """A CELL record with its children: references (persistent and temporary) and navmeshes."""

    def __init__(self, rec):
        self.rec = rec
        self.persistent = []
        self.temporary = []


class Plugin:
    def __init__(self, path, types=("STAT", "FURN", "CONT", "DOOR", "LIGH", "MSTT", "ACTI", "MISC")):
        self.records = {}      # formid -> Record (the base objects asked for)
        self.by_type = {}
        self.cells = {}        # formid -> Cell (interior cells)
        self.world_refs = []   # every exterior REFR (for finding a shop's building and door): (worldspace, rec)
        self.ref_index = {}    # formid -> REFR record (interior and exterior)
        self.types = set(types)
        with open(path, "rb") as f:
            self.data = f.read()
        self.masters = []
        self._read()

    def _record_at(self, i):
        tag = self.data[i:i + 4].decode("ascii")
        size, flags, formid, _ts, vc, version, unk = struct.unpack_from("<IIIHHHH", self.data, i + 4)
        body = self.data[i + 24:i + 24 + size]
        if flags & COMPRESSED:
            body = zlib.decompress(body[4:])
        return Record(tag, flags, formid, parse_subs(body), vc, version, unk), i + 24 + size

    def _read(self):
        hdr, i = self._record_at(0)
        self.header = hdr
        self.masters = [d.rstrip(b"\0").decode() for d in hdr.all("MAST")]
        n = len(self.data)
        while i < n:
            i = self._group(i, None, None)

    def _group(self, i, cell, world):
        assert self.data[i:i + 4] == b"GRUP", f"expected a group at {i}"
        size, label, gtype = struct.unpack_from("<I4si", self.data, i + 4)
        end = i + size
        j = i + 24
        if gtype == 0:
            top = label.decode("ascii", "replace")
            if top not in self.types and top not in ("CELL", "WRLD"):
                return end  # not wanted: skip it whole
        while j < end:
            if self.data[j:j + 4] == b"GRUP":
                sub_type = struct.unpack_from("<i", self.data, j + 12)[0]
                sub_label = struct.unpack_from("<I", self.data, j + 8)[0]
                if sub_type == 6:  # a cell's children
                    c = self.cells.get(sub_label)
                    j = self._group(j, c, world)
                elif sub_type == 1:  # a worldspace's children
                    j = self._group(j, None, sub_label)
                elif sub_type in (8, 9):  # persistent / temporary children of the current cell
                    kind = "persistent" if sub_type == 8 else "temporary"
                    j = self._children(j, cell, world, kind)
                else:
                    j = self._group(j, cell, world)
                continue
            rec, j = self._record_at(j)
            if rec.tag in self.types:
                self.records[rec.formid] = rec
                self.by_type.setdefault(rec.tag, []).append(rec)
            elif rec.tag == "CELL" and world is None:
                flags = rec.get("DATA")
                if flags and flags[0] & 1:  # interior
                    self.cells[rec.formid] = Cell(rec)
            elif rec.tag == "CELL" and world is not None:
                pass
        return end

    def _children(self, i, cell, world, kind):
        size = struct.unpack_from("<I", self.data, i + 4)[0]
        end = i + size
        j = i + 24
        while j < end:
            if self.data[j:j + 4] == b"GRUP":
                j = self._children(j, cell, world, kind)
                continue
            rec, j = self._record_at(j)
            if rec.tag not in ("REFR", "NAVM", "ACHR"):
                continue
            if rec.tag == "REFR":
                self.ref_index[rec.formid] = rec
            if cell is not None:
                getattr(cell, kind).append(rec)
            elif world is not None and rec.tag == "REFR":
                self.world_refs.append((world, rec))
        return end


# ---------------------------------------------------------------- writing

def sub(tag, data):
    if len(data) > 0xFFFF:
        return b"XXXX" + struct.pack("<HI", 4, len(data)) + tag.encode() + struct.pack("<H", 0) + data
    return tag.encode() + struct.pack("<H", len(data)) + data


def zstr(s):
    return s.encode("cp1252") + b"\0"


# Skyrim.esm is localized: its records' names (FULL, DESC) are string IDs, 4 bytes, into its strings files. Copied
# into Hearthshop.esp (not localized) they were read as text: "Stone Chair" showed as a box and a 6. Each is put
# back as the name itself from Skyrim_English.STRINGS (read by load_strings); one that can't be found stops the build
LSTRINGS = {}


def load_strings(esm_path):
    """Skyrim_English.STRINGS, from Skyrim - Interface.bsa beside the master (its files stored uncompressed)."""
    bsa = os.path.join(os.path.dirname(esm_path), "Skyrim - Interface.bsa")
    if not os.path.exists(bsa):
        return {}
    with open(bsa, "rb") as f:
        magic, ver, off, flags, nfold, nfile, lfold, lfile, fflags = struct.unpack("<4sIIIIIIII", f.read(36))
        counts = []
        for _ in range(nfold):
            if ver == 105:
                _, cnt, _, _ = struct.unpack("<QIIQ", f.read(24))
            else:
                _, cnt, _ = struct.unpack("<QII", f.read(16))
            counts.append(cnt)
        entries = []
        for cnt in counts:
            n = f.read(1)[0]
            folder = f.read(n)[:-1].decode("latin1")
            for _ in range(cnt):
                _, size, o = struct.unpack("<QII", f.read(16))
                entries.append((folder, size, o))
        names = f.read(lfile).split(b"\0")
        for k, (folder, size, o) in enumerate(entries):
            if (folder + "\\" + names[k].decode("latin1")).lower() == "strings\\skyrim_english.strings":
                f.seek(o)
                data = f.read(size & 0x3FFFFFFF)
                break
        else:
            return {}
    cnt, _ = struct.unpack_from("<II", data, 0)
    base = 8 + cnt * 8
    out = {}
    for i in range(cnt):
        sid, o = struct.unpack_from("<II", data, 8 + i * 8)
        e = data.index(b"\0", base + o)
        out[sid] = data[base + o:e].decode("utf-8", errors="replace")
    return out


def _lstring(data):
    """A localized name's string ID (4 bytes that aren't a name of their own), or None."""
    if len(data) != 4:
        return None
    if data[-1] == 0 and all(32 <= c < 127 for c in data[:-1]):
        return None  # ("Bed": a name of three letters)
    return struct.unpack("<I", data)[0]


def record_bytes(rec):
    for s in rec.subs:
        if s.tag in ("FULL", "DESC"):
            sid = _lstring(s.data)
            if sid is not None:
                if sid not in LSTRINGS:
                    raise SystemExit(f"!! {rec.tag} {rec.formid:08X} ({rec.edid()}): its {s.tag} is Skyrim.esm's string {sid:X}, not in Skyrim_English.STRINGS")
                s.data = zstr(LSTRINGS[sid])
    body = b"".join(sub(s.tag, s.data) for s in rec.subs)
    return rec.tag.encode() + struct.pack("<IIIHHHH", len(body), rec.flags & ~COMPRESSED, rec.formid, 0, 0, rec.version, 0) + body


def group(label, payload, gtype=0):
    lab = label.encode() if isinstance(label, str) else label
    return b"GRUP" + struct.pack("<I4siHHI", 24 + len(payload), lab, gtype, 0, 0, 0) + payload


def header(masters, next_id, nrec, esl=True, author="evodube", desc=""):
    subs = [Sub("HEDR", struct.pack("<fII", 1.70, nrec, next_id)), Sub("CNAM", zstr(author))]
    if desc:
        subs.append(Sub("SNAM", zstr(desc)))
    for m in masters:
        subs.append(Sub("MAST", zstr(m)))
        subs.append(Sub("DATA", struct.pack("<Q", 0)))
    flags = 0x200 if esl else 0  # light (ESL-flagged ESP)
    return record_bytes(Record("TES4", flags, 0, subs))
