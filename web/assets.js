// On-demand game data for the browser client (the engine side is client/cl_web.c).
//
// assets/manifest.json lists .pk3 bundles (built by web/bundles.py). When the engine precaches a
// map it calls Module.wfAssets.require() with every path the map's configstrings name; the
// bundles that provide them (and the "always" ones) are fetched, kept in the Cache API so a
// second visit loads from disk, and written into the engine's /basewf for it to mount.
(function () {
  const CACHE = 'warfork-assets-v1';
  const state = {
    manifest: null,
    mounted: new Set(),    // bundle names written to the filesystem
    inflight: new Map(),   // name -> {loaded, total}
    failed: new Set(),
    newlyMounted: false,   // tell the engine to rescan its paks
  };

  const manifestReady = fetch('assets/manifest.json', { cache: 'no-cache' })
    .then((r) => (r.ok ? r.json() : { bundles: {} }))
    .catch(() => ({ bundles: {} }))
    .then((m) => { state.manifest = m; });

  function needed(paths) {
    const list = paths.split('\n').filter(Boolean).map((p) => p.toLowerCase().replace(/^\$/, ''));
    return Object.entries(state.manifest.bundles)
      .filter(([, b]) => b.always || b.provides.some((pre) => list.some((p) => p.startsWith(pre))))
      .map(([name]) => name);
  }

  async function readWithProgress(response, progress) {
    const total = +response.headers.get('content-length') || progress.total;
    const reader = response.body.getReader();
    const out = new Uint8Array(total);
    let loaded = 0;
    for (;;) {
      const { done, value } = await reader.read();
      if (done) break;
      if (loaded + value.length > out.length) throw new Error('more data than expected');
      out.set(value, loaded);
      loaded += value.length;
      progress.loaded = loaded;
      report();
    }
    return loaded === out.length ? out : out.slice(0, loaded);
  }

  async function fetchBundle(name) {
    const b = state.manifest.bundles[name];
    const progress = { loaded: 0, total: b.size };
    state.inflight.set(name, progress);
    report();
    try {
      let data;
      // bundle URLs carry a content hash, so a cached copy never goes stale
      const cache = window.caches ? await caches.open(CACHE).catch(() => null) : null;
      const hit = cache && (await cache.match(b.url));
      if (hit) {
        data = new Uint8Array(await hit.arrayBuffer());
      } else {
        const res = await fetch(b.url);
        if (!res.ok) throw new Error('HTTP ' + res.status);
        data = await readWithProgress(res, progress);
        if (cache) cache.put(b.url, new Response(data, { headers: { 'content-type': 'application/octet-stream' } })).catch(() => {});
      }
      Module.FS.writeFile('/basewf/' + b.file, data);
      state.mounted.add(name);
      state.newlyMounted = true;
    } catch (e) {
      console.error('asset bundle ' + name + ' failed:', e);
      Module.printErr && Module.printErr('Download of ' + b.url + ' failed: ' + e.message);
      state.failed.add(name);
    } finally {
      // finished bundles stay in the progress total until the whole batch is done
      progress.done = true;
      progress.loaded = progress.total;
      if ([...state.inflight.values()].every((p) => p.done)) state.inflight.clear();
      report();
    }
  }

  // Called by the engine every frame while a precache waits.
  // 0: still downloading, 1: ready, 2: ready and new paks written, -1: ready but something failed
  function require(paths) {
    if (!state.manifest) return 0;
    const names = needed(paths);
    let pending = false;
    for (const name of names) {
      if (state.mounted.has(name) || state.failed.has(name)) continue;
      if (!state.inflight.has(name) || state.inflight.get(name).done) fetchBundle(name);
      pending = true;
    }
    if (pending) return 0;
    if (state.newlyMounted) { state.newlyMounted = false; return 2; }
    return names.some((n) => state.failed.has(n)) ? -1 : 1;
  }

  // progress for the page: onprogress({loaded, total, names}) while downloading, null when idle
  function report() {
    if (!api.onprogress) return;
    if (!state.inflight.size) return api.onprogress(null);
    let loaded = 0, total = 0;
    for (const p of state.inflight.values()) { loaded += p.loaded; total += p.total; }
    api.onprogress({ loaded, total, names: [...state.inflight.keys()] });
  }

  const api = { require, ready: manifestReady, onprogress: null, state };
  window.Module = window.Module || {};
  Module.wfAssets = api;
})();
