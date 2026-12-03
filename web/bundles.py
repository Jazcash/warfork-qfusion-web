#!/usr/bin/env python3
"""Build the asset bundles the browser client downloads on demand, and their manifest.

A bundle is a .pk3 the engine mounts as-is. The client asks for bundles when it precaches a
map (client/cl_web.c -> web/assets.js), matching the paths the server lists (world model,
models, sounds, ...) against each bundle's "provides" prefixes; bundles marked "always" are
needed by every map.

  gameplay          player/weapon/item models, effects, cubemaps, sounds    always
  pk3_<pak>         a map's own .pk3, unchanged (so its checksum still matches a server's);
                    a pak holding several maps is one bundle                  maps/<each>.bsp
  map_<name>_tex    textures the map uses from the shared texture set        maps/<name>.bsp
  pk3_<pak>         paks given with --always (e.g. a server's own UI paks)  always

Files are written as assets/<name>.<hash>.pk3 so they can be cached forever; the manifest
(assets/manifest.json) maps names to those URLs and to the filename to mount under /basewf.

Usage: bundles.py <www_dir> [options] <map> [<map> ...]
  maps are looked up in the .pk3 files of --pk3-dir (default: assets/); "all" means every map there
  --pk3-dir DIR      a server's basewf: its map paks, and the source for textures maps borrow
  --always NAME      a pak in --pk3-dir to load with every map (repeatable, globs allowed)
  --keep-gameplay    reuse the gameplay bundle already in the manifest instead of rebuilding it

The stock game data is read from assets/data0_21, assets/data0_21pure (and the sounds from
assets/data0_000_21*), next to this script's folder.
"""
import argparse
import fnmatch
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # holds web/ and assets/
A = os.path.join(ROOT, 'assets')
SOUND_CACHE = os.path.join(ROOT, 'build-web', 'sound-cache')
STAGING = os.path.join(ROOT, 'build-web', 'bundles')

# already-compressed formats are stored, everything else deflated
STORED = ('.ogg', '.jpg', '.jpeg', '.png', '.webp', '.ktx', '.dds', '.pk3')


def collect(root, rel_dirs):
    """(arcname, path) for every file under root/<rel_dir>."""
    out = []
    for rel in rel_dirs:
        base = os.path.join(root, rel)
        if os.path.isfile(base):
            out.append((rel, base))
            continue
        for dirpath, _, files in os.walk(base):
            for f in files:
                p = os.path.join(dirpath, f)
                out.append((os.path.relpath(p, root).replace(os.sep, '/'), p))
    return out


def drop_ktx_twins(entries):
    """The renderer tries <name>.ktx before .png/.tga/.jpg. KTX files are ETC-compressed for
    mobile GPUs, which desktop WebGL cannot use, so they get decoded in software; where an
    ordinary image of the same name exists, leave the .ktx out and let that load instead."""
    stems = {os.path.splitext(arc.lower())[0] for arc, _ in entries
             if arc.lower().endswith(('.png', '.tga', '.jpg', '.jpeg'))}
    return [(arc, src) for arc, src in entries
            if not (arc.lower().endswith('.ktx') and os.path.splitext(arc.lower())[0] in stems)]


IMAGE_EXTS = ('.tga', '.jpg', '.jpeg', '.png', '.webp')
_extra = None
_base_images = None


def shader_blocks(text):
    """lowercase shader name -> its full definition text, for one .shader script."""
    out = {}
    clean = re.sub(r'//[^\n]*', '', text)
    pos = 0
    for mt in re.finditer(r'([^\s{}]+)\s*\{', clean):
        if mt.start() < pos:
            continue
        depth, i = 0, mt.end() - 1
        while i < len(clean):
            if clean[i] == '{':
                depth += 1
            elif clean[i] == '}':
                depth -= 1
                if depth == 0:
                    break
            i += 1
        out.setdefault(mt.group(1).lower(), clean[mt.start():i + 1])
        pos = i + 1
    return out


def extra_index():
    """(images, shaders) over the .pk3 files in the folders listed in $WF_EXTRA_PK3_DIRS
    (':'-separated): image stem (lowercase, no ext) -> (pk3, member), and shader name ->
    (pk3, definition text). The first pk3 by name wins."""
    global _extra
    if _extra is None:
        images, shaders = {}, {}
        for d in filter(None, os.environ.get('WF_EXTRA_PK3_DIRS', '').split(':')):
            if not os.path.isdir(d):
                continue
            for f in sorted(os.listdir(d)):
                # the stock data is searched separately (base_images)
                if not f.lower().endswith('.pk3') or f.lower().startswith('data'):
                    continue
                p = os.path.join(d, f)
                try:
                    z = zipfile.ZipFile(p)
                    names = z.namelist()
                    for n in names:
                        nl = n.lower()
                        if nl.endswith(IMAGE_EXTS):
                            images.setdefault(os.path.splitext(nl)[0], (p, n))
                        elif nl.startswith('scripts/') and nl.endswith('.shader'):
                            for name, body in shader_blocks(z.read(n).decode('latin-1')).items():
                                shaders.setdefault(name, (p, body))
                except (zipfile.BadZipFile, OSError):
                    continue
        _extra = (images, shaders)
    return _extra


def base_images():
    """image stem -> path, over the stock game data."""
    global _base_images
    if _base_images is None:
        _base_images = {}
        for root in (os.path.join(A, 'data0_21'), os.path.join(A, 'data0_21pure')):
            for dirpath, _, files in os.walk(root):
                for f in files:
                    if f.lower().endswith(IMAGE_EXTS):
                        rel = os.path.relpath(os.path.join(dirpath, f), root).replace(os.sep, '/')
                        _base_images.setdefault(os.path.splitext(rel.lower())[0], (rel, os.path.join(root, rel)))
    return _base_images


def borrow_missing(m, missing):
    """Some maps use textures, or shaders, that only ship in another map's pk3, so they only
    look right for players who happen to have that other map too. Take them from the extra pk3
    folders: images as they are, shader definitions collected into one extra script (the
    renderer rescans scripts when a map loads) plus the images those use."""
    if not missing:
        return []
    images, shaders = extra_index()
    out_dir = os.path.join(STAGING, f'borrowed_{m}')
    shutil.rmtree(out_dir, ignore_errors=True)
    entries, script = [], []

    def take_image(st):
        hit = images.get(st)
        if not hit:
            return False
        p, n = hit
        dest = os.path.join(out_dir, n)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with zipfile.ZipFile(p) as z, open(dest, 'wb') as f:
            f.write(z.read(n))
        entries.append((n, dest))
        print(f'  {m}: {n} from {os.path.basename(p)}', file=sys.stderr)
        return True

    for st in missing:
        if take_image(st):
            continue
        if st in shaders:
            p, body = shaders[st]
            script.append(body)
            print(f'  {m}: shader {st} from {os.path.basename(p)}', file=sys.stderr)
            for tok in re.findall(r'[^\s{}]+/[^\s{}]+', body):
                img = os.path.splitext(tok.lower())[0]
                if img in base_images():
                    entries.append(base_images()[img])
                else:
                    take_image(img)
            continue
        print(f'  {m}: nothing for {st}', file=sys.stderr)

    if script:
        dest = os.path.join(out_dir, 'scripts', f'zz_web_{m}_borrowed.shader')
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with open(dest, 'w', encoding='latin-1') as f:
            f.write('// shaders this map uses that only other maps\' pk3s define\n\n' + '\n\n'.join(script) + '\n')
        entries.append((f'scripts/zz_web_{m}_borrowed.shader', dest))
    return entries


def write_pk3(path, entries):
    entries = drop_ktx_twins(entries)
    seen = set()
    with zipfile.ZipFile(path, 'w') as z:
        for arc, src in sorted(entries):
            if arc.lower() in seen:
                continue
            seen.add(arc.lower())
            method = zipfile.ZIP_STORED if arc.lower().endswith(STORED) else zipfile.ZIP_DEFLATED
            # fixed timestamps keep the archive (and so its hash and URL) stable across builds
            info = zipfile.ZipInfo(arc, date_time=(2020, 1, 1, 0, 0, 0))
            info.compress_type = method
            info.external_attr = 0o644 << 16
            with open(src, 'rb') as f:
                z.writestr(info, f.read(), compresslevel=9 if method == zipfile.ZIP_DEFLATED else None)


def publish(src, out_dir, name, mount_as, provides, always=False):
    h = hashlib.sha1()
    with open(src, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    digest = h.hexdigest()[:12]
    fname = f'{name}.{digest}.pk3'
    dst = os.path.join(out_dir, fname)
    if not os.path.exists(dst):
        shutil.copyfile(src, dst)
    entry = {'url': 'assets/' + fname, 'file': mount_as, 'size': os.path.getsize(src), 'provides': provides}
    if always:
        entry['always'] = True
    return name, entry


def map_paks(pk3_dir):
    """map name -> (pk3 path, bsp member), over the non-stock .pk3 files in pk3_dir."""
    out = {}
    for f in sorted(os.listdir(pk3_dir)):
        if not f.lower().endswith('.pk3') or f.lower().startswith('data'):
            continue
        p = os.path.join(pk3_dir, f)
        try:
            names = zipfile.ZipFile(p).namelist()
        except (zipfile.BadZipFile, OSError):
            continue
        for n in names:
            nl = n.lower()
            if nl.startswith('maps/') and nl.endswith('.bsp') and nl.count('/') == 1:
                out.setdefault(nl[5:-4], (p, n))
    return out


def bundle_name(pak):
    """a URL-safe bundle name for a pak (file names like '#q3dm6.pk3' happen)."""
    return 'pk3_' + re.sub(r'[^A-Za-z0-9_.-]', '_', os.path.splitext(os.path.basename(pak))[0])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('www')
    ap.add_argument('maps', nargs='*')
    ap.add_argument('--pk3-dir', default=A)
    ap.add_argument('--always', action='append', default=[])
    ap.add_argument('--keep-gameplay', action='store_true')
    args = ap.parse_args()
    www = args.www
    out_dir = os.path.join(www, 'assets')
    os.makedirs(out_dir, exist_ok=True)
    os.makedirs(STAGING, exist_ok=True)
    bundles = {}
    pure = os.path.join(A, 'data0_21pure')

    # a server's other paks are where its maps borrow textures from
    if os.path.abspath(args.pk3_dir) != os.path.abspath(A):
        os.environ['WF_EXTRA_PK3_DIRS'] = ':'.join(
            filter(None, [args.pk3_dir, os.environ.get('WF_EXTRA_PK3_DIRS', '')]))

    if args.keep_gameplay:
        with open(os.path.join(out_dir, 'manifest.json')) as f:
            bundles['gameplay'] = json.load(f)['bundles']['gameplay']
    else:
        # gameplay: everything a match needs whatever the map
        entries = collect(pure, ['models/' + d for d in
                                 ('players', 'weapons', 'items', 'powerups', 'effects', 'weapon_hits', 'objects')])
        entries += [e for e in collect(pure, ['env']) if os.path.basename(e[0]).startswith(('cell', 'chrome'))
                    or '/chrome/' in e[0]]
        subprocess.run(['bash', os.path.join(ROOT, 'web', 'transcode-sounds.sh'),
                        'data0_000_21pure/sounds', 'data0_000_21/sounds'], cwd=A, check=True, stdout=subprocess.DEVNULL)
        entries += collect(SOUND_CACHE, ['sounds'])
        pk3 = os.path.join(STAGING, 'gameplay.pk3')
        write_pk3(pk3, entries)
        n, e = publish(pk3, out_dir, 'gameplay', 'zz_web_gameplay.pk3', [], always=True)
        bundles[n] = e

    for pattern in args.always:
        for f in sorted(fnmatch.filter(os.listdir(args.pk3_dir), pattern)):
            n, e = publish(os.path.join(args.pk3_dir, f), out_dir, bundle_name(f), f, [], always=True)
            bundles[n] = e

    paks = map_paks(args.pk3_dir)
    maps = sorted(paks) if args.maps == ['all'] else [m.lower() for m in args.maps]
    for m in maps:
        if m not in paks:
            raise SystemExit(f'no pk3 in {args.pk3_dir} has maps/{m}.bsp')
        src, member = paks[m]
        bsp = member.lower()   # the client matches lowercased paths
        name = bundle_name(src)
        if name in bundles:
            bundles[name]['provides'].append(bsp)
        else:
            n, e = publish(src, out_dir, name, os.path.basename(src), [bsp])
            bundles[n] = e

        deps = subprocess.run([sys.executable, os.path.join(ROOT, 'web', 'mapdeps.py'), '--bsp', member, src,
                               os.path.join(A, 'data0_21'), pure], capture_output=True, text=True)
        if deps.returncode:
            print(f'  {m}: skipped, {deps.stderr.strip().splitlines()[-1] if deps.stderr.strip() else "mapdeps failed"}',
                  file=sys.stderr)
            continue
        entries = []
        missing = []
        for rel in deps.stdout.splitlines():
            if rel.startswith('?'):
                missing.append(rel[1:])
                continue
            for root in (os.path.join(A, 'data0_21'), pure):
                if os.path.isfile(os.path.join(root, rel)):
                    entries.append((rel, os.path.join(root, rel)))
                    break
        entries += borrow_missing(m, missing)
        pk3 = os.path.join(STAGING, f'map_{m}_tex.pk3')
        write_pk3(pk3, entries)
        n, e = publish(pk3, out_dir, f'map_{m}_tex', f'zz_web_map_{m}_tex.pk3', [bsp])
        bundles[n] = e

    with open(os.path.join(out_dir, 'manifest.json'), 'w') as f:
        json.dump({'bundles': bundles}, f, indent=1)

    # drop bundle files no longer in the manifest
    keep = {os.path.basename(b['url']) for b in bundles.values()} | {'manifest.json'}
    for f in os.listdir(out_dir):
        if f not in keep:
            os.remove(os.path.join(out_dir, f))

    for name, b in bundles.items():
        print(f"{b['size'] / 1e6:8.1f} MB  {name}")


if __name__ == '__main__':
    main()
