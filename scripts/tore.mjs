// Tor-Alarm: beobachtet während der Spiele die ESPN-Anzeigetafeln (1. und 2. Bundesliga, Champions League)
// und schickt bei jedem Tor sofort eine Telegram-Nachricht an alle, die Tore dieses Vereins abonniert haben
// (Tor, Gegentor und Endstand). Läuft per GitHub Actions dreimal am Tag und beendet sich von selbst, wenn heute nichts mehr ansteht.
// Aufruf: node scripts/tore.mjs [--probe]   (--probe: nur anzeigen, nichts schicken)

import { TOKEN, freshAbos, sendTo, html } from './telegram.mjs';
const ESPN = 'https://site.api.espn.com/apis/site/v2/sports/soccer';
const LEAGUES = ['ger.1', 'ger.2', 'uefa.champions'];
const BUDGET = (Number(process.env.BUDGET_MIN) || 350) * 60e3;   // GitHub erlaubt höchstens 6 Stunden je Lauf
const probe = process.argv.includes('--probe');
const start = Date.now();
const sleep = ms => new Promise(r => setTimeout(r, ms));
const today = () => new Date().toLocaleDateString('sv-SE', { timeZone:'Europe/Berlin' }).replace(/-/g, '');
const log = text => console.log(`${new Date().toISOString().slice(11, 19)} ${text}`);

async function events() {
  const boards = await Promise.all(LEAGUES.map(l =>
    fetch(`${ESPN}/${l}/scoreboard?dates=${today()}`).then(r => r.ok ? r.json() : null).catch(() => null)));
  return boards.flatMap(b => b?.events ?? []);
}
let abos = await freshAbos(), abosTime = Date.now();
async function post(teamId, title, message) {
  if (Date.now() - abosTime > 5 * 60e3) { abos = await freshAbos(); abosTime = Date.now(); }
  log(`Verein ${teamId}: ${title} | ${message}`);
  await sendTo(abos, abo => abo.t?.includes(String(teamId)), `<b>${html(title)}</b>\n${html(message)}`, probe);
}
if (!TOKEN && !probe) { log('Telegram ist noch nicht eingerichtet (Geheimnis TELEGRAM_TOKEN fehlt).'); process.exit(0); }

const seen = new Set(), ended = new Set();
let first = true;
while (Date.now() - start < BUDGET) {
  let list = [];
  try { list = await events(); } catch (e) { log(`ESPN nicht erreichbar: ${e.message}`); }
  const now = Date.now();
  for (const ev of list) {
    const c = ev.competitions[0], state = (ev.status ?? c.status)?.type?.state;
    const home = c.competitors.find(x => x.homeAway === 'home'), away = c.competitors.find(x => x.homeAway === 'away');
    const score = `${home.team.shortDisplayName} ${home.score}:${away.score} ${away.team.shortDisplayName}`;
    let h = 0, g = 0;   // Spielstand nach dem jeweiligen Tor
    for (const d of (c.details ?? []).filter(d => d.scoringPlay)) {
      if (d.team?.id === away.team.id) g++; else h++;
      const key = `${ev.id}|${d.clock?.displayValue}|${d.athletesInvolved?.[0]?.id}|${d.team?.id}`;
      if (seen.has(key)) continue;
      seen.add(key);
      if (first) continue;   // Tore, die schon vor dem Start dieses Laufs gefallen sind, nicht noch einmal melden
      const scorer = d.team?.id === away.team.id ? away : home, other = scorer === home ? away : home;
      const who = d.athletesInvolved?.[0]?.shortName ?? d.athletesInvolved?.[0]?.displayName ?? '';
      const extra = d.ownGoal ? ' (Eigentor)' : d.penaltyKick ? ' (Elfmeter)' : '';
      const line = `${home.team.shortDisplayName} ${h}:${g} ${away.team.shortDisplayName} · ${who} ${d.clock?.displayValue ?? ''}${extra}`.trim();
      await post(scorer.team.id, `⚽ TOR für ${scorer.team.shortDisplayName}!`, line);
      await post(other.team.id, `😬 Gegentor für ${other.team.shortDisplayName}`, line);
    }
    if (state === 'post' && !ended.has(ev.id)) {
      ended.add(ev.id);
      if (!first) for (const side of [home, away]) await post(side.team.id, '🏁 Abpfiff', score);
    }
  }
  first = false;
  const kick = ev => new Date(ev.date).getTime() - now;
  const stateOf = ev => (ev.status ?? ev.competitions[0].status)?.type?.state;
  const active = list.some(ev => stateOf(ev) === 'in' || (stateOf(ev) === 'pre' && kick(ev) < 90 * 60e3 && kick(ev) > -3 * 3600e3));
  const later = list.some(ev => stateOf(ev) === 'pre' && kick(ev) >= 90 * 60e3 && now + kick(ev) - start < BUDGET);
  if (!active && !later) { log(`Heute steht nichts mehr an (${list.length} Spiele angesehen).`); break; }
  await sleep(active ? 30e3 : 5 * 60e3);
}
