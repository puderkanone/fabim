// Liest neue Nachrichten an den Bot und verwaltet die Abos.
//   /start w1e1c0t124  Abo setzen (kommt als Link von der Fußball-Seite):
//                      w = Freitag Wochenende, e = Montag Ergebnisse, c = Dienstag Champions League,
//                      t = ESPN-Nummer des Vereins, dessen Tore als Pop-up kommen sollen
//   /status            zeigt das Abo
//   /stop              beendet alle Mitteilungen
// Gibt "geaendert" aus, wenn die Abo-Datei neu geschrieben wurde.
import { TOKEN, PAGE, loadAbos, saveAbos, tg, html } from './telegram.mjs';

if (!TOKEN) { console.log('Telegram ist noch nicht eingerichtet (Geheimnis TELEGRAM_TOKEN fehlt).'); process.exit(0); }

const abos = loadAbos();
const updates = await tg('getUpdates', { offset:abos.offset + 1, timeout:0, allowed_updates:['message'] });
if (!updates.ok || !updates.result.length) { console.log('Keine neuen Nachrichten.'); process.exit(0); }

const describe = (abo, teamName) => [
  abo.w && '• Freitag, 16 Uhr: wer am Wochenende spielt',
  abo.e && '• Montag, 9 Uhr: Ergebnisse und Tabellenspitze',
  abo.c && '• Dienstag, 11 Uhr: Champions League der Woche',
  abo.t?.length && `• Tore${teamName ? ` von ${html(teamName)}` : ' deines Vereins'} sofort als Mitteilung`
].filter(Boolean).join('\n') || '• nichts';

for (const u of updates.result) {
  abos.offset = Math.max(abos.offset, u.update_id);
  const msg = u.message, chat = msg?.chat?.id, text = (msg?.text ?? '').trim();
  if (!chat || msg.chat.type !== 'private') continue;
  const [cmd, arg = ''] = text.split(/\s+/);
  if (cmd === '/start' && arg) {
    const flag = k => (arg.match(new RegExp(k + '([01])')) ?? [])[1] === '1';
    const team = arg.match(/t(\d+)/)?.[1];
    const name = (arg.match(/n([A-Za-z0-9_-]+)$/)?.[1] ?? '').replace(/_/g, ' ');
    abos.chats[chat] = { w:flag('w'), e:flag('e'), c:flag('c'), t:team ? [team] : [] };
    await tg('sendMessage', { chat_id:chat, parse_mode:'HTML', text:`✅ <b>Eingerichtet.</b> Du bekommst jetzt:\n${describe(abos.chats[chat], name)}\n\nÄndern: auf der Seite neu auswählen. Beenden: /stop` });
  } else if (cmd === '/stop') {
    delete abos.chats[chat];
    await tg('sendMessage', { chat_id:chat, text:'🛑 Alle Mitteilungen sind aus. Wieder einschalten geht über die Glocke auf der Fußball-Seite.' });
  } else if (cmd === '/status') {
    const abo = abos.chats[chat];
    await tg('sendMessage', { chat_id:chat, parse_mode:'HTML', text:abo ? `Dein Abo:\n${describe(abo)}` : `Noch kein Abo. Einrichten über die Glocke auf ${PAGE}` });
  } else {
    await tg('sendMessage', { chat_id:chat, text:`Hallo! Einrichten geht über die Glocke 🔔 auf ${PAGE}\nBefehle: /status, /stop` });
  }
}
saveAbos(abos);
console.log('geaendert');
