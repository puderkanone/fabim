// Tor-Alarm als Baustein: beobachtet die ESPN-Anzeigetafeln (1. und 2. Bundesliga, DFB-Pokal, Champions League)
// und schickt bei jedem Tor eine Telegram-Nachricht an alle, die Tore dieses Vereins abonniert haben
// (Tor, Gegentor, zurückgenommenes Tor, Rote Karte und Endstand, dazu ohne Ton Aufstellung, Anpfiff und Halbzeit). Tore werden je Verein gezählt, nicht an Schütze oder
// Minute erkannt: Korrigiert ESPN den Torschützen nachträglich, kommt deshalb keine zweite Nachricht. Der Bot ruft tick() regelmäßig auf. tick() schaut während der Spiele
// alle 30 Sekunden nach, sonst alle 10 Minuten.
import { sendTo, html, teamDe } from './telegram.mjs';

const ESPN = 'https://site.api.espn.com/apis/site/v2/sports/soccer';
const LEAGUES = ['ger.1', 'ger.2', 'ger.dfb_pokal', 'uefa.champions'];
const berlinDay = (d = new Date()) => d.toLocaleDateString('sv-SE', { timeZone:'Europe/Berlin' }).replace(/-/g, '');
const log = text => console.log(`${new Date().toISOString().slice(11, 19)} ${text}`);
const stateOf = ev => (ev.status ?? ev.competitions[0].status)?.type?.state;

// Startelf eines Vereins aus dem Spielbericht, nach Mannschaftsteilen; leer, solange sie noch nicht feststeht.
const PART = [['Tor', /^G/], ['Abwehr', /^(CD|LB|RB|LWB|RWB|SW|D$)/], ['Mittelfeld', /^(CM|DM|AM|LM|RM|M$)/], ['Angriff', /./]];
export function lineupText(summary, teamId) {
  const r = summary?.rosters?.find(x => String(x.team?.id) === String(teamId)), start = (r?.roster ?? []).filter(p => p.starter);
  if (start.length !== 11) return '';
  const part = p => PART.find(([, re]) => re.test(p.position?.abbreviation ?? ''))?.[0] ?? 'Angriff';
  return [r.formation ? `System ${r.formation}` : '', ...PART.map(([name]) => { const l = start.filter(p => part(p) === name); return l.length ? `${name}: ${l.map(p => p.athlete.shortName ?? p.athlete.displayName).join(', ')}` : ''; })].filter(Boolean).join('\n');
}

export function goalWatch({ getAbos, probe = false, fetchFn = fetch }) {
  // known: Spiel → schon gemeldete Tore { h, g }, Rote Karten { red }, fehlende Tore { gone }, Spielstand der Uhr { state, half }
  const known = new Map(), ended = new Set(), lineups = new Set();
  let day = null, next = 0, active = false;
  async function events() {
    const boards = await Promise.all(LEAGUES.map(l =>
      fetchFn(`${ESPN}/${l}/scoreboard?dates=${day}`).then(r => r.ok ? r.json() : null).catch(() => null)));
    return boards.flatMap((b, i) => (b?.events ?? []).map(ev => Object.assign(ev, { slug:LEAGUES[i] })));
  }
  const wants = teamId => abo => abo.t?.includes(String(teamId));
  async function post(teamId, title, message, quiet = false) {
    log(`Verein ${teamId}: ${title} | ${message}`);
    await sendTo(getAbos(), wants(teamId), `<b>${html(title)}</b>\n${html(message)}`, probe, quiet);
  }
  // Aufstellungen kommen etwa eine Stunde vor dem Anpfiff. Nur für Vereine nachsehen, die jemand abonniert hat.
  async function postLineups(ev, sides) {
    const open = sides.filter(x => !lineups.has(`${ev.id}|${x.team.id}`) && (probe || Object.values(getAbos().chats).some(wants(x.team.id))));
    if (!open.length) return;
    const summary = await fetchFn(`${ESPN}/${ev.slug}/summary?event=${ev.id}`).then(r => r.ok ? r.json() : null).catch(() => null);
    for (const x of open) {
      const text = lineupText(summary, x.team.id);
      if (!text) continue;
      lineups.add(`${ev.id}|${x.team.id}`);
      const time = new Date(ev.date).toLocaleTimeString('de-DE', { timeZone:'Europe/Berlin', hour:'2-digit', minute:'2-digit' });
      await post(x.team.id, `📋 Aufstellung ${teamDe(x.team)}`, `${teamDe(sides[0].team)} – ${teamDe(sides[1].team)}, ${time} Uhr\n${text}`, true);
    }
  }
  return {
    get active() { return active; },
    async tick(now = Date.now()) {
      if (now < next) return;
      // Neuer Tag: alles, was heute schon passiert ist, als bekannt merken, damit nichts doppelt kommt.
      if (day !== berlinDay(new Date(now))) { day = berlinDay(new Date(now)); known.clear(); ended.clear(); lineups.clear(); }
      const list = await events();
      for (const ev of list) {
        const c = ev.competitions[0];
        const home = c.competitors.find(x => x.homeAway === 'home'), away = c.competitors.find(x => x.homeAway === 'away');
        if (!home || !away) continue;
        const names = (h, g) => `${teamDe(home.team)} ${h}:${g} ${teamDe(away.team)}`;
        const goals = (c.details ?? []).filter(d => d.scoringPlay && !d.shootout);   // Elfmeterschießen zählt nicht als Tor
        const count = { h:goals.filter(d => d.team?.id !== away.team.id).length, g:goals.filter(d => d.team?.id === away.team.id).length };
        // Zum ersten Mal gesehen: alles bisher Passierte als bekannt merken, damit nichts doppelt kommt.
        const reds = (c.details ?? []).filter(d => d.redCard), state = stateOf(ev), half = /HALFTIME/.test((ev.status ?? c.status)?.type?.name ?? '');
        const until = new Date(ev.date).getTime() - now;
        if (state === 'pre' && until > 0 && until < 75 * 60e3) await postLineups(ev, [home, away]);
        const old = known.get(ev.id);
        if (!old) { known.set(ev.id, { ...count, red:reds.length, state, half, gone:0 }); if (stateOf(ev) === 'post') ended.add(ev.id); continue; }
        if (old.state === 'pre' && state === 'in') for (const side of [home, away]) await post(side.team.id, '🟢 Anpfiff', `${teamDe(home.team)} – ${teamDe(away.team)}`, true);
        old.state = state;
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
          await post(scorer.team.id, `⚽ TOR für ${teamDe(scorer.team)}!`, line);
          await post(other.team.id, `😬 Gegentor für ${teamDe(other.team)}`, line);
        }
        for (const d of reds.slice(old.red)) {
          const own = d.team?.id === away.team.id ? away : home, who = d.athletesInvolved?.[0]?.shortName ?? d.athletesInvolved?.[0]?.displayName ?? '';
          for (const side of [home, away]) await post(side.team.id, `🟥 Platzverweis für ${teamDe(own.team)}`, `${names(count.h, count.g)} · ${who} ${d.clock?.displayValue ?? ''}`.trim());
        }
        old.red = reds.length;
        if (half && !old.half && state === 'in') for (const side of [home, away]) await post(side.team.id, '⏸ Halbzeit', names(count.h, count.g), true);
        old.half = half;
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
            if (off) await post(side.team.id, '⚠️ Spiel verschoben oder abgebrochen', `${teamDe(home.team)} – ${teamDe(away.team)}`);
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
