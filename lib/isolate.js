// For hosts where you cannot set response headers (GitHub Pages and similar). Copy this file next to your page and load it first:
//   <script src="isolate.js"></script>
// The same file runs twice: in the page it installs itself as a service worker, and there it adds the two headers that shared memory
// needs to everything the page loads. The first visit reloads once. Files from other sites must allow it (CORS or CORP).
// The technique is well known, e.g. from coi-serviceworker by Guido Zuidhof; this is an independent implementation.
if (typeof document === 'undefined') {
  self.addEventListener('install', () => self.skipWaiting());
  self.addEventListener('activate', e => e.waitUntil(self.clients.claim()));
  self.addEventListener('fetch', e => {
    const q = e.request; if (q.cache === 'only-if-cached' && q.mode !== 'same-origin') return;
    e.respondWith(fetch(q).then(r => {
      if (!r.status) return r;                           // opaque answer from another site: cannot be changed
      const h = new Headers(r.headers); h.set('Cross-Origin-Opener-Policy', 'same-origin'); h.set('Cross-Origin-Embedder-Policy', 'require-corp'); if (new URL(q.url).origin === location.origin) h.set('Cross-Origin-Resource-Policy', 'same-origin');
      return new Response([204, 205, 304].includes(r.status) ? null : r.body, { status: r.status, statusText: r.statusText, headers: h });
    }));
  });
} else if (!window.crossOriginIsolated && window.isSecureContext && navigator.serviceWorker) {
  const key = 'paorender-isolate', tries = +(sessionStorage.getItem(key) || 0), again = () => { sessionStorage.setItem(key, tries + 1); location.reload(); };
  if (tries < 2) {                                       // never reload for ever
    window.isolating = true;                             // the page is about to reload: no need to start anything yet
    navigator.serviceWorker.register(document.currentScript.src).then(r => {
      if (r.active) return again(); const w = r.installing || r.waiting; w.addEventListener('statechange', () => w.state === 'activated' && again());
    }).catch(e => { window.isolating = false; console.warn('PaoRender: could not add the headers: ' + e.message); dispatchEvent(new Event('isolate-failed')); });
  }
} else if (window.crossOriginIsolated) sessionStorage.removeItem('paorender-isolate');
