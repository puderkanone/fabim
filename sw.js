// Offline-Speicher für die Fußball-Seite.
// Die Seite selbst und alle Daten (OpenLigaDB, ESPN, Wappen) kommen immer zuerst frisch aus dem Netz.
// Nur ohne Verbindung wird der zuletzt geladene Stand gezeigt.
const PAGE = 'fussball-seite-v1', DATA = 'fussball-daten-v1';

self.addEventListener('install', e => {
  e.waitUntil(caches.open(PAGE).then(c => c.addAll(['./', './manifest.webmanifest', './icon-192.png'])));
  self.skipWaiting();
});
self.addEventListener('activate', e => {
  e.waitUntil(caches.keys().then(keys => Promise.all(keys.filter(k => k !== PAGE && k !== DATA).map(k => caches.delete(k)))));
  self.clients.claim();
});

const DATA_HOSTS = /(^|\.)(openligadb\.de|espn\.com|espncdn\.com|wikimedia\.org|googleapis\.com|gstatic\.com)$/;
function fresh(request, cacheName, revalidate = false) {
  // Eigene Seite: beim Server nachfragen, ob es Neues gibt (kein Warten auf den 10-Minuten-Zwischenspeicher).
  return fetch(revalidate ? new Request(request, { cache:'no-cache' }) : request).then(res => {
    if (res.ok || res.type === 'opaque') { const copy = res.clone(); caches.open(cacheName).then(c => c.put(request, copy)); }
    return res;
  }).catch(() => caches.match(request).then(hit => hit || (request.mode === 'navigate' ? caches.match('./') : Response.error())));
}
self.addEventListener('fetch', e => {
  const { request } = e;
  if (request.method !== 'GET') return;
  const url = new URL(request.url);
  if (url.pathname.includes('/esp32/firmware/')) return;   // Firmware-Dateien nicht im Offline-Speicher ablegen
  if (url.origin === location.origin) e.respondWith(fresh(request, PAGE, request.mode === 'navigate' || url.pathname.endsWith('/') || url.pathname.endsWith('.html')));
  else if (DATA_HOSTS.test(url.hostname)) e.respondWith(fresh(request, DATA));
});
