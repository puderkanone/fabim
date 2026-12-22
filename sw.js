// Offline-Speicher für die Fußball-Seite.
// Seite und Daten (OpenLigaDB, ESPN, Wappen) kommen zuerst frisch aus dem Netz. Der gespeicherte Stand
// springt ein, wenn die Verbindung fehlt, zu lange braucht oder der Datendienst einen Fehler meldet (z. B. 429).
// Abgeschlossene Spielzeiten ändern sich nicht und werden nur einmal geladen.
const PAGE = 'fussball-seite-v2', DATA = 'fussball-daten-v2', ARCHIVE = 'fussball-archiv-v1', PICS = 'fussball-bilder-v1';
const PATIENCE = 6000;    // so lange auf das Netz warten, wenn es einen gespeicherten Stand gibt
const MAX = { [DATA]:300, [PICS]:300 };   // so viele Einträge behalten, die ältesten fallen heraus

self.addEventListener('install', e => {
  e.waitUntil(caches.open(PAGE).then(c => c.addAll(['./', './manifest.webmanifest', './icon-192.png'])));
  self.skipWaiting();
});
self.addEventListener('activate', e => {
  e.waitUntil(caches.keys().then(keys => Promise.all(keys.filter(k => ![PAGE, DATA, ARCHIVE, PICS].includes(k)).map(k => caches.delete(k)))));
  self.clients.claim();
});

const DATA_HOSTS = /(^|\.)(openligadb\.de|espn\.com|espncdn\.com|wikimedia\.org|googleapis\.com|gstatic\.com|imgur\.com|dfb\.de)$/;
// Tabelle oder Spielplan einer Saison, die schon vorbei ist? (Eine Saison beginnt im Juli.)
function isArchive(url, now = new Date()) {
  const hit = url.hostname === 'api.openligadb.de' && /^\/(getmatchdata|getbltable)\/(bl1|bl2|dfb)\/(\d{4})$/.exec(url.pathname);
  return !!hit && Number(hit[3]) < (now.getMonth() >= 6 ? now.getFullYear() : now.getFullYear() - 1);
}
// Mit Uhrzeit ablegen, damit die Seite ehrlich anzeigen kann, von wann der Stand ist.
async function stamped(res) {
  if (res.type === 'opaque') return res;
  const headers = new Headers({ 'content-type':res.headers.get('content-type') ?? '', 'x-gespeichert':String(Date.now()) });
  return new Response(await res.blob(), { status:res.status, headers });
}
let puts = 0;
async function save(name, key, res, stamp) {
  try {
    const cache = await caches.open(name);
    await cache.put(key, stamp ? await stamped(res) : res);
    if (!MAX[name] || ++puts % 25) return;
    const keys = await cache.keys();
    await Promise.all(keys.slice(0, Math.max(0, keys.length - MAX[name])).map(k => cache.delete(k)));
  } catch {}   // Speicher voll oder gesperrt: dann eben ohne
}
const broken = res => !res || res.status === 429 || res.status >= 500;
async function fresh(event, name, key, request) {
  const net = fetch(request).then(res => {
    if (res.ok || res.type === 'opaque') event.waitUntil(save(name, key, res.clone(), name === DATA));
    return res;
  });
  event.waitUntil(net.catch(() => {}));
  const old = await caches.match(key).catch(() => null);
  if (!old) return net;
  const res = await Promise.race([net.catch(() => null), new Promise(r => setTimeout(r, PATIENCE, null))]);
  return broken(res) ? old : res;
}
async function once(event, request) {
  const hit = await caches.open(ARCHIVE).then(c => c.match(request)).catch(() => null);
  if (hit) return hit;
  const res = await fetch(request);
  if (res.ok) event.waitUntil(save(ARCHIVE, request, res.clone(), false));
  return res;
}
// Wappen und Fotos: einmal laden, dann aus dem Speicher. Mit CORS ist sichtbar, ob wirklich ein Bild kam;
// Server, die das nicht können, werden wie bisher ohne gefragt.
const noCors = new Set();
async function picture(event, request, url) {
  const hit = await caches.open(PICS).then(c => c.match(url.href)).catch(() => null);
  if (hit) return hit;
  if (!noCors.has(url.hostname)) {
    try {
      const res = await fetch(new Request(url.href, { mode:'cors', credentials:'omit' }));
      if (res.ok) event.waitUntil(save(PICS, url.href, res.clone(), false));
      return res;
    } catch { if (navigator.onLine !== false) noCors.add(url.hostname); }
  }
  return fresh(event, PICS, url.href, request);
}
self.addEventListener('fetch', e => {
  const { request } = e;
  if (request.method !== 'GET') return;
  const url = new URL(request.url);
  if (url.origin === location.origin) {
    // Firmware und die Suche nach einer neuen Version gehen immer direkt ins Netz.
    if (url.pathname.includes('/esp32/firmware/') || request.cache === 'no-store') return;
    // Seiten beim Server prüfen statt auf den 10-Minuten-Zwischenspeicher zu warten; Zusätze wie ?app=konf nicht extra ablegen.
    const page = request.mode === 'navigate' || /(\/|\.html)$/.test(url.pathname);
    const answer = fresh(e, PAGE, url.origin + url.pathname, page ? new Request(request, { cache:'no-cache' }) : request);
    e.respondWith(request.mode === 'navigate' ? answer.catch(async err => { const home = await caches.match('./'); if (home) return home; throw err; }) : answer);
  } else if (isArchive(url)) e.respondWith(once(e, request));
  else if (!DATA_HOSTS.test(url.hostname)) return;
  else if (request.destination === 'image') e.respondWith(picture(e, request, url));
  else e.respondWith(fresh(e, DATA, request, request));
});
