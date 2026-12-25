#!/usr/bin/env python3
"""Answers questions about BlackBox recordings, without Unreal. Prints one line of JSON for each question.

  python blackbox.py [--in PATH]... [--with PATH] "QUESTION"...
  python blackbox.py [--in FOLDER] list

PATH is a folder (its newest session, or a project folder), a file, or a name from `list` in its folder. Without
--in it is ./Saved/BlackBox. Give --in several times to put recordings on one time line. --with is the
second recording for "compare".

QUESTIONS
  info | types | entities [for ENTITY] [limit N]
  events SELECT CLAUSES
  count SELECT CLAUSES
  stats AGG, AGG... of SELECT CLAUSES        AGG: count sum(F) avg(F) min(F) max(F) median(F) p95(F) distinct(F)
  why ENTITY [at TIME]                       everything known about what it did last
  explain EVENT                              a decision: scores, and which change of an input would flip it
  trace EVENT                                the chain of causes, and everything it caused
  outliers | changes | compare [SELECT] [CLAUSES]

  SELECT   * | * except TYPE, TYPE | TYPE, TYPE | important
  CLAUSES  where CONDITION       = != < <= > >= ~ (contains) in (...) has(F) and or not ( )
           for ENTITY            41, zombie, zombie 41, "Name", 2/41 in the second recording;
                                 same 41: also what the server and the other clients call it
           from TIME to TIME     12:30, 1:02:03.5, 750 (seconds); or: last 30s
           within 10s before|after|around EVENT [same entity]
           by KEY, KEY           a field, last(round.number), own(health.amount), bucket(30s)
           order by COLUMN [desc]   limit N
  EVENT    #123 | first TYPE | last TYPE | (TYPE CLAUSES)
  F        a field, or one of: time type entity kind name id cause weight source, and for decisions
           choice score margin runner_up. Parts: position.x .y .z, entity.kind .name
"""
import collections
import heapq
import json
import math
import operator
import os
import re
import struct
import sys
import time
import zlib

# This file does what Source/BlackBox/Private/Core does, in the same order, so that both give the same
# answers. Tools/check_reader.py proves it. Change both together.

MAX_ID = (1 << 48) - 1
MAX_TIME = 1 << 52
MAX_TYPES = 512
PART_SHIFT = 48
MAGIC = b"BBOX\x01\r\n\x1a"
MARKER = b"BBCK"
HEADER = struct.Struct("<IBBHIIqqIII")
TRAILER = struct.Struct("<QII")
CHUNK_INFO, CHUNK_DEFINITIONS, CHUNK_EVENTS, CHUNK_INDEX = 1, 2, 3, 4

INT, FLOAT, BOOL, TEXT, ENTITY, EVENT, POSITION = 1, 2, 3, 4, 5, 6, 7
KIND_NAMES = ["nothing", "int", "number", "bool", "text", "entity", "event", "position"]

# A value is None or (class, contents). The classes sort like the values do.
C_NUMBER, C_TEXT, C_BOOL, C_ENTITY, C_EVENT, C_POSITION = 1, 2, 4, 8, 16, 32
CLASS_OF = [0, C_NUMBER, C_NUMBER, C_BOOL, C_TEXT, C_ENTITY, C_EVENT, C_POSITION]
CLASS_NAMES = ["a number", "text", "true or false", "an entity", "an event", "a position"]
EMPTY = (0, 0)

ASCII_LOWER = {c: c + 32 for c in range(ord("A"), ord("Z") + 1)}


def lower(text):
    return text.lower() if text.isascii() else text.translate(ASCII_LOWER)


def valid_text(data):
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError:
        return bytes(b if b < 128 else 63 for b in data).decode("ascii")


def clean_name(data):
    name = re.sub(rb"[^A-Za-z0-9_]", b"_", data[:64]).decode("ascii")
    return "_" + name if not name or name[0].isdigit() else name


# ---------------------------------------------------------------- files


class Damaged(Exception):
    pass


class Bytes:
    """Reads the parts of a chunk that are not worth generated code."""

    def __init__(self, data):
        self.data, self.at = data, 0

    def u8(self):
        if self.at >= len(self.data):
            raise Damaged
        self.at += 1
        return self.data[self.at - 1]

    def varint(self):
        value = shift = 0
        while True:
            byte = self.u8()
            value |= (byte & 127) << shift
            if byte < 128:
                if value >> 64:
                    raise Damaged
                return value
            shift += 7
            if shift > 63:
                raise Damaged

    def text(self):
        size = self.varint()
        if size > len(self.data) - self.at:
            raise Damaged
        self.at += size
        return self.data[self.at - size:self.at]


Header = collections.namedtuple("Header", "kind payload events first last directory crc")
Event = collections.namedtuple("Event", "time id cause entity type shift chosen values options")
Type = collections.namedtuple("Type", "name fields kinds decision important")


class Chunk:
    __slots__ = "file part offset header types counts first_id last_id entities first last verified damaged".split()


class Part:
    def __init__(self, name, role, app, started):
        self.name, self.role, self.app, self.started = name, role, app, started
        self.ended = True
        self.files = 0
        self.strings, self.types = {}, {}
        self.offset = self.drift = 0.0
        self.aligned_by = ""

    def align(self, at):
        return math.floor(float(at) - (self.offset + self.drift * float(at)) + 0.5)


class File:
    def __init__(self, path):
        self.handle = open(path, "rb")
        self.size = os.fstat(self.handle.fileno()).st_size

    def read(self, at, size):
        if at > self.size or size > self.size - at:
            return None
        self.handle.seek(at)
        data = self.handle.read(size)
        return data if len(data) == size else None


def read_header(data):
    if not data or len(data) < HEADER.size:
        return None
    marker, kind, version, _, payload, events, first, last, directory, crc, own_crc = HEADER.unpack_from(data)
    if (data[:4] != MARKER or zlib.crc32(data[:HEADER.size - 4]) != own_crc or version != 1 or not 1 <= kind <= 4
            or directory > payload or first > last):
        return None
    return Header(kind, payload, events, first, last, directory, crc)


def find_header(data):
    """Where the first intact header in this data starts, or -1."""
    found = data.find(MARKER)
    while found >= 0 and not read_header(data[found:found + HEADER.size]):
        found = data.find(MARKER, found + 1)
    return found


# Event chunks are most of a recording, so the loop over them is generated for the types in the chunk. Lines
# that start with "varint x" or "signed x" become code that reads a number into x.
DECODER = '''
def decode(d, p, count, time, last, id, last_id, base, strings, align, more, number, literal, new, Event, types):
    events = []
    add = events.append
    first_id = id
    entity = 0
    before = [0] * {types}
    latest = [dict() for _ in before]
    for _ in range(count):
        h = d[p]; p += 1
        w = h >> 4
        if w == 15:
            varint w
        varint v
        time += v
        signed v
        id += v
        if not h & 8:
            signed v
            entity = before[w] + v
        before[w] = entity
        shift = cause = empty = 0
        if h & 2:
            shift = d[p]; p += 1
        if h & 1:
            signed v
            cause = id - v
        if h & 4:
            varint empty
        if not (time <= last and first_id <= id <= last_id and 0 <= entity <= {max} and 0 <= cause <= {max} and shift <= 40):
            return None
        old = latest[w].get(entity)
        chosen = -1
        options = ()
{branches}
        latest[w][entity] = values
        add(new(Event, (align(time) if align else time, id | base, cause and cause | base, entity and entity | base,
            types[w], shift, chosen, values, options)))
    return events if p == len(d) else None
'''
FIELD_CODE = {
    INT: '''
signed v
if old and old[{i}] is not None:
    v += old[{i}]
if not -0x8000000000000000 <= v < 0x8000000000000000:
    v = (v + 0x8000000000000000) % 0x10000000000000000 - 0x8000000000000000
f{i} = v''',
    ENTITY: '''
signed v
if old and old[{i}] is not None:
    v += old[{i}] & {max}
if not 0 <= v <= {max}:
    return None
f{i} = v and v | base''',
    EVENT: '''
signed v
v = id - v
if not 0 <= v <= {max}:
    return None
f{i} = v and v | base''',
    BOOL: '''
f{i} = d[p] != 0; p += 1''',
    FLOAT: '''
varint v
if v & 7 < 4:
    f{i} = ((v >> 4) ^ -(v >> 3 & 1)) / (1.0, 10.0, 100.0, 1000.0)[v & 7]
else:
    f{i}, p = number(d, p, v & 7)''',
    TEXT: '''
varint v
if v:
    f{i} = strings.get(v - 1, "?")
else:
    f{i}, p = literal(d, p)''',
    POSITION: '''
x, y, z = old[{i}] or (0, 0, 0) if old else (0, 0, 0)
signed v
x += v
signed v
y += v
signed v
z += v
if not (-0x80000000 <= x < 0x80000000 and -0x80000000 <= y < 0x80000000 and -0x80000000 <= z < 0x80000000):
    return None
f{i} = (x, y, z)''',
}
DECISION_CODE = '''
varint chosen
varint n
if n > 32 or chosen > n:
    return None
chosen -= 1
options = []
for _ in range(n):
    varint v
    if v:
        name = strings.get(v - 1, "?")
    else:
        name, p = literal(d, p)
    varint v
    score, p = number(d, p, v & 7, v >> 3)
    varint n
    if n and n != {fields}:
        return None
    weights = []
    for _ in range(n):
        varint v
        weight, p = number(d, p, v & 7, v >> 3)
        weights.append(weight)
    options.append((name, score, weights))'''


def read_more(d, p, value):
    """The third and later bytes of a varint."""
    shift = 14
    while True:
        byte = d[p]
        p += 1
        value |= (byte & 127) << shift
        if byte < 128:
            if value >> 64:
                raise Damaged
            return value, p
        shift += 7
        if shift > 63:
            raise Damaged


def read_number(d, p, tag, scaled=0):
    if tag < 4:
        return ((scaled >> 1) ^ -(scaled & 1)) / (1.0, 10.0, 100.0, 1000.0)[tag], p
    value = None
    if tag == 4:
        value, p = struct.unpack_from("<f", d, p)[0], p + 4
    elif tag == 5:
        value, p = struct.unpack_from("<d", d, p)[0], p + 8
    return value if value is not None and math.isfinite(value) else None, p


def read_literal(d, p):
    reader = Bytes(d)
    reader.at = p
    return valid_text(reader.text()), reader.at


def make_decoder(shapes, cache={}):
    if shapes in cache:
        return cache[shapes]
    branches = []
    for number, (kinds, decision) in enumerate(shapes):
        code = []
        for i, kind in enumerate(kinds):
            body = FIELD_CODE[kind].replace("{i}", str(i)).strip("\n").split("\n")
            code += [f"if empty & {1 << i}:", f"    f{i} = None", "else:"] + ["    " + line for line in body]
        code.append("values = (%s)" % "".join(f"f{i}, " for i in range(len(kinds))))
        code += DECISION_CODE.replace("{fields}", str(len(kinds))).strip("\n").split("\n") if decision else []
        branches += [("if" if number == 0 else "elif") + f" w == {number}:"] + ["    " + line for line in code]
    source = DECODER.replace("{branches}", "\n".join("        " + line for line in branches))
    source = source.replace("{types}", str(len(shapes))).replace("{max}", str(MAX_ID))
    lines = []
    for line in source.split("\n"):
        match = re.match(r"( *)(varint|signed) (\w+)$", line)
        if not match:
            lines.append(line)
            continue
        space, what, name = match.groups()
        lines += [space + text for text in (
            f"{name} = d[p]; p += 1", f"if {name} > 127:", "    c = d[p]; p += 1",
            f"    if c < 128: {name} = {name} & 127 | c << 7",
            f"    else: {name}, p = more(d, p, {name} & 127 | (c & 127) << 7)")]
        if what == "signed":
            lines.append(f"{space}{name} = ({name} >> 1) ^ -({name} & 1)")
    scope = {}
    exec("\n".join(lines), scope)
    cache[shapes] = scope["decode"]
    return cache[shapes]


def started_ms(info):
    digits = re.match("[0-9]*", info.get("started_utc_ms", "")).group()
    return min(int(digits[:19] or "0"), 1 << 50)


def global_id(part, number):
    return part << PART_SHIFT | number if number else 0


class Recording:
    """The files of one or more recorded processes, on one time line."""

    def __init__(self, files):
        self.files = files
        self.parts, self.types, self.chunks = [], [], []
        self.entities = {}  # id: (kind, name)
        self.first = self.last = 0
        self.lane_first = [0, 0]
        self.damaged = 0
        self.problems = []
        seen, listed = set(), []
        for number, file in enumerate(files):
            which = f"file {number + 1}"
            data = file.read(0, len(MAGIC)) or b""
            if data != MAGIC:
                newer = len(data) == len(MAGIC) and data[:4] == MAGIC[:4]
                self.problems.append(which + (" was written by a newer version" if newer else " is not a recording"))
                continue
            info = self.read_info(file)
            name = info.get("recording", "") if info or not self.parts else self.parts[0].name
            key = (name, info.get("lane", ""), info.get("segment", ""))
            if info and key in seen:
                self.problems.append(which + " repeats another file and was ignored")
                continue
            seen.add(key)
            place = next((i for i, part in enumerate(self.parts) if part.name == name), len(self.parts))
            if place == 1024:
                self.problems.append(which + " was ignored: too many recordings at once")
                continue
            if place == len(self.parts):
                self.parts.append(Part(name, info.get("role", ""), info.get("app", ""), started_ms(info)))
            self.parts[place].files += 1
            chunks = self.list_from_index(file)
            if chunks is None:
                chunks = self.list_by_scanning(file)
                self.parts[place].ended = False
            listed.append((number, place, chunks))
        for number, place, chunks in listed:
            for offset, header, _, _ in chunks:
                if header.kind == CHUNK_DEFINITIONS:
                    payload = self.read_payload(files[number], offset, header)
                    if payload is None:
                        self.damaged += 1
                    else:
                        self.read_definitions(place, payload)
        for number, place, chunks in listed:
            for raw in chunks:
                if raw[1].kind == CHUNK_EVENTS and not self.add_chunk(number, place, *raw):
                    self.damaged += 1
        sessions = self.sessions() if len(self.parts) > 1 else {}
        if len(self.parts) > 1:
            self.align_parts(sessions)
        self.copies = self.find_copies(sessions)  # id: what the server and the clients call the same thing
        for chunk in self.chunks:
            align = self.parts[chunk.part].align
            chunk.first, chunk.last = align(chunk.header.first), align(chunk.header.last)
        self.chunks.sort(key=lambda c: c.first)
        self.entity_order = sorted(self.entities)
        if self.chunks:
            self.first = self.chunks[0].first
            self.last = max(c.last for c in self.chunks)
        known = [False, False]
        for chunk in self.chunks:
            for t in chunk.types:
                lane = self.types[t].important
                if not known[lane]:
                    known[lane] = True
                    self.lane_first[lane] = chunk.first

    @staticmethod
    def read_payload(file, offset, header):
        payload = file.read(offset + HEADER.size, header.payload)
        return payload if payload is not None and zlib.crc32(payload) == header.crc else None

    @classmethod
    def read_info(cls, file):
        info = {}
        header = read_header(file.read(len(MAGIC), HEADER.size))
        payload = cls.read_payload(file, len(MAGIC), header) if header and header.kind == CHUNK_INFO else None
        if payload is not None:
            data = Bytes(payload)
            try:
                for _ in range(data.varint()):
                    key, text = data.text(), data.text()
                    info.setdefault(valid_text(key), valid_text(text))
            except Damaged:
                pass
        return info

    def list_from_index(self, file):
        data = file.read(file.size - TRAILER.size, TRAILER.size) if file.size >= TRAILER.size else None
        if data is None:
            return None
        index_at, crc, marker = TRAILER.unpack(data)
        if crc != zlib.crc32(data[:8]) or data[12:] != b"BBND":
            return None
        header = read_header(file.read(index_at, HEADER.size))
        payload = self.read_payload(file, index_at, header) if header and header.kind == CHUNK_INDEX else None
        if payload is None or index_at + HEADER.size + header.payload + TRAILER.size != file.size:
            return None
        chunks = []
        data, at, end = Bytes(payload), 0, len(MAGIC)
        try:
            while data.at < len(payload):
                at += data.varint()
                header = read_header(payload[data.at:data.at + HEADER.size])
                if not header or at < end or at >= index_at:
                    return None
                end = at + HEADER.size + header.payload
                data.at += HEADER.size
                if end > index_at or header.directory > len(payload) - data.at:
                    return None
                chunks.append((at, header, payload[data.at:data.at + header.directory], False))
                data.at += header.directory
        except Damaged:
            return None
        return chunks

    def list_by_scanning(self, file):
        """For files that were never completed, or that are damaged."""
        chunks, at, looking = [], len(MAGIC), False
        patience = 4 * file.size + (1 << 26)  # bytes to read for chunks that are not what their header says
        while at + HEADER.size <= file.size:
            header = read_header(file.read(at, HEADER.size))
            payload = self.read_payload(file, at, header) if header else None
            if payload is not None:
                chunks.append((at, header, payload[:header.directory], True))
                at += HEADER.size + header.payload
                looking = False
                continue
            self.damaged += not looking
            looking = True
            if header and header.payload <= file.size - at - HEADER.size:
                if header.payload > patience:
                    break  # no accident looks like this
                patience -= header.payload
            at += 1
            while at + HEADER.size <= file.size:
                data = file.read(at, min(file.size - at, 1 << 16)) or b""
                found = find_header(data)
                if found >= 0:
                    at += found
                    break
                at += max(1, len(data) - (HEADER.size - 1))
        self.damaged += at < file.size and not looking
        return chunks

    def read_text_ref(self, part, data):
        number = data.varint()
        return part.strings.get(number - 1, "?") if number else valid_text(data.text())

    def read_definitions(self, place, payload):
        part, data = self.parts[place], Bytes(payload)
        try:
            number = data.varint()
            for number in range(number, number + data.varint()):
                part.strings.setdefault(number, valid_text(data.text()))
            for _ in range(data.varint()):
                type_id, name, flags = data.varint(), clean_name(data.text()), data.u8()
                fields, kinds = [], []
                for _ in range(data.varint()):
                    fields.append(clean_name(data.text()))
                    kinds.append(min(max(data.u8(), 1), POSITION))
                if 0 < type_id <= 0xFFFF and type_id not in part.types:
                    part.types[type_id] = len(self.types)
                    self.types.append(Type(name, tuple(fields), tuple(kinds), bool(flags & 1), bool(flags & 2)))
            for _ in range(data.varint()):
                entity = data.varint()
                kind, name = self.read_text_ref(part, data), self.read_text_ref(part, data)
                if 0 < entity <= MAX_ID:
                    self.entities[global_id(place, entity)] = (kind, name)
        except Damaged:
            pass

    def add_chunk(self, number, place, offset, header, directory, verified):
        chunk = Chunk()
        chunk.file, chunk.part, chunk.offset, chunk.header = number, place, offset, header
        chunk.verified, chunk.damaged = verified, False
        chunk.types, chunk.counts = [], []
        part, data = self.parts[place], Bytes(directory)
        try:
            entries = []
            for _ in range(data.varint()):
                type_id, events, weighted, flags = data.varint(), data.varint(), data.varint(), data.u8()
                kinds = tuple(data.u8() for _ in range(data.varint()))
                if (not 0 < type_id <= 0xFFFF or len(kinds) > 32 or not all(1 <= k <= POSITION for k in kinds)
                        or len(entries) == MAX_TYPES):
                    return False
                entries.append((type_id, events, weighted, flags, kinds))
            first_id = data.varint()
            last_id = first_id + data.varint()
            entities, entity = [], 0
            for _ in range(data.varint()):
                entity += data.varint()
                if entity > MAX_ID:
                    return False
                entities.append(global_id(place, entity))
        except Damaged:
            return False
        if last_id > MAX_ID or header.first < 0 or header.last > MAX_TIME:
            return False
        for type_id, events, weighted, flags, kinds in entries:
            if type_id not in part.types:
                # Its definition was damaged. The events are still readable, only the names are gone.
                part.types[type_id] = len(self.types)
                fields = tuple(f"field_{i + 1}" for i in range(len(kinds)))
                self.types.append(Type(f"type_{type_id}", fields, kinds, bool(flags & 1), bool(flags & 2)))
            place_of_type = part.types[type_id]
            if self.types[place_of_type].kinds != kinds or self.types[place_of_type].decision != bool(flags & 1):
                return False
            chunk.types.append(place_of_type)
            chunk.counts.append((events, weighted))
        chunk.first_id, chunk.last_id = global_id(place, first_id), global_id(place, last_id)
        chunk.entities = frozenset(entities)
        self.chunks.append(chunk)
        return True

    def decode(self, chunk):
        """The events of a chunk, in order of time. None, and counted as damaged, when it is not intact."""
        if chunk.damaged:
            return ()
        header, file, part = chunk.header, self.files[chunk.file], self.parts[chunk.part]
        payload = (file.read(chunk.offset + HEADER.size, header.payload) if chunk.verified
                   else self.read_payload(file, chunk.offset, header))
        events = None
        if payload is not None:
            decoder = make_decoder(tuple((self.types[t].kinds, self.types[t].decision) for t in chunk.types))
            align = part.align if part.offset or part.drift else None
            try:
                events = decoder(payload, header.directory, header.events, header.first, header.last,
                                 chunk.first_id & MAX_ID, chunk.last_id & MAX_ID, chunk.part << PART_SHIFT,
                                 part.strings, align, read_more, read_number, read_literal, tuple.__new__, Event, chunk.types)
            except (Damaged, IndexError, struct.error):
                events = None
        chunk.verified = events is not None
        if events is None:
            chunk.damaged = True
            self.damaged += 1
            return ()
        return events

    def sessions(self):
        """For each network session, in order of appearance, the clock readings of each part."""
        result = {}
        for chunk in self.chunks:
            if not any(self.types[t].name == "bb_sync" for t in chunk.types):
                continue
            for event in self.decode(chunk):
                kinds = self.types[event.type].kinds
                if self.types[event.type].name != "bb_sync" or kinds != (TEXT, INT, FLOAT) or None in event.values:
                    continue
                session, server, trip = event.values
                if not 0 <= server <= MAX_TIME:
                    continue
                points, trips = result.setdefault(session, {}).setdefault(chunk.part, ([], []))
                points.append((float(event.time), float(event.time) - float(server)))
                trips.append(min(max(trip, 0.0), 10000.0) * 1000)
        return result

    def find_copies(self, sessions):
        """What the server and the clients call the same thing, and what a client called it before it lost sight of it."""
        groups = {}  # by session and the server's number
        for chunk in self.chunks:
            if not any(self.types[t].name == "bb_same" for t in chunk.types):
                continue
            for event in self.decode(chunk):
                kinds = self.types[event.type].kinds
                if (self.types[event.type].name == "bb_same" and kinds == (TEXT, INT) and event.entity
                        and None not in event.values and 0 < event.values[1] <= MAX_ID):
                    groups.setdefault(tuple(event.values), set()).add(event.entity)
        result = {}
        for session, number in sorted(groups):
            group = groups[session, number]
            for place in sorted(sessions.get(session, ())):
                if self.parts[place].role == "server":
                    if global_id(place, number) in self.entities:
                        group.add(global_id(place, number))
                    break
            if len(group) > 1:
                group = sorted(group)
                for entity in group:
                    result.setdefault(entity, group)
        return result

    def align_parts(self, sessions):
        """BlackBoxRecording.cpp explains why the lower convex hull gives the true clock difference."""
        best = {}
        for clocks in sessions.values():
            if len(clocks) > len(best):
                best = clocks
        reference = self.parts[min(best) if best else 0]
        for place, (points, trips) in best.items():
            points.sort()
            lowest, middle, hull = points[0][1], 0.0, []
            for x, y in points:
                lowest = min(lowest, y)
                middle += x
                while len(hull) >= 2:
                    (ax, ay), (bx, by) = hull[-2], hull[-1]
                    if (bx - ax) * (y - ay) - (by - ay) * (x - ax) > 0:
                        break
                    hull.pop()
                if not hull or x > hull[-1][0]:
                    hull.append((x, y))
            middle /= float(len(points))
            part = self.parts[place]
            part.aligned_by = "session"
            part.offset = lowest
            edge = 1
            while edge + 1 < len(hull) and hull[edge][0] < middle:
                edge += 1
            if edge < len(hull) and points[-1][0] - points[0][0] >= 60e6:
                (ax, ay), (bx, by) = hull[edge - 1], hull[edge]
                slope = (by - ay) / (bx - ax)
                if abs(slope) <= 5e-4:
                    part.drift = slope
                    part.offset = ay - slope * ax
            part.offset -= min(trips) / 2
        for part in self.parts:
            if not part.aligned_by:
                part.aligned_by = "wall clock"
                part.offset = reference.offset - float(part.started - reference.started) * 1000


# ---------------------------------------------------------------- the question


class Problem(Exception):
    def __init__(self, message, at=0, hint=""):
        super().__init__(message)
        self.message, self.at, self.hint = message, at, hint


VERBS = ["info", "types", "entities", "events", "count", "stats", "why", "explain", "trace", "outliers", "changes", "compare"]
CLAUSES = ["where", "for", "from", "to", "last", "within", "by", "order", "limit"]
FUNCTIONS = ["count", "sum", "avg", "min", "max", "median", "p50", "p90", "p95", "p99", "distinct"]
COMPARISONS = {"=": "=", "==": "=", "!=": "!=", "<>": "!=", "<": "<", "<=": "<=", ">": ">", ">=": ">=", "~": "~"}
TIME_HINT = "times look like 12:30 or 1:02:03.5, durations like 10s, 500ms or 1m30s"

Token = collections.namedtuple("Token", "kind text value at")  # value: seconds, or an id


class Operand:
    def __init__(self, at, label):
        self.kind = "constant"
        self.value = None
        self.type_name = self.field = self.part = ""
        self.width = 0.0
        self.at, self.label = at, label


Expression = collections.namedtuple("Expression", "kind at how parts operands")
EntityQuestion = collections.namedtuple("EntityQuestion", "at name id")
Reference = collections.namedtuple("Reference", "kind at id events")
Within = collections.namedtuple("Within", "side seconds of same_entity")
Aggregate = collections.namedtuple("Aggregate", "kind label percent of")


class Selection:
    def __init__(self):
        self.all = self.descending = False
        self.types, self.excepted, self.by = [], [], []
        self.entity = self.start = self.end = self.last = self.near = self.where = None
        self.time_at = self.order_at = 0
        self.order_by, self.order_field, self.limit = "", None, None


def suggest(wrong, candidates):
    """The candidate that wrong is most likely a misspelling of, or an empty text."""
    a = lower(wrong).encode()
    best, best_distance = "", max(2, len(a) // 3) + 1
    for candidate in candidates:
        b = lower(candidate).encode()
        row = list(range(len(b) + 1))
        for i, x in enumerate(a):
            diagonal, row[0] = row[0], i + 1
            for j, y in enumerate(b):
                replace, diagonal = diagonal + (x != y), row[j + 1]
                row[j + 1] = min(replace, row[j] + 1, row[j + 1] + 1)
        if row[-1] < best_distance and row[-1] < max(len(a), len(b)):
            best, best_distance = candidate, row[-1]
    return best


def did_you_mean(known, otherwise=""):
    return f"did you mean '{known}'?" if known else otherwise


def to_time(seconds):
    return math.floor(min(max(seconds, -4e9), 4e9) * 1e6 + 0.5)


NUMBER = re.compile(r"[0-9]+(?:\.[0-9]+)?(?:[eE](?:[+-]?[0-9]+))?")
CLOCK = re.compile(r"[0-9]+((?::[0-9]+(?:\.[0-9]+)?){1,2})")
UNITS = {"h": (3600.0, 1.0), "m": (60.0, 1.0), "s": (1.0, 1.0), "ms": (1.0, 1000.0), "us": (1.0, 1000000.0)}


def tokenize(text):
    tokens, at = [], 0
    while True:
        while at < len(text) and text[at] in " \t\n\r":
            at += 1
        start = at
        if at == len(text):
            return tokens + [Token("end", "", None, start + 1)]
        c = text[at]
        name = re.compile(r"[A-Za-z_][A-Za-z0-9_]*").match(text, at)
        if name:
            at = name.end()
            tokens.append(Token("name", name.group(), None, start + 1))
        elif re.compile("#|[0-9]+/").match(text, at):
            match = re.compile("#?([0-9]+)(?:/([0-9]+))?").match(text, at)
            part, number = (float(match[1]), float(match[2])) if match and match[2] else (1.0, float(match[1]) if match else 0.0)
            if not (1 <= number <= MAX_ID and 1 <= part <= 1024) or re.compile("[A-Za-z0-9_]").match(text, match.end()):
                raise Problem("cannot read this id", start + 1, "ids look like #123, or 2/123 for the second recording")
            at = match.end()
            tokens.append(Token("id", text[start:at], (int(part) - 1) << PART_SHIFT | int(number), start + 1))
        elif re.compile("-?[0-9]").match(text, at):
            kind, value, at = read_time(text, start)
            tokens.append(Token(kind, text[start:at], value, start + 1))
        elif c in "\"'":
            closing = text.find(c, at + 1)
            if closing < 0:
                raise Problem("this text has no closing quote", start + 1)
            at = closing + 1
            tokens.append(Token("text", text[start + 1:closing], None, start + 1))
        else:
            symbol = re.compile(r"==|!=|<>|<=|>=|[(),*=<>~.]").match(text, at)
            if not symbol:
                raise Problem(f"unexpected character '{c}'", start + 1)
            at = symbol.end()
            tokens.append(Token("symbol", symbol.group(), None, start + 1))


def read_time(text, start):
    """12, 12.5, 1e3, all with an optional unit, 1m30s, 12:30, 1:02:03.5."""
    sign = -1.0 if text[start] == "-" else 1.0
    first = at = start + (text[start] == "-")
    clock = CLOCK.match(text, at)
    if clock:
        at = clock.end()
        total = 0.0
        for part in clock.group().split(":"):
            total = total * 60 + float(part)
        kind, value = "time", sign * total
    else:
        kind, total, plain, begin = "number", 0.0, True, at
        while True:
            number = NUMBER.match(text, begin)
            at = number.end()
            plain = plain and number.group().isdigit()
            amount = float(number.group())
            unit = re.compile("[A-Za-z]*").match(text, at)
            if not unit.group():
                total += amount
                plain = plain and begin == first
                break
            if lower(unit.group()) not in UNITS:
                break
            times, over = UNITS[lower(unit.group())]
            total += amount * times / over
            plain, kind = False, "duration"
            at = begin = unit.end()
            if not (at < len(text) and text[at] in "0123456789"):
                break
        value = int(text[start:at]) if plain and at - first <= 18 else sign * total
    rest = re.compile("[A-Za-z0-9_:]*").match(text, at).end()
    if rest > at:
        raise Problem(f"cannot read '{text[start:rest]}'", start + 1, TIME_HINT)
    return kind, value, at


def is_whole_id(token):
    return token.kind == "id" or (token.kind == "number" and type(token.value) is int and token.value > 0)


class Parser:
    MAX_DEPTH = 64

    def __init__(self, text):
        if len(text.encode()) > 4096:
            raise Problem("the question is longer than 4096 bytes")
        self.tokens, self.at, self.depth = tokenize(text), 0, 0
        self.verb, self.events = "", Selection()
        self.aggregates, self.of, self.who, self.when = [], None, None, None
        self.run()

    def run(self):
        verb = self.next()
        if verb.kind != "name" or lower(verb.text) not in VERBS:
            raise Problem("a question starts with what you want to know, not " + self.describe(verb), verb.at,
                          did_you_mean(suggest(verb.text, VERBS), "use one of: " + ", ".join(VERBS)))
        self.verb, events = lower(verb.text), self.events
        if self.verb == "entities":
            self.clauses(events, ["for", "limit"])
        elif self.verb == "events":
            self.type_list(events)
            self.clauses(events, ["where", "for", "from", "to", "last", "within", "order", "limit"])
        elif self.verb in ("count", "stats"):
            if self.verb == "count":
                self.aggregates.append(Aggregate("count", "count", 0, None))
            else:
                self.aggregates.append(self.aggregate())
                while self.take(","):
                    self.aggregates.append(self.aggregate())
                self.expect("of", "'of' and the event types", "for example: stats count, avg(amount) of damage")
            self.type_list(events)
            self.clauses(events, CLAUSES)
        elif self.verb == "why":
            self.who = self.entity()
            if self.take_word("at"):
                self.when = self.time()
        elif self.verb in ("explain", "trace"):
            self.of = self.reference(True)
        elif self.verb not in ("info", "types"):
            first = self.peek()
            if first.kind == "end" or (first.kind == "name" and lower(first.text) in CLAUSES):
                events.all = True
            else:
                self.type_list(events)
            self.clauses(events, ["where", "for", "from", "to", "last", "within", "limit"])
        if self.peek().kind != "end":
            raise Problem("expected the end of the question, found " + self.describe(self.peek()), self.peek().at)

    def peek(self, ahead=0):
        return self.tokens[min(self.at + ahead, len(self.tokens) - 1)]

    def next(self):
        token = self.peek()
        self.at = min(self.at + 1, len(self.tokens) - 1)
        return token

    def is_word(self, word, ahead=0):
        return self.peek(ahead).kind == "name" and lower(self.peek(ahead).text) == word

    def is_symbol(self, symbol, ahead=0):
        return self.peek(ahead).kind == "symbol" and self.peek(ahead).text == symbol

    def take_word(self, word):
        return self.is_word(word) and bool(self.next())

    def take(self, symbol):
        return self.is_symbol(symbol) and bool(self.next())

    @staticmethod
    def describe(token):
        return "the end" if token.kind == "end" else f"'{token.text}'"

    def expect(self, word, what, hint=""):
        if not self.take_word(word) and not self.take(word):
            raise Problem(f"expected {what}, found {self.describe(self.peek())}", self.peek().at, hint)

    def enter(self):
        self.depth += 1
        if self.depth > self.MAX_DEPTH:
            raise Problem("this is nested too deeply", self.peek().at)

    def time(self):
        token = self.next()
        if token.kind not in ("number", "duration", "time"):
            raise Problem("expected a time, found " + self.describe(token), token.at, TIME_HINT)
        return float(token.value)

    def type_name(self):
        token = self.next()
        if token.kind != "text" and (token.kind != "name" or lower(token.text) in CLAUSES):
            raise Problem("expected an event type or *, found " + self.describe(token), token.at, "`types` lists the event types")
        return token.text, token.at

    def type_list(self, into):
        names = into.types
        if self.take("*"):
            into.all = True
            if not self.take_word("except"):
                return
            names = into.excepted
        names.append(self.type_name())
        while self.take(","):
            names.append(self.type_name())

    def entity(self):
        token = self.next()
        if is_whole_id(token):
            return EntityQuestion(token.at, "", token.value)
        if token.kind not in ("name", "text"):
            raise Problem("expected an entity, found " + self.describe(token), token.at,
                          "write its number, its name in quotes, or its kind; `entities` lists them")
        return EntityQuestion(token.at, token.text, self.next().value if is_whole_id(self.peek()) else None)

    def reference(self, whole_question):
        at = self.peek().at
        self.enter()
        if self.peek().kind == "id":
            self.depth -= 1
            return Reference("id", at, self.next().value, None)
        parentheses, kind = self.take("("), "all"
        if self.take_word("first"):
            kind = "first"
        elif self.take_word("last"):
            kind = "last"
        elif not parentheses and not whole_question:
            raise Problem("expected an event, found " + self.describe(self.peek()), self.peek().at,
                          "write #123, first damage, last damage, or (damage where amount > 50)")
        events = Selection()
        self.type_list(events)
        if parentheses or whole_question:
            self.clauses(events, ["where", "for", "from", "to", "last", "within"])
        if parentheses:
            self.expect(")", "')'")
        self.depth -= 1
        return Reference(kind, at, 0, events)

    def clauses(self, into, allowed):
        seen = []
        while self.peek().kind != "end" and not self.is_symbol(")"):
            clause = self.next()
            name = lower(clause.text)
            if clause.kind != "name" or name not in CLAUSES:
                raise Problem("expected where, for, from, to, last, within, by, order by or limit, found " + self.describe(clause),
                              clause.at, did_you_mean(suggest(clause.text, CLAUSES) if clause.kind == "name" else ""))
            if name not in allowed:
                raise Problem(f"'{name}' cannot be used here", clause.at)
            if name in seen:
                raise Problem(f"'{name}' is given twice", clause.at)
            seen.append(name)
            if name == "where":
                into.where = self.either()
            elif name == "for":
                into.entity = self.entity()
            elif name in ("from", "to", "last"):
                into.time_at = clause.at
                setattr(into, {"from": "start", "to": "end", "last": "last"}[name], self.time())
            elif name == "within":
                seconds, side = self.time(), self.next()
                if side.kind != "name" or lower(side.text) not in ("before", "after", "around"):
                    raise Problem("expected before, after or around, found " + self.describe(side), side.at,
                                  "for example: within 10s before last crash")
                of, same = self.reference(False), self.take_word("same")
                if same:
                    self.expect("entity", "'entity'")
                into.near = Within(lower(side.text), seconds, of, same)
            elif name == "by":
                into.by.append(self.operand(True))
                while self.take(","):
                    into.by.append(self.operand(True))
            elif name == "order":
                self.expect("by", "'by'")
                into.order_at = self.peek().at
                if self.peek().kind == "name" and self.is_symbol("(", 1) and not self.is_word("last") and not self.is_word("own"):
                    into.order_by = self.aggregate().label
                else:
                    into.order_field = self.operand(False)
                    into.order_by = into.order_field.label
                into.descending = self.take_word("desc")
                if not into.descending:
                    self.take_word("asc")
            else:
                count = self.next()
                if count.kind != "number" or type(count.value) is not int or not 0 <= count.value <= 1000000:
                    raise Problem("expected a whole number up to 1000000, found " + self.describe(count), count.at)
                into.limit = count.value

    def aggregate(self):
        name = self.next()
        label = lower(name.text)
        if name.kind == "name" and label == "count":
            return Aggregate("count", label, 0, None)
        percentile = re.fullmatch("p([0-9]{1,2})", label)
        if name.kind != "name" or (label not in ("sum", "avg", "min", "max", "distinct", "median") and not percentile):
            raise Problem("expected count, sum, avg, min, max, median, distinct or a percentile such as p95, found " + self.describe(name),
                          name.at, did_you_mean(suggest(name.text, FUNCTIONS) if name.kind == "name" else ""))
        self.expect("(", "'(' and a field", f"for example: {label}(amount)")
        of = self.operand(False)
        self.expect(")", "')'")
        kind = "percentile" if percentile or label == "median" else label
        return Aggregate(kind, f"{label}({of.label})", int(percentile[1]) if percentile else 50, of)

    def either(self):
        return self.expression_list("or", self.both)

    def both(self):
        return self.expression_list("and", self.unary)

    def expression_list(self, word, part):
        first = part()
        if not self.is_word(word):
            return first
        parts = [first]
        while self.take_word(word):
            parts.append(part())
        return Expression(word, first.at, None, parts, [])

    def unary(self):
        at = self.peek().at
        self.enter()
        if self.take_word("not"):
            result = Expression("not", at, None, [self.unary()], [])
        elif self.take("("):
            result = self.either()
            self.expect(")", "')'")
        elif self.is_word("has") and self.is_symbol("(", 1):
            self.next()
            self.next()
            result = Expression("has", at, "=", [], [self.operand(False)])
            self.expect(")", "')'")
        else:
            result = self.comparison(at)
        self.depth -= 1
        return result

    def comparison(self, at):
        operands = [self.operand(False)]
        if self.peek().kind == "symbol" and self.peek().text in COMPARISONS:
            symbol = self.next()
            operands.append(self.operand(False))
            return Expression("compare", symbol.at, COMPARISONS[symbol.text], [], operands)
        if self.is_word("in"):
            at = self.next().at
            self.expect("(", "'('", "for example: weapon in ('knife', 'axe')")
            while True:
                operands.append(self.operand(False))
                if operands[-1].kind != "constant":
                    raise Problem("a list holds only numbers and texts in quotes", operands[-1].at)
                if not self.take(","):
                    break
            self.expect(")", "')'")
            return Expression("in", at, "=", [], operands)
        return Expression("test", at, "=", [], operands)

    def operand(self, group_key):
        token = self.next()
        result = Operand(token.at, token.text)
        if token.kind in ("number", "duration", "time"):
            result.value = (C_NUMBER, token.value)
        elif token.kind == "id":
            result.value = (C_EVENT, token.value)
        elif token.kind == "text":
            result.value = (C_TEXT, token.text)
        elif token.kind == "name" and lower(token.text) in ("true", "false"):
            result.value = (C_BOOL, lower(token.text) == "true")
        elif token.kind == "name" and self.take("("):
            self.function(result, token, group_key)
        elif token.kind == "name":
            result.kind, result.field = "field", token.text
            self.part(result)
        else:
            raise Problem("expected a field or a value, found " + self.describe(token), token.at)
        if group_key and result.kind == "constant":
            raise Problem("expected a field to group by, found " + self.describe(token), token.at)
        return result

    def part(self, into):
        if self.take("."):
            token = self.next()
            if token.kind != "name" or lower(token.text) not in ("x", "y", "z", "kind", "name"):
                raise Problem("expected x, y, z, kind or name after the dot, found " + self.describe(token), token.at,
                              f"for the latest value of another event write last({into.field}.{token.text})")
            into.part = lower(token.text)
            into.label += "." + into.part

    def function(self, into, name, group_key):
        word = lower(name.text)
        if group_key and word == "bucket":
            into.kind = into.label = "bucket"
            at = self.peek().at
            into.width = self.time()
            if not into.width >= 0.001:
                raise Problem("a bucket is at least 1ms wide", at)
        elif word in ("last", "own"):
            into.kind = word
            into.type_name = self.type_name()[0]
            self.expect(".", "'.' and a field", "for example: last(round.number)")
            token = self.next()
            if token.kind != "name":
                raise Problem("expected a field, found " + self.describe(token), token.at)
            into.field = token.text
            into.label = f"{word}({into.type_name}.{token.text}"
            self.part(into)
            into.label += ")"
        else:
            raise Problem(f"there is no function '{name.text}' here", name.at,
                          "use last(type.field), own(type.field) or bucket(30s)" if group_key else "use last(type.field) or own(type.field)")
        self.expect(")", "')'")


# ---------------------------------------------------------------- finding events


BUILT_INS = [("time", C_NUMBER, False), ("type", C_TEXT, False), ("entity", C_ENTITY, False), ("kind", C_TEXT, False),
             ("name", C_TEXT, False), ("id", C_EVENT, False), ("cause", C_EVENT, False), ("weight", C_NUMBER, False),
             ("source", C_TEXT, False), ("choice", C_TEXT, True), ("score", C_NUMBER, True), ("margin", C_NUMBER, True),
             ("runner_up", C_TEXT, True)]


def class_of_part(whole, part):
    if not part:
        return whole
    if len(part) == 1:
        return C_NUMBER if whole == C_POSITION else 0
    return C_TEXT if whole == C_ENTITY else 0


def describe_classes(classes):
    return " or ".join(name for i, name in enumerate(CLASS_NAMES) if classes >> i & 1)


def comparable(how, a, b):
    if how == "~":
        return a & (C_TEXT | C_ENTITY) and b & C_TEXT
    if how not in ("=", "!="):
        return a & b & (C_NUMBER | C_TEXT)

    def pair(x, y):
        return (a & x and b & y) or (a & y and b & x)
    return a & b or pair(C_ENTITY, C_NUMBER | C_TEXT | C_EVENT) or pair(C_EVENT, C_NUMBER)


def merge(intervals):
    result = []
    for first, last in sorted(intervals):
        if result and first <= result[-1][1]:
            result[-1][1] = max(result[-1][1], last)
        else:
            result.append([first, last])
    return result


def touches(intervals, first, last):
    """Whether any of the intervals has a moment between first and last."""
    low, high = 0, len(intervals)
    while low < high:
        middle = (low + high) // 2
        if intervals[middle][1] < first:
            low = middle + 1
        else:
            high = middle
    return low < len(intervals) and intervals[low][0] <= last


def runner_up(event):
    """The best option that was not chosen."""
    best = None
    for i, option in enumerate(event.options):
        if i != event.chosen and option[1] is not None and (best is None or option[1] > best[1]):
            best = option
    return best


def clock(at):
    ms = abs(at) // 1000
    hours, minutes, seconds, rest = ms // 3600000, ms // 60000 % 60, ms // 1000 % 60, ms % 1000
    text = f"{hours}:{minutes:02}:{seconds:02}.{rest:03}" if hours else f"{minutes}:{seconds:02}.{rest:03}"
    return "-" + text if at < 0 else text


class Plan:
    """A selection that has met a recording."""

    def __init__(self):
        self.selected, self.start, self.end = [], 0, 0
        self.who = self.near = None
        self.same_entity = False
        self.where = None
        self.contexts = []


class Context:
    """The latest value of a field of another event type, kept up to date while events go by."""

    def __init__(self, getters, own):
        self.getters, self.own = getters, own
        self.latest, self.by_entity = None, {}


class Scanner:
    def __init__(self, recording):
        self.recording = recording
        self.chunks_read = 0
        self.recent = collections.OrderedDict()
        self.sources, counts = [], collections.Counter()
        for part in recording.parts:
            role = part.role or "recording"
            counts[role] += 1
            self.sources.append(role if counts[role] == 1 else f"{role}_{counts[role]}")

    # -- meeting the recording

    def resolve_types(self, names, selected, value, lenient):
        types = self.recording.types
        for name, at in names:
            found = [t for t, kind in enumerate(types) if lower(kind.name) == lower(name)]
            if not found and lower(name) == "important":
                found = [t for t, kind in enumerate(types) if kind.important and not kind.name.startswith("bb_")]
            elif not found and not lenient:
                known = [kind.name for kind in types if not kind.name.startswith("bb_")]
                raise Problem(f"there is no event type '{name}' in this recording", at,
                              did_you_mean(suggest(name, known), "`types` lists the event types"))
            for t in found:
                selected[t] = value

    def resolve_entities(self, wanted):
        entities = self.recording.entities
        if wanted.id is not None:
            named = entities.get(wanted.id)
            kind = named[0] if named else "thing without a name"
            if not named and not any(wanted.id in chunk.entities for chunk in self.recording.chunks):
                raise Problem(f"there is no entity {self.id_text(wanted.id)}", wanted.at, "`entities` lists them")
            if lower(wanted.name) == "same":
                if wanted.id not in self.recording.copies:
                    raise Problem("nothing else is known to be the same as entity " + self.id_text(wanted.id), wanted.at,
                                  "clients note what the server calls the replicated actors that both track; "
                                  "open the recordings of both sides together")
                return self.recording.copies[wanted.id]
            if lower(wanted.name) not in lower(kind):  # "zombie 41" may be a ZombieCharacter
                raise Problem(f"entity {self.id_text(wanted.id)} is a {kind}, not a {wanted.name}", wanted.at)
            return [wanted.id]
        name = lower(wanted.name)
        result = [i for i in self.recording.entity_order if name in (lower(entities[i][0]), lower(entities[i][1]))]
        if not result:
            names = dict.fromkeys(text for i in self.recording.entity_order for text in entities[i])
            known = suggest(wanted.name, names) or next((text for text in names if name in lower(text)), "")
            raise Problem(f"no entity or kind is called '{wanted.name}'", wanted.at, did_you_mean(known, "`entities` lists them"))
        return result

    def resolve_field(self, operand, among):
        """For each type, a function from an event to a value."""
        types, field = self.recording.types, lower(operand.field)
        getters, whole, known = [None] * len(types), 0, {}
        operand.classes = 0
        for t, kind in enumerate(types):
            if not among[t]:
                continue
            for name, of_class, decision in BUILT_INS:
                if name == field and (kind.decision or not decision):
                    getters[t] = self.built_in(name, operand.part)
                    whole |= of_class
                    operand.classes |= class_of_part(of_class, operand.part)
            for f, name in enumerate(kind.fields):
                known[name] = True
                if getters[t] is None and lower(name) == field:
                    getters[t] = self.of_field(f, CLASS_OF[kind.kinds[f]], operand.part)
                    whole |= CLASS_OF[kind.kinds[f]]
                    operand.classes |= class_of_part(CLASS_OF[kind.kinds[f]], operand.part)
        if not whole:
            own = list(known)
            meant = suggest(operand.field, list(dict.fromkeys(own + [name for name, _, _ in BUILT_INS])))
            raise Problem(f"these events have no field '{operand.field}'", operand.at,
                          f"did you mean '{meant}'? Write text in quotes" if meant
                          else ("fields: " + ", ".join(own[:20]) + ". " if own else "") + "Write text in quotes")
        if not operand.classes:
            raise Problem(f"'{operand.field}' is {describe_classes(whole)} and has no part '{operand.part}'", operand.at)
        return getters

    def entity_part(self, entity, kind):
        found = self.recording.entities.get(entity)
        return (C_TEXT, found[0 if kind else 1]) if found else None

    def of_field(self, f, of_class, part):
        if not part:
            def whole(event):
                value = event.values[f]
                return None if value is None else (of_class, value)
            return whole
        if of_class == C_POSITION and len(part) == 1:
            axis = "xyz".index(part)
            return lambda event: None if event.values[f] is None else (C_NUMBER, event.values[f][axis] / 10.0)
        if of_class == C_ENTITY and len(part) > 1:
            return lambda event: None if event.values[f] is None else self.entity_part(event.values[f], part == "kind")
        return lambda event: None

    def built_in(self, name, part):
        types, sources = self.recording.types, self.sources

        def margin(event):
            second = runner_up(event)
            score = event.options[event.chosen][1] if event.chosen >= 0 else None
            return (C_NUMBER, score - second[1]) if second and score is not None else None

        def score(event):
            value = event.options[event.chosen][1] if event.chosen >= 0 else None
            return None if value is None else (C_NUMBER, value)

        def second_name(event):
            second = runner_up(event)
            return (C_TEXT, second[0]) if second else None

        if name == "entity" and part:
            return (lambda event: self.entity_part(event.entity, part == "kind") if event.entity else None) if len(part) > 1 else lambda event: None
        return {
            "time": lambda event: (C_NUMBER, event.time / 1e6),
            "type": lambda event: (C_TEXT, types[event.type].name),
            "entity": lambda event: (C_ENTITY, event.entity) if event.entity else None,
            "kind": lambda event: self.entity_part(event.entity, True),
            "name": lambda event: self.entity_part(event.entity, False),
            "id": lambda event: (C_EVENT, event.id),
            "cause": lambda event: (C_EVENT, event.cause) if event.cause else None,
            "weight": lambda event: (C_NUMBER, 1 << event.shift),
            "source": lambda event: (C_TEXT, sources[event.id >> PART_SHIFT]),
            "choice": lambda event: (C_TEXT, event.options[event.chosen][0]) if event.chosen >= 0 else None,
            "score": score, "margin": margin, "runner_up": second_name}[name]

    def resolve_operand(self, operand, plan):
        """A function from an event to the value of the operand."""
        if operand.kind == "constant":
            operand.classes = operand.value[0]
            return lambda event: operand.value
        if operand.kind == "bucket":
            operand.classes, width = C_NUMBER, max(1, to_time(operand.width))
            return lambda event: (C_NUMBER, float(event.time // width * width) / 1e6)
        if operand.kind == "field":
            getters = self.resolve_field(operand, plan.selected)

            def field(event):
                getter = getters[event.type]
                return getter(event) if getter else None
            return field
        selected = [False] * len(self.recording.types)
        self.resolve_types([(operand.type_name, operand.at)], selected, True, False)
        context = Context(self.resolve_field(operand, selected), operand.kind == "own")
        plan.contexts.append(context)
        if context.own:
            return lambda event: context.by_entity.get(event.entity) if event.entity else None
        return lambda event: context.latest

    def resolve_expression(self, expression, plan):
        """A function from an event to true or false."""
        kind = expression.kind
        parts = [self.resolve_expression(part, plan) for part in expression.parts]
        operands = [self.resolve_operand(operand, plan) for operand in expression.operands]

        def describes(operand):
            return f"'{operand.label}' ({describe_classes(operand.classes)})"
        first = expression.operands[0] if operands else None
        if kind == "test" and not first.classes & C_BOOL:
            raise Problem(describes(first) + " is not true or false by itself", expression.at, "compare it with something")
        for other in expression.operands[1:]:
            if not comparable(expression.how, first.classes, other.classes):
                raise Problem(f"cannot compare {describes(first)} with {describes(other)} this way", expression.at)
        if kind == "and":
            return lambda event: all(part(event) for part in parts)
        if kind == "or":
            return lambda event: any(part(event) for part in parts)
        if kind == "not":
            return lambda event: not parts[0](event)
        get = operands[0]
        if kind == "has":
            return lambda event: get(event) is not None
        if kind == "test":
            return lambda event: get(event) == (C_BOOL, True)
        compare = self.compare(expression.how)
        if kind == "compare":
            other = operands[1]
            return lambda event: compare(get(event), other(event))

        def is_in(event):
            value = get(event)
            return any(compare(value, operand(event)) for operand in operands[1:])
        return is_in

    def compare(self, how):
        order = {"=": operator.eq, "!=": operator.ne, "<": operator.lt, "<=": operator.le, ">": operator.gt, ">=": operator.ge,
                 "~": lambda x, y: False}[how]

        def test(a, b):
            if a is None or b is None:
                return False
            if a[0] == C_ENTITY and b[0] == C_TEXT:
                a = self.entity_part(a[1], False) or EMPTY
            elif b[0] == C_ENTITY and a[0] == C_TEXT:
                b = self.entity_part(b[1], False) or EMPTY
            (x_class, x), (y_class, y) = a, b
            if x_class == y_class == C_TEXT:
                return lower(y) in lower(x) if how == "~" else order(lower(x), lower(y))
            if x_class == y_class == C_NUMBER:
                return order(x, y)
            # Ids compare with whole numbers and with each other; everything else only with its own kind.
            whole = (x_class in (C_ENTITY, C_EVENT) or type(x) is int and x_class == C_NUMBER) and (
                y_class in (C_ENTITY, C_EVENT) or type(y) is int and y_class == C_NUMBER)
            if whole or (x_class == y_class and x_class in (C_BOOL, C_POSITION)):
                return how in ("=", "!=") and order(x, y)
            return how == "!="
        return test

    def resolve(self, wanted, lenient=False):
        plan, types, recording = Plan(), self.recording.types, self.recording
        plan.selected = [wanted.all and not kind.name.startswith("bb_") for kind in types]
        self.resolve_types(wanted.types, plan.selected, True, lenient)
        self.resolve_types(wanted.excepted, plan.selected, False, lenient)
        if wanted.last is not None and (wanted.start is not None or wanted.end is not None):
            raise Problem("'last' cannot be combined with 'from' or 'to'", wanted.time_at)
        plan.start = (to_time(wanted.start) if wanted.start is not None
                      else recording.last - to_time(wanted.last) if wanted.last is not None else recording.first)
        plan.end = to_time(wanted.end) if wanted.end is not None else recording.last
        if wanted.start is not None and wanted.end is not None and plan.start > plan.end:
            raise Problem("'from' is after 'to'", wanted.time_at)
        if wanted.entity:
            plan.who = frozenset(self.resolve_entities(wanted.entity))
        if wanted.near:
            self.resolve_near(wanted.near, plan)
        if wanted.where and any(plan.selected):
            plan.where = self.resolve_expression(wanted.where, plan)
        return plan

    def resolve_near(self, wanted, plan):
        width = to_time(wanted.seconds)
        before, after = 0 if wanted.side == "after" else width, 0 if wanted.side == "before" else width
        near = {}
        events = self.visit(self.resolve(wanted.of.events)) if wanted.of.kind == "all" else [self.resolve_one(wanted.of)]
        for event in events:
            near.setdefault(event.entity if wanted.same_entity else 0, []).append((event.time - before, event.time + after))
        if not near:
            raise Problem("no event matches", wanted.of.at)
        plan.near = {entity: merge(intervals) for entity, intervals in near.items()}
        plan.same_entity = wanted.same_entity

    def resolve_one(self, wanted):
        number = wanted.id
        if wanted.kind != "id":
            count = 0
            for event in self.visit(self.resolve(wanted.events)):
                number = event.id
                count += 1
                if wanted.kind == "first":
                    break
            if count == 0:
                raise Problem("no event matches", wanted.at)
            if count > 1 and wanted.kind == "all":
                raise Problem(f"{count} events match, but this needs one", wanted.at, "write first or last before the event type")
        found = self.find(number)
        if not found:
            raise Problem(f"event {self.id_text(number)} is not in this recording", wanted.at,
                          "it may have been sampled out, lost, or deleted with old files")
        return found

    # -- reading events

    def takes_part(self, event, who):
        if event.entity in who:
            return True
        return any(kind == ENTITY and value in who for kind, value in zip(self.recording.types[event.type].kinds, event.values))

    def visit(self, plan):
        """The selected events in order of time."""
        types = range(len(self.recording.types))
        for context in plan.contexts:
            context.latest, context.by_entity = None, {}
        in_context = [any(context.getters[t] for context in plan.contexts) for t in types]
        selected, start, end, near, who, where = plan.selected, plan.start, plan.end, plan.near, plan.who, plan.where

        def needed(chunk):
            if chunk.first > end:
                return False
            if any(in_context[t] for t in chunk.types):
                return True
            return (any(selected[t] for t in chunk.types) and chunk.last >= start
                    and (near is None or any(touches(intervals, chunk.first, chunk.last) for intervals in near.values()))
                    and (who is None or not who.isdisjoint(chunk.entities)))
        wanted = [chunk for chunk in self.recording.chunks if needed(chunk)]

        # Chunks overlap in time, because threads and lanes fill them side by side. The heap holds the chunks
        # being read, as (time and id of the next event, that event, an iterator over the rest).
        heap, unread = [], 0
        while True:
            while unread < len(wanted) and (not heap or wanted[unread].first <= heap[0][0]):
                self.chunks_read += 1
                events = iter([event for event in self.recording.decode(wanted[unread])
                               if event.time <= end and (in_context[event.type] or selected[event.type] and event.time >= start)])
                unread += 1
                event = next(events, None)
                if event:
                    heapq.heappush(heap, (event.time, event.id, unread, event, events))
            if not heap:
                return
            _, _, order, event, events = heapq.heappop(heap)
            until = wanted[unread].first if unread < len(wanted) else math.inf
            if heap and heap[0][0] < until:
                until = heap[0][0]
            while True:
                if in_context[event.type]:
                    for context in plan.contexts:
                        getter = context.getters[event.type]
                        value = getter(event) if getter else None
                        if value is not None:
                            if context.own:
                                context.by_entity[event.entity] = value
                            else:
                                context.latest = value
                if (selected[event.type] and event.time >= start
                        and (near is None or touches(near.get(event.entity if plan.same_entity else 0, ()), event.time, event.time))
                        and (who is None or self.takes_part(event, who)) and (where is None or where(event))):
                    yield event
                event = next(events, None)
                if not event or event.time >= until:
                    break
            if event:
                heapq.heappush(heap, (event.time, event.id, order, event, events))

    def find(self, number):
        for place, chunk in enumerate(self.recording.chunks):
            if not chunk.first_id <= number <= chunk.last_id:
                continue
            if place not in self.recent:
                self.recent[place] = {event.id: event for event in reversed(self.recording.decode(chunk))}
                if len(self.recent) > 16:
                    self.recent.popitem(last=False)
            if number in self.recent[place]:
                return self.recent[place][number]
        return None

    # -- writing

    @staticmethod
    def id_json(number):
        return f"{(number >> PART_SHIFT) + 1}/{number & MAX_ID}" if number >> PART_SHIFT else number

    @classmethod
    def id_text(cls, number):
        return str(cls.id_json(number))

    def entity_json(self, entity):
        result = {"id": self.id_json(entity)}
        if entity in self.recording.entities:
            result["kind"], result["name"] = self.recording.entities[entity]
        return result

    def same_json(self, entity):
        copies = self.recording.copies.get(entity, ())
        return {"same_as": [self.id_json(other) for other in copies[:20] if other != entity]} if copies else {}

    def value_json(self, value):
        if value is None or value[0] in (C_NUMBER, C_TEXT, C_BOOL):
            return value and value[1]
        if value[0] == C_ENTITY:
            return self.entity_json(value[1])
        return self.id_json(value[1]) if value[0] == C_EVENT else [tenths / 10.0 for tenths in value[1]]

    def field_json(self, event, f):
        value = event.values[f]
        return None if value is None else self.value_json((CLASS_OF[self.recording.types[event.type].kinds[f]], value))

    def event_json(self, event):
        kind = self.recording.types[event.type]
        result = {"id": self.id_json(event.id), "at": clock(event.time), "t": event.time / 1e6, "type": kind.name}
        if event.entity:
            result["entity"] = self.entity_json(event.entity)
        if event.cause:
            result["cause"] = self.id_json(event.cause)
        if event.shift:
            result["weight"] = 1 << event.shift
        if len(self.recording.parts) > 1:
            result["source"] = self.sources[event.id >> PART_SHIFT]
        result["inputs" if kind.decision else "values"] = {
            name: self.field_json(event, f) for f, name in enumerate(kind.fields) if event.values[f] is not None}
        if kind.decision:
            result["choice"] = event.options[event.chosen][0] if event.chosen >= 0 else None
            result["options"] = [[name, score] for name, score, _ in event.options]
        return result


# ---------------------------------------------------------------- answers


def percentile(samples, percent):
    """The smallest value that at least this share of the total weight does not exceed."""
    samples.sort()
    total = 0.0
    for _, weight in samples:
        total += weight
    target, below = percent * total / 100, 0.0
    for value, weight in samples:
        below += weight
        if below >= target:
            return value
    return samples[-1][0]


def rank(items, key, descending):
    """Empty keys come last in both directions, and equal keys keep their order."""
    keyed = [(key(item), item) for item in items]
    full = sorted((pair for pair in keyed if pair[0] is not None), key=operator.itemgetter(0), reverse=descending)
    return [item for _, item in full] + [item for value, item in keyed if value is None]


class Accumulator:
    def __init__(self, of):
        self.of = of
        self.sum = self.weight = 0.0
        self.best, self.samples, self.seen = None, [], set()

    def add(self, value, weight):
        kind = self.of.kind
        if value is None or (kind != "distinct" and value[0] not in (C_NUMBER, C_BOOL)):
            return
        self.weight += weight
        if kind in ("sum", "avg"):
            self.sum += weight * float(value[1])
        elif kind == "min":
            self.best = value if self.best is None or value < self.best else self.best
        elif kind == "max":
            self.best = value if self.best is None or value > self.best else self.best
        elif kind == "percentile":
            self.samples.append((float(value[1]), weight))
        else:
            self.seen.add(value)

    def result(self):
        kind = self.of.kind
        if kind == "sum":
            return C_NUMBER, self.sum
        if kind == "avg":
            return (C_NUMBER, self.sum / self.weight) if self.weight > 0 else None
        if kind == "percentile":
            return (C_NUMBER, percentile(self.samples, self.of.percent)) if self.samples else None
        return (C_NUMBER, len(self.seen)) if kind == "distinct" else self.best


class Group:
    def __init__(self, key, aggregates):
        self.key, self.weighted, self.uncertainty = key, 0, 0.0
        self.results = [Accumulator(of) for of in aggregates]


def answer(recording, question, other=None):
    """The answer as something json.dumps can write."""
    try:
        return Answerer(recording, Parser(question)).run(other)
    except Problem as problem:
        result = {"ok": False, "error": problem.message}
        if problem.at:
            result["at"] = problem.at
        if problem.hint:
            result["hint"] = problem.hint
        return result


class Answerer:
    def __init__(self, recording, query):
        self.recording, self.query, self.scan = recording, query, Scanner(recording)
        self.warnings = []

    def run(self, other):
        result = {"ok": True}
        verb = self.query.verb
        if verb == "compare":
            result.update(self.compare(other))
        else:
            result.update(getattr(self, {"count": "stats"}.get(verb, verb))())
        for recording in (self.recording, other):
            if recording:
                self.warnings += recording.problems
                if recording.damaged:
                    self.warnings.append(f"{recording.damaged} damaged parts of the recording were skipped")
        if self.warnings:
            result["warnings"] = self.warnings
        result["chunks"] = {"read": self.scan.chunks_read, "of": len(self.recording.chunks)}
        return result

    def limit(self, default):
        return default if self.query.events.limit is None else self.query.events.limit

    def note_lost(self, plan):
        """Events that never reached the recording make every count of their type too low, so say so."""
        types = self.recording.types
        losses = Plan()
        losses.selected = [kind.name == "bb_lost" and len(kind.fields) == 2 for kind in types]
        losses.start, losses.end = plan.start, plan.end
        counts = collections.Counter()
        for event in self.scan.visit(losses):
            if types[event.type].kinds == (TEXT, INT) and None not in event.values:
                counts[event.values[0]] += event.values[1]
        for name in sorted(counts):
            if any(chosen and kind.name == name for chosen, kind in zip(plan.selected, types)):
                self.warnings.append(f"{counts[name]} {name} events of this time are missing: a buffer was full or a file could not be written")

    def info(self):
        recording, recordings = self.recording, []
        for part, source in zip(recording.parts, self.scan.sources):
            item = {"source": source, "app": part.app, "started_utc_ms": part.started, "files": part.files,
                    "ended": "properly" if part.ended else "cut short"}
            if len(recording.parts) > 1:
                item["aligned_by"], item["clock_offset_s"] = part.aligned_by, -part.offset / 1e6
            recordings.append(item)
        by_type = {}
        for chunk in recording.chunks:
            for t, (events, weighted) in zip(chunk.types, chunk.counts):
                name = recording.types[t].name
                if not name.startswith("bb_"):
                    before = by_type.get(name, (0, 0))
                    by_type[name] = (before[0] + events, before[1] + weighted)
        everything = Plan()
        everything.selected = [True] * len(recording.types)
        everything.start, everything.end = recording.first, recording.last
        self.note_lost(everything)
        kinds = collections.Counter(kind for kind, _ in recording.entities.values())
        return {"recordings": recordings, "from": clock(recording.first), "to": clock(recording.last),
                "events": sum(events for events, _ in by_type.values()),
                "types": {name: by_type[name][1] for name in sorted(by_type)},
                "sampled_types": [name for name in sorted(by_type) if by_type[name][0] != by_type[name][1]],
                "entities": {kind: kinds[kind] for kind in sorted(kinds)}}

    def types(self):
        events = collections.Counter()
        for chunk in self.recording.chunks:
            for t, (_, weighted) in zip(chunk.types, chunk.counts):
                events[t] += weighted
        return {"types": [{"type": kind.name, "important": kind.important, "decision": kind.decision, "events": events[t],
                           "fields": {name: KIND_NAMES[k] for name, k in zip(kind.fields, kind.kinds)}}
                          for t, kind in enumerate(self.recording.types) if not kind.name.startswith("bb_")]}

    def entities(self):
        wanted = self.recording.entity_order
        if self.query.events.entity:
            wanted = self.scan.resolve_entities(self.query.events.entity)
        return {"total": len(wanted), "entities": [{**self.scan.entity_json(entity), **self.scan.same_json(entity)}
                                                   for entity in wanted[:self.limit(50)]]}

    def events(self):
        asked, scan, types = self.query.events, self.scan, self.recording.types
        plan, order = scan.resolve(asked), None
        if asked.order_by:
            if not asked.order_field:
                raise Problem(f"single events cannot be ordered by '{asked.order_by}'", asked.order_at, "use stats for this")
            order = scan.resolve_operand(asked.order_field, plan)
        rows = weighted = 0
        by_type, shown, keys = collections.Counter(), [], []
        for event in scan.visit(plan):
            rows += 1
            weighted += 1 << event.shift
            by_type[types[event.type].name] += 1
            if order:
                keys.append((order(event), event.id))
            elif rows <= self.limit(50):
                shown.append(scan.event_json(event))
        for _, number in rank(keys, operator.itemgetter(0), asked.descending)[:self.limit(50)]:
            shown.append(scan.event_json(scan.find(number)))
        result = {"matched": rows}
        if weighted != rows:
            result["matched_estimate"] = weighted
        result["by_type"] = {name: by_type[name] for name in sorted(by_type)}
        result["events"] = shown
        self.note_lost(plan)
        return result

    def stats(self):
        asked, scan, aggregates = self.query.events, self.scan, self.query.aggregates
        plan, keys = scan.resolve(asked), asked.by
        nothing = not any(plan.selected)
        key_of = [] if nothing else [scan.resolve_operand(key, plan) for key in keys]
        value_of = []
        for of in aggregates:
            if of.kind == "count" or nothing:
                value_of.append(None)
                continue
            value_of.append(scan.resolve_operand(of.of, plan))
            if of.kind != "distinct" and not of.of.classes & (C_NUMBER | C_BOOL):
                raise Problem(f"'{of.label}' needs a number, and '{of.of.label}' is not one", of.of.at,
                              "count and distinct work with everything")
        labels = [column.label for column in keys + aggregates]
        order = next((i for i, label in enumerate(labels) if lower(label) == lower(asked.order_by)), None) if asked.order_by else None
        if asked.order_by and order is None:
            raise Problem(f"the answer has no column '{asked.order_by}'", asked.order_at, "order by one of: " + ", ".join(labels))
        groups = {} if keys else {(): Group([], aggregates)}
        for event in scan.visit(plan):
            key = [of(event) for of in key_of]
            place = tuple(value or EMPTY for value in key)
            if place not in groups:
                groups[place] = Group(key, aggregates)
            group, weight = groups[place], float(1 << event.shift)
            group.weighted += 1 << event.shift
            group.uncertainty += weight * (weight - 1)
            for result, of in zip(group.results, value_of):
                if of:
                    result.add(of(event), weight)
        ordered = [groups[place] for place in sorted(groups)]
        for group in ordered:
            group.columns = group.key + [(C_NUMBER, group.weighted) if result.of.kind == "count" else result.result() for result in group.results]
        if order is not None:
            ordered = rank(ordered, lambda group: group.columns[order], asked.descending)
        written = []
        for group in ordered[:self.limit(50) if keys else 1]:
            row = {}
            for i, (label, value) in enumerate(zip(labels, group.columns)):
                bucket = i < len(keys) and keys[i].kind == "bucket"
                row[label] = clock(to_time(value[1])) if bucket else scan.value_json(value)
            if group.uncertainty > 0:
                row["count_error"] = math.sqrt(group.uncertainty)
            written.append(row)
        self.note_lost(plan)
        return {"total_groups": len(ordered), "groups": written} if keys else {"result": written[0]}

    def causes(self, event):
        """The chain of causes that ends with this event, oldest first."""
        if not event:
            return {}
        chain, missing = [event], 0
        while chain[-1].cause:
            cause = chain[-1].cause
            following = self.scan.find(cause)
            if not following or any(known.id == cause for known in chain) or len(chain) == 100:
                missing = cause
                break
            chain.append(following)
        written = []
        for i in range(len(chain) - 1, -1, -1):
            item = self.scan.event_json(chain[i])
            if i + 1 < len(chain):
                item["after_s"] = (chain[i].time - chain[i + 1].time) / 1e6
            written.append(item)
        result = {"causes": written}
        if missing:
            result["earlier_cause"] = {"id": self.scan.id_json(missing),
                                       "note": "not in the recording: sampled out, lost, or deleted with old files"}
        return result

    def trace(self):
        root = self.scan.resolve_one(self.query.of)
        result = self.causes(root)
        later = Plan()
        later.selected = [True] * len(self.recording.types)
        later.start, later.end = root.time, self.recording.last
        effects = {}
        for event in self.scan.visit(later):
            if event.cause:
                effects.setdefault(event.cause, []).append(event.id)
        found, seen = [(root.id, 0)], {root.id}
        for number, steps in found:
            for effect in effects.get(number, ()):
                if effect not in seen:
                    seen.add(effect)
                    found.append((effect, steps + 1))
        result["effects_total"] = len(found) - 1
        result["effects"] = [dict(self.scan.event_json(self.scan.find(number)), steps=steps) for number, steps in found[1:51]]
        return result

    # -- decisions

    def explain(self):
        return self.explain_event(self.scan.resolve_one(self.query.of))

    def explain_event(self, event):
        if not event:
            return {}
        scan, recording = self.scan, self.recording
        kind = recording.types[event.type]
        if not kind.decision:
            raise Problem(f"a '{kind.name}' event is not a decision", self.query.of.at if self.query.of else 0, "trace shows what caused it")
        result = {"decision": scan.event_json(event)}

        # Other decisions of this type show what is usual and how the scores come about.
        same = Plan()
        same.selected = [t == event.type for t in range(len(recording.types))]
        same.start, same.end = recording.first, recording.last
        samples, usual = [], collections.Counter()
        for other in scan.visit(same):
            choice = other.options[other.chosen][0] if other.chosen >= 0 else ""
            samples.append((abs(other.time - event.time), other.id, other, choice, label_options(other)))
            usual[choice] += 1 << other.shift
            if len(samples) >= 4 * MAX_SAMPLES:
                samples = sorted(samples, key=operator.itemgetter(0, 1))[:MAX_SAMPLES]
        samples = sorted(samples, key=operator.itemgetter(0, 1))[:MAX_SAMPLES]
        result["usual_choices"] = {name or "(nothing)": usual[name] for name in sorted(usual)}
        if event.chosen < 0:
            result["note"] = "nothing was chosen"
            return result
        options, chosen = label_options(event), event.chosen
        score = options[chosen][1]
        others = [i for i, option in enumerate(options) if i != chosen and option[1] is not None]
        others.sort(key=lambda i: -options[i][1])
        if not others or score is None:
            result["note"] = "the choice has no score" if others else "there was no other option with a score"
            return result
        margin = score - options[others[0]][1]
        result["runner_up"], result["margin"] = options[others[0]][0], margin

        numeric = [k in (INT, FLOAT, BOOL) and v is not None for k, v in zip(kind.kinds, event.values)]
        inputs, spreads = {}, [0.0] * len(kind.fields)  # field: (spread, least, most)
        for f, value in enumerate(event.values):
            if not numeric[f]:
                continue
            seen = [float(sample[2].values[f]) for sample in samples if sample[2].values[f] is not None]
            mean = 0.0
            for v in seen:
                mean += v
            mean /= float(len(seen))
            variance = 0.0
            for v in seen:
                variance += (v - mean) * (v - mean) / float(len(seen))
            spreads[f] = math.sqrt(variance)
            if spreads[f] > 0:
                inputs[f] = (spreads[f], min(seen + [float(value)]), max(seen + [float(value)]))
        if margin <= 0:
            result["note"] = "the choice did not have the best score" if margin < 0 else "the choice was tied with the runner-up"
        model = LeadModel(samples, [(f, inputs[f][0]) for f in inputs])
        flips = []
        for f, field in enumerate(kind.fields):
            if margin > 0 and numeric[f]:
                flip = self.find_flip(event, f, options, others, model, inputs)
                if flip and math.isfinite(flip[0]):
                    effort = abs(flip[0] - float(event.values[f])) / spreads[f] if spreads[f] > 0 else 1e9
                    flips.append((effort, f, flip))
        flips.sort(key=operator.itemgetter(0))
        result["would_flip"] = []
        for _, f, (then, becomes, fit) in flips:
            item = {"input": kind.fields[f], "now": scan.field_json(event, f), "flips_at": then != 0 if kind.kinds[f] == BOOL else then,
                    "becomes": becomes, "basis": "recorded weights" if fit < 0 else "learned from similar decisions"}
            if fit >= 0:
                item["fit"] = fit
            result["would_flip"].append(item)

        nearest, nearest_distance = None, 0.0
        for sample in samples:
            if sample[3] == event.options[chosen][0]:
                continue
            distance = 0.0
            for f, value in enumerate(event.values):
                there = sample[2].values[f]
                if spreads[f] > 0 and there is not None:
                    z = (float(value) - float(there)) / spreads[f]
                    distance += z * z
                else:
                    distance += value != there
            if nearest is None or distance < nearest_distance:
                nearest, nearest_distance = sample, distance
        if nearest:
            there = nearest[2]
            result["most_similar_other_choice"] = {
                "id": scan.id_json(there.id), "at": clock(there.time), "choice": nearest[3],
                "differences": {name: {"here": scan.field_json(event, f), "there": scan.field_json(there, f)}
                                for f, name in enumerate(kind.fields) if event.values[f] != there.values[f]}}
        return result

    def find_flip(self, event, f, options, others, model, inputs):
        """The nearest value of one input that gives another choice: (value, choice, fit), fit below 0 when it is exact."""
        is_bool = self.recording.types[event.type].kinds[f] == BOOL
        now, chosen = float(event.values[f]), event.chosen
        best, exact = None, False

        def consider(then, option, fit):
            nonlocal best
            if best is None or abs(then - now) < abs(best[0] - now):
                best = (then, options[option][0], fit)
        for option in others:
            mine, theirs = event.options[chosen][2], event.options[option][2]
            if not mine or not theirs:
                continue
            slope = (mine[f] or 0.0) - (theirs[f] or 0.0)
            lead = options[chosen][1] - options[option][1]
            exact = True
            if is_bool and lead + slope * (1 - 2 * now) < 0:
                consider(1 - now, option, -1)
            elif not is_bool and slope != 0:
                consider(now - lead / slope, option, -1)
        if exact or f not in inputs:
            return best
        spread, least, most = inputs[f]
        number = list(inputs).index(f)
        for option in others[:3]:
            point = [float(event.values[i]) for i in inputs]
            if is_bool:
                point[number] = 1 - now
                there = model.at(point, options[chosen][0], options[option][0], number)
                if there and there[0] < 0:
                    consider(1 - now, option, there[2])
                continue
            # Walk to where the lead is gone, learning the slope again at every stop.
            for step in range(12):
                there = model.at(point, options[chosen][0], options[option][0], number)
                if not there or abs(there[1]) * spread < 1e-9:
                    break
                lead = there[0] if step else options[chosen][1] - options[option][1]
                reach = 1.5 * spread
                move = min(max(-lead / there[1], -reach), reach)
                point[number] += move
                if point[number] < least or point[number] > most:
                    break  # nothing was recorded out there
                if abs(move) < 1e-3 * spread:
                    consider(point[number], option, there[2])
                    break
        return best

    def why(self):
        """Everything the recording says about what one entity did up to a moment."""
        scan, recording, types = self.scan, self.recording, self.recording.types
        ids = scan.resolve_entities(self.query.who)
        first = scan.id_text(ids[0])
        if len(ids) > 1:
            raise Problem(f"{len(ids)} entities match, but this needs one", self.query.who.at, "use its number, for example: why " + first)
        plan = Plan()
        plan.selected = [not kind.name.startswith("bb_") for kind in types]
        # Where it is. Other positions, such as where it wants to go, only count when nothing is called "position".
        for by_name in (True, False):
            position_field = [next((f for f, name in enumerate(kind.fields) if kind.kinds[f] == POSITION
                                    and (not by_name or "position" in (lower(kind.name), lower(name)))), -1) for kind in types]
            if max(position_field, default=-1) >= 0:
                break
        plan.start = recording.first
        plan.end = to_time(self.query.when) if self.query.when is not None else recording.last
        plan.who = frozenset(ids)
        latest, track, recent, decision, caused = {}, [], collections.deque(maxlen=10), 0, 0
        for event in scan.visit(plan):
            recent.append(event.id)
            if event.entity == ids[0]:
                latest[types[event.type].name] = event.id
                decision = event.id if types[event.type].decision else decision
                caused = event.id if event.cause else caused
                f = position_field[event.type]
                if f >= 0 and event.values[f] is not None:
                    track.append((event.time, event.values[f]))
        if not recent:
            raise Problem(f"entity {first} has no events up to {clock(plan.end)}", self.query.who.at)
        result = {"entity": {**scan.entity_json(ids[0]), **scan.same_json(ids[0])}, "at": clock(plan.end)}
        if track:
            still = len(track) - 1
            while still > 0 and distance_cm(track[still - 1][1], track[-1][1]) <= 50:
                still -= 1
            motion = {"position": scan.value_json((C_POSITION, track[-1][1])), "seen_at": clock(track[-1][0]),
                      "still_since": clock(track[still][0]), "still_for_s": (track[-1][0] - track[still][0]) / 1e6}
            if still > 0 and track[still][0] > track[still - 1][0]:
                motion["speed_before"] = distance_cm(track[still - 1][1], track[still][1]) / ((track[still][0] - track[still - 1][0]) / 1e6)
            result["motion"] = motion
        if decision:
            result["last_decision"] = self.explain_event(scan.find(decision))
        if caused:
            result["last_cause"] = self.causes(scan.find(caused))
        result["latest_of_each_type"] = {name: scan.event_json(scan.find(latest[name])) for name in sorted(latest)}
        result["last_events"] = [scan.event_json(scan.find(number)) for number in recent]
        return result

    # -- what is unusual

    @staticmethod
    def covered_from(recording, name):
        return min([recording.last] + [recording.lane_first[kind.important] for kind in recording.types if kind.name == name])

    def outliers(self):
        scan, recording, types = self.scan, self.recording, self.recording.types
        plan = scan.resolve(self.query.events)
        lives = {}
        names = [[f"{kind.name}.{field}" for field in kind.fields] for kind in types]
        for event in scan.visit(plan):
            if not event.entity:
                continue
            kind, weight = types[event.type], float(1 << event.shift)
            life = lives.get(event.entity)
            if life is None:
                life = lives[event.entity] = Life(event.time)
            life.last = event.time
            life.counts[kind.name] = life.counts.get(kind.name, 0.0) + weight
            for f, value in enumerate(event.values):
                if value is None:
                    continue
                if kind.kinds[f] in (INT, FLOAT):
                    total = life.totals.setdefault(names[event.type][f], [0.0, 0.0, 0])
                    total[0] += weight * float(value)
                    total[1] += weight
                    total[2] += 1
                elif kind.kinds[f] == POSITION:
                    life.moves.setdefault(names[event.type][f], Movement()).add(event.time, value)
        metrics, kinds, types_of_kind = {}, {}, {}
        for entity in sorted(lives):
            life = lives[entity]
            if entity not in recording.entities or life.last - life.first < 5000000:
                continue
            kind = recording.entities[entity][0]
            kinds.setdefault(kind, []).append(entity)
            types_of_kind.setdefault(kind, set()).update(life.counts)
            for name, (total, weight, samples) in life.totals.items():
                if samples >= 3:
                    metrics.setdefault((kind, "avg " + name), []).append((entity, total / weight))
            for name, move in life.moves.items():
                if move.count >= 3 and move.last > move.first:
                    metrics.setdefault((kind, "speed of " + name), []).append((entity, move.path / ((move.last - move.first) / 1e6)))
                    metrics.setdefault((kind, "longest stop of " + name), []).append((entity, move.longest_still / 1e6))
        for kind, members in kinds.items():
            for name in types_of_kind[kind]:
                covered = self.covered_from(recording, name)
                for entity in members:
                    life = lives[entity]
                    minutes = float(life.last - max(life.first, covered)) / 60e6
                    if minutes * 60 >= 5:
                        metrics.setdefault((kind, name + " per minute"), []).append((entity, life.counts.get(name, 0.0) / minutes))
        findings = []
        for (_, metric), measured in metrics.items():
            if len(measured) < 8:
                continue
            middle = median([value for _, value in measured])
            offsets = [abs(value - middle) for _, value in measured]
            # When more than half agree exactly the median offset is 0, and the mean offset takes over.
            median_offset = median(offsets)
            unit = median_offset / 0.6745 if median_offset > 0 else mean_of(offsets) * 1.253314
            for entity, value in measured:
                off = value - middle
                if unit > 0 and abs(off) >= 3.5 * unit and abs(off) >= 0.2 * abs(middle):
                    findings.append((-abs(off / unit), entity, metric, value, middle, off / unit, len(measured)))
        findings.sort()
        self.note_lost(plan)
        return {"compared": {kind: len(kinds[kind]) for kind in sorted(kinds)}, "total": len(findings),
                "outliers": [{"entity": scan.entity_json(entity), "metric": metric, "value": value, "usual": middle, "peers": peers, "score": score}
                             for _, entity, metric, value, middle, score, peers in findings[:self.limit(20)]]}

    def changes(self):
        buckets, min_side = 60, 3
        scan, recording, types = self.scan, self.recording, self.recording.types
        plan = scan.resolve(self.query.events)
        start, end = max(plan.start, recording.first), min(plan.end, recording.last)
        width = float(end - start) / float(buckets)
        series = {}

        def add(name, number, total, weight):
            bucket = series.setdefault(name, [[0.0, 0.0] for _ in range(buckets)])[number]
            bucket[0] += total
            bucket[1] += weight
        for event in scan.visit(plan):
            kind, weight = types[event.type], float(1 << event.shift)
            number = min(buckets - 1, int(float(event.time - start) / width)) if width > 0 else 0
            add(kind.name + " per minute", number, weight, 0.0)
            for f, value in enumerate(event.values):
                if value is not None and kind.kinds[f] in (INT, FLOAT):
                    add(f"avg {kind.name}.{kind.fields[f]}", number, weight * float(value), weight)
        found = []
        for name in sorted(series):
            rate = not name.startswith("avg ")
            covered = self.covered_from(recording, name.split(" ")[0]) if rate else 0
            values, numbers = [], []
            for b, (total, weight) in enumerate(series[name]):
                if float(start) + float(b) * width >= float(covered) if rate else weight > 0:
                    values.append(total / (width / 60e6) if rate and width > 0 else total / weight if weight else 0.0)
                    numbers.append(b)
            if len(values) < 4 * min_side or not width > 0:
                continue
            # Neighbouring buckets differ by noise alone, except at the change itself, which a median ignores.
            steps = [abs(b - a) for a, b in zip(values, values[1:])]
            median_step = median(steps)
            noise = median_step / 0.9539 if median_step > 0 else mean_of(steps) / 1.1284
            total = left = 0.0
            for value in values:
                total += value
            if rate:
                # Events that have nothing to do with each other vary by the root of their number.
                minutes = width / 60e6
                events = total * minutes
                noise = max(noise, math.sqrt(events / float(len(values))) / minutes) if events >= 10 else 0.0
            if not noise > 0:
                continue
            best, count = (0.0,), float(len(values))
            for i in range(1, len(values)):
                left += values[i - 1]
                if i < min_side or i > len(values) - min_side:
                    continue
                n = float(i)
                before, after = left / n, (total - left) / (count - n)
                score = abs(after - before) * math.sqrt(n * (count - n) / count) / noise
                if score > best[0]:
                    best = (score, start + math.floor(float(numbers[i]) * width), before, after)
            if best[0] >= 5:
                found.append((name, *best))
        found.sort(key=lambda change: -change[1])
        self.note_lost(plan)
        return {"precision_s": width / 1e6,
                "changes": [{"what": name, "at": clock(at), "before": before, "after": after, "score": score}
                            for name, score, at, before, after in found[:self.limit(20)]]}

    def compare(self, other):
        if not other:
            raise Problem("compare needs a second recording", 0, "blackbox.py takes it as --with <file or folder>")
        scanners, sides, ranges = [self.scan, Scanner(other)], [{}, {}], []
        for side, scan in enumerate(scanners):
            try:
                plan = scan.resolve(self.query.events, side == 1)
            except Problem as problem:
                raise Problem("in the second recording: " + problem.message if side else problem.message, problem.at, problem.hint)
            types, summaries = scan.recording.types, sides[side]
            for event in scan.visit(plan):
                kind, weight = types[event.type], float(1 << event.shift)
                summaries.setdefault(kind.name, Summary()).add(0.0, weight)
                for f, value in enumerate(event.values):
                    if value is not None and kind.kinds[f] in (INT, FLOAT):
                        summaries.setdefault(f"{kind.name}.{kind.fields[f]}", Summary()).add(float(value), weight)
            ranges.append((max(plan.start, scan.recording.first), min(plan.end, scan.recording.last)))
        self.scan.chunks_read += scanners[1].chunks_read

        def minutes(side, covered):
            return max(1e6, float(ranges[side][1] - max(ranges[side][0], covered))) / 60e6
        found = []
        for name in sorted(set(sides[0]) | set(sides[1])):
            a, b = sides[0].get(name) or Summary(), sides[1].get(name) or Summary()
            item = {"what": name + " per minute" if "." not in name else "avg " + name}
            if "." not in name:
                m, n = (minutes(side, self.covered_from(scanners[side].recording, name)) for side in range(2))
                item["values"] = [a.weight / m, b.weight / n]
                off = b.weight / n - a.weight / m
                error = a.weight_squared / (m * m) + b.weight_squared / (n * n)
            elif a.rows and b.rows:
                item["values"] = [a.average(), b.average()]
                item["p50"] = [percentile(a.samples, 50), percentile(b.samples, 50)]
                item["p95"] = [percentile(a.samples, 95), percentile(b.samples, 95)]
                off = b.average() - a.average()
                error = a.error_squared() + b.error_squared()
            else:
                continue  # the difference in how often the event happens already says it
            item["score"] = off / math.sqrt(error) if error > 0 else 0 if off == 0 else 1000 if off > 0 else -1000
            found.append(item)
        found.sort(key=lambda item: -abs(item["score"]))
        return {"minutes": [minutes(side, ranges[side][0]) for side in range(2)], "differences": found[:self.limit(30)]}


MAX_SAMPLES = 2000


def label_options(event):
    """Several options may share a name, such as one "cover" for each cover point. The second is "cover#2"."""
    result, seen = [], collections.Counter()
    for name, score, _ in event.options:
        seen[name] += 1
        result.append((f"{name}#{seen[name]}" if seen[name] > 1 else name, score))
    return result


class LeadModel:
    """Learns how the lead of one option over another depends on the inputs. BlackBoxExplain.cpp says how."""

    def __init__(self, samples, inputs):
        self.samples, self.inputs, self.rows = samples, inputs, {}

    def rows_of(self, a, b):
        if (a, b) not in self.rows:
            rows = []
            for number, (_, _, event, _, options) in enumerate(self.samples):
                score_a = score_b = None
                for label, score in options:
                    score_a = score if label == a else score_a
                    score_b = score if label == b else score_b
                values = [event.values[f] for f, _ in self.inputs]
                if score_a is not None and score_b is not None and None not in values:
                    rows.append((number, score_a - score_b, [float(value) for value in values]))
            self.rows[a, b] = rows
        return self.rows[a, b]

    def at(self, point, a, b, asked):
        """(lead, slope for the input asked about, R squared), or None when the samples do not tell."""
        size = len(self.inputs) + 1
        near = []
        for number, lead, values in self.rows_of(a, b):
            distance, x = 0.0, [1.0]
            for value, here, (_, spread) in zip(values, point, self.inputs):
                z = (value - here) / spread
                distance += z * z
                x.append(z)
            near.append((distance, number, lead, x))
        if len(near) < 2 * size + 2:
            return None
        near.sort(key=operator.itemgetter(0, 1))
        del near[max(40, 8 * size):]
        count = float(len(near))
        m = [[0.0] * (2 * size) for _ in range(size)]
        target, mean = [0.0] * size, 0.0
        for _, _, lead, x in near:
            mean += lead
            for i in range(size):
                for j in range(size):
                    m[i][j] += x[i] * x[j]
                target[i] += x[i] * lead
        mean /= count
        for i in range(size):
            m[i][size + i] = 1.0
            m[i][i] += 1e-9 * count if i else 0.0
        for p in range(size):
            pivot = m[p][p]
            if not pivot > 1e-12 * count:
                return None
            m[p] = [value / pivot for value in m[p]]
            for i in range(size):
                if i != p:
                    factor = m[i][p]
                    m[i] = [value - factor * other for value, other in zip(m[i], m[p])]
        solution = [0.0] * size
        for i in range(size):
            for j in range(size):
                solution[i] += m[i][size + j] * target[j]
        wrong = total = 0.0
        for _, _, lead, x in near:
            guess = 0.0
            for i in range(size):
                guess += solution[i] * x[i]
            wrong += (lead - guess) * (lead - guess)
            total += (lead - mean) * (lead - mean)
        fit = 1 - wrong / total if total > 0 else 1.0
        clear = m[asked + 1][size + asked + 1] * count < 1e6
        return (solution[0], solution[asked + 1] / self.inputs[asked][1], fit) if clear and fit >= 0.9 else None


def median(values):
    values = sorted(values)
    half = len(values) // 2
    return values[half] if len(values) % 2 else (values[half - 1] + values[half]) / 2


def mean_of(values):
    total = 0.0
    for value in values:
        total += value
    return total / float(len(values))


def distance_cm(a, b):
    total = 0.0
    for x, y in zip(a, b):
        d = (float(x) - float(y)) / 10
        total += d * d
    return math.sqrt(total)


class Movement:
    def __init__(self):
        self.count = 0
        self.now = self.anchor = None
        self.first = self.last = self.anchor_at = self.longest_still = 0
        self.path = 0.0

    def add(self, at, position):
        if self.count == 0:
            self.first = self.anchor_at = at
            self.anchor = position
        else:
            self.path += distance_cm(self.now, position)
        self.count += 1
        if distance_cm(self.anchor, position) > 50:
            self.anchor, self.anchor_at = position, at
        self.longest_still = max(self.longest_still, at - self.anchor_at)
        self.now, self.last = position, at


class Life:
    """What one entity did."""

    def __init__(self, at):
        self.first = self.last = at
        self.counts, self.totals, self.moves = {}, {}, {}


class Summary:
    """One type or field in one recording."""

    def __init__(self):
        self.rows = self.weight = self.weight_squared = self.sum = self.sum_squared = 0.0
        self.samples = []

    def add(self, value, weight):
        self.rows += 1
        self.weight += weight
        self.weight_squared += weight * weight
        self.sum += weight * value
        self.sum_squared += weight * value * value
        self.samples.append((value, weight))

    def average(self):
        return self.sum / self.weight

    def error_squared(self):
        return max(0.0, self.sum_squared / self.weight - self.average() * self.average()) / self.rows


# ---------------------------------------------------------------- command line


USUAL_FOLDER = os.path.join("Saved", "BlackBox")
FILE_NAME = re.compile(r"(.+)\.(main|detail)\.([0-9]+)\.bbox")


def recordings_in(folder):
    """The files of each recording in a folder, by the start of their names."""
    result = {}
    for name in sorted(os.listdir(folder)):
        match = FILE_NAME.fullmatch(name)
        if match:
            result.setdefault(match[1], []).append(os.path.join(folder, name))
    return {stem: sorted(paths, key=lambda path: (os.path.basename(path).split(".")[-3], int(path.split(".")[-2])))
            for stem, paths in result.items()}


def describe_recording(paths):
    info = Recording.read_info(File(paths[0]))
    return {"role": info.get("role", ""), "app": info.get("app", ""), "started": started_ms(info) / 1000,
            "written": max(os.path.getmtime(path) for path in paths), "bytes": sum(os.path.getsize(path) for path in paths)}


def newest_session(folder):
    """The newest recording and those of other processes that took part in the same network session."""
    recordings = recordings_in(folder)
    if not recordings:
        raise Problem(f"there are no recordings in {folder}", 0, "the game writes them to Saved/BlackBox; use --in")
    about = {stem: describe_recording(paths) for stem, paths in recordings.items()}
    newest = max(about, key=lambda stem: (about[stem]["written"], stem))
    chosen = [newest]
    sessions = None
    for stem, other in about.items():
        overlaps = other["started"] < about[newest]["written"] and other["written"] > about[newest]["started"]
        if stem == newest or not overlaps:
            continue
        if sessions is None:
            sessions = set(Recording([File(path) for path in recordings[newest]]).sessions())
        if sessions & set(Recording([File(path) for path in recordings[stem]]).sessions()):
            chosen.append(stem)
    chosen.sort(key=lambda stem: (about[stem]["role"] != "server", stem))
    return [path for stem in chosen for path in recordings[stem]]


def find_files(path):
    if os.path.isdir(path):
        inside = os.path.join(path, USUAL_FOLDER)
        return newest_session(inside if os.path.isdir(inside) else path)
    folder, name = os.path.split(path)
    match = FILE_NAME.fullmatch(name)
    stem = match[1] if match else name
    for place in [folder] if folder else [".", USUAL_FOLDER]:
        recordings = recordings_in(place) if os.path.isdir(place) else {}
        if stem in recordings:
            return recordings[stem]
    if os.path.isfile(path):
        return [path]
    raise Problem(f"there is no recording at {path}", 0, "give a folder, a file, or a name that `list` shows")


def open_recording(paths):
    files = [file for path in paths for file in find_files(path)]
    recording = Recording([File(path) for path in dict.fromkeys(files)])
    if not recording.parts:
        raise Problem("these files are not recordings", 0, "; ".join(recording.problems))
    return recording


def utc(seconds):
    try:
        return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(seconds))
    except (OSError, OverflowError, ValueError):
        return None  # a time that this system cannot show


def list_recordings(folder):
    if os.path.isdir(os.path.join(folder, USUAL_FOLDER)):
        folder = os.path.join(folder, USUAL_FOLDER)
    result = []
    for stem, paths in recordings_in(folder).items() if os.path.isdir(folder) else ():
        about = describe_recording(paths)
        for key in ("started", "written"):
            about[key] = utc(about[key])
        result.append(dict(name=stem, files=len(paths), **about))
    return {"ok": True, "folder": folder, "recordings": sorted(result, key=lambda item: item["written"] or "", reverse=True)}


def tidy(value):
    """Whole numbers without the ".0", and null for what JSON has no number for."""
    if isinstance(value, dict):
        return {key: tidy(inner) for key, inner in value.items()}
    if isinstance(value, list):
        return [tidy(inner) for inner in value]
    if type(value) is float:
        return None if not math.isfinite(value) else int(value) if value.is_integer() and abs(value) < 1e15 else value
    return value


def main(arguments):
    paths, others, questions = [], [], []
    while arguments:
        argument = arguments.pop(0)
        if argument in ("--in", "--with") and arguments:
            (paths if argument == "--in" else others).append(arguments.pop(0))
        elif argument in ("-h", "--help") or argument.startswith("--"):
            questions = []
            break
        else:
            questions.append(valid_text(os.fsencode(argument)))
    if not questions:
        print(__doc__)
        return 2
    if len(questions) > 1 and questions[0] in VERBS and questions[1] not in [*VERBS, "list"] and not any(" " in word for word in questions):
        questions = [" ".join(questions)]  # somebody forgot the quotes
    sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")  # a file name may hold anything
    good, recording, other = True, None, None
    for question in questions:
        try:
            if question.strip() == "list":
                result = list_recordings(paths[0] if paths else USUAL_FOLDER)
            else:
                recording = recording or open_recording(paths or [USUAL_FOLDER])
                other = other or (open_recording(others) if others else None)
                result = answer(recording, question, other)
        except Problem as problem:
            result = {"ok": False, "error": problem.message, "hint": problem.hint}
        except OSError as problem:
            result = {"ok": False, "error": f"cannot read the recording: {problem}"}
        good = good and result["ok"]
        print(json.dumps(tidy(result), ensure_ascii=False))
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
