// Liest neue Nachrichten an den Bot und verwaltet die Abos.
//   /start w1e1c0t124nName  Abo setzen (kommt als Link von der Fußball-Seite):
//                      w = Freitag Wochenende, e = Montag Ergebnisse, c = Dienstag Champions League,
//                      t = ESPN-Nummer des Vereins, dessen Tore als Pop-up kommen sollen, n = Vereinsname
//   /start test, /test schickt eine Testnachricht (Knopf „Test“ auf der Seite)
//   /status            zeigt das Abo
//   /stop              beendet alle Mitteilungen
//   /heute, /naechstes, /spieltag, /tabelle, /torjaeger, /spieler, /hilfe, Knöpfe und Namen   Fragen zum Fußball (befehle.mjs)
// Ein Lauf wartet bis zu MINUTES Minuten auf neue Nachrichten, damit Antworten nach Sekunden kommen.
// Nebenbei schickt er den Tor-Alarm (tore-watch.mjs) und pünktlich die Wochen-Nachrichten (mitteilungen.mjs).
// Geänderte Abos werden sofort ins Projekt geschrieben (in GitHub Actions per git push).
import { execSync } from 'node:child_process';
import fs from 'node:fs';
import { TOKEN, PAGE, loadAbos, saveAbos, tg, html } from './telegram.mjs';
import { goalWatch } from './tore-watch.mjs';
import { answer, HELP, KEYBOARD } from './befehle.mjs';

if (!TOKEN) { console.log('Telegram ist noch nicht eingerichtet (Geheimnis TELEGRAM_TOKEN fehlt).'); process.exit(0); }

const MINUTES = Number(process.env.MINUTES ?? 0);
const until = Date.now() + MINUTES * 60e3;

const describe = (abo, teamName = abo.n) => [
  abo.w && '• Freitag, 16 Uhr: wer am Wochenende spielt',
  abo.e && '• Montag, 9 Uhr: Ergebnisse und Tabellenspitze',
  abo.c && '• Dienstag, 11 Uhr: Champions League der Woche',
  abo.t?.length && `• Tore${teamName ? ` von ${html(teamName)}` : ' deines Vereins'} sofort als Mitteilung, auch im DFB-Pokal und in der Champions League. Dazu Aufstellung, Anpfiff, Halbzeit, Rote Karten und Endstand`
].filter(Boolean).join('\n') || '• nichts';

function testText(abo) {
  if (!abo) return `🧪 <b>Test angekommen!</b> Der Bot erreicht dich.\n\nDu hast aber noch nichts eingeschaltet. Das geht über die Glocke 🔔 auf ${PAGE}`;
  const club = html(abo.n || 'Dein Verein');
  return [
    '🧪 <b>Test angekommen!</b> So sehen deine Mitteilungen aus:',
    abo.t?.length ? `\n⚽ <b>TOR für ${club}!</b>\n${club} 1:0 Musterstadt · M. Mustermann 23'` : '',
    abo.t?.length ? `\n🏁 <b>Abpfiff</b>\n${club} 2:1 Musterstadt` : '',
    `\nDein Abo:\n${describe(abo)}`
  ].filter(Boolean).join('\n');
}

// Speichert die Abos und schiebt sie ins Projekt. Scheitert das Hochladen (jemand anderes hat gerade
// etwas hochgeladen), wird es bis zu dreimal neu versucht. Der Bot läuft in jedem Fall weiter.
function persist(abos) {
  saveAbos(abos);
  if (!process.env.GITHUB_ACTIONS) return;
  const run = cmd => execSync(cmd, { stdio:'inherit' });
  try {
    run('git config user.name "github-actions[bot]"');
    run('git config user.email "41898283+github-actions[bot]@users.noreply.github.com"');
    run('git add scripts/abos.enc');
    run('git commit -q -m "Telegram-Abos aktualisiert"');
  } catch (e) { console.log('Nichts zu speichern:', e.message); return; }
  for (let i = 0; i < 3; i++) {
    try { run('git pull -q --rebase -X theirs'); run('git push -q'); return; }
    catch (e) { console.log(`Hochladen fehlgeschlagen (Versuch ${i + 1}):`, e.message); try { run('git rebase --abort'); } catch {} }
  }
}

// Wochen-Nachrichten zur festen deutschen Uhrzeit (bis zu 6 Stunden später wird nachgeholt).
const WEEKLY = [{ kind:'wochenende', day:'Fri', hour:16 }, { kind:'ergebnisse', day:'Mon', hour:9 }, { kind:'cl', day:'Tue', hour:11 }];
function berlinNow(d = new Date()) {
  const parts = new Intl.DateTimeFormat('en-US', { timeZone:'Europe/Berlin', weekday:'short', hour:'numeric', hourCycle:'h23' }).formatToParts(d);
  return { day:parts.find(p => p.type === 'weekday').value, hour:Number(parts.find(p => p.type === 'hour').value), date:d.toLocaleDateString('sv-SE', { timeZone:'Europe/Berlin' }) };
}
const failed = new Map(), retryAt = new Map();
function weekly(abos) {
  const t = berlinNow();
  if (!abos.sent) { abos.sent = Object.fromEntries(WEEKLY.map(w => [w.kind, t.date])); persist(abos); }   // erster Start: heute nichts nachholen
  for (const w of WEEKLY) {
    const again = retryAt.has(w.kind) && Date.now() > retryAt.get(w.kind);
    if (t.day !== w.day || t.hour < w.hour || t.hour >= w.hour + 6 || (abos.sent[w.kind] === t.date && !again)) continue;
    retryAt.delete(w.kind);
    if (abos.sent[w.kind] !== t.date) failed.delete(w.kind);
    abos.sent[w.kind] = t.date;
    persist(abos);   // vorher merken, damit nach einem Neustart nichts doppelt kommt
    // Verschickt wird erst, wenn alle Daten da sind. Scheitert der Lauf vorher, in zehn Minuten noch einmal (höchstens viermal).
    try { execSync(`node scripts/mitteilungen.mjs ${w.kind}`, { stdio:'inherit' }); }
    catch (e) {
      const n = (failed.get(w.kind) ?? 0) + 1;
      failed.set(w.kind, n);
      console.log(`Mitteilung ${w.kind} fehlgeschlagen (${n}. Mal): ${e.message}`);
      if (n < 4) retryAt.set(w.kind, Date.now() + 600e3);
    }
  }
}

// Befehlsmenü, das Telegram beim Tippen von „/“ anzeigt.
await tg('setMyCommands', { commands:[
  { command:'heute', description:'Spiele von heute mit Live-Stand' },
  { command:'naechstes', description:'Nächstes Spiel deines Vereins' },
  { command:'spieltag', description:'Ergebnisse und Termine des Spieltags' },
  { command:'tabelle', description:'Tabelle (/tabelle 2 für die 2. Liga)' },
  { command:'torjaeger', description:'Beste Torschützen und Vorlagengeber' },
  { command:'spieler', description:'Steckbrief eines Spielers, z. B. /spieler Musiala' },
  { command:'test', description:'Testnachricht schicken' },
  { command:'status', description:'Dein Abo anzeigen' },
  { command:'stop', description:'Alle Mitteilungen aus' },
  { command:'hilfe', description:'Was der Bot kann' }] });

const abos = loadAbos();
const watch = goalWatch({ getAbos:() => abos });
let saved = 0;
do {
  try { weekly(abos); await watch.tick(); }
  catch (e) { console.log(`Fehler bei Tor-Alarm oder Wochen-Nachricht: ${e.message}`); }
  // Während der Spiele kürzer warten, damit der Tor-Alarm alle 30 Sekunden nachsehen kann.
  const wait = Math.max(0, Math.min(watch.active ? 25 : 50, Math.floor((until - Date.now()) / 1000) - 5));
  const updates = await tg('getUpdates', { offset:abos.offset + 1, timeout:wait, allowed_updates:['message'] });
  if (!updates.ok) { await new Promise(r => setTimeout(r, 5000)); continue; }
  if (!updates.result.length) continue;
  for (const u of updates.result) {
    abos.offset = Math.max(abos.offset, u.update_id);
    const msg = u.message, chat = msg?.chat?.id, text = (msg?.text ?? '').trim();
    if (!chat || msg.chat.type !== 'private') continue;
    const [cmd, arg = ''] = text.split(/\s+/);
    if ((cmd === '/start' && arg === 'test') || cmd === '/test') {
      await tg('sendMessage', { chat_id:chat, parse_mode:'HTML', text:testText(abos.chats[chat]) });
    } else if (cmd === '/start' && arg) {
      const flag = k => (arg.match(new RegExp(k + '([01])')) ?? [])[1] === '1';
      const team = arg.match(/t(\d+)/)?.[1];
      const name = (arg.match(/n([A-Za-z0-9_-]+)$/)?.[1] ?? '').replace(/_/g, ' ');
      abos.chats[chat] = { w:flag('w'), e:flag('e'), c:flag('c'), t:team ? [team] : [], n:name };
      await tg('sendMessage', { chat_id:chat, parse_mode:'HTML', reply_markup:KEYBOARD, text:`✅ <b>Eingerichtet.</b> Du bekommst jetzt:\n${describe(abos.chats[chat])}\n\nAusprobieren: /test · Ändern: auf der Seite neu auswählen · Beenden: /stop` });
    } else if (cmd === '/stop') {
      delete abos.chats[chat];
      await tg('sendMessage', { chat_id:chat, text:'🛑 Alle Mitteilungen sind aus. Wieder einschalten geht über die Glocke auf der Fußball-Seite.' });
    } else if (cmd === '/status') {
      const abo = abos.chats[chat];
      await tg('sendMessage', { chat_id:chat, parse_mode:'HTML', text:abo ? `Dein Abo:\n${describe(abo)}` : `Noch kein Abo. Einrichten über die Glocke auf ${PAGE}` });
    } else {
      tg('sendChatAction', { chat_id:chat, action:'typing' });   // „schreibt …“, während die Daten geholt werden
      const reply = await answer(cmd, text.slice(cmd.length).trim(), abos.chats[chat]);
      await tg('sendMessage', { chat_id:chat, parse_mode:'HTML', disable_web_page_preview:true, reply_markup:KEYBOARD,
        text:reply ?? `👋 Hallo! Ich bin der Fußball-Bot.\n\n${HELP}` });
    }
  }
  persist(abos);
  saved++;
} while (Date.now() < until - 10e3);
console.log(saved ? `${saved}-mal gespeichert` : 'Keine neuen Nachrichten.');
// Nach einem vollen Lauf soll der Arbeitsablauf gleich den nächsten starten (lückenlos).
if (MINUTES && process.env.GITHUB_OUTPUT) fs.appendFileSync(process.env.GITHUB_OUTPUT, 'weiter=1\n');
