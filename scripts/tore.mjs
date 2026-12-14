// Tor-Alarm einzeln ausprobieren (der Bot in telegram-abos.mjs nutzt denselben Baustein dauerhaft).
// Aufruf: node scripts/tore.mjs [--probe]   (--probe: nur anzeigen, nichts schicken)
//         MINUTES=10 begrenzt die Laufzeit (Standard 5 Minuten).
import { TOKEN, loadAbos } from './telegram.mjs';
import { goalWatch } from './tore-watch.mjs';

const probe = process.argv.includes('--probe');
if (!TOKEN && !probe) { console.log('Telegram ist noch nicht eingerichtet (Geheimnis TELEGRAM_TOKEN fehlt).'); process.exit(0); }
const until = Date.now() + (Number(process.env.MINUTES) || 5) * 60e3;
const watch = goalWatch({ getAbos:loadAbos, probe });
while (Date.now() < until) {
  await watch.tick();
  await new Promise(r => setTimeout(r, 5000));
}
