#!/usr/bin/env python3
"""Builds Hearthshop.esp from Skyrim.esm, and src/plugin/EspIds.h to match.

    python tools/make_esp.py --esm "C:/.../Skyrim Special Edition/Data/Skyrim.esm" --list   (what tools/picks.json matches)
    python tools/make_esp.py --esm "C:/.../Skyrim Special Edition/Data/Skyrim.esm"          (writes the plugin and the header)

What goes in (all new forms; nothing of the game's is changed):

  CELL x6   one room per interior shop kind, a copy of a vanilla shop's shell: its walls, floors, beams and lights, its
            room markers and portals, its navmesh (patched to the new cell), and its doors (the front one becomes the
            way out; the DLL takes you through it, so it has no teleport of its own). Its furniture and clutter are left
            behind, for the player to furnish. Plus a heading marker just inside the front door (where you arrive).
  NAVI      the navmesh info for those navmeshes (the vanilla entries, copied and patched), merged by the game.
  STAT x6   the building each of those shops has in the game (found from its front door), to put down outside.
  DOOR x6   its front door, put on the building by the DLL at the offset found here.
  CONT ...  the catalog's shelves, displays, counters, tables and storage: Hearthshop's own containers (empty) wearing
            the game's meshes, so whatever is put in them can be shown on them. Seats and decor are the game's own forms.

Header 1.70, form version 44: loads on 1.5.97 and up. ESL-flagged if it fits in a light plugin's 2048 forms.
"""
import argparse
import json
import math
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import esm  # noqa: E402
from esm import Record, Sub, zstr  # noqa: E402
import navfill  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KINDS = ["GeneralGoods", "Alchemy", "Jewelry", "Clothing", "Blacksmith", "Tavern"]
CATS = ["Shelf", "Display", "Counter", "Table", "Seat", "Storage", "Decor"]
XMARKER_HEADING = 0x00000034
SETTLE_FLOOR = 0x000D06CF  # WRIntCastleFloorWoodMid01Quad: something to stand on in the waiting room
NAVI_ID = 0x00012FB4
FIRST = 0x800
OVERFLOW = 0xD00   # forms that don't fit their shop's block (and after everything added last)
OWN = 0x01000000
NO_INVENTORY = ("Shelf", "Display", "Counter", "Table", "Decor")  # catalog kinds with no inventory of their own (goods are put on them by hand)   # (one master: Skyrim.esm)
PERSISTENT = 0x400
TAMRIEL = 0x3C      # WRLD: Skyrim
DOOR_NUDGE = 3.0    # how far a room's door to the street is moved to its right (seen from inside), over the gap
MAP_MARKER = 0x10   # STAT: MapMarker


def find_raw(p, tag, formid):
    """A record straight from the master's bytes (one the reader doesn't keep)."""
    t = tag.encode()
    i = p.data.find(t)
    while i >= 0:
        if struct.unpack_from("<I", p.data, i + 12)[0] == formid and p.data[i + 4:i + 8] != b"\0\0\0\0":
            try:
                rec, _ = p._record_at(i)
                if rec.tag == tag and rec.formid == formid:
                    return rec
            except Exception:
                pass
        i = p.data.find(t, i + 1)
    return None


def find_world_cell(p, world):
    """A worldspace's persistent cell: the first record in its children's group."""
    i = p.data.find(b"GRUP")
    while i >= 0:
        lab, gt = struct.unpack_from("<Ii", p.data, i + 8)
        if gt == 1 and lab == world and p.data[i + 24:i + 28] == b"CELL":
            rec, _ = p._record_at(i + 24)
            return rec
        i = p.data.find(b"GRUP", i + 1)
    return None

# the shell of a shop: architecture, lights, effects. Not furniture, clutter, or anything that can be carried.
SHELL_NOT = ("furniture\\", "clutter\\", "shelf", "counter", "table", "chair", "bench", "stool", "bed", "barrel", "crate",
             "sack", "basket", "rug", "banner", "tapestry", "mounted", "trophy", "weaponrack", "mannequin", "cupboard",
             "dresser", "wardrobe", "chest", "displaycase", "plaque", "sign")


class Ids:
    """New forms' IDs. The top byte is the plugin's own place in its master list: with one master (Skyrim.esm, 00) that
    is 01. (00 would make every new record an edit of Skyrim.esm's form with that number.)"""

    def __init__(self):
        self.next = FIRST
        self.block = None      # (end, pinned IDs): IDs taken from a shop's own block of the plugin
        self.overflow = OVERFLOW
        self.pinned = set()    # IDs kept for particular forms (never handed out in turn)
        self.kept = {}         # keep_ids: key -> ID

    def __call__(self):
        if self.block:
            end, pinned = self.block
            while self.next < end and self.next in pinned:
                self.next += 1
            if self.next >= end:
                # (a room bigger than its block: the rest at the end, stepping round pinned IDs. It didn't once:
                # the Clothier's last twelve took D00-D0B, the late catalog's own, and its door found a chest)
                while self.overflow in self.pinned:
                    self.overflow += 1
                v = self.overflow
                self.overflow += 1
                return OWN | v
        while not self.block and self.next in self.pinned:
            self.next += 1
        v = self.next
        self.next += 1
        return OWN | v

    def keep(self, key):
        """A form picks.json's keep_ids gives an ID (the one it had in a released build): that one, whatever came
        before it. Others: the next in turn."""
        v = self.kept.get(key)
        return OWN | v if v is not None else self()

    def begin_block(self, start, end, pinned, overflow=None):
        """A shop's forms come from its block (as they did when the plugin was first made), so changing one shop's room
        leaves every other form's ID where it was: saves hold references to them (buildings, doors, rooms)."""
        self.next = start
        self.block = (end, set(pinned))
        self.saved_overflow = None
        if overflow is not None:
            # (a room of its own past the rest: its leftovers don't push another room's along)
            self.saved_overflow, self.overflow = self.overflow, overflow

    def end_block(self, end):
        self.next = end
        self.block = None
        if getattr(self, "saved_overflow", None) is not None:
            self.overflow, self.saved_overflow = self.saved_overflow, None


def nice_name(model):
    base = os.path.splitext(model.replace("/", "\\").split("\\")[-1])[0]
    low = model.lower()
    style = ""
    for k, v in (("upper", "Fine "), ("noble", "Noble "), ("orc", "Orcish "), ("riften", "Riften "), ("solitude", "Solitude "),
                 ("windhelm", "Windhelm "), ("markarth", "Markarth "), ("whiterun", "Whiterun "), ("farm", "Farmhouse ")):
        if k in low:
            style = v
            break
    base = re.sub(r"^(RT|WR|WH|SMd|SM|S|Mrk)(?=[A-Z])", "", base)
    base = base.replace("CWal", "Wall").replace("Raound", "Round")
    words = re.sub(r"(?<=[a-z])(?=[A-Z])|(?<=[A-Za-z])(?=[0-9])|(?<=[0-9])(?=[A-Za-z])", " ", base).split()
    words = [w for w in words if w.lower() not in ("common", "upper", "noble", "orc", "farm", "wr", "rt", "light", "sn", "snow", "misc")]
    words = [str(int(w)) if w.isdigit() else w[:1].upper() + w[1:] for w in words]
    name = (style + " ".join(words)).strip()
    return name


STYLED = ("Shelf", "Table", "Seat")  # groups shown in subgroups by style (Common, Fine, Noble, Orcish, Rustic...)


def style_sub(cat, model):
    """A shelf's, table's or seat's subgroup, by its model's style (only the catalog's labels: no form changes)."""
    if cat not in STYLED:
        return ""
    m = (model or "").lower()
    if "bookcase" in m:
        return "Bookcases"
    for k, v in (("noble", "Noble"), ("upper", "Fine"), ("orc", "Orcish"), ("highhrothgar", "Rustic"), ("farm", "Rustic"),
                 ("exteriorwooden", "Rustic"), ("wooden", "Rustic")):
        if k in m:
            return v
    return "Common"


def light_sub(name):
    """A light's subgroup by what it is."""
    n = name.lower()
    if "chandelier" in n:
        return "Chandeliers"
    if "wall" in n or "sconce" in n:
        return "Wall Lights"
    if "lantern" in n or "lamp" in n or "brazier" in n:
        return "Lanterns"
    return "Candles"


def matches(model, spec):
    m = model.lower()
    return any(k in m for k in spec.get("model_has_any", [])) and not any(k in m for k in spec.get("model_not", []))


def snowy(r):
    """A record with a directional material (DNAM's second word: snow, laid on whatever faces up): Rug03SnowLight and
    Rug07SnowLight were picked for their models, and came out grey-blue indoors."""
    d = r.get("DNAM") if r.tag == "STAT" else None
    return bool(d and len(d) >= 8 and struct.unpack_from("<I", d, 4)[0])


def candidates(p, spec):
    seen, out = {}, []
    for t in spec["types"]:
        for r in p.by_type.get(t, []):
            if r.formid >> 24:
                continue  # Skyrim.esm's own only
            m = r.model
            if not m or not matches(m, spec):
                continue
            x0, y0, z0, x1, y1, z1 = r.obnd()
            if (x1 - x0) < 10 or (z1 - z0) < spec.get("min_height", 4):
                continue
            k = m.lower()
            if k in seen:
                if snowy(out[seen[k]]) and not snowy(r):
                    out[seen[k]] = r  # (the same model without its snow)
                continue
            seen[k] = len(out)
            out.append(r)
    out.sort(key=lambda r: r.model.lower())
    return out


def find_cell(p, edid):
    for c in p.cells.values():
        if c.rec.edid.lower() == edid.lower():
            return c
    return None


def ref_pos(rec):
    d = rec.get("DATA")
    return struct.unpack("<6f", d) if d and len(d) >= 24 else (0, 0, 0, 0, 0, 0)


def base_of(rec):
    d = rec.get("NAME")
    return struct.unpack("<I", d)[0] if d else 0


# ---------------------------------------------------------------- navmesh

def parse_nvnm(d):
    """The SSE navmesh (version 12): pieces we patch, and the layout to put it back together. Edge links are 10 or 11
    bytes depending on the game's build; the one that accounts for every byte is the one used."""
    for link_size in (10, 11):
        try:
            i = 0
            version, magic, world = struct.unpack_from("<III", d, i)
            i += 12
            parent_at = i
            i += 4
            nv = struct.unpack_from("<I", d, i)[0]
            i += 4
            verts_at = i
            i += nv * 12
            nt = struct.unpack_from("<I", d, i)[0]
            i += 4 + nt * 16
            ne = struct.unpack_from("<I", d, i)[0]
            links_at = i + 4
            i += 4 + ne * link_size
            nd = struct.unpack_from("<I", d, i)[0]
            doors_at = i + 4
            i += 4 + nd * 10
            nc = struct.unpack_from("<I", d, i)[0]
            i += 4 + nc * 2
            div = struct.unpack_from("<I", d, i)[0]
            i += 4 + 8 + 24
            for _ in range(div * div):
                n = struct.unpack_from("<I", d, i)[0]
                i += 4 + n * 2
            if i != len(d):
                continue
            verts = [struct.unpack_from("<3f", d, verts_at + k * 12) for k in range(nv)]
            return {"world": world, "parent_at": parent_at, "links_at": links_at, "nlinks": ne, "link_size": link_size,
                    "doors_at": doors_at, "ndoors": nd, "verts": verts}
        except struct.error:
            continue
    return None


def navmesh_tris(d):
    """A navmesh's triangles, as three (x, y, z) points each."""
    info = parse_nvnm(d) if d else None
    if not info:
        return []
    v = info["verts"]
    at = 12 + 4 + 4 + len(v) * 12
    nt = struct.unpack_from("<I", d, at)[0]
    out = []
    for k in range(nt):
        a, b, c = struct.unpack_from("<3H", d, at + 4 + k * 16)
        out.append((v[a], v[b], v[c]))
    return out


def floor_at(tris, x, y, near_z, reach=400.0):
    """The navmesh's height at (x, y), on the triangle nearest near_z in height (None: no floor there)."""
    best = None
    for a, b, c in tris:
        den = (b[1] - c[1]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[1] - c[1])
        if abs(den) < 1e-6:
            continue
        l1 = ((b[1] - c[1]) * (x - c[0]) + (c[0] - b[0]) * (y - c[1])) / den
        l2 = ((c[1] - a[1]) * (x - c[0]) + (a[0] - c[0]) * (y - c[1])) / den
        l3 = 1.0 - l1 - l2
        if min(l1, l2, l3) < -1e-4:
            continue
        z = l1 * a[2] + l2 * b[2] + l3 * c[2]
        if abs(z - near_z) <= reach and (best is None or abs(z - near_z) < abs(best - near_z)):
            best = z
    return best


DOOR_RECORDS = {}  # (filled by build: the door bases, to tell which way each faces)


def door_facing(door, yaw):
    """The way a door faces, in world terms (a unit vector, either side): along its thinnest side (most doors' models
    are thin along X, a farmhouse's along Y)."""
    b = DOOR_RECORDS.get(base_of(door))
    along_y = False
    if b is not None:
        x0, y0, _, x1, y1, _ = b.obnd()
        along_y = (y1 - y0) < (x1 - x0)
    if along_y:
        return math.sin(yaw), math.cos(yaw)
    return math.cos(yaw), -math.sin(yaw)


def arrival(tris, door):
    """Where you arrive coming in by a door: on the room's floor (its navmesh), straight in from it, facing in. A door
    faces along its own X axis (the models are thin that way): the side of it the navmesh is on is in."""
    dx, dy, dz, _, _, drz = ref_pos(door)
    ux, uy = door_facing(door, drz)
    for dist in (80, 96, 64, 128, 48, 160, 200, 256, 320, 400):
        for sign in (1, -1):
            fx, fy = ux * sign, uy * sign
            px, py = dx + fx * dist, dy + fy * dist
            z = floor_at(tris, px, py, dz)
            if z is not None:
                return (px, py, z, math.atan2(fx, fy))
    return None


def patch_nvnm(d, info, new_cell, remap):
    b = bytearray(d)
    struct.pack_into("<I", b, info["parent_at"], new_cell)
    for k in range(info["nlinks"]):
        at = info["links_at"] + k * info["link_size"] + 4
        old = struct.unpack_from("<I", b, at)[0]
        struct.pack_into("<I", b, at, remap.get(old, old))
    for k in range(info["ndoors"]):
        at = info["doors_at"] + k * 10 + 6
        old = struct.unpack_from("<I", b, at)[0]
        struct.pack_into("<I", b, at, remap.get(old, old))
    return bytes(b)


def remap_blob(d, remap):
    """Every 4-byte little-endian occurrence of an old form ID in a blob, swapped for its new one."""
    b = bytearray(d)
    for i in range(0, len(b) - 3):
        v = struct.unpack_from("<I", b, i)[0]
        if v in remap:
            struct.pack_into("<I", b, i, remap[v])
    return bytes(b)


# ---------------------------------------------------------------- building

def building_of_cell(p, cell_edid):
    """picks.json's "cell:<room>": that room's own building in the game and its front door outside (Morthal's Highmoon
    Hall for the General Goods), so a building can be named by the place it is: (outer door, (ref, base, scale))"""
    c = find_cell(p, cell_edid)
    if not c:
        print(f"!! building: no cell {cell_edid}")
        return None
    found = find_building(p, c, "")
    return (found[1], found[2]) if found else None


def find_building(p, cell, building_edid):
    """The shop's front door inside (a door whose teleport leads out to the town), the door outside it leads to, and
    the building it's on (picks.json names it; the copy of it standing nearest that door). Named "" (or as
    "cell:<room>"): the building that door is in, whatever it is."""
    if building_edid.lower().startswith("cell:"):
        # that very building, where it stands (its stairs and what's round it with it), and its door; the door inside
        # is this room's own (another copy of the model elsewhere was taken before, with nothing of Highmoon's by it)
        theirs = building_of_cell(p, building_edid[5:])
        if not theirs:
            return None
        inner = next((r for r in cell.persistent + cell.temporary if r.tag == "REFR" and r.get("XTEL") and
                      struct.unpack_from("<I", r.get("XTEL"), 0)[0] not in {x.formid for x in cell.persistent + cell.temporary}), None)
        return (inner, theirs[0], theirs[1]) if inner else None
    ids_here = {x.formid for x in cell.persistent + cell.temporary}
    world_of = {}
    best = None
    for inner in cell.persistent + cell.temporary:
        if inner.tag != "REFR" or not inner.get("XTEL"):
            continue
        dest = struct.unpack_from("<I", inner.get("XTEL"), 0)[0]
        if dest in ids_here or dest not in p.ref_index:
            continue
        outer = p.ref_index[dest]
        if not world_of:
            world_of = {r.formid: w for w, r in p.world_refs}
        world = world_of.get(outer.formid)
        if world is None:
            continue  # leads to another interior (a back room)
        ox, oy, oz, _, _, _ = ref_pos(outer)
        for w, r in p.world_refs:
            if w != world:
                continue
            base = p.records.get(base_of(r))
            if not base or base.tag != "STAT" or (building_edid and base.edid.lower() != building_edid.lower()):
                continue
            x, y, z, _, _, rz = ref_pos(r)
            d = math.hypot(x - ox, y - oy)
            if not building_edid:
                # any building: the one the door stands in (inside its box, a little round it), the biggest such
                x0, y0, z0, x1, y1, z1 = base.obnd()
                c_, s_ = math.cos(rz), math.sin(rz)
                lx, ly = (ox - x) * c_ - (oy - y) * s_, (ox - x) * s_ + (oy - y) * c_
                if not (x0 - 150 <= lx <= x1 + 150 and y0 - 150 <= ly <= y1 + 150) or (x1 - x0) * (y1 - y0) < 300 * 300:
                    continue
                d = -(x1 - x0) * (y1 - y0)
            if (not building_edid or d < 2000) and (best is None or d < best[0]):
                s = struct.unpack("<f", r.get("XSCL"))[0] if r.get("XSCL") else 1.0
                best = (d, inner, outer, (r, base, s))
    if best:
        return best[1:]
    # the building isn't the one this shop has in the game (the picks give it another): its own front door, a door
    # standing on its footprint that leads into some interior
    return find_own_door(p, cell, building_edid)


def find_own_door(p, cell, building_edid):
    inner = None
    for r in cell.persistent + cell.temporary:
        if r.tag == "REFR" and r.get("XTEL"):
            dest = struct.unpack_from("<I", r.get("XTEL"), 0)[0]
            if dest not in {x.formid for x in cell.persistent + cell.temporary}:
                inner = r
                break
    if not inner:
        return None
    door_refs = {}
    for w, r in p.world_refs:
        if r.get("XTEL"):
            b = p.records.get(base_of(r))
            if b and b.tag == "DOOR":
                door_refs.setdefault(w, []).append(r)
    for w, r in p.world_refs:
        base = p.records.get(base_of(r))
        if not base or base.tag != "STAT" or base.edid.lower() != building_edid.lower():
            continue
        x, y, z, _, _, rz = ref_pos(r)
        x0, y0, z0, x1, y1, z1 = base.obnd()
        c, sn = math.cos(rz), math.sin(rz)
        best = None
        for d in door_refs.get(w, []):
            ox, oy, oz, _, _, _ = ref_pos(d)
            dx, dy = ox - x, oy - y
            lx, ly = dx * c - dy * sn, dx * sn + dy * c
            if x0 - 150 <= lx <= x1 + 150 and y0 - 150 <= ly <= y1 + 150 and z0 - 200 <= oz - z <= z1:
                dist = math.hypot(dx, dy)
                if best is None or dist < best[0]:
                    best = (dist, d)
        if best:
            s = struct.unpack("<f", r.get("XSCL"))[0] if r.get("XSCL") else 1.0
            return inner, best[1], (r, base, s)
    return None


def building_doors(p, bref, bbase):
    """Every door on the building (a teleport door standing in one of its doorways): the game's houses have two."""
    world = next((w for w, r in p.world_refs if r is bref), None)
    x, y, z, _, _, rz = ref_pos(bref)
    x0, y0, z0, x1, y1, z1 = bbase.obnd()
    c, sn = math.cos(rz), math.sin(rz)
    out = []
    for w, r in p.world_refs:
        if w != world or not r.get("XTEL"):
            continue
        b = p.records.get(base_of(r))
        if not b or b.tag != "DOOR":
            continue
        ox, oy, oz, _, _, _ = ref_pos(r)
        dx, dy = ox - x, oy - y
        lx, ly = dx * c - dy * sn, dx * sn + dy * c
        if x0 - 60 <= lx <= x1 + 60 and y0 - 60 <= ly <= y1 + 60 and z0 - 300 <= oz - z <= z1 + 100:
            out.append(r)
    return out


# ---------------------------------------------------------------- building the plugin

def build(p, picks, out_esp, out_h):
    DOOR_RECORDS.update({r.formid: r for r in p.by_type.get("DOOR", [])})
    ids = Ids()
    # forms that must keep the ID they were first given (in a released build) are pinned: the rest step round them
    for e in picks.get("late_catalog", []):
        if e.get("id"):
            ids.pinned.add(int(e["id"], 16))
        if e.get("entries"):
            ids.pinned.add(int(e["entries"]["id"], 16))
    for key, v in picks.get("keep_ids", {}).items():
        if not key.startswith("_"):
            ids.kept[key] = int(v, 16)
            ids.pinned.add(int(v, 16))
    for key, v in picks.get("hired_hand", {}).items():
        if not key.startswith("_"):
            ids.pinned.add(int(v["id"], 16))
    for key, v in picks.get("flyers", {}).items():
        if not key.startswith("_") and not isinstance(v, str):
            for one in (v if isinstance(v, list) else [v]):
                for k in ("id", "topic", "info", "no"):
                    if isinstance(one, dict) and k in one:
                        ids.pinned.add(int(one[k], 16))
    ch = picks.get("chatter") or {}
    for key in ("quest", "global", "topic"):
        if key in ch:
            ids.pinned.add(int(ch[key]["id"], 16))
    for ln in ch.get("lines", []):
        ids.pinned.add(int(ln["id"], 16))
    for b in (picks.get("bards") or {}).get("list", []):
        ids.pinned.add(int(b["id"], 16))
    ck = picks.get("cooks") or {}
    for key in ("vendor_faction", "chest", "package"):
        if key in ck:
            ids.pinned.add(int(ck[key]["id"], 16))
    if "chest" in ck:
        ids.pinned.add(int(ck["chest"]["ref"], 16))
    for c in ck.get("list", []):
        ids.pinned.add(int(c["id"], 16))
    tops = {"NPC_": [], "GLOB": [], "STAT": [], "DOOR": [], "CONT": [], "ACTI": [], "FURN": [], "NAVI": [], "LIGH": [], "FACT": [], "PACK": [], "QUST": [], "BOOK": [], "DLBR": []}
    dials = []  # (DIAL record, its INFOs)
    cells = []  # (cell record, persistent refs, temporary refs)
    shops_h, catalog_h = [], []
    more_doors_h, more_exits_h = [], []
    extras_h = []  # (shop index, vanilla base, x, y, yaw, edid): working furniture placed round a building
    ground_h = {}  # shop index -> its level ground, up from the building's origin (none: the door's sill)
    dead_doors = []  # door references that led to other cells: given a nameless base (made last, keeping IDs)
    late_fires = []  # (the room's temporary list, the game's reference, its room's remap): burning fires, made last
    room_doors = {}  # the game's doors between the rooms' rooms (their bases): to the build menu, Decor > Doors
    backings = []    # (the room's temporary list, a door out to the street, the room's middle): a backing behind each, made last
    later_entries = []  # (index into more_exits_h, the cell's persistent list, x, y, z, yaw): arrival markers made last
    world_ids = {r.formid for _, r in p.world_refs}  # (shop index, x, y, z, yaw, out yaw); (shop index, the door inside)
    navi_entries = []

    def new_cont(edid, name, model_rec, fixed=None, opens=True):
        rid = OWN | fixed if fixed else ids()
        model = (model_rec.model or "").lower()
        if "displaycase" in model or "daggercase" in model:
            # a glass case with a lid: an activator, named, with the game's own prompt ("Open Display Case"); the DLL
            # lifts its lid when it's used. No inventory (a container with a name opens one)
            subs = [Sub("EDID", zstr(edid)), Sub("OBND", model_rec.get("OBND")), Sub("FULL", zstr(name)),
                    Sub("MODL", model_rec.get("MODL")), Sub("RNAM", zstr("Open"))]
            tops["ACTI"].append(Record("ACTI", 0, rid, subs))
            return rid
        # (no name: no prompt, it can't be opened; shelves and cases are for goods put on them, not an inventory)
        subs = [Sub("EDID", zstr(edid)), Sub("OBND", model_rec.get("OBND"))] + ([Sub("FULL", zstr(name))] if opens else []) + \
               [Sub("MODL", model_rec.get("MODL"))]
        subs.append(Sub("DATA", struct.pack("<Bf", 0, 0.0)))
        tops["CONT"].append(Record("CONT", 0, rid, subs))
        return rid

    def copy_base(rec, edid, fixed=None):
        r = rec.copy(OWN | fixed if fixed else ids())
        # (the game's names are string IDs into its strings files, meaningless in this unlocalized plugin)
        r.subs = [s for s in r.subs if s.tag not in ("FULL", "VMAD")]
        for s in r.subs:
            if s.tag == "EDID":
                s.data = zstr(edid)
        if r.tag == "DOOR":
            # a thing with no name can't be used: no prompt, the crosshair passes over it. The DLL names each
            # shop's door after the shop.
            at = next((i for i, s in enumerate(r.subs) if s.tag == "OBND"), next(i for i, s in enumerate(r.subs) if s.tag == "EDID"))
            r.subs.insert(at + 1, Sub("FULL", zstr("Door")))  # (after OBND, as the game writes them)
        tops[r.tag].append(r)
        return r.formid

    # ---- the catalog
    for cat in CATS:
        spec = picks["catalog"][cat]
        hide = [h.lower() for h in picks.get("catalog_hide", [])]
        if spec.get("subs"):
            # a group of subgroups (the game's own forms, so nothing's made: no IDs used)
            for subg, sspec in spec["subs"].items():
                full = dict(spec, **sspec)
                for r in candidates(p, full)[: full.get("max", 16)]:
                    name = nice_name(r.model)
                    if not any(h in name.lower() for h in hide):
                        catalog_h.append((r.formid, True, cat, name, subg))
            continue
        for n, r in enumerate(candidates(p, spec)[: spec.get("max", 12)]):
            name = nice_name(r.model)
            hidden = any(h in name.lower() for h in hide)
            if not spec.get("as_container") and hidden:
                continue  # (the game's own form: left out of the catalog, nothing else moves)
            if spec.get("as_container"):
                rid = new_cont(f"HS_{cat}{n:02}", name, r, opens=cat not in NO_INVENTORY)  # (made even if hidden: IDs kept)
                if not hidden:
                    catalog_h.append((rid, False, cat, name, style_sub(cat, r.model)))
            else:
                fid = r.formid
                sw = picks.get("seat_swap", {}).get(f"{fid:06X}") if cat == "Seat" else None
                if sw:
                    fid = int(sw, 16)  # (the same chair, one anyone can sit in from any side)
                fix = picks.get("seat_entries", {}).get(f"{fid:06X}") if cat == "Seat" else None
                if fix:
                    # a bench with no entry points in its record: ours, each marker given its way in from the front
                    raw = find_raw(p, "FURN", fid)
                    n = raw.copy(OWN | int(fix["id"], 16))
                    subs = []
                    mnam = 0
                    for sb in n.subs:
                        if sb.tag == "EDID":
                            sb.data = zstr(fix["edid"])
                        if sb.tag == "MNAM":
                            mnam = struct.unpack_from("<I", sb.data, 0)[0]
                        subs.append(sb)
                        if sb.tag == "WBDT":
                            for bit in range(24):
                                if mnam & (1 << bit):
                                    subs.append(Sub("FNPR", struct.pack("<HH", 1, 1)))  # (sit, in from the front)
                    n.subs = subs
                    tops["FURN"].append(n)
                    catalog_h.append((n.formid, False, cat, name, style_sub(cat, r.model)))
                    print(f"catalog: {name}: our own {fix['edid']} {n.formid & 0xFFFFFF:03X} (Skyrim.esm {fid:06X} given entry points)")
                else:
                    catalog_h.append((fid, True, cat, name, style_sub(cat, r.model)))

    # ---- interiors
    blocks = picks.get("id_blocks", {})
    blk = None
    for kind in KINDS:
        if blk:
            ids.end_block(int(blk["end"], 16))  # (a room that was skipped)
        blk = blocks.get(kind)
        if blk:
            ids.begin_block(int(blk["start"], 16), int(blk["end"], 16), [int(blk["building"], 16), int(blk["door"], 16)],
                            int(blk["overflow"], 16) if blk.get("overflow") else None)
        edid = picks["interiors"][kind]
        src = find_cell(p, edid)
        if not src:
            print(f"!! cell {edid} not found")
            shops_h.append(None)
            continue
        cell_id = ids()
        remap = {src.rec.formid: cell_id}
        here = {x.formid for x in src.persistent + src.temporary}

        def leads_out(r):
            if not r.get("XTEL"):
                return False
            d = struct.unpack_from("<I", r.get("XTEL"), 0)[0]
            return d not in here and d in world_ids
        kept_p, kept_t = [], []
        entry_door = None
        exit_refs = []  # (index into more_exits_h, the game's door): the room's other doors to the street
        out_t_ref = []  # (this room's temporary references, filled below: late additions go in it too)
        found = find_building(p, src, picks["buildings"][kind])
        # fires that sat on clutter that's taken out (a cooking stone, firewood, a spit) would float: they go too
        props = []
        for r in src.persistent + src.temporary:
            b = p.records.get(base_of(r)) if r.tag == "REFR" else None
            m = b.model.lower() if b is not None else ""
            if any(k in m for k in ("cookingstone", "cookingspit")) or ("firewood" in m and "burning" not in m):
                props.append(ref_pos(r)[:3])

        def floats(r, b):
            m = b.model.lower()
            if "fxfire" not in m and "embers" not in m:
                return False
            x, y, z = ref_pos(r)[:3]
            return any(math.hypot(x - px, y - py) < 60 and -20 < z - pz < 80 for px, py, pz in props)

        dropped_fires = 0
        for group, kept in ((src.persistent, kept_p), (src.temporary, kept_t)):
            for r in group:
                if r.tag == "ACHR":
                    continue
                if r.tag == "NAVM":
                    remap[r.formid] = ids()
                    kept.append(r)
                    continue
                base = p.records.get(base_of(r))
                keep = False
                if r.get("XPRM") or r.get("XPOD") or r.get("XRMR"):
                    keep = True  # room bounds, portals, occlusion
                elif base is not None:
                    m = base.model.lower()
                    if base.tag in ("LIGH", "MSTT") and "clutter" not in m:
                        keep = True
                    elif base.tag == "STAT" and (not any(k in m for k in SHELL_NOT) or any(k in m for k in ("firepit", "fireplace", "hearth"))):
                        keep = True  # (a fire pit stays with its fire)
                    elif base.tag == "DOOR":
                        keep = True
                        if not r.get("XTEL"):
                            room_doors.setdefault(base.formid, base)  # (to the build menu: the DLL takes it out of the room)
                if not keep and base is not None and r.tag == "REFR" and "burning" in base.model.lower() and not r.get("XESP"):
                    # a fire pit's burning logs (they're filed under clutter): kept, made at the end (IDs)
                    late_fires.append((out_t_ref, r, remap, kind))
                if keep and base is not None and floats(r, base):
                    keep = False
                    dropped_fires += 1
                    ids()  # (its ID is used up all the same: every later form keeps its ID)
                if keep:
                    remap[r.formid] = ids()
                    kept.append(r)
                    if found and r.formid == found[0].formid:
                        entry_door = r
        out_p, out_t = [], out_t_ref
        # what's kept that stands where people walk (a pillar, a wall, a hearth: body height, from the floor up): a hole
        # in the navmesh round one of those is right, and stays (navfill fills the rest: what stood there is gone)
        standing = []
        for r in kept_p + kept_t:
            b = p.records.get(base_of(r)) if r.tag == "REFR" else None
            if not b or b.tag not in ("STAT", "MSTT") or not r.get("DATA") or r.get("XPRM") or r.get("XPOD") or r.get("XRMR"):
                continue
            x, y, z, _, _, rz = ref_pos(r)
            sc = struct.unpack_from("<f", r.get("XSCL"))[0] if r.get("XSCL") else 1.0
            x0, y0, z0, x1, y1, z1 = b.obnd()
            standing.append((x, y, z, rz, sc, x0, y0, z0, x1, y1, z1))
        def blocked(px, py, pz):
            for (x, y, z, rz, sc, x0, y0, z0, x1, y1, z1) in standing:
                if z + z1 * sc < pz + 30 or z + z0 * sc > pz + 150:
                    continue  # (under the floor, or overhead)
                c_, s_ = math.cos(rz), math.sin(rz)
                dx, dy = px - x, py - y
                lx, ly = (dx * c_ - dy * s_) / sc, (dx * s_ + dy * c_) / sc
                if x0 <= lx <= x1 and y0 <= ly <= y1:
                    return True
            return False
        pts = [ref_pos(r)[:2] for r in kept_p + kept_t if r.get("DATA")]
        middle = (sum(x for x, _ in pts) / max(1, len(pts)), sum(y for _, y in pts) / max(1, len(pts)))
        for src_list, dst in ((kept_p, out_p), (kept_t, out_t)):
            for r in src_list:
                n = r.copy(remap[r.formid])
                if r.tag == "NAVM":
                    for s in n.subs:
                        if s.tag == "NVNM":
                            info = parse_nvnm(s.data)
                            if not info:
                                print(f"!! {kind}: navmesh {r.formid:08X} layout not understood; skipped")
                                n = None
                                break
                            s.data = patch_nvnm(s.data, info, cell_id, remap)
                            s.data = navfill.fill_holes(s.data, blocked, name=f"{kind} navmesh {remap[r.formid]:08X}")
                            # (navfill.refine: off. With the rooms' navmeshes in small triangles (0.28.0-0.30.0) the
                            # game's own walking stopped people on open, joined floor far more often than with the
                            # game's own large ones)
                    if n:
                        dst.append(n)
                    continue
                keep_subs = []
                for s in n.subs:
                    if s.tag in ("XOWN", "XRNK", "XESP", "XLRT", "XLCN", "XACT", "XTEL", "XLOC", "XEZN", "XLRL", "XAPD", "XAPR", "VMAD"):
                        continue
                    if s.tag == "XLKR":
                        kw, ref = struct.unpack_from("<II", s.data)
                        if ref not in remap:
                            continue
                        s.data = struct.pack("<II", kw, remap[ref])
                    elif s.tag in ("XLRM", "XPOD", "XNDP"):
                        s.data = remap_blob(s.data, remap)
                    keep_subs.append(s)
                n.subs = keep_subs
                base = p.records.get(base_of(r))
                street_door = False
                if base is not None and base.tag == "DOOR" and r is not entry_door:
                    if leads_out(r):
                        street_door = True
                        # another way out to the street (a back door): it takes you out too, and in (its own
                        # arrival marker, made at the end)
                        more_exits_h.append([KINDS.index(kind), remap[r.formid], 0])
                        exit_refs.append((len(more_exits_h) - 1, r))
                    elif r.get("XTEL"):
                        # it led to another cell (a cellar, upstairs, the owner's house): that's gone, so it's a door
                        # in the wall now, with no name and so no prompt (its nameless base is made at the end)
                        dead_doors.append(n)
                if r is entry_door or street_door:
                    n.flags |= PERSISTENT  # the DLL looks it up (and links it) while the room isn't loaded
                    out_p.append(n)
                    backings.append((out_t, r, middle))
                    # a little to the right (seen from inside, facing it): the light showed through the gap at its
                    # right edge, between the door and its frame
                    x, y, z, rx, ry, rz = ref_pos(n)
                    fx, fy = door_facing(n, rz)
                    if (x - middle[0]) * fx + (y - middle[1]) * fy < 0:  # (outward: away from the room's middle)
                        fx, fy = -fx, -fy
                    for sb in n.subs:
                        if sb.tag == "DATA":
                            sb.data = struct.pack("<6f", x + fy * DOOR_NUDGE, y - fx * DOOR_NUDGE, z, rx, ry, rz)
                else:
                    dst.append(n)
        # where you arrive: just inside the front door, facing in (the side of the door the navmesh is on)
        verts = []
        for r in out_t + out_p:
            if r.tag == "NAVM":
                info = parse_nvnm(r.get("NVNM"))
                if info:
                    verts += info["verts"]
        if not verts or not entry_door:
            print(f"!! {kind}: no navmesh or no front door in {edid}")
            shops_h.append(None)
            continue
        if dropped_fires:
            print(f"{kind}: {dropped_fires} fire(s) that sat on clutter taken out")
        # where you arrive: on the room's floor (its navmesh), straight in from the door. A door faces along its own
        # X axis (the models are thin that way): the side of it the navmesh is on is in.
        tris = []
        for r in out_t + out_p:
            if r.tag == "NAVM":
                tris += navmesh_tris(r.get("NVNM"))
        dx_, dy_, dz_, _, _, drz = ref_pos(entry_door)
        best = arrival(tris, entry_door)
        for k, r in exit_refs:
            spot = arrival(tris, r)
            if spot:
                later_entries.append((k, out_p) + spot)
        if not best:
            print(f"!! {kind}: no floor found inside the front door")
            shops_h.append(None)
            continue
        ex, ey, floor, eyaw = best
        print(f"{kind}: you arrive at {ex:.0f},{ey:.0f},{floor:.0f} (from the door at {dx_:.0f},{dy_:.0f},{dz_:.0f})")
        entry_id = ids()
        entry = Record("REFR", PERSISTENT, entry_id, [Sub("EDID", zstr(f"HS_{kind}Entry")), Sub("NAME", struct.pack("<I", XMARKER_HEADING)),
                                                      Sub("DATA", struct.pack("<6f", ex, ey, floor + 2.0, 0.0, 0.0, eyaw))])
        out_p.append(entry)
        # the room's ground floor, for the walk grid
        near = [v for v in verts if abs(v[2] - floor) < 60]
        x0 = min(v[0] for v in near) - 24
        x1 = max(v[0] for v in near) + 24
        y0 = min(v[1] for v in near) - 24
        y1 = max(v[1] for v in near) + 24
        # the cell itself
        c = src.rec.copy(cell_id)
        keep = []
        for s in c.subs:
            if s.tag in ("XOWN", "XRNK", "XLCN", "XEZN", "XCCM", "XWEM", "FULL", "XILL", "XLCN"):
                continue
            if s.tag == "EDID":
                s.data = zstr(f"HSShop{kind}")  # (no underscore in a cell's editor ID: a game saved in it is named by it, and the game splits a save's name at underscores: such a save isn't listed under its character, or won't load)
            if s.tag == "XCLL" and len(s.data) >= 92:
                # the nothing outside the room is drawn in its fog's colour (the lighting template's: a light tan), and
                # showed as a bright line round the doors: its own fog colour, near black, not the template's
                x = bytearray(s.data)
                x[8:12] = bytes((10, 9, 8, 0))     # fog near colour
                x[72:76] = bytes((10, 9, 8, 0))    # fog far colour
                flags = struct.unpack_from("<I", x, 88)[0] & ~0x4  # (fog colour no longer inherited)
                struct.pack_into("<I", x, 88, flags)
                s.data = bytes(x)
            keep.append(s)
        keep.insert(1, Sub("FULL", zstr(picks["interior_names"][kind])))
        c.subs = keep
        cells.append((c, out_p, out_t))
        # its navmesh info, from the game's
        navi = (p.by_type.get("NAVI") or [None])[0]
        if navi:
            for d in navi.all("NVMI"):
                nid = struct.unpack_from("<I", d, 0)[0]
                if nid in remap and nid != src.rec.formid:
                    navi_entries.append(remap_blob(d, remap))
        # the building outside, and its door
        building_id = door_id = 0
        dxo = dyo = dzo = dyaw = oyaw = 0.0
        if found:
            _, outer, (bref, bbase, bscale) = found
            building_id = copy_base(bbase, f"HS_{kind}Building", int(blk["building"], 16) if blk else None)
            if kind in picks.get("buildings_no_snow", []):
                # its snow is a material on the record (a directional one, laid on whatever faces up): ours has none
                br = next(r for r in tops["STAT"] if r.formid == building_id)
                for s in br.subs:
                    if s.tag == "DNAM" and len(s.data) >= 8 and struct.unpack_from("<I", s.data, 4)[0]:
                        s.data = s.data[:4] + struct.pack("<I", 0) + s.data[8:]
                        print(f"{kind}: building without its snow")
            door_base = p.records.get(base_of(outer))
            door_id = copy_base(door_base, f"HS_{kind}Door", int(blk["door"], 16) if blk else None) if door_base else 0
            bx, by, bz, _, _, brz = ref_pos(bref)
            c_, s_ = math.cos(brz), math.sin(brz)
            x0b, y0b, _, x1b, y1b, _ = bbase.obnd()
            mx, my = (x0b + x1b) / 2, (y0b + y1b) / 2

            def rel(door):
                ox, oy, oz, _, _, orz = ref_pos(door)
                ddx, ddy = ox - bx, oy - by
                rx, ry, rz_ = ddx * c_ - ddy * s_, ddx * s_ + ddy * c_, oz - bz
                ryaw = orz - brz
                # out: the way the door faces, away from the building's middle; as a heading
                fx, fy = door_facing(door, ryaw)
                if (rx - mx) * fx + (ry - my) * fy < 0:
                    fx, fy = -fx, -fy
                ro = math.atan2(fx, fy)
                return rx, ry, rz_, ryaw, ro

            dxo, dyo, dzo, dyaw, oyaw = rel(outer)
            # the working furniture that stands round this building in the game (a smithy's forge...)
            want = picks.get("extras", {}).get(kind, [])
            if want:
                bw = next((w for w, r in p.world_refs if r is bref), None)
                fx_after = []  # (after the furniture: a shop's extras are matched to these in order)
                door_z0 = (p.records[base_of(outer)].obnd()[2] if p.records.get(base_of(outer)) else 0.0)
                for spec in want:
                    # a name, or {"edid": the game's one by this building, "place": what to put there instead (its
                    # snowless twin), "keep_height": at its own height, not on the shop's ground (Highmoon Hall's stairs
                    # up to its door)}
                    spec = spec if isinstance(spec, dict) else {"edid": spec}
                    edid = spec["edid"]
                    best = None
                    for w, r in p.world_refs:
                        b = p.records.get(base_of(r))
                        if w != bw or not b or b.edid != edid:
                            continue
                        ex, ey, ez, _, _, erz = ref_pos(r)
                        d = math.hypot(ex - bx, ey - by)
                        if d < 1200 and (best is None or d < best[0]):
                            best = (d, b, ex, ey, erz, ez)
                    if not best:
                        print(f"!! {kind}: {edid} not found by its building")
                        continue
                    _, b, ex, ey, erz, ez = best
                    ddx, ddy = ex - bx, ey - by
                    lx, ly, lyaw = ddx * c_ - ddy * s_, ddx * s_ + ddy * c_, erz - brz
                    lz = 0.0  # (on the shop's ground: the door's sill, less 3)
                    if spec.get("keep_height"):
                        lz = (ez - bz) - (dzo + door_z0) + 3.0  # (at its height by the building, as the DLL reckons from the sill)
                    pb = b
                    if spec.get("place"):
                        pb = next((r for r in p.records.values() if r.edid == spec["place"]), None) or b
                    extras_h.append((KINDS.index(kind), pb.formid, lx, ly, lyaw, pb.edid, lz))
                    if kind in picks.get("ground_at_foot_of", {}) and picks["ground_at_foot_of"][kind] == edid:
                        # the shop's level ground: at the foot of this (stairs up to a raised door), not up at the door
                        ground_h[KINDS.index(kind)] = (ez - bz) + b.obnd()[2]
                        # (its foot is sunk in the ground: the road by the door, if there is one, is where the ground is)
                        ox_, oy_ = ref_pos(outer)[0], ref_pos(outer)[1]
                        roads = sorted(ref_pos(r)[2] - bz for w2, r in p.world_refs if w2 == bw and
                                       (lambda rb: rb is not None and rb.edid.startswith("RoadChunk"))(p.records.get(base_of(r))) and
                                       math.hypot(ref_pos(r)[0] - ox_, ref_pos(r)[1] - oy_) < 700)
                        if roads:
                            ground_h[KINDS.index(kind)] = roads[len(roads) // 2]
                        print(f"    its ground: {ground_h[KINDS.index(kind)]:.0f} up from the building's origin "
                              f"({'the road by its door' if roads else 'the foot of ' + edid})")
                    print(f"    with {edid} at {lx:.0f},{ly:.0f} (the game's stands {ez - bz:.0f} up from the building's origin; its door {dzo:.0f})")
                    # what goes with it, placed by it (a forge's embers and fire light, on its coal bed)
                    for fx in picks.get("extras_fx", {}).get(edid, []):
                        fb = next((r for r in p.records.values() if r.edid == fx["edid"]), None)
                        if not fb:
                            print(f"!! {fx['edid']} not found")
                            continue
                        cy, sy = math.cos(lyaw), math.sin(lyaw)
                        ox, oy = fx["x"], fx["y"]  # (in the forge's own frame)
                        fx_after.append((KINDS.index(kind), fb.formid, lx + ox * cy + oy * sy, ly - ox * sy + oy * cy, lyaw, fx["edid"], float(fx["z"])))
                        print(f"      and {fx['edid']} at {fx_after[-1][2]:.0f},{fx_after[-1][3]:.0f}, {fx['z']} up")
                extras_h.extend(fx_after)
            print(f"{kind}: {edid} -> building {bbase.edid} ({bbase.model}), door at {dxo:.0f},{dyo:.0f},{dzo:.0f}")
            for d in building_doors(p, bref, bbase):
                if d is outer:
                    continue
                more_doors_h.append((KINDS.index(kind),) + rel(d))
                print(f"    and a door at {more_doors_h[-1][1]:.0f},{more_doors_h[-1][2]:.0f},{more_doors_h[-1][3]:.0f}")
        else:
            print(f"!! {kind}: the building outside wasn't found")
        door_in = remap[entry_door.formid]
        shops_h.append((building_id, door_id, dxo, dyo, dzo, dyaw, oyaw, cell_id, entry_id, door_in, x0, y0, x1, y1, floor))
        if blk:
            ids.end_block(int(blk["end"], 16))
            blk = None

    if blk:
        ids.end_block(int(blk["end"], 16))
        blk = None

    # ---- a small room to wait in for a moment while the ground outside is read again (added last: every other
    # form keeps its ID)
    settle_marker = 0
    room_src = find_cell(p, picks["interiors"]["GeneralGoods"])
    if room_src:
        room_id = ids()
        room = room_src.rec.copy(room_id)
        room.subs = [s for s in room.subs if s.tag in ("EDID", "DATA", "XCLL", "LTMP")]
        for s in room.subs:
            if s.tag == "EDID":
                s.data = zstr("HSSettleRoom")  # (no underscore: see the shops' rooms)
        room.subs.insert(1, Sub("FULL", zstr("Hearthshop")))
        floor = Record("REFR", 0, ids(), [Sub("NAME", struct.pack("<I", SETTLE_FLOOR)), Sub("DATA", struct.pack("<6f", 0, 0, 0, 0, 0, 0))])
        settle_marker = ids()
        mark = Record("REFR", PERSISTENT, settle_marker, [Sub("EDID", zstr("HS_SettleMarker")), Sub("NAME", struct.pack("<I", XMARKER_HEADING)),
                                                         Sub("DATA", struct.pack("<6f", 0, 0, 24, 0, 0, 0))])
        cells.append((room, [mark], [floor]))

    # nameless copies of the dead-end doors' bases (after everything else: every other form keeps its ID)
    nameless = {}
    for n in dead_doors:
        b = base_of(n)
        if b not in nameless:
            rec = p.records.get(b)
            if not rec:
                continue
            c = rec.copy(ids())
            c.subs = [s for s in c.subs if s.tag not in ("FULL", "VMAD")]
            for s in c.subs:
                if s.tag == "EDID":
                    s.data = zstr(f"HS_NoWay_{rec.edid}")
            tops["DOOR"].append(c)
            nameless[b] = c.formid
        for s in n.subs:
            if s.tag == "NAME":
                s.data = struct.pack("<I", nameless[b])
    print(f"{len(dead_doors)} door(s) that led to other cells: no prompt now ({len(nameless)} nameless base(s))")

    # arrival markers inside the rooms' other doors to the street (last: every other form keeps its ID)
    for k, plist, x, y, z, yaw in later_entries:
        kind = KINDS[more_exits_h[k][0]]
        mid = ids.keep(f"entry:{kind}")
        plist.append(Record("REFR", PERSISTENT, mid, [Sub("EDID", zstr(f"HS_{kind}Entry{KINDS.index(kind)}")), Sub("NAME", struct.pack("<I", XMARKER_HEADING)),
                                                      Sub("DATA", struct.pack("<6f", x, y, z + 2.0, 0.0, 0.0, yaw))]))
        more_exits_h[k][2] = mid
        print(f"{kind}: arriving by its other door at {x:.0f},{y:.0f},{z:.0f}")

    # burning fires the clutter rule had taken out (last: every other form keeps its ID)
    fire_n = {}
    for tlist, r, rm, fkind in late_fires:
        j = fire_n[fkind] = fire_n.get(fkind, -1) + 1
        n = r.copy(ids.keep(f"fire:{fkind}:{j}"))
        n.subs = [s for s in n.subs if s.tag in ("NAME", "DATA", "XSCL", "XEMI", "XLIG")]
        tlist.append(n)
    if late_fires:
        print(f"{len(late_fires)} burning fire(s) kept")

    # furniture added to the catalog later (at the very end: every other form keeps its ID). The player homes' glass
    # display cases (Breezehome, the Hearthfire houses use them too): Hearthshop's own containers wearing their meshes
    by_edid = {r.edid: r for t in ("ACTI", "STAT", "CONT", "DOOR", "FURN") for r in p.by_type.get(t, [])}
    by_any_edid = {r.edid: r for r in p.records.values() if r.edid}
    companions_h = []
    for k, e in enumerate(picks.get("late_catalog", [])):
        if e.get("_removed"):
            continue  # (taken out of the catalog: its place kept, so the others' editor IDs stay as they were)
        if e.get("vanilla_id") and e.get("entries"):
            # a seat with no entry points in its record (nobody can sit in it): ours, each marker in from the front
            fix = e["entries"]
            raw = find_raw(p, "FURN", int(e["vanilla_id"], 16))
            n = raw.copy(OWN | int(fix["id"], 16))
            subs, mnam = [], 0
            for sb in n.subs:
                if sb.tag == "EDID":
                    sb.data = zstr(fix["edid"])
                if sb.tag == "MNAM":
                    mnam = struct.unpack_from("<I", sb.data, 0)[0]
                subs.append(sb)
                if sb.tag == "WBDT":
                    for bit in range(24):
                        if mnam & (1 << bit):
                            subs.append(Sub("FNPR", struct.pack("<HH", 1, 1)))  # (sit, in from the front)
            n.subs = subs
            tops["FURN"].append(n)
            catalog_h.append((n.formid, False, e["cat"], e["name"], e.get("sub") or ""))
            print(f"catalog: {e['name']}: our own {fix['edid']} {n.formid & 0xFFFFFF:03X} (Skyrim.esm {e['vanilla_id']} given entry points)")
            continue
        if e.get("vanilla_id"):
            # the game's own form, used as it is (a mannequin: an actor, with its scripts)
            vr = p.records.get(int(e["vanilla_id"], 16))
            catalog_h.append((int(e["vanilla_id"], 16), True, e["cat"], e["name"], e.get("sub") or style_sub(e["cat"], vr.model if vr else "")))
            # parts that come with it (a lamp post's light, a fire pit's flames and firelight): the game's own forms
            for part in e.get("parts", []):
                if part.get("own"):
                    # one of ours (a street lamp's candle: our Candle light), by its pinned local ID: uses no new ID
                    companions_h.append((int(e["vanilla_id"], 16), True, int(part["own"], 16), float(part["x"]), float(part["y"]), float(part["z"]), True))
                    continue
                pr = by_any_edid.get(part["edid"])
                if pr is None:
                    print(f"!! {e['name']}: part {part['edid']} not found")
                    continue
                companions_h.append((int(e["vanilla_id"], 16), True, pr.formid, float(part["x"]), float(part["y"]), float(part["z"])))
            print(f"catalog: {e['name']} (Skyrim.esm {e['vanilla_id']})")
            continue
        if e.get("model"):
            # a model shipped with Hearthshop (meshes\Hearthshop\...), on a static of our own; or, given door_like, a
            # door of ours wearing it (the game's door's sounds, its record otherwise)
            x0, y0, z0, x1, y1, z1 = e["bounds"]
            obnd = struct.pack("<6h", x0, y0, z0, x1, y1, z1)
            rid = OWN | int(e["id"], 16) if e.get("id") else ids()
            if e.get("door_like"):
                n = by_edid[e["door_like"]].copy(rid)
                subs = []
                for sb in n.subs:
                    if sb.tag == "EDID":
                        sb.data = zstr(f"HS_Late{k:02}")
                    elif sb.tag == "OBND":
                        sb.data = obnd
                    elif sb.tag == "FULL":
                        sb.data = zstr(e["name"])
                    elif sb.tag == "MODL":
                        sb.data = zstr(e["model"])
                    elif sb.tag == "MODT":
                        continue
                    subs.append(sb)
                n.subs = subs
                tops["DOOR"].append(n)
            else:
                tops["STAT"].append(Record("STAT", 0, rid, [Sub("EDID", zstr(f"HS_Late{k:02}")), Sub("OBND", obnd), Sub("MODL", zstr(e["model"]))]))
            catalog_h.append((rid, False, e["cat"], e["name"], e.get("sub") or ""))
            print(f"catalog: {e['name']} ({e['model']}{', a door' if e.get('door_like') else ''})")
            continue
        r = by_edid.get(e["edid"])
        if not r or not r.model:
            print(f"!! late catalog: {e['edid']} not found")
            continue
        if e.get("as_door"):
            # a door of Hearthshop's own wearing the game's (a Staff Door: customers never go through it, nor shop from
            # what's past it): the game's record, renamed
            rid = OWN | int(e["id"], 16)
            n = r.copy(rid)
            for sb in n.subs:
                if sb.tag == "EDID":
                    sb.data = zstr(f"HS_Late{k:02}")
                elif sb.tag == "FULL":
                    sb.data = zstr(e["name"])
            tops["DOOR"].append(n)
            catalog_h.append((rid, False, e["cat"], e["name"], e.get("sub") or ""))
            print(f"catalog: {e['name']} ({r.model}, a door)")
            continue
        if e.get("as_static"):
            # a plain static wearing the game's model (a shrine without its blessing): no name, nothing to use
            rid = OWN | int(e["id"], 16)
            tops["STAT"].append(Record("STAT", 0, rid, [Sub("EDID", zstr(f"HS_Late{k:02}")), Sub("OBND", r.get("OBND")), Sub("MODL", r.get("MODL"))]))
            catalog_h.append((rid, False, e["cat"], e["name"], e.get("sub") or ""))
            print(f"catalog: {e['name']} ({r.model}, a static)")
            continue
        rid = new_cont(f"HS_Late{k:02}", e["name"], r, int(e["id"], 16) if e.get("id") else None, opens=e["cat"] not in NO_INVENTORY)
        catalog_h.append((rid, False, e["cat"], e["name"], e.get("sub") or style_sub(e["cat"], r.model)))
        print(f"catalog: {e['name']} ({r.model})")

    # ---- light fixtures: a light of the game's, with a fixture's model (as its torch is): placed, it shines
    by_any = {r.edid: r for r in p.records.values() if r.edid}
    for e in picks.get("lights", []):
        fx, li = by_any.get(e["fixture"]), by_any.get(e["light"])
        if e.get("model"):
            # a fixture shipped with Hearthshop: its model and bounds given
            x0, y0, z0, x1, y1, z1 = e["bounds"]
            fx = Record("STAT", 0, 0, [Sub("OBND", struct.pack("<6h", x0, y0, z0, x1, y1, z1)), Sub("MODL", zstr(e["model"]))])
        if not fx or not li or li.tag != "LIGH":
            print(f"!! light fixture {e['name']}: {e['fixture']} / {e['light']} not found")
            continue
        r = li.copy(OWN | int(e["id"], 16))
        subs = []
        for s in r.subs:
            if s.tag == "EDID":
                subs.append(Sub("EDID", zstr("HS_Light_" + e["fixture"])))
            elif s.tag == "OBND":
                subs.append(Sub("OBND", fx.get("OBND")))
                subs.append(Sub("MODL", fx.get("MODL")))
                subs.append(Sub("FULL", zstr(e["name"])))
            elif s.tag in ("MODL", "MODT", "FULL", "VMAD"):
                continue
            else:
                subs.append(s)
        r.subs = subs
        tops["LIGH"].append(r)
        if not e.get("hidden"):  # (out of the catalog: its record kept, so ones already put up stay)
            catalog_h.append((r.formid, False, "Light", e["name"], light_sub(e["name"])))
        print(f"light: {e['name']} ({fx.model}, {e['light']})")

    # ---- (the doors to the street were once backed by a copy of each, a little outside it: it showed as a second door.
    # Gone; the room's fog colour is dark now instead. Their IDs stay taken, so the map markers after keep theirs)
    back_bases = set()
    for tlist, d, mid in backings:
        db = DOOR_RECORDS.get(base_of(d))
        if db is None or not db.get("MODL"):
            continue
        if db.formid not in back_bases:
            ids()
            back_bases.add(db.formid)
        ids()

    # ---- the doors between the rooms' rooms, to place where you like: the game's own forms, so they use no IDs (last in
    # the catalog: everything before keeps its place)
    seen_names = set()
    for fid, base in sorted(room_doors.items()):
        if any(c[0] == fid for c in catalog_h):
            continue
        name = picks.get("door_names", {}).get(f"{fid:06X}") or nice_name(base.model) or "Door"
        if name in seen_names:
            name = f"{name} {sum(1 for n in seen_names if n.startswith(name)) + 1}"
        seen_names.add(name)
        catalog_h.append((fid, True, "Decor", name, "Doors"))
        print(f"catalog: {name} (Skyrim.esm {fid:06X}), a room's door")

    # ---- map markers: one for each kind of shop, in Skyrim's (Tamriel's) persistent cell, hidden till the DLL moves it
    # to a shop and shows it (named for the shop, travelled to). Made last: every other form keeps its ID
    tamriel = find_raw(p, "WRLD", TAMRIEL)
    tam_cell = find_world_cell(p, TAMRIEL)
    map_markers = []
    if tamriel is not None and tam_cell is not None:
        for k in KINDS:
            mid = ids.keep(f"marker:{k}")
            map_markers.append(Record("REFR", PERSISTENT | 0x800, mid, [  # (initially disabled: off the compass till shown)
                Sub("EDID", zstr(f"HS_MapMarker_{k}")), Sub("NAME", struct.pack("<I", MAP_MARKER)),
                Sub("XMRK", b""), Sub("FNAM", struct.pack("<B", 0)), Sub("FULL", zstr("Hearthshop")),
                Sub("TNAM", struct.pack("<BB", 3, 0)),  # (a settlement's icon)
                Sub("DATA", struct.pack("<6f", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0))]))
        print(f"{len(map_markers)} map markers (Tamriel's persistent cell)")
    else:
        print("!! Tamriel or its persistent cell not found: no map markers")

    # ---- the hired hand: a quest of Hearthshop's own whose aliases a hand at work is put in, and the packages they
    # carry. An alias's packages come before the actor's own, whatever those are (a hired wench's sandbox at her
    # editor location always won over packages handed her by the DLL: the game threw those away on every look at her
    # AI). Which of the two runs is her rank in HSHiredHandFaction: 0, leaning on the counter (Skyrim.esm
    # GuardRiftenExteriorTowerStay: sat on her linked ref, a CounterLeanMarker the DLL puts behind the Hired Counter);
    # 1, stood where she is, serving (Skyrim.esm DoNothing). Not in the faction (let go): neither, her own life again
    hand_h = {}
    hh = picks.get("hired_hand")
    if hh:
        fac_id = OWN | int(hh["faction"]["id"], 16)
        tops["FACT"].append(Record("FACT", 0, fac_id, [
            Sub("EDID", zstr(hh["faction"]["edid"])),
            Sub("DATA", struct.pack("<I", 0x1)),  # (hidden from the player)
            Sub("CRVA", bytes(20))]))  # (no crime)
        hand_h["faction"] = fac_id
        packs = []
        for part in ("lean_package", "serve_package", "off_package", "sleep_package"):
            if part not in hh:
                continue
            hp = hh[part]
            src = find_raw(p, "PACK", int(hp["from"], 16))
            if src is None:
                print("!! the hand's package: Skyrim.esm's", hp["from"], "not found")
                continue
            r = src.copy(OWN | int(hp["id"], 16))
            subs = []
            drop = set(hp.get("drop", []))
            for sb in r.subs:
                if sb.tag in drop:
                    continue
                if sb.tag == "EDID":
                    sb.data = zstr(hp["edid"])
                elif sb.tag == "PSDT":
                    sb.data = struct.pack("<bbBbb3si", -1, -1, 0, -1, -1, b"\0\0\0", 0)  # (any day, any hour)
                elif sb.tag == "PLDT" and hp.get("location"):
                    sb.data = struct.pack("<IIi", *hp["location"])  # (where: type, form, radius)
                subs.append(sb)
                if sb.tag == "PSDT":
                    # GetFactionRank HSHiredHandFaction == rank (on the subject): -1 not in it, so neither runs
                    subs.append(Sub("CTDA", struct.pack("<B3sfHHIIIIi", 0x00, b"\0\0\0", float(hp["rank"]), 73, 0,
                                                        fac_id, 0, 0, 0, -1)))
            r.subs = subs
            tops["PACK"].append(r)
            packs.append(r.formid)
            hand_h[part] = r.formid
            print(f"the hand's package: {hp['edid']} {r.formid & 0xFFFFFF:03X} (from {hp['from']}), at rank {hp['rank']}")
        q = hh["quest"]
        slots = int(q["slots"])
        qsubs = [Sub("EDID", zstr(q["edid"])),
                 # Start Game Enabled (and enabled), its priority; no type
                 Sub("DNAM", struct.pack("<HBB4sI", 0x0011, int(q["priority"]), 0, b"\0\0\0\0", 0)),
                 Sub("NEXT", b""),
                 Sub("ANAM", struct.pack("<I", slots))]
        for i in range(slots):
            # optional, filled by the DLL (ForceRefTo), and allowed to take someone another quest has reserved
            qsubs += [Sub("ALST", struct.pack("<I", i)), Sub("ALID", zstr(f"Hand{i}")),
                      Sub("FNAM", struct.pack("<I", 0x2 | 0x80 | 0x200 | 0x10000))]
            qsubs += [Sub("ALPC", struct.pack("<I", pk)) for pk in packs]
            qsubs += [Sub("VTCK", struct.pack("<I", 0)), Sub("ALED", b"")]
        quest_id = OWN | int(q["id"], 16)
        tops["QUST"].append(Record("QUST", 0, quest_id, qsubs))
        hand_h["quest"] = quest_id
        hand_h["slots"] = slots
        print(f"the hand's quest: {q['edid']} {quest_id & 0xFFFFFF:03X}, {slots} aliases, {len(packs)} packages each")

    # ---- a customer sat at a table (the tavern: eating and drinking what they bought): a package of Hearthshop's own,
    # handed them by the DLL (as the game's DoNothing is, to hold them): sat in their linked ref, a chair or bench by a
    # table, any time. A copy of Skyrim.esm GuardRiftenExteriorTowerStay (the hand's lean is another), its schedule
    # any day and hour, none of its conditions
    sit_h = {}
    cs = picks.get("customer_sit_package")
    if cs:
        src = find_raw(p, "PACK", int(cs["from"], 16))
        if src is None:
            print("!! the customers' sit package: Skyrim.esm's", cs["from"], "not found")
        else:
            r = src.copy(OWN | int(cs["id"], 16))
            subs = []
            for sb in r.subs:
                if sb.tag == "EDID":
                    sb.data = zstr(cs["edid"])
                elif sb.tag == "PSDT":
                    sb.data = struct.pack("<bbBbb3si", -1, -1, 0, -1, -1, b"\0\0\0", 0)  # (any day, any hour)
                elif sb.tag in ("CTDA", "CITC", "CIS1", "CIS2"):
                    continue  # (none of its conditions)
                subs.append(sb)
            r.subs = subs
            tops["PACK"].append(r)
            sit_h["package"] = r.formid
            print(f"the customers' sit package: {cs['edid']} {r.formid & 0xFFFFFF:03X} (from {cs['from']})")

    # ---- flyers: the note (a copy of one of the game's, named; its text the DLL's, for the shop each was printed
    # for), and the line to hand one over: a quest of Hearthshop's own, its top-level branch, the topic "Give a flyer"
    # (shown with a flyer on you, to someone who hasn't one) and its one info (goodbye: the DLL hands it over then)
    flyer_h = {}
    fl = picks.get("flyers")
    if fl:
        src = find_raw(p, "BOOK", int(fl["book"]["from"], 16))
        if src is None:
            print("!! flyers: Skyrim.esm's note", fl["book"]["from"], "not found")
        else:
            book_id = OWN | int(fl["book"]["id"], 16)
            b = src.copy(book_id)
            subs = []
            for sb in b.subs:
                if sb.tag == "EDID":
                    sb.data = zstr(fl["book"]["edid"])
                elif sb.tag == "FULL":
                    sb.data = zstr(fl["book"]["name"])
                elif sb.tag == "DESC":
                    sb.data = zstr("Come and see what's on the shelves!")
                elif sb.tag == "CNAM":
                    sb.data = zstr("")
                elif sb.tag == "DATA":
                    sb.data = struct.pack("<BBHiIf", 0, 0xFF, 0, -1, 0, 0.0)  # (a note; no skill; no value, no weight)
                elif sb.tag in ("KSIZ", "KWDA"):
                    continue  # (not a book to sell: no vendor keyword)
                subs.append(sb)
            b.subs = subs
            tops["BOOK"].append(b)
            flyer_h["book"] = book_id
            # one of its own for each kind of shop (the DLL names each for its shop): copies of it
            per_ids = []
            for ps in fl.get("per_shop", []):
                pb = b.copy(OWN | int(ps["id"], 16))
                for sb in pb.subs:
                    if sb.tag == "EDID":
                        sb.data = zstr(ps["edid"])
                    elif sb.tag == "FULL":
                        sb.data = zstr(ps["name"])
                tops["BOOK"].append(pb)
                per_ids.append(pb.formid)
            flyer_h["per_shop"] = per_ids
            quest_id = OWN | int(fl["quest"]["id"], 16)
            branch_id = OWN | int(fl["branch"]["id"], 16)
            topic_id = OWN | int(fl["topic"]["id"], 16)
            info_id = OWN | int(fl["info"]["id"], 16)
            tops["QUST"].append(Record("QUST", 0, quest_id, [
                Sub("EDID", zstr(fl["quest"]["edid"])),
                Sub("DNAM", struct.pack("<HBB4sI", 0x0011, int(fl["quest"]["priority"]), 0, b"\0\0\0\0", 0)),  # (start game enabled)
                Sub("NEXT", b""), Sub("ANAM", struct.pack("<I", 0))]))
            tops["DLBR"].append(Record("DLBR", 0, branch_id, [
                Sub("EDID", zstr(fl["branch"]["edid"])), Sub("QNAM", struct.pack("<I", quest_id)),
                Sub("TNAM", struct.pack("<I", 0)),  # (the player's)
                Sub("DNAM", struct.pack("<I", 0x1)),  # (top-level)
                Sub("SNAM", struct.pack("<I", topic_id))]))
            dial = Record("DIAL", 0, topic_id, [
                Sub("EDID", zstr(fl["topic"]["edid"])), Sub("FULL", zstr(fl["topic"]["prompt"])),
                Sub("PNAM", struct.pack("<f", 50.0)), Sub("BNAM", struct.pack("<I", branch_id)), Sub("QNAM", struct.pack("<I", quest_id)),
                Sub("DATA", struct.pack("<BBH", 0, 0, 0)),  # (a topic; custom)
                Sub("SNAM", b"CUST"), Sub("TIFC", struct.pack("<I", 1))])
            # GetItemCount (47) of the flyer: the player's 1 or more (run on a reference: the player), the one spoken
            # to's none
            ctda = lambda op, val, run, ref: Sub("CTDA", struct.pack("<B3sfHHIIIIi", op << 5, b"\0\0\0", float(val), 47, 0, book_id, 0, run, ref, -1))
            # and not in the faction of those handed one already (GetInFaction, 71, on the one spoken to == 0): the
            # flyer's gone once given (not in their pack), so this is how the line knows
            given_id = OWN | int(fl["given"]["id"], 16) if "given" in fl else 0
            if given_id:
                tops["FACT"].append(Record("FACT", 0, given_id, [
                    Sub("EDID", zstr(fl["given"]["edid"])),
                    Sub("DATA", struct.pack("<I", 0x1)),  # (hidden from the player)
                    Sub("CRVA", bytes(20))]))
                flyer_h["given"] = given_id
            notgiven = [Sub("CTDA", struct.pack("<B3sfHHIIIIi", 0, b"\0\0\0", 0.0, 71, 0, given_id, 0, 0, 0, -1))] if given_id else []
            # and only to whom the shops take (Who comes in): GetIsSex Female (70, its parameter 1) on the one spoken to
            # == HSFlyerSex (a global, compared to: flag 4; 1 women, 0 men), OR HSFlyerAnySex (GetGlobalValue, 74) == 1.
            # (130 is GetIsVoiceType: with no voice type given, the line was never offered to anyone)
            sexcond = []
            if "sex" in fl and "any_sex" in fl:
                sex_id = OWN | int(fl["sex"]["id"], 16)
                any_id = OWN | int(fl["any_sex"]["id"], 16)
                tops["GLOB"].append(Record("GLOB", 0, sex_id, [Sub("EDID", zstr(fl["sex"]["edid"])), Sub("FNAM", b"s"), Sub("FLTV", struct.pack("<f", 1.0))]))
                tops["GLOB"].append(Record("GLOB", 0, any_id, [Sub("EDID", zstr(fl["any_sex"]["edid"])), Sub("FNAM", b"s"), Sub("FLTV", struct.pack("<f", 1.0))]))
                sexcond = [Sub("CTDA", struct.pack("<B3sIHHIIIIi", 0x04 | 0x01, b"\0\0\0", sex_id, 70, 0, 1, 0, 0, 0, -1)),
                           Sub("CTDA", struct.pack("<B3sfHHIIIIi", 0, b"\0\0\0", 1.0, 74, 0, any_id, 0, 0, 0, -1))]
                flyer_h.update(sex=sex_id, any_sex=any_id)
            # which flyer: a topic each under it, shown with that flyer on you (its prompt the shop's name, the DLL's)
            choice_dials = []
            choice_h = []
            chance_id = OWN | int(fl["chance"]["id"], 16) if "chance" in fl else 0
            if chance_id:
                tops["GLOB"].append(Record("GLOB", 0, chance_id, [Sub("EDID", zstr(fl["chance"]["edid"])), Sub("FNAM", b"s"), Sub("FLTV", struct.pack("<f", 50.0))]))
                flyer_h["chance"] = chance_id
            for c in fl.get("choices", []):
                kind = int(c["kind"])
                ct_id = OWN | int(c["topic"], 16)
                ci_id = OWN | int(c["info"], 16)
                fid = per_ids[kind] if 0 <= kind < len(per_ids) else book_id
                name = fl["per_shop"][kind]["name"] if 0 <= kind < len(per_ids) else "An old flyer"
                cd = Record("DIAL", 0, ct_id, [
                    Sub("EDID", zstr(f"HSFlyerChoice{kind if kind >= 0 else 'Old'}")), Sub("FULL", zstr(name)),
                    Sub("PNAM", struct.pack("<f", 50.0)), Sub("BNAM", struct.pack("<I", branch_id)), Sub("QNAM", struct.pack("<I", quest_id)),
                    Sub("DATA", struct.pack("<BBH", 0, 0, 0)), Sub("SNAM", b"CUST"), Sub("TIFC", struct.pack("<I", 1))])
                ci = Record("INFO", 0, ci_id, [
                    Sub("ENAM", struct.pack("<HH", 0x0001, 0)),  # (goodbye: the DLL hands it over then)
                    Sub("PNAM", struct.pack("<I", 0)), Sub("CNAM", struct.pack("<B", 0)),
                    Sub("TRDT", struct.pack("<II4sB3sIB3s", 0, 50, b"\0" * 4, 1, b"\0" * 3, 0, 0, b"\0" * 3)),
                    Sub("NAM1", zstr(fl.get("choice_response", "Hm. I'll have a look."))), Sub("NAM2", zstr("")), Sub("NAM3", zstr("")),
                    Sub("CTDA", struct.pack("<B3sfHHIIIIi", 3 << 5, b"\0\0\0", 1.0, 47, 0, fid, 0, 2, 0x14, -1))])
                # (taken by chance: GetRandomPercent (77) under HSFlyerChance (a global, flag 4); else the 'no' below)
                if chance_id:
                    ci.subs.append(Sub("CTDA", struct.pack("<B3sIHHIIIIi", (4 << 5) | 0x04, b"\0\0\0", chance_id, 77, 0, 0, 0, 0, 0, -1)))
                infos_c = [ci]
                no_id = OWN | int(c["no"], 16) if "no" in c else 0
                if no_id:
                    infos_c.append(Record("INFO", 0, no_id, [
                        Sub("ENAM", struct.pack("<HH", 0x0001, 0)),  # (goodbye: the flyer stays yours)
                        Sub("PNAM", struct.pack("<I", ci_id)), Sub("CNAM", struct.pack("<B", 0)),
                        Sub("TRDT", struct.pack("<II4sB3sIB3s", 0, 50, b"\0" * 4, 1, b"\0" * 3, 0, 0, b"\0" * 3)),
                        Sub("NAM1", zstr(fl.get("choice_no", "Nah, not interested."))), Sub("NAM2", zstr("")), Sub("NAM3", zstr("")),
                        Sub("CTDA", struct.pack("<B3sfHHIIIIi", 3 << 5, b"\0\0\0", 1.0, 47, 0, fid, 0, 2, 0x14, -1))]))
                cd.subs[-1] = Sub("TIFC", struct.pack("<I", len(infos_c)))
                choice_dials.append((cd, infos_c))
                choice_h.append((kind, ct_id, ci_id, no_id))
            info = Record("INFO", 0, info_id, [
                Sub("ENAM", struct.pack("<HH", 0x0001 if not choice_h else 0, 0)),  # (goodbye, or the choice of which)
                Sub("PNAM", struct.pack("<I", 0)), Sub("CNAM", struct.pack("<B", 0))] +
                [Sub("TCLT", struct.pack("<I", ct)) for _, ct, _, _ in choice_h] + [
                Sub("TRDT", struct.pack("<II4sB3sIB3s", 0, 50, b"\0" * 4, 1, b"\0" * 3, 0, 0, b"\0" * 3)),
                Sub("NAM1", zstr(fl["info"]["response"])), Sub("NAM2", zstr("")), Sub("NAM3", zstr("")),
                # (a flyer on you: the old one, or any shop's, OR'd; then the old one not on them, and not handed one)
                ] + [Sub("CTDA", struct.pack("<B3sfHHIIIIi", (3 << 5) | 0x01, b"\0\0\0", 1.0, 47, 0, fid, 0, 2, 0x14, -1)) for fid in per_ids] +
                [ctda(3, 1, 2, 0x14), ctda(0, 0, 0, 0)] + notgiven + sexcond)
            dials.append((dial, [info]))
            dials.extend(choice_dials)
            flyer_h.update(quest=quest_id, topic=topic_id, info=info_id, choices=choice_h)
            print(f"flyers: note {book_id & 0xFFFFFF:03X}, quest {quest_id & 0xFFFFFF:03X}, topic {topic_id & 0xFFFFFF:03X}, info {info_id & 0xFFFFFF:03X}")

    # ---- chatter: the game's own lines, said in shops (a customer asking the price, the hand greeting them). A quest
    # of Hearthshop's own (start game enabled), a global, and one topic (in a normal branch: never in the dialogue menu), its
    # infos each sharing one of Skyrim.esm's (DNAM: its words and its voice files), said when the global is the info's
    # place in the list (GetGlobalValue, 74). The DLL sets the global, and has them Say the topic
    chat_h = {}
    if ch.get("lines"):
        quest_id = OWN | int(ch["quest"]["id"], 16)
        glob_id = OWN | int(ch["global"]["id"], 16)
        topic_id = OWN | int(ch["topic"]["id"], 16)
        tops["GLOB"].append(Record("GLOB", 0, glob_id, [Sub("EDID", zstr(ch["global"]["edid"])), Sub("FNAM", b"s"), Sub("FLTV", struct.pack("<f", -1.0))]))
        tops["QUST"].append(Record("QUST", 0, quest_id, [
            Sub("EDID", zstr(ch["quest"]["edid"])),
            Sub("DNAM", struct.pack("<HBB4sI", 0x0011, int(ch["quest"]["priority"]), 0, b"\0\0\0\0", 0)),  # (start game enabled)
            Sub("NEXT", b""), Sub("ANAM", struct.pack("<I", 0))]))
        lines = ch["lines"]
        # (its branch: a topic outside one has none of its lines loaded by the game; normal, so not in the menu)
        cbr_id = OWN | int(ch["branch"]["id"], 16)
        tops["DLBR"].append(Record("DLBR", 0, cbr_id, [
            Sub("EDID", zstr(ch["branch"]["edid"])), Sub("QNAM", struct.pack("<I", quest_id)), Sub("TNAM", struct.pack("<I", 0)),
            Sub("DNAM", struct.pack("<I", 0)), Sub("SNAM", struct.pack("<I", topic_id))]))
        dial = Record("DIAL", 0, topic_id, [
            Sub("EDID", zstr(ch["topic"]["edid"])),
            Sub("PNAM", struct.pack("<f", 50.0)), Sub("BNAM", struct.pack("<I", cbr_id)), Sub("QNAM", struct.pack("<I", quest_id)),
            Sub("DATA", struct.pack("<BBH", 0, 0, 0)),  # (a topic; custom)
            Sub("SNAM", b"CUST"), Sub("TIFC", struct.pack("<I", len(lines)))])
        infos = []
        for i, ln in enumerate(lines):
            shared = int(ln["info"], 16)
            infos.append(Record("INFO", 0, OWN | int(ln["id"], 16), [
                Sub("ENAM", struct.pack("<HH", 0, 0)), Sub("CNAM", struct.pack("<B", 0)),
                Sub("DNAM", struct.pack("<I", shared)),
                # GetGlobalValue (74) of ours == its place
                Sub("CTDA", struct.pack("<B3sfHHIIIIi", 0, b"\0\0\0", float(i), 74, 0, glob_id, 0, 0, 0, -1))]))
        dials.append((dial, infos))
        chat_h = dict(quest=quest_id, glob=glob_id, topic=topic_id)
        print(f"chatter: quest {quest_id & 0xFFFFFF:03X}, global {glob_id & 0xFFFFFF:03X}, topic {topic_id & 0xFFFFFF:03X}, {len(lines)} lines")

    # ---- the tavern's bards: each a copy of one of the game's bards (their outfit, class, and the bards' factions: the
    # game's bard songs are for those in BardSingerFaction), its looks, people and voice from another of the game's
    # people (Use Traits: the game's own face for them), unique and protected, no packages (the DLL has them stand and
    # play), no scripts, no home, no crime faction
    bards_h = []
    for b in (picks.get("bards") or {}).get("list", []):
        src = find_raw(p, "NPC_", int(b["from"], 16))
        face = find_raw(p, "NPC_", int(b["face"], 16))
        if src is None or face is None:
            print("!! bard", b["name"], ": Skyrim.esm's", b["from"] if src is None else b["face"], "not found")
            continue
        r = src.copy(OWN | int(b["id"], 16))
        female = bool(struct.unpack_from("<I", face.get("ACBS"), 0)[0] & 0x1)
        subs = []
        for sb in r.subs:
            if sb.tag in ("VMAD", "SNAM", "CNTO", "COCT", "PKID", "CRIF", "INAM", "SPCT", "SPLO", "PRKR", "PRKZ", "KSIZ", "KWDA", "TPLT"):
                continue
            if sb.tag == "EDID":
                sb.data = zstr(b["edid"])
            elif sb.tag == "FULL":
                sb.data = zstr(b["name"])
            elif sb.tag == "ACBS":
                d = bytearray(sb.data)
                fl = struct.unpack_from("<I", d, 0)[0]
                fl = (fl & ~0x1 & ~0x8) | (0x1 if female else 0) | 0x20 | 0x800  # (her or his sex; no respawn; unique, protected)
                struct.pack_into("<I", d, 0, fl)
                struct.pack_into("<H", d, 18, 0x0001)  # (template: Use Traits)
                sb.data = bytes(d)
            elif sb.tag == "VTCK":
                sb.data = face.get("VTCK")
            elif sb.tag == "RNAM":
                sb.data = face.get("RNAM")
            subs.append(sb)
            if sb.tag == "ACBS":
                # BardSingerFaction, JobBardFaction (rank 0)
                subs += [Sub("SNAM", struct.pack("<Ib3s", 0x000CF8F9, 0, b"\0\0\0")), Sub("SNAM", struct.pack("<Ib3s", 0x00053514, 0, b"\0\0\0"))]
            if sb.tag == "VTCK":
                subs.append(Sub("TPLT", struct.pack("<I", int(b["face"], 16))))
        r.subs = subs
        tops["NPC_"].append(r)
        bards_h.append((r.formid, female, b["name"], b["people"]))
        print(f"bard: {b['name']} {r.formid & 0xFFFFFF:03X} ({b['people']}, from {b['from']}, looks {b['face']})")

    # ---- the tavern's cooks: each a copy of one of the game's innkeepers (their outfit, class), looks, people and voice
    # from another of the game's people (Use Traits), unique and protected, no scripts, no home, no crime faction. In
    # the game's innkeeper and merchant factions (its own innkeeper lines: "What have you got for sale?", the rumors)
    # and the tavern's vendor faction (its wares: the inn's food and drink, from a chest of Hearthshop's own). Their
    # package: a sandbox round their linked ref (the kitchen's fire: the DLL links them to it)
    cooks_h = []
    cook_h = {}
    ck = picks.get("cooks")
    if ck:
        JOB_INNKEEPER, JOB_MERCHANT, INNKEEPER_WARES = 0x0005091B, 0x00051596, 0x000914F0
        chest_src = find_raw(p, "CONT", int(ck["chest"]["from"], 16))
        pk_src = find_raw(p, "PACK", int(ck["package"]["from"], 16))
        settle = next((c for c in cells if c[0].get("EDID") == zstr("HSSettleRoom")), None)
        if chest_src is None or pk_src is None or settle is None:
            print("!! cooks: Skyrim.esm's chest or package, or the settle room, not found: no cooks")
            ck = None
    if ck:
        # the chest (its food, drink and gold; respawns), out of sight under the settle room
        chest_id = OWN | int(ck["chest"]["id"], 16)
        c = chest_src.copy(chest_id)
        drop = {int(x, 16) for x in ck["chest"].get("drop", [])}
        subs = []
        for sb in c.subs:
            if sb.tag == "EDID":
                sb.data = zstr(ck["chest"]["edid"])
            elif sb.tag == "CNTO" and struct.unpack_from("<I", sb.data, 0)[0] in drop:
                continue
            subs.append(sb)
        n_items = sum(1 for sb in subs if sb.tag == "CNTO")
        for sb in subs:
            if sb.tag == "COCT":
                sb.data = struct.pack("<I", n_items)
        c.subs = subs
        tops["CONT"].append(c)
        chest_ref = OWN | int(ck["chest"]["ref"], 16)
        settle[1].append(Record("REFR", PERSISTENT, chest_ref, [Sub("EDID", zstr(ck["chest"]["edid"] + "Ref")), Sub("NAME", struct.pack("<I", chest_id)),
                                                                Sub("DATA", struct.pack("<6f", 0.0, 0.0, -2000.0, 0.0, 0.0, 0.0))]))
        # the vendor faction: the innkeepers' wares (food, raw food), any hour, near self; hidden, no crime
        vf = ck["vendor_faction"]
        vend_id = OWN | int(vf["id"], 16)
        tops["FACT"].append(Record("FACT", 0, vend_id, [
            Sub("EDID", zstr(vf["edid"])),
            Sub("DATA", struct.pack("<I", 0x4000 | 0x1)),  # (a vendor; hidden from the player)
            Sub("CRVA", bytes(20)),
            Sub("VEND", struct.pack("<I", INNKEEPER_WARES)),
            Sub("VENC", struct.pack("<I", chest_ref)),
            Sub("VENV", struct.pack("<HHHBBBBH", 0, 24, 0, 0, 0, 0, 0, 0)),  # (0 to 24: any hour; buys what it sells)
            Sub("PLVD", struct.pack("<IIi", 12, 0, 0))]))  # (near self: wherever they are)
        # the package: a sandbox round their linked ref, any time
        pk = ck["package"]
        r = pk_src.copy(OWN | int(pk["id"], 16))
        psubs = []
        for sb in r.subs:
            if sb.tag == "EDID":
                sb.data = zstr(pk["edid"])
            elif sb.tag == "PSDT":
                sb.data = struct.pack("<bbBbb3si", -1, -1, 0, -1, -1, b"\0\0\0", 0)  # (any day, any hour)
            elif sb.tag == "PLDT":
                sb.data = struct.pack("<IIi", *pk["location"])  # (round the linked ref)
            elif sb.tag in ("CTDA", "CITC", "CIS1", "CIS2", "VMAD"):
                continue
            psubs.append(sb)
        r.subs = psubs
        tops["PACK"].append(r)
        cook_pack = r.formid
        cook_h = {"vendor": vend_id, "chest": chest_ref, "package": cook_pack}
        for b in ck.get("list", []):
            src = find_raw(p, "NPC_", int(b["from"], 16))
            face = find_raw(p, "NPC_", int(b["face"], 16))
            if src is None or face is None:
                print("!! cook", b["name"], ": Skyrim.esm's", b["from"] if src is None else b["face"], "not found")
                continue
            r = src.copy(OWN | int(b["id"], 16))
            female = bool(struct.unpack_from("<I", face.get("ACBS"), 0)[0] & 0x1)
            subs = []
            for sb in r.subs:
                if sb.tag in ("VMAD", "SNAM", "CNTO", "COCT", "PKID", "CRIF", "INAM", "SPCT", "SPLO", "PRKR", "PRKZ", "KSIZ", "KWDA", "TPLT"):
                    continue
                if sb.tag == "EDID":
                    sb.data = zstr(b["edid"])
                elif sb.tag == "FULL":
                    sb.data = zstr(b["name"])
                elif sb.tag == "ACBS":
                    d = bytearray(sb.data)
                    fl = struct.unpack_from("<I", d, 0)[0]
                    fl = (fl & ~0x1 & ~0x8) | (0x1 if female else 0) | 0x20 | 0x800  # (her or his sex; no respawn; unique, protected)
                    struct.pack_into("<I", d, 0, fl)
                    struct.pack_into("<H", d, 18, 0x0001)  # (template: Use Traits)
                    sb.data = bytes(d)
                elif sb.tag == "VTCK":
                    sb.data = face.get("VTCK")
                elif sb.tag == "RNAM":
                    sb.data = face.get("RNAM")
                subs.append(sb)
                if sb.tag == "ACBS":
                    # JobInnkeeperFaction, JobMerchantFaction, the tavern's vendor faction (rank 0)
                    subs += [Sub("SNAM", struct.pack("<Ib3s", f, 0, b"\0\0\0")) for f in (JOB_INNKEEPER, JOB_MERCHANT, vend_id)]
                if sb.tag == "VTCK":
                    subs.append(Sub("TPLT", struct.pack("<I", int(b["face"], 16))))
                if sb.tag == "AIDT":
                    subs.append(Sub("PKID", struct.pack("<I", cook_pack)))
            r.subs = subs
            tops["NPC_"].append(r)
            cooks_h.append((r.formid, female, b["name"], b["people"]))
            print(f"cook: {b['name']} {r.formid & 0xFFFFFF:03X} ({b['people']}, from {b['from']}, looks {b['face']})")
        print(f"cooks: the tavern's wares {vend_id & 0xFFFFFF:03X} (chest {chest_id & 0xFFFFFF:03X}, at {chest_ref & 0xFFFFFF:03X}, {n_items} lists), package {cook_pack & 0xFFFFFF:03X}")

    # ---- write
    recs = []
    payload = b""
    for tag in ("GLOB", "STAT", "DOOR", "CONT", "ACTI", "FURN", "BOOK", "LIGH", "FACT", "NPC_", "PACK", "QUST", "DLBR"):
        if tops[tag]:
            payload += esm.group(tag, b"".join(esm.record_bytes(r) for r in tops[tag]))
            recs += tops[tag]
    if dials:
        # each topic, then its infos in a group of their own (type 7, labelled with the topic)
        payload += esm.group("DIAL", b"".join(esm.record_bytes(d) + esm.group(struct.pack("<I", d.formid), b"".join(esm.record_bytes(i) for i in infos), 7)
                                              for d, infos in dials))
        for d, infos in dials:
            recs += [d] + infos
    if navi_entries:
        game_navi = (p.by_type.get("NAVI") or [None])[0]
        navi = Record("NAVI", 0, game_navi.formid if game_navi else NAVI_ID, [Sub("NVER", struct.pack("<I", 12))] + [Sub("NVMI", e) for e in navi_entries],
                      version=game_navi.version if game_navi else 44)
        payload += esm.group("NAVI", esm.record_bytes(navi))
        recs.append(navi)
    if cells:
        blocks = {}
        for c, pers, temp in cells:
            block, subblock = c.formid % 10, (c.formid // 10) % 10
            children = b""
            if pers:
                children += esm.group(struct.pack("<I", c.formid), b"".join(esm.record_bytes(r) for r in pers), 8)
            if temp:
                children += esm.group(struct.pack("<I", c.formid), b"".join(esm.record_bytes(r) for r in temp), 9)
            body = esm.record_bytes(c) + esm.group(struct.pack("<I", c.formid), children, 6)
            blocks.setdefault(block, {}).setdefault(subblock, b"")
            blocks[block][subblock] += body
            recs += [c] + pers + temp
        cell_payload = b""
        for b in sorted(blocks):
            sub_payload = b"".join(esm.group(struct.pack("<i", sb), blocks[b][sb], 3) for sb in sorted(blocks[b]))
            cell_payload += esm.group(struct.pack("<i", b), sub_payload, 2)
        payload += esm.group("CELL", cell_payload)
    if map_markers:
        # the world's record as Skyrim.esm has it (its offsets table left out: it points into Skyrim.esm), its persistent
        # cell, and in it the markers
        tamriel.subs = [s for s in tamriel.subs if s.tag != "OFST"]
        kids = esm.group(struct.pack("<I", tam_cell.formid), b"".join(esm.record_bytes(r) for r in map_markers), 8)
        world_kids = esm.record_bytes(tam_cell) + esm.group(struct.pack("<I", tam_cell.formid), kids, 6)
        payload += esm.group("WRLD", esm.record_bytes(tamriel) + esm.group(struct.pack("<I", TAMRIEL), world_kids, 1))
        recs += [tamriel, tam_cell] + map_markers
    light = ids.next <= 0xFFF
    if not light:
        print(f"note: {ids.next - FIRST} new forms, more than a light plugin holds: Hearthshop.esp is a full plugin")
    with open(out_esp, "wb") as f:
        f.write(esm.header(["Skyrim.esm"], OWN | ids.next, len(recs), esl=light, desc="Hearthshop: run your own shop") + payload)
    print(f"wrote {out_esp}: {len(recs)} records, {ids.next - FIRST} new forms")

    # ---- the header for the DLL
    L = ["// Generated by tools/make_esp.py - do not edit by hand.", "#pragma once", "", "#include <cstdint>", "", "namespace EspIds", "{",
         '\tinline constexpr const char* kPlugin = "Hearthshop.esp";', "\tinline constexpr bool        kGenerated = true;", ""]
    L += open(os.path.join(ROOT, "tools", "espids_types.h.in")).read().rstrip().split("\n")
    L.append("")
    L.append("\tinline constexpr ShopForms kShops[6] = {")
    for k, s in zip(KINDS, shops_h):
        if s is None:
            L.append(f"\t\t{{}},  // {k}: not built")
        else:
            b, d, dx, dy, dz, dyaw, oyaw, c, e, di, x0, y0, x1, y1, fz = s
            b, d, c, e, di = (v & 0xFFFFFF for v in (b, d, c, e, di))
            L.append(f"\t\t{{ 0x{b:03X}, 0x{d:03X}, {dx:.1f}f, {dy:.1f}f, {dz:.1f}f, {dyaw:.4f}f, {oyaw:.4f}f, 0x{c:03X}, 0x{e:03X}, 0x{di:03X}, "
                     f"{x0:.1f}f, {y0:.1f}f, {x1:.1f}f, {y1:.1f}f, {fz:.1f}f }},  // {k}")
    L.append("\t};")
    L.append("\t// the buildings' other doorways: each gets a door that takes you in too")
    L.append("\t// the hired hand at work: put in one of the quest's aliases, her rank in the faction picking its package")
    L.append(f"\tinline constexpr std::uint32_t kHandQuest = 0x{hand_h.get('quest', 0) & 0xFFFFFF:03X};  // QUST: HSHiredHandsQuest (0: none)")
    L.append(f"\tinline constexpr std::uint32_t kHandSlots = {hand_h.get('slots', 0)};  // its aliases, IDs 0 up")
    L.append(f"\tinline constexpr std::uint32_t kHandFaction = 0x{hand_h.get('faction', 0) & 0xFFFFFF:03X};  // FACT: rank 0 leaning, 1 serving")
    L.append(f"\tinline constexpr std::uint32_t kHandLeanPackage = 0x{hand_h.get('lean_package', 0) & 0xFFFFFF:03X};  // PACK: leaning on her linked ref (a CounterLeanMarker)")
    L.append(f"\tinline constexpr std::uint32_t kHandServePackage = 0x{hand_h.get('serve_package', 0) & 0xFFFFFF:03X};  // PACK: stood where she is")
    L.append(f"\tinline constexpr std::uint32_t kHandOffPackage = 0x{hand_h.get('off_package', 0) & 0xFFFFFF:03X};  // PACK: about the shop while you're away (wander, sit, sleep)")
    L.append(f"\tinline constexpr std::uint32_t kHandSleepPackage = 0x{hand_h.get('sleep_package', 0) & 0xFFFFFF:03X};  // PACK: to bed in the shop at night (rank 3)")
    L.append(f"\tinline constexpr std::uint32_t kCustomerSitPackage = 0x{sit_h.get('package', 0) & 0xFFFFFF:03X};  // PACK: sat in their linked ref (a seat by a table), any time")
    L.append(f"\tinline constexpr std::uint32_t kFlyer = 0x{flyer_h.get('book', 0) & 0xFFFFFF:03X};  // BOOK: a shop's flyer (its text the DLL's)")
    L.append(f"\tinline constexpr std::uint32_t kFlyerQuest = 0x{flyer_h.get('quest', 0) & 0xFFFFFF:03X};  // QUST: the line to give one (started if not running)")
    L.append("\tinline constexpr std::uint32_t kFlyerOf[] = { " + ", ".join(f"0x{x & 0xFFFFFF:03X}" for x in flyer_h.get("per_shop", [])) + " };  // BOOK: each kind of shop's own flyer (sim::ShopKind order; named for its shop by the DLL)")
    L.append("\tstruct FlyerChoice\n\t{\n\t\tint kind; std::uint32_t topic, info, no;\n\t};")
    L.append("\tinline constexpr FlyerChoice kFlyerChoices[] = { " + ", ".join(f"{{ {k}, 0x{tp & 0xFFFFFF:03X}, 0x{inf & 0xFFFFFF:03X}, 0x{no & 0xFFFFFF:03X} }}" for k, tp, inf, no in flyer_h.get("choices", [])) + " };  // DIAL/INFO: 'Give a flyer' > which (kind; -1 the old one): its prompt the shop's name; info: taken (by chance), no: turned down")
    L.append(f"\tinline constexpr std::uint32_t kFlyerChance = 0x{flyer_h.get('chance', 0) & 0xFFFFFF:03X};  // GLOB: of a hundred, how likely a flyer's taken (the DLL's, from your Speech)")
    L.append(f"\tinline constexpr std::uint32_t kFlyerSex = 0x{flyer_h.get('sex', 0) & 0xFFFFFF:03X};  // GLOB: the line for women (1) or men (0), with Who comes in one of them")
    L.append(f"\tinline constexpr std::uint32_t kFlyerAnySex = 0x{flyer_h.get('any_sex', 0) & 0xFFFFFF:03X};  // GLOB: 1, the line for everyone")
    L.append(f"\tinline constexpr std::uint32_t kFlyerGiven = 0x{flyer_h.get('given', 0) & 0xFFFFFF:03X};  // FACT: handed a flyer (the line not offered again)")
    L.append("\tstruct Bard")
    L.append("\t{")
    L.append("\t\tstd::uint32_t npc;  // NPC_ (local form ID)")
    L.append("\t\tbool          female;")
    L.append("\t\tconst char*   name;")
    L.append("\t\tconst char*   people;")
    L.append("\t};")
    L.append(f"\tinline constexpr Bard kCooks[{max(1, len(cooks_h))}] = {{")
    for fid, fem, nm, people in cooks_h:
        L.append(f'\t\t{{ 0x{fid & 0xFFFFFF:03X}, {"true" if fem else "false"}, "{nm}", "{people}" }},')
    if not cooks_h:
        L.append("\t\t{},")
    L.append("\t};")
    L.append(f"\tinline constexpr std::uint32_t kTavernVendor = 0x{cook_h.get('vendor', 0) & 0xFFFFFF:03X};  // FACT: the tavern's wares (the cook's, the tavern hand's)")
    L.append(f"\tinline constexpr std::uint32_t kTavernChest = 0x{cook_h.get('chest', 0) & 0xFFFFFF:03X};  // REFR: their merchant chest")
    L.append(f"\tinline constexpr Bard kBards[{max(1, len(bards_h))}] = {{")
    for fid, fem, nm, people in bards_h:
        L.append(f'\t\t{{ 0x{fid & 0xFFFFFF:03X}, {"true" if fem else "false"}, "{nm}", "{people}" }},')
    if not bards_h:
        L.append("\t\t{},")
    L.append("\t};")
    L.append(f"\tinline constexpr std::uint32_t kChatterQuest = 0x{chat_h.get('quest', 0) & 0xFFFFFF:03X};  // QUST: the shops' chatter (started if not running)")
    L.append(f"\tinline constexpr std::uint32_t kChatterLine = 0x{chat_h.get('glob', 0) & 0xFFFFFF:03X};  // GLOB: which of kChatter is said")
    L.append(f"\tinline constexpr std::uint32_t kChatterTopic = 0x{chat_h.get('topic', 0) & 0xFFFFFF:03X};  // DIAL: said (Say) with kChatterLine set")
    pools = ch.get("pools", [])
    L.append("\tenum class ChatPool : std::uint8_t")
    L.append("\t{")
    L += [f"\t\t{''.join(w.capitalize() for w in pl.split('_'))}," for pl in pools]
    L.append("\t};")
    L.append("\tstruct ChatLine")
    L.append("\t{")
    L.append("\t\tChatPool      pool;")
    L.append("\t\tstd::uint32_t info;  // Skyrim.esm's INFO it shares (its words and voice files)")
    L.append("\t};")
    L.append(f"\tinline constexpr ChatLine kChatter[{max(1, len(ch.get('lines', [])))}] = {{")
    for ln in ch.get("lines", []):
        pn = "".join(w.capitalize() for w in ln["pool"].split("_"))
        L.append(f"\t\t{{ ChatPool::{pn}, 0x{int(ln['info'], 16):08X} }},")
    if not ch.get("lines"):
        L.append("\t\t{},")
    L.append("\t};")
    L.append(f"\tinline constexpr std::uint32_t kFlyerInfo = 0x{flyer_h.get('info', 0) & 0xFFFFFF:03X};  // INFO: said, the flyer's handed over")
    L.append(f"\tinline constexpr std::uint32_t kSettleMarker = 0x{settle_marker & 0xFFFFFF:03X};  // REFR: the waiting room's spot")
    L.append("\tinline constexpr MoreDoor kMoreDoors[] = {")
    for k, x, y, z, yaw, oy in more_doors_h:
        L.append(f"\t\t{{ {k}, {x:.1f}f, {y:.1f}f, {z:.1f}f, {yaw:.4f}f, {oy:.4f}f }},  // {KINDS[k]}")
    if not more_doors_h:
        L.append("\t\t{ 255 },")
    L.append("\t};")
    L.append("\t// working furniture round a shop's building (the game's own: a smithy's forge, workbench...), on its ground")
    L.append("\tinline constexpr ShopExtra kShopExtras[] = {")
    for k, b, x, y, yaw, edid, z in extras_h:
        L.append(f"\t\t{{ {k}, 0x{b:08X}, {x:.1f}f, {y:.1f}f, {yaw:.4f}f, {z:.1f}f }},  // {KINDS[k]}: {edid}")
    if not extras_h:
        L.append("\t\t{ 255 },")
    L.append("\t};")
    L.append("\t// each shop's level ground outside, up from its building's origin (-1e9: level with the door's sill)")
    L.append("\tinline constexpr float kShopGround[] = { " + ", ".join(f"{ground_h.get(i, -1e9):.1f}f" for i in range(len(KINDS))) + " };")
    L.append("\t// the rooms' other doors to the street: each takes you out too")
    L.append("\tinline constexpr MoreExit kMoreExits[] = {")
    for k, r, e in more_exits_h:
        L.append(f"\t\t{{ {k}, 0x{r & 0xFFFFFF:03X}, 0x{e & 0xFFFFFF:03X} }},  // {KINDS[k]}")
    if not more_exits_h:
        L.append("\t\t{ 255 },")
    L.append("\t};")
    L.append("\t// the shops' map markers (REFRs in Tamriel's persistent cell), by kind of shop: hidden till the DLL shows one")
    L.append(f"\tinline constexpr std::uint32_t kMapMarkers[{len(KINDS)}] = {{ " +
             ", ".join(f"0x{(r.formid & 0xFFFFFF) if map_markers else 0:03X}" for r in (map_markers or [None] * len(KINDS))) + " };")
    L.append("\t// parts placed with a catalog piece (a lamp post's light, a fire pit's flames and light), in its own frame")
    L.append("\tinline constexpr Companion kCompanions[] = {")
    for c in companions_h or [(0, True, 0, 0.0, 0.0, 0.0)]:
        ours = ", true" if len(c) > 6 and c[6] else ""
        L.append(f"\t\t{{ 0x{c[0]:08X}, {'true' if c[1] else 'false'}, 0x{c[2]:08X}, {c[3]:.1f}f, {c[4]:.1f}f, {c[5]:.1f}f{ours} }},")
    L.append("\t};")
    # (the lights in the order of their subgroups: candles first, fires last)
    light_order = ["Candles", "Wall Lights", "Chandeliers", "Lanterns", "Street Lamps", "Fires"]
    lights_h = sorted((e for e in catalog_h if e[2] == "Light"),
                      key=lambda e: light_order.index(e[4]) if len(e) > 4 and e[4] in light_order else len(light_order))
    catalog_h = [e for e in catalog_h if e[2] != "Light"] + lights_h
    # (the build menu's groups set in order: pieces moved to the group they belong in, a few renamed; labels only, no
    # form changes)
    regroup, rename = picks.get("catalog_regroup", {}), picks.get("catalog_rename", {})
    def relabel(e):
        rid, vanilla, cat, name = e[:4]
        subg = e[4] if len(e) > 4 else ""
        key = f"{rid:08X}" if vanilla else f"{rid & 0xFFFFFF:03X}"
        name = rename.get(key, name)
        return (rid, vanilla, cat, name, regroup.get(name, subg))
    catalog_h = [relabel(e) for e in catalog_h]
    # (decorations for out of doors in their own group, Outdoors: by subgroup)
    outdoor = set(picks.get("outdoor_subs", []))
    catalog_h = [(e[0], e[1], "Outdoor", e[3], e[4]) if e[2] == "Decor" and len(e) > 4 and e[4] in outdoor else e for e in catalog_h]
    decor_order = picks.get("decor_order", [])
    if decor_order:
        rank = {g: i for i, g in enumerate(decor_order)}
        for cat in ("Decor", "Outdoor"):
            decor = sorted((e for e in catalog_h if e[2] == cat), key=lambda e: rank.get(e[4], len(rank)))
            out, it = [], iter(decor)
            for e in catalog_h:
                out.append(next(it) if e[2] == cat else e)
            catalog_h = out
    L.append("\tinline constexpr CatalogEntry kCatalog[] = {")
    for e in catalog_h:
        rid, vanilla, cat, name = e[:4]
        subg = e[4] if len(e) > 4 else ""
        rid = rid if vanilla else rid & 0xFFFFFF
        L.append(f'\t\t{{ 0x{rid:08X}, {"true" if vanilla else "false"}, Cat::{cat}, "{name}", "{subg}" }},')
    if not catalog_h:
        L.append('\t\t{ 0, false, Cat::Decor, "" },')
    L.append("\t};")
    L.append("}")
    with open(out_h, "w", newline="\n") as f:
        f.write("\n".join(L) + "\n")
    print(f"wrote {out_h}")


def list_picks(p, picks):
    print("== interiors (picks.json -> cell, found?)")
    for k in KINDS:
        e = picks["interiors"][k]
        c = find_cell(p, e)
        print(f"  {k:13} {e:40} {'ok' if c else 'MISSING'}")
        if not c:
            words = re.findall(r"[A-Z][a-z]+", e)[1:]
            near = [x.rec.edid for x in p.cells.values() if any(w.lower() in x.rec.edid.lower() for w in words)][:12]
            print("      similar:", ", ".join(near))
        else:
            f = find_building(p, c, picks["buildings"][k])
            print("      building:", f"{f[2][1].edid} {f[2][1].model}" if f else "NOT FOUND")
    print("== catalog")
    for cat in CATS:
        spec = picks["catalog"][cat]
        c = candidates(p, spec)
        print(f"  {cat} ({len(c)}, max {spec.get('max')}):")
        for r in c[:40]:
            print(f"      {r.tag} {r.formid:08X} {r.edid:40} {r.model}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--esm", required=True)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--out", default=os.path.join(ROOT, "Hearthshop.esp"))
    ap.add_argument("--header", default=os.path.join(ROOT, "src", "plugin", "EspIds.h"))
    a = ap.parse_args()
    picks = json.load(open(os.path.join(ROOT, "tools", "picks.json")))
    print("reading", a.esm, "...")
    esm.LSTRINGS.update(esm.load_strings(a.esm))
    print(f"  {len(esm.LSTRINGS)} names from Skyrim_English.STRINGS (for Skyrim.esm's names copied over)")
    p = esm.Plugin(a.esm, types=("STAT", "FURN", "CONT", "DOOR", "LIGH", "MSTT", "NAVI", "ACTI", "MISC"))
    print(f"  {len(p.records)} base objects, {len(p.cells)} interior cells, {len(p.world_refs)} exterior references")
    if a.list:
        list_picks(p, picks)
    else:
        build(p, picks, a.out, a.header)


if __name__ == "__main__":
    main()
