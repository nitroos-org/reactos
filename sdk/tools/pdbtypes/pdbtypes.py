#!/usr/bin/env python3
# PROJECT:     NitroOS host tools
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Adds type information, generated from the DWARF of our own build, to a PDB written by GNU ld --pdb
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
"""pdbtypes: type information for a PDB, from DWARF.

  pdbtypes.py [options] OBJECT PDB_IN PDB_OUT

OBJECT is a COFF object compiled by GCC with DWARF (-g) from the same headers, definitions and options as the image
the PDB belongs to (see README.md). The tool reads the types of that object (structures, unions, enumerations,
typedefs, pointers, arrays, bit fields, function types, const/volatile) and the declarations of global variables, and
writes PDB_OUT: a copy of PDB_IN with
  - a TPI stream (type records LF_STRUCTURE, LF_UNION, LF_ENUM, LF_FIELDLIST, LF_MEMBER, LF_ENUMERATE, LF_POINTER,
    LF_MODIFIER, LF_ARRAY, LF_BITFIELD, LF_PROCEDURE, LF_ARGLIST, LF_INDEX) and its hash stream,
  - S_UDT symbols (every typedef and every named structure, union and enumeration) and S_GDATA32 symbols (every
    declared global variable that has a public symbol in the PDB: the address is taken from the public) in the
    global symbol stream, with a new global symbol hash.
Everything else of PDB_IN (the PDB information stream with GUID and age, the public symbols, DBI, modules, section
headers) is kept, so the PDB still matches its image.

Options:
  --check           read PDB_OUT back and verify the streams (always done; with --check only, nothing is written: PDB_IN is read)
  --stats FILE      write counts (records, bytes, symbols) to FILE
  --name-anon NAME  name given to unnamed structures and unions (default <unnamed-tag>)
  --layout-of NAME=SOURCE
                    the structure NAME gets the members and the size of the structure SOURCE (both named structures of
                    OBJECT); for a public declaration that is only the head of what the image allocates, such as the
                    amd64 _KPCR, whose processor block follows in _KIPCR. References to NAME stay references to NAME.
                    May be given more than once.

References (public): the LLVM documentation of the PDB file format (llvm.org/docs/PDB/, Apache-2.0 WITH LLVM-exception),
the CodeView record layouts as documented there and in Microsoft's public microsoft-pdb repository (cvinfo.h, MIT),
the DWARF 2-5 standards (dwarfstd.org). No code was copied from any of them.
"""

import struct
import sys
import zlib

# ---------------------------------------------------------------------------------------------------------------------
# COFF object reader: the sections by name

def coff_sections(data):
    machine, nsec, _ts, symptr, nsym, optsz, _ch = struct.unpack_from('<HHIIIHH', data, 0)
    if machine not in (0x14c, 0x8664):
        raise ValueError('not an i386 or amd64 COFF object (machine 0x%x)' % machine)
    strtab = symptr + nsym * 18
    secs = {}
    for i in range(nsec):
        off = 20 + optsz + i * 40
        raw = data[off:off + 8]
        name = raw.rstrip(b'\0').decode('latin-1')
        if name.startswith('/'):
            so = strtab + int(name[1:])
            name = data[so:data.index(b'\0', so)].decode('latin-1')
        vsize, vaddr, rsize, rptr = struct.unpack_from('<IIII', data, off + 8)
        secs[name] = data[rptr:rptr + rsize] if rptr else b''
    return machine, secs

# ---------------------------------------------------------------------------------------------------------------------
# DWARF reader (versions 2 to 5, 32-bit format, one or more compilation units of one object)

DW_TAG = dict(array_type=0x01, enumeration_type=0x04, formal_parameter=0x05, member=0x0d, pointer_type=0x0f,
              compile_unit=0x11, structure_type=0x13, subroutine_type=0x15, typedef=0x16, union_type=0x17,
              unspecified_parameters=0x18, variable=0x34, volatile_type=0x35, restrict_type=0x37, base_type=0x24,
              const_type=0x26, enumerator=0x28, subrange_type=0x21, atomic_type=0x47, reference_type=0x10)
TAGNAME = {v: k for k, v in DW_TAG.items()}
AT_name, AT_byte_size, AT_type, AT_data_member_location, AT_bit_offset, AT_bit_size, AT_data_bit_offset = 0x03, 0x0b, 0x49, 0x38, 0x0c, 0x0d, 0x6b
AT_upper_bound, AT_count, AT_lower_bound, AT_const_value, AT_encoding, AT_declaration, AT_external = 0x2f, 0x37, 0x22, 0x1c, 0x3e, 0x3c, 0x3f
AT_specification, AT_location = 0x47, 0x02


class Die:
    __slots__ = ('off', 'tag', 'attrs', 'children', 'parent')

    def __init__(self, off, tag, parent):
        self.off, self.tag, self.attrs, self.children, self.parent = off, tag, {}, [], parent

    def name(self):
        return self.attrs.get(AT_name)


def uleb(b, p):
    r = s = 0
    while True:
        x = b[p]; p += 1
        r |= (x & 0x7f) << s; s += 7
        if not x & 0x80:
            return r, p


def sleb(b, p):
    r = s = 0
    while True:
        x = b[p]; p += 1
        r |= (x & 0x7f) << s; s += 7
        if not x & 0x80:
            if x & 0x40:
                r -= 1 << s
            return r, p


def parse_abbrevs(ab, off):
    table = {}
    p = off
    while True:
        code, p = uleb(ab, p)
        if code == 0:
            return table
        tag, p = uleb(ab, p)
        has_children = ab[p]; p += 1
        specs = []
        while True:
            at, p = uleb(ab, p)
            form, p = uleb(ab, p)
            ic = None
            if form == 0x21:  # DW_FORM_implicit_const
                ic, p = sleb(ab, p)
            if at == 0 and form == 0:
                break
            specs.append((at, form, ic))
        table[code] = (tag, has_children, specs)


def parse_dwarf(secs):
    info = secs.get('.debug_info')
    ab = secs.get('.debug_abbrev')
    if not info or not ab:
        raise ValueError('the object has no DWARF (.debug_info/.debug_abbrev): compile it with -g')
    strs = secs.get('.debug_str', b'')
    lstrs = secs.get('.debug_line_str', b'')
    dies = {}
    cus = []
    p = 0
    while p < len(info):
        cu_off = p
        ulen = struct.unpack_from('<I', info, p)[0]; p += 4
        if ulen >= 0xfffffff0:
            raise ValueError('64-bit DWARF is not supported')
        end = p + ulen
        ver = struct.unpack_from('<H', info, p)[0]; p += 2
        if ver >= 5:
            _ut = info[p]; asz = info[p + 1]; aoff = struct.unpack_from('<I', info, p + 2)[0]; p += 6
        else:
            aoff = struct.unpack_from('<I', info, p)[0]; asz = info[p + 4]; p += 5
        abbr = parse_abbrevs(ab, aoff)
        stack = []
        root = None
        while p < end:
            doff = p
            code, p = uleb(info, p)
            if code == 0:
                if stack:
                    stack.pop()
                continue
            tag, hc, specs = abbr[code]
            if tag == 0x02:   # DW_TAG_class_type: a C++ class is a structure for the PDB (the members of "class" and "struct" are alike)
                tag = 0x13
            d = Die(doff, tag, stack[-1] if stack else None)
            for at, form, ic in specs:
                v, p = read_form(info, p, form, asz, ver, cu_off, strs, lstrs, ic)
                d.attrs[at] = v
            dies[doff] = d
            if stack:
                stack[-1].children.append(d)
            else:
                root = d
            if hc:
                stack.append(d)
        cus.append(root)
        p = end
    return dies, cus


class Block(bytes):
    pass


def read_form(b, p, form, asz, ver, cu_off, strs, lstrs, ic):
    if form == 0x01:  # addr
        return int.from_bytes(b[p:p + asz], 'little'), p + asz
    if form in (0x0b, 0x11):  # data1, ref1
        v = b[p]; p += 1
        return (v + cu_off if form == 0x11 else v), p
    if form in (0x05, 0x12):  # data2, ref2
        v = struct.unpack_from('<H', b, p)[0]; p += 2
        return (v + cu_off if form == 0x12 else v), p
    if form in (0x06, 0x13):  # data4, ref4
        v = struct.unpack_from('<I', b, p)[0]; p += 4
        return (v + cu_off if form == 0x13 else v), p
    if form in (0x07, 0x14):  # data8, ref8
        v = struct.unpack_from('<Q', b, p)[0]; p += 8
        return (v + cu_off if form == 0x14 else v), p
    if form == 0x0d:  # sdata
        return sleb(b, p)
    if form in (0x0f, 0x15):  # udata, ref_udata
        v, p = uleb(b, p)
        return (v + cu_off if form == 0x15 else v), p
    if form == 0x08:  # string
        e = b.index(b'\0', p)
        return b[p:e].decode('utf-8', 'replace'), e + 1
    if form == 0x0e:  # strp
        o = struct.unpack_from('<I', b, p)[0]
        return strs[o:strs.index(b'\0', o)].decode('utf-8', 'replace'), p + 4
    if form == 0x1f:  # line_strp
        o = struct.unpack_from('<I', b, p)[0]
        return lstrs[o:lstrs.index(b'\0', o)].decode('utf-8', 'replace'), p + 4
    if form == 0x0c:  # flag
        return bool(b[p]), p + 1
    if form == 0x19:  # flag_present
        return True, p
    if form == 0x21:  # implicit_const
        return ic, p
    if form in (0x17, 0x10):  # sec_offset, ref_addr
        sz = 4 if (form == 0x17 or ver >= 3) else asz
        return int.from_bytes(b[p:p + sz], 'little'), p + sz
    if form == 0x20:  # ref_sig8
        return None, p + 8
    if form in (0x18, 0x09):  # exprloc, block
        n, p = uleb(b, p)
        return Block(b[p:p + n]), p + n
    if form == 0x0a:  # block1
        n = b[p]; p += 1
        return Block(b[p:p + n]), p + n
    if form == 0x03:  # block2
        n = struct.unpack_from('<H', b, p)[0]; p += 2
        return Block(b[p:p + n]), p + n
    if form == 0x04:  # block4
        n = struct.unpack_from('<I', b, p)[0]; p += 4
        return Block(b[p:p + n]), p + n
    if form == 0x16:  # indirect
        f, p = uleb(b, p)
        return read_form(b, p, f, asz, ver, cu_off, strs, lstrs, ic)
    if form in (0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x1a, 0x1b, 0x23, 0x22):
        raise ValueError('DWARF 5 indexed form 0x%x not supported: compile with -gdwarf-4' % form)
    raise ValueError('unknown DWARF form 0x%x' % form)


def member_offset(v):
    if isinstance(v, Block):
        # DW_OP_plus_uconst N (DWARF 2) or DW_OP_constu N
        if v and v[0] in (0x23, 0x10):
            return uleb(v, 1)[0]
        raise ValueError('unsupported member location expression %s' % bytes(v).hex())
    return v or 0

# ---------------------------------------------------------------------------------------------------------------------
# CodeView type records

LF_MODIFIER, LF_POINTER, LF_PROCEDURE, LF_ARGLIST, LF_FIELDLIST, LF_BITFIELD, LF_INDEX = 0x1001, 0x1002, 0x1008, 0x1201, 0x1203, 0x1205, 0x1404
LF_ENUMERATE, LF_ARRAY, LF_STRUCTURE, LF_UNION, LF_ENUM, LF_MEMBER = 0x1502, 0x1503, 0x1505, 0x1506, 0x1507, 0x150d
T_VOID, T_RCHAR, T_CHAR, T_UCHAR, T_WCHAR, T_SHORT, T_USHORT = 0x03, 0x70, 0x10, 0x20, 0x71, 0x11, 0x21
T_LONG, T_ULONG, T_INT4, T_UINT4, T_QUAD, T_UQUAD, T_OCT, T_UOCT = 0x12, 0x22, 0x74, 0x75, 0x13, 0x23, 0x14, 0x24
T_REAL32, T_REAL64, T_REAL80, T_BOOL08 = 0x40, 0x41, 0x42, 0x30
PROP_PACKED, PROP_FWDREF = 0x01, 0x80


def numeric(v):
    """CodeView numeric leaf"""
    if 0 <= v < 0x8000:
        return struct.pack('<H', v)
    if -0x80 <= v < 0:
        return struct.pack('<Hb', 0x8000, v)
    if -0x8000 <= v < 0:
        return struct.pack('<Hh', 0x8001, v)
    if 0 <= v <= 0xffff:
        return struct.pack('<HH', 0x8002, v)
    if -0x80000000 <= v < 0:
        return struct.pack('<Hi', 0x8003, v)
    if 0 <= v <= 0xffffffff:
        return struct.pack('<HI', 0x8004, v)
    if v < 0:
        return struct.pack('<Hq', 0x8009, v)
    return struct.pack('<HQ', 0x800a, v)


def cstr(s):
    return s.encode('utf-8') + b'\0'


def pad4(body, start=0):
    """pad a record body with LF_PAD bytes (0xF3 0xF2 0xF1) so that start+len is a multiple of 4"""
    n = (-(start + len(body))) % 4
    return body + bytes(0xf0 + i for i in range(n, 0, -1))


class TypeTable:
    def __init__(self):
        self.records = []      # full records (length prefix included)
        self.index = {}        # body -> type index (deduplication)
        self.kinds = []

    def add(self, kind, body, dedup=True):
        rec = struct.pack('<H', kind) + body
        rec = pad4(rec, 2)
        if dedup and rec in self.index:
            return self.index[rec]
        if len(rec) > 0xfff0:
            raise ValueError('type record too long (%d bytes)' % len(rec))
        ti = 0x1000 + len(self.records)
        self.records.append(struct.pack('<H', len(rec)) + rec)
        self.kinds.append(kind)
        if dedup:
            self.index[rec] = ti
        return ti


class Converter:
    def __init__(self, dies, cus, ptrsize, anon_name='<unnamed-tag>', layout_of=None):
        self.dies, self.cus, self.ptrsize, self.anon = dies, cus, ptrsize, anon_name
        self.layout_of = dict(layout_of or {})  # structure name -> name of the structure whose layout it gets
        self.tt = TypeTable()
        self.done = {}         # die offset -> type index (complete definition or simple)
        self.fwd = {}          # (kind, name) -> forward reference type index
        self.inprogress = set()
        self.pending = []      # named UDT DIEs whose definition must still be emitted
        self.defined_names = {}  # (kind, name) -> type index of the definition
        self.udts = {}         # S_UDT name -> type index
        self.typedef_name_of = {}  # anonymous UDT die offset -> name of the first typedef naming it
        self.warnings = []
        for cu in cus:
            for d in cu.children:
                if d.tag == DW_TAG['typedef'] and AT_type in d.attrs:
                    t = self.dies.get(d.attrs[AT_type])
                    if t is not None and t.tag in (0x13, 0x17, 0x04) and t.name() is None and t.off not in self.typedef_name_of:
                        self.typedef_name_of[t.off] = d.name()

    # -- helpers
    def simple_ptr(self, ti):
        return ti | (0x600 if self.ptrsize == 8 else 0x400)

    def udt_name(self, d):
        n = d.name()
        if n is None:
            n = self.typedef_name_of.get(d.off)
        return n

    def resolve_decl(self, d):
        """a declaration of a structure (DW_AT_declaration) -> its definition in the object, if any"""
        if d.attrs.get(AT_declaration) and d.name():
            return self.defs_by_name.get((d.tag, d.name()), d)
        return d

    def base(self, d):
        enc = d.attrs.get(AT_encoding)
        size = d.attrs.get(AT_byte_size, 0)
        name = d.name() or ''
        if enc == 0x02:  # boolean
            return T_BOOL08 if size == 1 else T_UINT4
        if enc == 0x04:  # float
            return {4: T_REAL32, 8: T_REAL64}.get(size, T_REAL80)
        if enc == 0x06:  # signed_char
            return T_RCHAR if name == 'char' else T_CHAR
        if enc == 0x08:  # unsigned_char
            return T_RCHAR if name == 'char' else T_UCHAR
        if enc in (0x05, 0x0d):  # signed
            if size == 4:
                return T_LONG if 'long' in name else T_INT4
            return {1: T_CHAR, 2: T_SHORT, 8: T_QUAD, 16: T_OCT}.get(size, T_INT4)
        if enc in (0x07, 0x0e, 0x10):  # unsigned, UTF
            if size == 4:
                return T_ULONG if 'long' in name else T_UINT4
            return {1: T_UCHAR, 2: T_USHORT, 8: T_UQUAD, 16: T_UOCT}.get(size, T_UINT4)
        if enc == 0x03:  # complex float: no CodeView type of that size
            return {8: T_UQUAD, 16: T_UOCT}.get(size, T_UQUAD)
        self.warnings.append('base type %s encoding %s mapped to int' % (name, enc))
        return T_INT4

    def strip(self, d):
        """skip typedefs (CodeView has none in type records)"""
        while d is not None and d.tag == DW_TAG['typedef']:
            if d.name() in ('wchar_t', 'WCHAR'):
                return d
            t = d.attrs.get(AT_type)
            d = self.dies.get(t) if t is not None else None
        return d

    # -- the conversion
    def ti_of(self, toff, by_value=True):
        """type index for the DIE at offset toff (None = void)"""
        if toff is None:
            return T_VOID
        d = self.dies[toff]
        if d.tag == DW_TAG['typedef']:
            if d.name() in ('wchar_t', 'WCHAR'):
                t = self.strip(self.dies.get(d.attrs.get(AT_type)) if AT_type in d.attrs else None)
                inner = self.strip(self.dies.get(t.attrs.get(AT_type))) if t is not None and t.tag == DW_TAG['typedef'] else t
                if inner is not None and inner.tag == DW_TAG['base_type'] and inner.attrs.get(AT_byte_size) == 2:
                    return T_WCHAR
            return self.ti_of(d.attrs.get(AT_type), by_value)
        if d.off in self.done:
            return self.done[d.off]
        tag = d.tag
        if tag == DW_TAG['base_type']:
            ti = self.base(d)
        elif tag in (DW_TAG['pointer_type'], DW_TAG['reference_type']):
            ti = self.pointer(d)
        elif tag in (DW_TAG['const_type'], DW_TAG['volatile_type']):
            ti = self.modifier(d)
        elif tag in (DW_TAG['restrict_type'], DW_TAG['atomic_type']):
            ti = self.ti_of(d.attrs.get(AT_type), by_value)
        elif tag == DW_TAG['array_type']:
            ti = self.array(d)
        elif tag == DW_TAG['subroutine_type']:
            ti = self.procedure(d)
        elif tag in (DW_TAG['structure_type'], DW_TAG['union_type'], DW_TAG['enumeration_type']):
            return self.udt_ref(d, by_value)
        else:
            self.warnings.append('unsupported DWARF tag 0x%x at 0x%x: void' % (tag, d.off))
            ti = T_VOID
        self.done[d.off] = ti
        return ti

    def leaf_kind(self, d):
        return {DW_TAG['structure_type']: LF_STRUCTURE, DW_TAG['union_type']: LF_UNION, DW_TAG['enumeration_type']: LF_ENUM}[d.tag]

    def forward(self, d):
        kind = self.leaf_kind(d)
        name = self.udt_name(d) or self.anon
        key = (kind, name)
        if key in self.fwd:
            return self.fwd[key]
        if kind == LF_ENUM:
            body = struct.pack('<HHII', 0, PROP_FWDREF, self.enum_utype(d), 0) + cstr(name)
        elif kind == LF_UNION:
            body = struct.pack('<HHI', 0, PROP_FWDREF, 0) + numeric(0) + cstr(name)
        else:
            body = struct.pack('<HHIII', 0, PROP_FWDREF, 0, 0, 0) + numeric(0) + cstr(name)
        ti = self.tt.add(kind, body)
        self.fwd[key] = ti
        return ti

    def udt_ref(self, d, by_value):
        """reference to a structure/union/enumeration: the definition when it can be referenced (it is complete and its
        record exists or can be written now), else the forward reference (pointers always use it, as MSVC does)"""
        d = self.resolve_decl(d)
        named = self.udt_name(d) is not None
        if d.attrs.get(AT_declaration):
            return self.forward(d)
        if named and not by_value:
            if d.off not in self.done:
                self.pending.append(d)
            return self.forward(d)
        if d.off in self.done:
            return self.done[d.off]
        if d.off in self.inprogress:
            # a cycle through an unnamed type (or by value, which C does not allow): use a forward reference
            self.pending.append(d)
            return self.forward(d)
        return self.define(d)

    def enum_utype(self, d):
        if AT_type in d.attrs:
            u = self.ti_of(d.attrs[AT_type])
            if u < 0x1000:
                return u
        return {1: T_UCHAR, 2: T_SHORT, 8: T_QUAD}.get(d.attrs.get(AT_byte_size, 4), T_INT4)

    def define(self, d):
        kind = self.leaf_kind(d)
        name = self.udt_name(d) or self.anon
        key = (kind, name)
        if self.udt_name(d) is not None and key in self.defined_names:
            ti = self.defined_names[key]
            self.done[d.off] = ti
            return ti
        self.inprogress.add(d.off)
        layout = self.layout_source(d, kind, name)
        size = layout.attrs.get(AT_byte_size, 0)
        if kind == LF_ENUM:
            entries = []
            for c in d.children:
                if c.tag == DW_TAG['enumerator']:
                    entries.append(struct.pack('<HH', LF_ENUMERATE, 3) + numeric(c.attrs.get(AT_const_value, 0)) + cstr(c.name() or ''))
            fl, count = self.fieldlist(entries), len(entries)
            body = struct.pack('<HHII', count, 0, self.enum_utype(d), fl) + cstr(name)
        else:
            entries = []
            packed = [False]
            self.members(layout, 0, entries, packed)
            fl, count = self.fieldlist(entries), len(entries)
            prop = PROP_PACKED if packed[0] else 0
            if kind == LF_UNION:
                body = struct.pack('<HHI', count, prop, fl) + numeric(size) + cstr(name)
            else:
                body = struct.pack('<HHIII', count, prop, fl, 0, 0) + numeric(size) + cstr(name)
        ti = self.tt.add(kind, body, dedup=self.udt_name(d) is not None)
        self.inprogress.discard(d.off)
        self.done[d.off] = ti
        if self.udt_name(d) is not None:
            self.defined_names[key] = ti
        return ti

    def layout_source(self, d, kind, name):
        """the DIE whose members and size the definition of d gets: d itself, or the structure --layout-of names"""
        src = self.layout_of.get(name) if kind == LF_STRUCTURE and self.udt_name(d) is not None else None
        if src is None:
            return d
        s = self.defs_by_name.get((DW_TAG['structure_type'], src))
        if s is None:
            self.warnings.append('--layout-of %s=%s: no structure %s in the object; %s keeps its own layout' % (name, src, src, name))
            return d
        return s

    def members(self, d, base, out, packed):
        """LF_MEMBER entries of a structure/union; unnamed structure/union members are flattened into the parent, the way
        MSVC presents anonymous unions and structures (their members are found by name in the parent)"""
        for c in d.children:
            if c.tag == 0x1c:   # DW_TAG_inheritance: the members of a base class are members of the derived class (a C++ structure)
                bt = self.strip(self.dies.get(c.attrs.get(AT_type))) if AT_type in c.attrs else None
                if bt is not None and bt.tag in (DW_TAG['structure_type'], DW_TAG['union_type']):
                    self.members(self.resolve_decl(bt), base + member_offset(c.attrs.get(AT_data_member_location, 0)), out, packed)
                continue
            if c.tag != DW_TAG['member'] or AT_declaration in c.attrs:   # no member, or a C++ static data member
                continue
            off = base + member_offset(c.attrs.get(AT_data_member_location, 0))
            t = self.strip(self.dies.get(c.attrs.get(AT_type))) if AT_type in c.attrs else None
            if c.name() is None and t is not None and t.tag in (DW_TAG['structure_type'], DW_TAG['union_type']) \
                    and AT_bit_size not in c.attrs:
                self.members(t, off, out, packed)
                continue
            if AT_bit_size in c.attrs:
                bits = c.attrs[AT_bit_size]
                tsize = (self.strip(self.dies.get(c.attrs.get(AT_type))).attrs.get(AT_byte_size, 4)
                         if AT_type in c.attrs else 4)
                bsize = c.attrs.get(AT_byte_size, tsize)
                if AT_data_bit_offset in c.attrs:
                    dbo = base * 8 + c.attrs[AT_data_bit_offset]
                    unit = (dbo // (bsize * 8)) * bsize
                    pos = dbo - unit * 8
                    off = unit
                else:
                    pos = bsize * 8 - c.attrs.get(AT_bit_offset, 0) - bits
                    if pos < 0:
                        off, pos = off + (pos // 8), pos % 8
                if pos + bits > bsize * 8:
                    packed[0] = True
                    self.warnings.append('bit field %s spans its storage unit' % c.name())
                ti = self.tt.add(LF_BITFIELD, struct.pack('<IBB', self.ti_of(c.attrs.get(AT_type)), bits, pos) + b'')
            else:
                ti = self.ti_of(c.attrs.get(AT_type), by_value=True)
            out.append(struct.pack('<HHI', LF_MEMBER, 3, ti) + numeric(off) + cstr(c.name() or ''))

    def fieldlist(self, entries):
        """LF_FIELDLIST record(s); a list that does not fit one record continues in an earlier one through LF_INDEX"""
        chunks, cur, size = [], [], 0
        for e in entries:
            e = pad4(e)
            if size + len(e) > 0xff00 - 16:
                chunks.append(cur); cur, size = [], 0
            cur.append(e); size += len(e)
        chunks.append(cur)
        prev = None
        for chunk in reversed(chunks):
            body = b''.join(chunk)
            if prev is not None:
                body += struct.pack('<HHI', LF_INDEX, 0, prev)
            prev = self.tt.add(LF_FIELDLIST, body, dedup=False)
        return prev

    def pointer(self, d):
        t = d.attrs.get(AT_type)
        target = self.ti_of(t, by_value=False) if t is not None else T_VOID
        if target < 0x1000 and (target & 0x700) == 0:
            return self.simple_ptr(target)
        kind = 0x0c if self.ptrsize == 8 else 0x0a
        attrs = kind | (self.ptrsize << 13)
        return self.tt.add(LF_POINTER, struct.pack('<II', target, attrs))

    def modifier(self, d):
        mods = 0
        x = d
        while x is not None and x.tag in (DW_TAG['const_type'], DW_TAG['volatile_type']):
            mods |= 1 if x.tag == DW_TAG['const_type'] else 2
            t = x.attrs.get(AT_type)
            x = self.dies.get(t) if t is not None else None
            while x is not None and x.tag == DW_TAG['typedef'] and x.name() not in ('wchar_t', 'WCHAR'):
                t = x.attrs.get(AT_type)
                x = self.dies.get(t) if t is not None else None
        inner = self.ti_of(x.off, by_value=True) if x is not None else T_VOID
        return self.tt.add(LF_MODIFIER, struct.pack('<IHH', inner, mods, 0)[:6] + b'')

    def array(self, d):
        elem = self.ti_of(d.attrs.get(AT_type), by_value=True)
        esize = self.size_of(d.attrs.get(AT_type))
        dims = []
        for c in d.children:
            if c.tag == DW_TAG['subrange_type']:
                if AT_count in c.attrs and isinstance(c.attrs[AT_count], int):
                    n = c.attrs[AT_count]
                elif AT_upper_bound in c.attrs and isinstance(c.attrs[AT_upper_bound], int):
                    ub = c.attrs[AT_upper_bound]
                    if ub >= (1 << 63):
                        ub -= 1 << 64
                    n = ub - c.attrs.get(AT_lower_bound, 0) + 1
                else:
                    n = 0
                dims.append(max(n, 0))
        if not dims:
            dims = [0]
        idx = T_UQUAD if self.ptrsize == 8 else T_ULONG
        ti, size = elem, esize
        for n in reversed(dims):
            size *= n
            ti = self.tt.add(LF_ARRAY, struct.pack('<II', ti, idx) + numeric(size) + cstr(''))
        return ti

    def size_of(self, toff):
        if toff is None:
            return 0
        d = self.dies[toff]
        while d.tag in (DW_TAG['typedef'], DW_TAG['const_type'], DW_TAG['volatile_type'], DW_TAG['restrict_type'], DW_TAG['atomic_type']):
            t = d.attrs.get(AT_type)
            if t is None:
                return 0
            d = self.dies[t]
        d = self.resolve_decl(d)
        if d.tag in (DW_TAG['pointer_type'], DW_TAG['reference_type']):
            return d.attrs.get(AT_byte_size, self.ptrsize)
        if d.tag == DW_TAG['array_type']:
            n = 1
            for c in d.children:
                if c.tag == DW_TAG['subrange_type']:
                    if AT_count in c.attrs:
                        n *= c.attrs[AT_count]
                    elif AT_upper_bound in c.attrs and isinstance(c.attrs[AT_upper_bound], int) and c.attrs[AT_upper_bound] < (1 << 63):
                        n *= c.attrs[AT_upper_bound] - c.attrs.get(AT_lower_bound, 0) + 1
                    else:
                        n = 0
            return n * self.size_of(d.attrs.get(AT_type))
        return d.attrs.get(AT_byte_size, 0)

    def procedure(self, d):
        ret = self.ti_of(d.attrs.get(AT_type), by_value=False) if AT_type in d.attrs else T_VOID
        args = []
        for c in d.children:
            if c.tag == DW_TAG['formal_parameter']:
                args.append(self.ti_of(c.attrs.get(AT_type), by_value=False))
            elif c.tag == DW_TAG['unspecified_parameters']:
                args.append(0)  # ... (T_NOTYPE)
        al = self.tt.add(LF_ARGLIST, struct.pack('<I', len(args)) + b''.join(struct.pack('<I', a) for a in args))
        return self.tt.add(LF_PROCEDURE, struct.pack('<IBBHI', ret, 0, 0, len(args), al))

    # -- driver
    def run(self):
        self.defs_by_name = {}
        for cu in self.cus:
            for d in cu.children:
                if d.tag in (0x13, 0x17, 0x04) and d.name() and not d.attrs.get(AT_declaration):
                    self.defs_by_name.setdefault((d.tag, d.name()), d)
        variables = []
        for cu in self.cus:
            for d in cu.children:
                if d.tag in (0x13, 0x17, 0x04):
                    if self.udt_name(d) is not None and not d.attrs.get(AT_declaration):
                        ti = self.udt_ref(d, by_value=True)
                        if d.name():
                            self.udts.setdefault(d.name(), ti)
                elif d.tag == DW_TAG['typedef'] and d.name():
                    self.udts.setdefault(d.name(), self.ti_of(d.off, by_value=True))
                elif d.tag == DW_TAG['variable'] and d.name():
                    variables.append(d)
            while self.pending:
                d = self.pending.pop()
                if d.off not in self.done and not d.attrs.get(AT_declaration):
                    self.define(d)
        # anything referenced only through pointers has its definition now; forward references without one stay
        gvars = {}
        for d in variables:
            if AT_type in d.attrs and d.name() not in gvars:
                gvars[d.name()] = self.ti_of(d.attrs[AT_type], by_value=True)
            while self.pending:
                p = self.pending.pop()
                if p.off not in self.done and not p.attrs.get(AT_declaration):
                    self.define(p)
        return gvars

# ---------------------------------------------------------------------------------------------------------------------
# Hashes (PDB): the string hash of the name tables and the CRC of other type records

def hash_v1(s):
    b = s if isinstance(s, bytes) else s.encode('utf-8')
    r = 0
    n4 = len(b) // 4
    for i in range(n4):
        r ^= struct.unpack_from('<I', b, i * 4)[0]
    rem = b[n4 * 4:]
    if len(rem) >= 2:
        r ^= struct.unpack_from('<H', rem, 0)[0]
        rem = rem[2:]
    if rem:
        r ^= rem[0]
    r |= 0x20202020
    r ^= r >> 11
    r ^= r >> 16
    return r & 0xffffffff


def hash_crc(b):
    # JamCRC with initial value 0
    return zlib.crc32(b, 0xffffffff) ^ 0xffffffff


def tpi_hash(rec):
    kind = struct.unpack_from('<H', rec, 2)[0]
    if kind in (LF_STRUCTURE, LF_UNION, LF_ENUM):
        if kind == LF_ENUM:
            prop = struct.unpack_from('<H', rec, 6)[0]
            p = 4 + 12
        else:
            prop = struct.unpack_from('<H', rec, 6)[0]
            p = 4 + (16 if kind == LF_STRUCTURE else 8)
            leaf = struct.unpack_from('<H', rec, p)[0]
            p += 2 + ({0x8000: 1, 0x8001: 2, 0x8002: 2, 0x8003: 4, 0x8004: 4, 0x8009: 8, 0x800a: 8}.get(leaf, 0) if leaf >= 0x8000 else 0)
        name = rec[p:rec.index(b'\0', p)]
        anon = name in (b'<unnamed-tag>', b'__unnamed', b'<anonymous-tag>')
        if not prop & PROP_FWDREF and not anon:
            return hash_v1(name)
    return hash_crc(rec)

# ---------------------------------------------------------------------------------------------------------------------
# MSF (the PDB container)

MSF_MAGIC = b'Microsoft C/C++ MSF 7.00\r\n\x1aDS\0\0\0'


def msf_read(data):
    if data[:32] != MSF_MAGIC:
        raise ValueError('not an MSF 7.00 file')
    bs, _fpm, nblocks, dirbytes, _u, bmaddr = struct.unpack_from('<IIIIII', data, 32)
    ndirblocks = (dirbytes + bs - 1) // bs
    dirblocks = struct.unpack_from('<%dI' % ndirblocks, data, bmaddr * bs)
    d = b''.join(data[b * bs:(b + 1) * bs] for b in dirblocks)[:dirbytes]
    nstreams = struct.unpack_from('<I', d, 0)[0]
    sizes = list(struct.unpack_from('<%dI' % nstreams, d, 4))
    p = 4 + 4 * nstreams
    streams = []
    for s in sizes:
        if s == 0xffffffff:
            streams.append(None)
            continue
        nb = (s + bs - 1) // bs
        blocks = struct.unpack_from('<%dI' % nb, d, p); p += 4 * nb
        streams.append(b''.join(data[b * bs:(b + 1) * bs] for b in blocks)[:s])
    return bs, streams


def msf_write(streams, bs=4096):
    """a new MSF file: block 0 superblock, blocks 1 and 2 the free block maps (and again at every bs-th block), streams,
    the directory and its block map at the end"""
    out = {}
    nxt = [3]

    def alloc():
        b = nxt[0]
        while b % bs in (1, 2):
            b += 1
        nxt[0] = b + 1
        return b

    def place(data):
        blocks = []
        for i in range(0, len(data), bs):
            b = alloc()
            out[b] = data[i:i + bs]
            blocks.append(b)
        return blocks

    sblocks = [place(s) if s else [] for s in streams]
    sizes = [len(s) if s is not None else 0xffffffff for s in streams]
    d = struct.pack('<I', len(streams)) + b''.join(struct.pack('<I', s) for s in sizes) + \
        b''.join(struct.pack('<%dI' % len(bl), *bl) for bl in sblocks)
    dblocks = place(d)
    bmap = struct.pack('<%dI' % len(dblocks), *dblocks)
    if len(bmap) > bs:
        raise ValueError('stream directory too large for one block map block')
    bmblock = place(bmap)[0]
    nblocks = nxt[0]
    nblocks = max(nblocks, ((nblocks - 1) // bs) * bs + 3)
    # free block map: bit set = free; every used block is clear, the blocks past the end are marked free
    fpm = bytearray(b'\xff' * ((nblocks + 7) // 8 + bs))
    for b in list(out.keys()) + [0] + [x for x in range(nblocks) if x % bs in (1, 2)]:
        fpm[b // 8] &= ~(1 << (b % 8)) & 0xff
    # the map is stored in block 1 of every interval of bs blocks (fpm bits per interval: bs*8 blocks per map block)
    for iv in range(0, nblocks, bs):
        start = (iv // bs) * bs
        chunk_index = iv // bs
        seg = bytes(fpm[chunk_index * bs:(chunk_index + 1) * bs])
        out[start + 1] = seg
        out[start + 2] = b'\xff' * bs
    sb = MSF_MAGIC + struct.pack('<IIIIII', bs, 1, nblocks, len(d), 0, bmblock)
    out[0] = sb
    buf = bytearray(nblocks * bs)
    for b, chunk in out.items():
        if b < nblocks:
            buf[b * bs:b * bs + len(chunk)] = chunk
    return bytes(buf)

# ---------------------------------------------------------------------------------------------------------------------
# PDB streams

S_UDT, S_GDATA32, S_PUB32 = 0x1108, 0x110d, 0x110e


def tpi_stream(tt, hash_stream_index):
    recs = b''.join(tt.records)
    nbuckets = 0x3ffff
    hashes = b''.join(struct.pack('<I', tpi_hash(r) % nbuckets) for r in tt.records)
    offs = []
    pos = 0
    last = -0x10000
    for i, r in enumerate(tt.records):
        if pos - last >= 8192:
            offs.append(struct.pack('<II', 0x1000 + i, pos))
            last = pos
        pos += len(r)
    offbuf = b''.join(offs)
    hdr = struct.pack('<IIIIIHHIIIIIIII', 20040203, 56, 0x1000, 0x1000 + len(tt.records), len(recs),
                      hash_stream_index, 0xffff, 4, nbuckets, 0, len(hashes), len(hashes), len(offbuf),
                      len(hashes) + len(offbuf), 0)
    return hdr + recs, hashes + offbuf


def empty_tpi():
    return struct.pack('<IIIIIHHIIIIIIII', 20040203, 56, 0x1000, 0x1000, 0, 0xffff, 0xffff, 4, 0x3ffff, 0, 0, 0, 0, 0, 0)


def sym_record(kind, body):
    rec = struct.pack('<H', kind) + body
    rec += b'\0' * ((-(len(rec) + 2)) % 4)
    return struct.pack('<H', len(rec)) + rec


def iter_syms(buf):
    p = 0
    while p + 4 <= len(buf):
        ln, kind = struct.unpack_from('<HH', buf, p)
        yield p, kind, buf[p + 4:p + 2 + ln]
        p += 2 + ln


def sym_name(kind, body):
    """name of a global symbol record (the kinds a global symbol stream holds)"""
    if kind in (0x1125, 0x1127, 0x1126, 0x1128, 0x110c, 0x110d, 0x1113, 0x1112):  # PROCREF, LPROCREF, DATAREF, ANNOTATIONREF, LDATA32, GDATA32, GTHREAD32, LTHREAD32
        p = 10
    elif kind == S_UDT:
        p = 4
    elif kind == 0x1107:  # S_CONSTANT: type, numeric value, name
        leaf = struct.unpack_from('<H', body, 4)[0]
        p = 6 + ({0x8000: 1, 0x8001: 2, 0x8002: 2, 0x8003: 4, 0x8004: 4, 0x8009: 8, 0x800a: 8}.get(leaf, 0) if leaf >= 0x8000 else 0)
    else:
        raise ValueError('global symbol of kind 0x%x not supported' % kind)
    return body[p:body.index(b'\0', p)]


def gsi_read(buf):
    """global symbol hash -> list of record offsets"""
    if not buf:
        return []
    sig, ver, hrsize, nb = struct.unpack_from('<IIII', buf, 0)
    if sig != 0xffffffff or ver != 0xeffe0000 + 19990810:
        raise ValueError('unknown global symbol hash format')
    return [struct.unpack_from('<I', buf, 16 + i * 8)[0] - 1 for i in range(hrsize // 8)]


def gsi_write(entries):
    """entries: (name bytes, record offset) -> GSI hash (4096 buckets, as written by MSVC and LLVM)"""
    nb = 4096
    buckets = [[] for _ in range(nb)]
    for name, off in entries:
        buckets[hash_v1(name) % nb].append((name, off))
    hr = []
    bitmap = bytearray((nb + 32) // 32 * 4)
    starts = []
    for i, bl in enumerate(buckets):
        if not bl:
            continue
        bitmap[i // 8] |= 1 << (i % 8)
        starts.append(len(hr) * 12)
        bl.sort(key=lambda e: (len(e[0]), e[0].lower()))
        for name, off in bl:
            hr.append(struct.pack('<II', off + 1, 1))
    hrb = b''.join(hr)
    body = bytes(bitmap) + b''.join(struct.pack('<I', s) for s in starts)
    return struct.pack('<IIII', 0xffffffff, 0xeffe0000 + 19990810, len(hrb), len(body)) + hrb + body


def add_types(obj_data, pdb_data, anon_name='<unnamed-tag>', stats=None, layout_of=None):
    machine, secs = coff_sections(obj_data)
    ptrsize = 8 if machine == 0x8664 else 4
    dies, cus = parse_dwarf(secs)
    conv = Converter(dies, cus, ptrsize, anon_name, layout_of)
    gvars = conv.run()
    bs, streams = msf_read(pdb_data)
    dbi = bytearray(streams[3])
    if struct.unpack_from('<i', dbi, 0)[0] != -1:
        raise ValueError('unknown DBI stream format')
    gsi_idx, sym_idx = struct.unpack_from('<H', dbi, 12)[0], struct.unpack_from('<H', dbi, 20)[0]
    symrec = streams[sym_idx] if sym_idx != 0xffff else b''
    # the addresses of the globals: from the public symbols (i386 names carry the leading underscore)
    pubs = {}
    for off, kind, body in iter_syms(symrec):
        if kind == S_PUB32:
            flags, o, seg = struct.unpack_from('<IIH', body, 0)
            name = body[10:body.index(b'\0', 10)]
            if not flags & 2:  # not a function
                pubs.setdefault(name, (o, seg))
    old_globals = gsi_read(streams[gsi_idx]) if gsi_idx != 0xffff and streams[gsi_idx] else []
    entries = []
    for off in old_globals:
        _ln, kind = struct.unpack_from('<HH', symrec, off)
        # keep what the linker wrote unless it is one of ours (the tool may run on its own output)
        if kind in (S_UDT, S_GDATA32):
            continue
        entries.append((sym_name(kind, symrec[off + 4:]), off))
    new = bytearray(symrec)
    nudt = ngdata = 0
    for name in sorted(conv.udts):
        ti = conv.udts[name]
        if ti == T_VOID:
            continue
        off = len(new)
        new += sym_record(S_UDT, struct.pack('<I', ti) + cstr(name))
        entries.append((name.encode('utf-8'), off))
        nudt += 1
    missing = []
    for name in sorted(gvars):
        bn = name.encode('utf-8')
        addr = pubs.get(bn) or (pubs.get(b'_' + bn) if ptrsize == 4 else None)
        if addr is None:
            missing.append(name)
            continue
        off = len(new)
        new += sym_record(S_GDATA32, struct.pack('<IIH', gvars[name], addr[0], addr[1]) + cstr(name))
        entries.append((bn, off))
        ngdata += 1
    streams = list(streams)
    if sym_idx == 0xffff:
        raise ValueError('the PDB has no symbol record stream')
    streams[sym_idx] = bytes(new)
    gsi = gsi_write(entries)
    if gsi_idx == 0xffff:
        streams.append(gsi)
        struct.pack_into('<H', dbi, 12, len(streams) - 1)
    else:
        streams[gsi_idx] = gsi
    # TPI and its hash stream (a new stream unless the linker's TPI already names one)
    old_tpi = streams[2]
    hidx = struct.unpack_from('<H', old_tpi, 20)[0] if old_tpi and len(old_tpi) >= 56 else 0xffff
    if hidx == 0xffff or hidx >= len(streams):
        streams.append(b'')
        hidx = len(streams) - 1
    tpi, hashes = tpi_stream(conv.tt, hidx)
    streams[2] = tpi
    streams[hidx] = hashes
    if not streams[4]:
        streams[4] = empty_tpi()
    streams[3] = bytes(dbi)
    streams[0] = b''
    # the block size of the input while the stream directory fits one block map block, else 4096
    try:
        out = msf_write(streams, bs)
    except ValueError:
        out = msf_write(streams, 4096)
    if stats is not None:
        stats.update(types=len(conv.tt.records), tpi_bytes=len(tpi), udts=nudt, globals=ngdata,
                     globals_without_public=len(missing), structures=sum(1 for k in conv.tt.kinds if k in (LF_STRUCTURE, LF_UNION)),
                     warnings=len(conv.warnings), pdb_in=len(pdb_data), pdb_out=len(out))
    return out, conv, missing


def check(pdb):
    """re-read: directory, TPI records walk to the end with consistent indices, the global hash points at records"""
    bs, streams = msf_read(pdb)
    tpi = streams[2]
    ver, hsz, tb, te, rb = struct.unpack_from('<IIIII', tpi, 0)
    assert ver == 20040203 and hsz == 56 and tb == 0x1000, 'TPI header'
    p, n = 56, 0
    while p < 56 + rb:
        ln = struct.unpack_from('<H', tpi, p)[0]
        assert ln >= 2 and (ln + 2) % 4 == 0, 'record length at %d' % p
        p += 2 + ln; n += 1
    assert p == 56 + rb and n == te - tb, 'TPI record count'
    dbi = streams[3]
    gsi_idx, sym_idx = struct.unpack_from('<H', dbi, 12)[0], struct.unpack_from('<H', dbi, 20)[0]
    sym = streams[sym_idx]
    for off in gsi_read(streams[gsi_idx]):
        assert 0 <= off < len(sym), 'global hash entry outside the record stream'
    return n


def main(argv):
    args, stats_file, anon, check_only, layout_of = [], None, '<unnamed-tag>', False, {}
    it = iter(argv)
    for a in it:
        if a == '--stats':
            stats_file = next(it)
        elif a == '--name-anon':
            anon = next(it)
        elif a == '--layout-of':
            name, eq, src = next(it).partition('=')
            if not eq or not name or not src:
                print(__doc__, file=sys.stderr)
                return 2
            layout_of[name] = src
        elif a == '--check':
            check_only = True
        elif a.startswith('-'):
            print(__doc__, file=sys.stderr)
            return 2
        else:
            args.append(a)
    if check_only and len(args) == 1:
        n = check(open(args[0], 'rb').read())
        print('pdbtypes: %s: %d type records, ok' % (args[0], n))
        return 0
    if len(args) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    obj, pin, pout = args
    st = {}
    out, conv, missing = add_types(open(obj, 'rb').read(), open(pin, 'rb').read(), anon, st, layout_of)
    check(out)
    with open(pout, 'wb') as f:
        f.write(out)
    for w in sorted(set(conv.warnings))[:20]:
        print('pdbtypes: warning: %s' % w, file=sys.stderr)
    msg = ' '.join('%s=%s' % (k, st[k]) for k in sorted(st))
    print('pdbtypes: %s: %s' % (pout, msg))
    if stats_file:
        with open(stats_file, 'w') as f:
            f.write(msg + '\n')
            if missing:
                f.write('globals without a public symbol: %s\n' % ' '.join(missing))
    return 0


if __name__ == '__main__':
    sys.setrecursionlimit(20000)
    sys.exit(main(sys.argv[1:]))
