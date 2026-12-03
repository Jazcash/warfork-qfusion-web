#!/usr/bin/env python3
"""Work out which loose asset files a map needs, so the browser build can ship only those.

Reads the map's BSP (from its .pk3) for shader names and entity models, resolves shaders
through all .shader scripts to the image files they reference, and prints the relative
paths (one per line) of every matching file found under the given asset roots.

Usage: mapdeps.py [--bsp maps/<name>.bsp] <map.pk3> <asset_root> [<asset_root> ...]
"""
import os
import re
import struct
import sys
import zipfile

IMAGE_EXTS = ('.tga', '.jpg', '.jpeg', '.png', '.webp', '.ktx', '.dds')


def read_bsp(pk3, bsp=None):
    z = zipfile.ZipFile(pk3)
    names = z.namelist()
    if bsp:
        name = next(n for n in names if n.lower() == bsp.lower())
    else:
        name = next(n for n in names if n.lower().startswith('maps/') and n.lower().endswith('.bsp'))
    return z.read(name)


def bsp_lumps(data):
    ident = data[:4]
    if ident not in (b'IBSP', b'FBSP', b'RBSP'):
        raise SystemExit(f'unknown BSP format {ident!r}')
    # header: ident, version, then (offset, length) pairs
    lumps = []
    for i in range(17):
        off, length = struct.unpack_from('<ii', data, 8 + i * 8)
        lumps.append(data[off:off + length])
    return ident, lumps


def bsp_shaders(ident, lumps):
    raw = lumps[1]
    size = 64 + 8  # name[64], surfaceFlags, contents
    out = set()
    for i in range(0, len(raw) - size + 1, size):
        name = raw[i:i + 64].split(b'\0', 1)[0].decode('latin-1').strip()
        if name:
            out.add(name.replace('\\', '/').lower())
    return out


def bsp_entity_models(lumps):
    text = lumps[0].decode('latin-1', 'replace')
    models = set()
    for m in re.finditer(r'"(model|model2|noise|music)"\s+"([^"]+)"', text):
        v = m.group(2)
        if not v.startswith('*'):
            models.add(v.replace('\\', '/').lower())
    return models


def parse_shader_scripts(roots, pk3):
    """name -> list of referenced image paths (without extension)."""
    texts = []
    for root in roots:
        for dirpath, _, files in os.walk(root):
            for f in files:
                if f.endswith('.shader'):
                    texts.append(open(os.path.join(dirpath, f), encoding='latin-1').read())
    z = zipfile.ZipFile(pk3)
    for n in z.namelist():
        if n.endswith('.shader'):
            texts.append(z.read(n).decode('latin-1'))

    shaders = {}
    for text in texts:
        text = re.sub(r'//[^\n]*', '', text)
        pos, depth, name, body = 0, 0, None, []
        for tok in re.finditer(r'\{|\}|[^\s{}]+', text):
            t = tok.group(0)
            if t == '{':
                depth += 1
            elif t == '}':
                depth -= 1
                if depth == 0 and name:
                    shaders.setdefault(name, []).extend(body)
                    name, body = None, []
            elif depth == 0:
                name, body = t.lower(), []
            else:
                body.append(t)
    refs = {}
    for name, toks in shaders.items():
        imgs = []
        for i, t in enumerate(toks):
            tl = t.lower()
            if tl in ('map', 'clampmap', 'normalmap', 'glossmap', 'decalmap', 'skyparms', 'animmap', 'animclampmap', 'cubemap', 'surroundmap', 'qer_editorimage', 'lightmap', 'material'):
                for nxt in toks[i + 1:i + 9]:
                    nl = nxt.lower()
                    if nl.startswith('$') or nl in ('-',) or re.fullmatch(r'[\d.]+', nl):
                        continue
                    if '/' in nl:
                        imgs.append(os.path.splitext(nl)[0])
                    if tl not in ('animmap', 'animclampmap', 'material'):
                        break
        refs[name] = imgs
    return refs


def index_files(roots):
    """stem (lowercase, no ext) -> list of (root, relpath)."""
    idx = {}
    for root in roots:
        for dirpath, _, files in os.walk(root):
            for f in files:
                rel = os.path.relpath(os.path.join(dirpath, f), root).replace(os.sep, '/')
                idx.setdefault(os.path.splitext(rel.lower())[0], []).append(rel)
                idx.setdefault(rel.lower(), []).append(rel)
    return idx


def main():
    args = sys.argv[1:]
    bsp = None
    if args[:1] == ['--bsp']:      # which map, for a pk3 that holds several
        bsp, args = args[1], args[2:]
    pk3, roots = args[0], args[1:]
    ident, lumps = bsp_lumps(read_bsp(pk3, bsp))
    wanted = bsp_shaders(ident, lumps)
    models = bsp_entity_models(lumps)
    refs = parse_shader_scripts(roots, pk3)
    idx = index_files(roots)

    stems = set()
    # images the map can't render without (unlike the optional _norm/_gloss/... layers and sky
    # face guesses): a shader's own images, or the shader name itself if no script defines it
    required = set()
    for s in wanted:
        stems.add(s)
        required.update(refs[s] if s in refs else [s])
        for img in refs.get(s, []):
            stems.add(img)
            # skies: env/foo -> env/foo_rt etc.
            for suf in ('_rt', '_lf', '_ft', '_bk', '_up', '_dn', '_px', '_nx', '_py', '_ny', '_pz', '_nz'):
                stems.add(img + suf)
        for suf in ('_norm', '_gloss', '_decal', '_add'):
            stems.add(s + suf)
    out = set()
    for st in stems:
        for rel in idx.get(st, []):
            if rel.lower().endswith(IMAGE_EXTS):
                out.add(rel)
    for m in models:
        base = os.path.splitext(m)[0]
        for rel in idx.get(m, []) + idx.get(base, []):
            out.add(rel)
        # model skins/textures live next to the model
        d = os.path.dirname(m)
        for key, rels in idx.items():
            if key.startswith(d + '/'):
                out.update(rels)
    for rel in sorted(out):
        print(rel)
    # required images found nowhere in the roots or the map's own pk3, prefixed with '?':
    # maps sometimes use textures that only ship in another map's pk3
    in_map = {os.path.splitext(n.lower())[0] for n in zipfile.ZipFile(pk3).namelist()}
    missing = sorted(st for st in required
                     if st not in in_map and not any(r.lower().endswith(IMAGE_EXTS) for r in idx.get(st, [])))
    for st in missing:
        print('?' + st)
    print(f'# {len(wanted)} shaders, {len(models)} entity models, {len(out)} files, '
          f'{len(missing)} required images missing', file=sys.stderr)


if __name__ == '__main__':
    main()
