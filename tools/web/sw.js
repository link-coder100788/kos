// A service worker that makes the page "cross-origin isolated", which
// SharedArrayBuffer (and so QEMU's threads) needs, on hosts that can't
// send the headers themselves (GitHub Pages, for one): it adds them to
// every response this site serves. kos-web.js registers it and reloads
// once. With serve.py, which sends the headers itself, it isn't used.

self.addEventListener('install', () => self.skipWaiting());
self.addEventListener('activate', (event) => event.waitUntil(self.clients.claim()));

self.addEventListener('fetch', (event) => {
  const request = event.request;
  if (request.cache === 'only-if-cached' && request.mode !== 'same-origin') return;
  event.respondWith(fetch(request).then((response) => {
    if (response.status === 0) return response;
    const headers = new Headers(response.headers);
    headers.set('Cross-Origin-Embedder-Policy', 'require-corp');
    headers.set('Cross-Origin-Opener-Policy', 'same-origin');
    return new Response(response.body, {
      status: response.status,
      statusText: response.statusText,
      headers,
    });
  }));
});
