// Tor-Alarm als Baustein: beobachtet die ESPN-Anzeigetafeln (1. und 2. Bundesliga, Champions League)
// und schickt bei jedem Tor eine Telegram-Nachricht an alle, die Tore dieses Vereins abonniert haben
// (Tor, Gegentor und Endstand). Der Bot ruft tick() regelmäßig auf. tick() schaut während der Spiele
// alle 30 Sekunden nach, sonst alle 10 Minuten.
import { sendTo, html } from './telegram.mjs';

const ESPN = 'https://site.api.espn.com/apis/site/v2/sports/soccer';
const LEAGUES = ['ger.1', 'ger.2', 'uefa.champions'];
const berlinDay = (d = new Date()) => d.toLocaleDateString('sv-SE', { timeZone:'Europe/Berlin' }).replace(/-/g, '');
const log = text => console.log(`${new Date().toISOString().slice(11, 19)} ${text}`);
const stateOf = ev => (ev.status ?? ev.competitions[0].status)?.type?.state;

export function goalWatch({ getAbos, probe = false, fetchFn = fetch }) {
  const seen = new Set(), ended = new Set();
  let day = null, next = 0, active = false;
  async function events() {
    const boards = await Promise.all(LEAGUES.map(l =>
      fetchFn(`${ESPN}/${l}/scoreboard?dates=${day}`).then(r => r.ok ? r.json() : null).catch(() => null)));
    return boards.flatMap(b => b?.events ?? []);
  }
  async function post(teamId, title, message) {
    log(`Verein ${teamId}: ${title} | ${message}`);
    await sendTo(getAbos(), abo => abo.t?.includes(String(teamId)), `<b>${html(title)}</b>\n${html(message)}`, probe);
  }
  return {
    get active() { return active; },
    async tick(now = Date.now()) {
      if (now < next) return;
      // Neuer Tag: alles, was heute schon passiert ist, als bekannt merken, damit nichts doppelt kommt.
      const first = day !== berlinDay(new Date(now));
      if (first) { day = berlinDay(new Date(now)); seen.clear(); ended.clear(); }
      const list = await events();
      for (const ev of list) {
        const c = ev.competitions[0];
        const home = c.competitors.find(x => x.homeAway === 'home'), away = c.competitors.find(x => x.homeAway === 'away');
        if (!home || !away) continue;
        let h = 0, g = 0;   // Spielstand nach dem jeweiligen Tor
        for (const d of (c.details ?? []).filter(d => d.scoringPlay)) {
          if (d.team?.id === away.team.id) g++; else h++;
          const key = `${ev.id}|${d.clock?.displayValue}|${d.athletesInvolved?.[0]?.id}|${d.team?.id}`;
          if (seen.has(key)) continue;
          seen.add(key);
          if (first) continue;
          const scorer = d.team?.id === away.team.id ? away : home, other = scorer === home ? away : home;
          const who = d.athletesInvolved?.[0]?.shortName ?? d.athletesInvolved?.[0]?.displayName ?? '';
          const extra = d.ownGoal ? ' (Eigentor)' : d.penaltyKick ? ' (Elfmeter)' : '';
          const line = `${home.team.shortDisplayName} ${h}:${g} ${away.team.shortDisplayName} · ${who} ${d.clock?.displayValue ?? ''}${extra}`.trim();
          await post(scorer.team.id, `⚽ TOR für ${scorer.team.shortDisplayName}!`, line);
          await post(other.team.id, `😬 Gegentor für ${other.team.shortDisplayName}`, line);
        }
        if (stateOf(ev) === 'post' && !ended.has(ev.id)) {
          ended.add(ev.id);
          if (!first) {
            const score = `${home.team.shortDisplayName} ${home.score}:${away.score} ${away.team.shortDisplayName}`;
            for (const side of [home, away]) await post(side.team.id, '🏁 Abpfiff', score);
          }
        }
      }
      const kick = ev => new Date(ev.date).getTime() - now;
      active = list.some(ev => stateOf(ev) === 'in' || (stateOf(ev) === 'pre' && kick(ev) < 20 * 60e3 && kick(ev) > -3 * 3600e3));
      const soon = list.some(ev => stateOf(ev) === 'pre' && kick(ev) > 0 && kick(ev) < 70 * 60e3);
      next = now + (active ? 30e3 : soon ? 5 * 60e3 : 10 * 60e3);
    }
  };
}
