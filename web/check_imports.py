#!/usr/bin/env python3
"""List functions/globals a side module imports from "env"/"GOT.*" that the main module does not export.

Usage: check_imports.py main.wasm side1.so [side2.so ...]
"""
import sys


def leb(data, pos):
    result = shift = 0
    while True:
        b = data[pos]
        pos += 1
        result |= (b & 0x7F) << shift
        shift += 7
        if not b & 0x80:
            return result, pos


def name(data, pos):
    n, pos = leb(data, pos)
    return data[pos:pos + n].decode('utf-8', 'replace'), pos + n


def sections(data):
    pos = 8
    while pos < len(data):
        sid = data[pos]
        size, pos = leb(data, pos + 1)
        yield sid, data[pos:pos + size]
        pos += size


def imports(data):
    out = []
    for sid, body in sections(data):
        if sid != 2:
            continue
        count, p = leb(body, 0)
        for _ in range(count):
            mod, p = name(body, p)
            field, p = name(body, p)
            kind = body[p]
            p += 1
            if kind == 0:  # func
                _, p = leb(body, p)
            elif kind == 1:  # table
                p += 1
                flags, p = leb(body, p)
                _, p = leb(body, p)
                if flags & 1:
                    _, p = leb(body, p)
            elif kind == 2:  # memory
                flags, p = leb(body, p)
                _, p = leb(body, p)
                if flags & 1:
                    _, p = leb(body, p)
            elif kind == 3:  # global
                p += 2
            elif kind == 4:  # tag
                p += 1
                _, p = leb(body, p)
            out.append((mod, field, kind))
    return out


def exports(data):
    out = set()
    for sid, body in sections(data):
        if sid != 7:
            continue
        count, p = leb(body, 0)
        for _ in range(count):
            n, p = name(body, p)
            p += 1
            _, p = leb(body, p)
            out.add(n)
    return out


main = open(sys.argv[1], 'rb').read()
main_exports = exports(main)
provided_by_sides = set()
sides = {}
for path in sys.argv[2:]:
    d = open(path, 'rb').read()
    sides[path] = d
    provided_by_sides |= exports(d)

ignore = {'memory', '__indirect_function_table', '__stack_pointer', '__memory_base', '__table_base'}
for path, d in sides.items():
    missing = sorted({f for m, f, k in imports(d)
                      if m in ('env', 'GOT.func', 'GOT.mem') and f not in ignore
                      and f not in main_exports and f not in provided_by_sides})
    print(f'{path}: {len(missing)} unresolved')
    for f in missing:
        print('   ', f)
