// Tor-Alarm als Baustein: beobachtet die ESPN-Anzeigetafeln (1. und 2. Bundesliga, DFB-Pokal, Champions League)
// und schickt bei jedem Tor eine Telegram-Nachricht an alle, die Tore dieses Vereins abonniert haben
// (Tor, Gegentor, zurückgenommenes Tor und Endstand). Tore werden je Verein gezählt, nicht an Schütze oder
// Minute erkannt: Korrigiert ESPN den Torschützen nachträglich, kommt deshalb keine zweite Nachricht. Der Bot ruft tick() regelmäßig auf. tick() schaut während der Spiele
// alle 30 Sekunden nach, sonst alle 10 Minuten.
import { sendTo, html } from './telegram.mjs';

const ESPN = 'https://site.api.espn.com/apis/site/v2/sports/soccer';
const LEAGUES = ['ger.1', 'ger.2', 'ger.dfb_pokal', 'uefa.champions'];
const berlinDay = (d = new Date()) => d.toLocaleDateString('sv-SE', { timeZone:'Europe/Berlin' }).replace(/-/g, '');
const log = text => console.log(`${new Date().toISOString().slice(11, 19)} ${text}`);
const stateOf = ev => (ev.status ?? ev.competitions[0].status)?.type?.state;

export function goalWatch({ getAbos, probe = false, fetchFn = fetch }) {
  const known = new Map(), ended = new Set();   // known: Spiel → schon gemeldete Tore { h, g } und fehlende Tore { gone }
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
      if (day !== berlinDay(new Date(now))) { day = berlinDay(new Date(now)); known.clear(); ended.clear(); }
      const list = await events();
      for (const ev of list) {
        const c = ev.competitions[0];
        const home = c.competitors.find(x => x.homeAway === 'home'), away = c.competitors.find(x => x.homeAway === 'away');
        if (!home || !away) continue;
        const names = (h, g) => `${home.team.shortDisplayName} ${h}:${g} ${away.team.shortDisplayName}`;
        const goals = (c.details ?? []).filter(d => d.scoringPlay && !d.shootout);   // Elfmeterschießen zählt nicht als Tor
        const count = { h:goals.filter(d => d.team?.id !== away.team.id).length, g:goals.filter(d => d.team?.id === away.team.id).length };
        // Zum ersten Mal gesehen: alles bisher Passierte als bekannt merken, damit nichts doppelt kommt.
        const old = known.get(ev.id);
        if (!old) { known.set(ev.id, { ...count, gone:0 }); if (stateOf(ev) === 'post') ended.add(ev.id); continue; }
        let h = 0, g = 0;   // Spielstand nach dem jeweiligen Tor
        for (const d of goals) {
          const isAway = d.team?.id === away.team.id;
          if (isAway) g++; else h++;
          if (isAway ? g <= old.g : h <= old.h) continue;
          const scorer = isAway ? away : home, other = isAway ? home : away;
          const who = d.athletesInvolved?.[0]?.shortName ?? d.athletesInvolved?.[0]?.displayName ?? '';
          const extra = d.ownGoal ? ' (Eigentor)' : d.penaltyKick ? ' (Elfmeter)' : '';
          const line = `${names(h, g)} · ${who} ${d.clock?.displayValue ?? ''}${extra}`.trim();
          if (isAway) old.g = g; else old.h = h;
          await post(scorer.team.id, `⚽ TOR für ${scorer.team.shortDisplayName}!`, line);
          await post(other.team.id, `😬 Gegentor für ${other.team.shortDisplayName}`, line);
        }
        // Tor zurückgenommen (Videobeweis): erst melden, wenn Torliste und Spielstand es zweimal hintereinander sagen.
        const less = (count.h < old.h && Number(home.score) < old.h) || (count.g < old.g && Number(away.score) < old.g);
        old.gone = less ? old.gone + 1 : 0;
        if (old.gone >= 2) {
          Object.assign(old, count, { gone:0 });
          for (const side of [home, away]) await post(side.team.id, '❌ Tor zählt nicht', `Neuer Stand: ${names(count.h, count.g)}`);
        }
        if (stateOf(ev) === 'post' && !ended.has(ev.id)) {
          ended.add(ev.id);
          const pens = home.shootoutScore != null && away.shootoutScore != null ? ` (${home.shootoutScore}:${away.shootoutScore} i. E.)`
            : /AET/.test((ev.status ?? c.status)?.type?.name ?? '') ? ' (n. V.)' : '';
          const off = /POSTPONED|CANCEL|ABANDON|SUSPEND/.test((ev.status ?? c.status)?.type?.name ?? '');
          for (const side of [home, away]) {
            if (off) await post(side.team.id, '⚠️ Spiel verschoben oder abgebrochen', `${home.team.shortDisplayName} – ${away.team.shortDisplayName}`);
            else await post(side.team.id, '🏁 Abpfiff', names(home.score, away.score) + pens);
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
