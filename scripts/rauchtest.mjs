// Rauchtest vor dem Hochladen: lädt die Seite in Edge oder Chrome ohne Fenster,
// klickt durch alle Wettbewerbe und die wichtigsten Fenster und meldet Fehler aus der Konsole.
// Die Champions League kommt nur von ESPN, und ESPN antwortet Browsern ohne Fenster nicht. Deshalb bekommt die
// Seite im Test gespeicherte Beispieldaten aus scripts/rauchtest-daten/ (ohne Netz, immer gleich).
// Aufruf: node scripts/rauchtest.mjs [Ordner mit index.html]   (Standard: dieser Projektordner)
//         node scripts/rauchtest.mjs --aufnehmen               Beispieldaten neu holen (einmal pro Saison reicht)
// Ergebnis: Exit-Code 0 = alles gut, 1 = Fehler gefunden.
import { createServer } from 'node:http';
import { readFile, writeFile, mkdir, mkdtemp, rm } from 'node:fs/promises';
import { existsSync } from 'node:fs';
import { spawn } from 'node:child_process';
import { join, extname, resolve, dirname } from 'node:path';
import { tmpdir } from 'node:os';
import { fileURLToPath } from 'node:url';

const args = process.argv.slice(2), record = args.includes('--aufnehmen');
const here = dirname(fileURLToPath(import.meta.url)), FIX = join(here, 'rauchtest-daten');
const root = resolve(args.find(a => !a.startsWith('--')) ?? join(here, '..'));
const fixName = u => u.replace(/^https:\/\/site\.(web\.)?api\.espn\.com\/apis\//, '').replace(/[^a-z0-9]+/gi, '_').slice(0, 150) + '.json';
let replayed = 0, recorded = 0, missing = [];
const BROWSERS = [
  'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe',
  'C:/Program Files/Microsoft/Edge/Application/msedge.exe',
  'C:/Program Files/Google/Chrome/Application/chrome.exe',
  '/usr/bin/google-chrome', '/usr/bin/google-chrome-stable', '/usr/bin/chromium', '/usr/bin/chromium-browser',
  '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome'
];
const browser = process.env.BROWSER ?? BROWSERS.find(existsSync);
if (!browser) { console.error('Kein Edge oder Chrome gefunden. Pfad über BROWSER=... angeben.'); process.exit(2); }

// Doppelte Namen: Eine zweite Funktion gleichen Namens ersetzt die erste ohne Fehlermeldung.
const source = await readFile(join(root, 'index.html'), 'utf8'), twice = list => [...new Set(list.filter((x, i) => list.indexOf(x) !== i))];
const code = [...source.matchAll(/<script(?![^>]*src)[^>]*>([\s\S]*?)<\/script>/g)].map(m => m[1]).join('\n');
const early = [...twice([...code.matchAll(/^(?:async )?function (\w+)|^(?:const|let) (\w+) =/gm)].map(m => m[1] ?? m[2])).map(n => `Name doppelt vergeben: ${n}`),
  ...twice([...source.replace(/<script[\s\S]*?<\/script>/g, '').matchAll(/\sid="([^"]+)"/g)].map(m => m[1])).map(n => `id doppelt vergeben: ${n}`)];

// Kleiner Webserver für den Ordner
const TYPES = { '.html':'text/html; charset=utf-8', '.js':'text/javascript', '.json':'application/json', '.webmanifest':'application/manifest+json', '.png':'image/png', '.svg':'image/svg+xml' };
const server = createServer(async (req, res) => {
  const path = decodeURIComponent(new URL(req.url, 'http://x').pathname);
  try { const body = await readFile(join(root, path === '/' ? 'index.html' : path)); res.writeHead(200, { 'content-type':TYPES[extname(path)] ?? 'text/html; charset=utf-8' }); res.end(body); }
  catch { res.writeHead(404); res.end(); }
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const url = `http://127.0.0.1:${server.address().port}/#bl1`;

// Browser ohne Fenster mit Fernsteuerung starten
const profile = await mkdtemp(join(tmpdir(), 'rauchtest-'));
const port = 9300 + Math.floor(Math.random() * 500);
const proc = spawn(browser, ['--headless=new', `--remote-debugging-port=${port}`, `--user-data-dir=${profile}`, '--no-first-run', '--window-size=390,844', ...(process.env.CI ? ['--no-sandbox', '--disable-gpu', '--disable-dev-shm-usage'] : []), 'about:blank'], { stdio:['ignore', 'ignore', 'pipe'] });
let browserLog = '';
proc.stderr.on('data', d => { browserLog = (browserLog + d).slice(-2000); });
const sleep = ms => new Promise(r => setTimeout(r, ms));
let target;
for (let i = 0; i < 150 && !target; i++) { await sleep(200); try { target = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find(t => t.type === 'page'); } catch {} }
if (!target) { console.error(`Browser hat sich nicht gemeldet (${browser}).\n${browserLog}`); proc.kill(); process.exit(2); }

const ws = new WebSocket(target.webSocketDebuggerUrl);
await new Promise(r => ws.addEventListener('open', r, { once:true }));
let seq = 0; const waiting = new Map(), problems = [], notes = [];
ws.addEventListener('message', ev => {
  const msg = JSON.parse(ev.data);
  if (msg.id && waiting.has(msg.id)) { waiting.get(msg.id)(msg); waiting.delete(msg.id); return; }
  if (msg.method === 'Runtime.exceptionThrown') problems.push(`Ausnahme: ${msg.params.exceptionDetails.exception?.description ?? msg.params.exceptionDetails.text}`.split('\n')[0]);
  if (msg.method === 'Runtime.consoleAPICalled' && msg.params.type === 'error') problems.push(`Konsole: ${msg.params.args.map(a => a.value ?? a.description ?? '').join(' ')}`);
  // Netzwerkfehler fremder Dienste (ESPN, OpenLigaDB) sind keine Fehler der Seite: nur als Hinweis.
  if (msg.method === 'Log.entryAdded' && msg.params.entry.level === 'error' && !/favicon/i.test(msg.params.entry.text)) (/CORS|Failed to load resource|net::/i.test(msg.params.entry.text) ? notes : problems).push(`Log: ${msg.params.entry.text.slice(0, 160)}`);
});
const send = (method, params = {}) => new Promise(r => { const id = ++seq; waiting.set(id, r); ws.send(JSON.stringify({ id, method, params })); });
const run = async code => { const r = await send('Runtime.evaluate', { expression:`(async () => { ${code} })()`, awaitPromise:true, returnByValue:true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.exception?.description; };

await send('Runtime.enable'); await send('Log.enable'); await send('Page.enable');
// ESPN-Abrufe der Champions League aus Beispieldateien beantworten (beim Aufnehmen einmal echt holen und speichern).
await send('Fetch.enable', { patterns:[{ urlPattern:'*espn.com*uefa.champions*', requestStage:'Request' }] });
ws.addEventListener('message', async ev => {
  const msg = JSON.parse(ev.data);
  if (msg.method !== 'Fetch.requestPaused') return;
  const { requestId, request } = msg.params, file = join(FIX, fixName(request.url));
  let body = null;
  try { body = await readFile(file, 'utf8'); replayed++; } catch {}
  if (body == null && record) {
    try { const r = await fetch(request.url); if (r.ok) { body = await r.text(); await mkdir(FIX, { recursive:true }); await writeFile(file, body); recorded++; } } catch {}
  }
  // Tagesaktuelle Spielpläne (dates=JJJJMMTT) ändern sich täglich: ohne Aufnahme als "heute keine Spiele".
  if (body == null && /scoreboard\?dates=\d{8}$/.test(request.url)) body = '{"events":[]}';
  if (body == null) { missing.push(request.url); return send('Fetch.fulfillRequest', { requestId, responseCode:404, responseHeaders:[{ name:'access-control-allow-origin', value:'*' }], body:'' }); }
  send('Fetch.fulfillRequest', { requestId, responseCode:200, responseHeaders:[{ name:'content-type', value:'application/json' }, { name:'access-control-allow-origin', value:'*' }], body:Buffer.from(body).toString('base64') });
});
await send('Page.navigate', { url });
const report = await run(`
  const wait = ms => new Promise(r => setTimeout(r, ms));
  const until = async (f, ms = 15000) => { const t = Date.now(); while (!f() && Date.now() - t < ms) await wait(100); return f(); };
  const steps = [];
  // Platzhalter wie „undefined“ dürfen nirgends im Text stehen.
  const plain = html => { const d = document.createElement('div'); d.innerHTML = html ?? ''; return d.textContent.replace(/\\s+/g, ' '); };
  const odd = (where, text) => { const hit = /.{0,40}(undefined|NaN|\\[object|Infinity|Invalid Date).{0,25}/.exec(text); if (hit && steps.filter(s => s.startsWith('FEHLER')).length < 12) steps.push('FEHLER ' + where + ': „' + hit[0].trim() + '“'); };
  if (!await until(() => typeof data !== 'undefined' && data)) return { steps, fail:'Daten kamen nicht an' };
  for (const lg of ['bl1', 'bl2', 'cl', 'dfb']) {
    document.querySelector('[data-liga="' + lg + '"]').click();
    if (!await until(() => data?.league === lg, 30000)) { steps.push(lg === 'cl' && !${existsSync(FIX)} ? 'HINWEIS cl: nicht geprüft (keine Beispieldaten, ESPN antwortet Browsern ohne Fenster nicht)' : 'FEHLER ' + lg + ': lädt nicht'); continue; }
    await wait(300);
    const t = data.table[0]?.teamInfoId, m = data.matches.find(isDone);
    if (t) { openSheet({ type:'club', id:t }); await wait(600); $('sheet').close(); }
    if (m) { openSheet({ type:'match', id:m.matchID }); await wait(1500); $('sheet').close(); }
    if (lg !== 'dfb') for (const mode of ['home', 'away', 'outlook', ...(lg === 'cl' ? [] : ['form', 'matrix', 'year', ...(lg === 'bl1' ? ['ever'] : [])]), 'all']) { tableMode = mode; renderTable(); odd(lg + ' Tabelle ' + mode, $('table').innerText + $('season').innerText); }
    // Jede Vereinsseite, jede Saison-Story und jedes Spiel einmal berechnen, ohne sie anzuzeigen.
    let views = 0;
    for (const id of Object.keys(data.teams).map(Number)) {
      for (const [name, make] of [['Übersicht', () => clubInfo(id)], ['Spiele', () => clubGames(id)], ['Vergleich', () => clubCompare({ id })], ['Story', () => wrappedSlides(id).map(x => [x.kicker, x.big, x.small ?? '', x.line].map(v => v === null ? '' : String(v ?? '')).join(' ')).join(' | ')]]) {
        try { odd(lg + ' ' + name + ' ' + short(data.teams[id]), plain(make())); views++; } catch (e) { steps.push('FEHLER ' + lg + ' ' + name + ' ' + id + ': ' + e.message); }
      }
    }
    for (const g of data.matches) { try { odd(lg + ' Spiel ' + g.matchID, plain(gameCard(g))); views++; } catch (e) { steps.push('FEHLER ' + lg + ' Spiel ' + g.matchID + ': ' + e.message); } }
    if (document.documentElement.scrollWidth > innerWidth + 1) steps.push('FEHLER ' + lg + ': Seite breiter als der Bildschirm');
    steps.push(lg + ': ' + data.matches.length + ' Spiele, ' + views + ' Ansichten');
  }
  document.querySelector('[data-liga="bl1"]').click(); await until(() => data?.league === 'bl1');
  for (const open of [() => openSim(), () => openQuiz(), () => openFriends(), () => openWeek(), () => openSearch(), () => $('features').showModal(), () => { $('notify').showModal(); renderNotify(); }]) {
    open(); await wait(300); document.querySelectorAll('dialog[open]').forEach(d => d.close());
  }
  return { steps };
`);
ws.close(); proc.kill(); server.close();
await sleep(300); await rm(profile, { recursive:true, force:true }).catch(() => {});

if (notes.length) { console.log(`Hinweise (Netzwerk fremder Dienste, ${notes.length}):`); [...new Set(notes)].slice(0, 6).forEach(n => console.log('  ~', n)); }
console.log(`Beispieldaten: ${replayed} aus Dateien${recorded ? `, ${recorded} neu aufgenommen` : ''}${missing.length ? `, ${missing.length} fehlen (node scripts/rauchtest.mjs --aufnehmen)` : ''}`);
console.log(`Rauchtest mit ${browser.split(/[\\/]/).pop()} für ${root}`);
for (const s of report?.steps ?? []) console.log('  ·', s);
problems.unshift(...early);
if (report?.fail) problems.unshift(report.fail);
for (const s of report?.steps ?? []) if (s.startsWith('FEHLER')) problems.push(s.slice(7));
if (typeof report === 'string') problems.unshift(report);
if (problems.length) { console.log(`\n✗ ${problems.length} Problem(e):`); [...new Set(problems)].forEach(p => console.log('  -', p)); process.exit(1); }
console.log('\n✓ Keine Fehler.');
