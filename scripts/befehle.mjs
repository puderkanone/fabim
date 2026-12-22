// Antworten des Bots auf Fragen: /tabelle, /naechstes, /heute, /hilfe.
// Daten: OpenLigaDB (Tabellen und Spielpläne) und ESPN (Spiele heute mit Live-Stand).
// Zum Ausprobieren ohne Telegram: node scripts/befehle.mjs /tabelle 2
import { html, PAGE } from './telegram.mjs';

const TZ = 'Europe/Berlin';
const seasonOf = d => d.getUTCMonth() >= 6 ? d.getUTCFullYear() : d.getUTCFullYear() - 1;
const day = d => d.toLocaleDateString('de-DE', { timeZone:TZ, weekday:'short', day:'2-digit', month:'2-digit' });
const time = d => d.toLocaleTimeString('de-DE', { timeZone:TZ, hour:'2-digit', minute:'2-digit' });
const short = t => t.shortName || t.teamName;
const final = m => m.matchResults?.find(r => r.resultTypeID === 2);
const LEAGUE = { bl1:'1. Bundesliga', bl2:'2. Bundesliga' };
// OpenLigaDB mischt private Ligen und Frauenteams unter die Termine; nur diese Wettbewerbe zählen.
const REAL = /^(bl1|bl2|dfb|ucl|uel|uecl)(\d{4})?$/i;
const CUP = { dfb:'DFB-Pokal', ucl:'Champions League', uel:'Europa League', uecl:'Conference League' };

async function json(url) {
  const res = await fetch(url, { signal:AbortSignal.timeout(15000) });
  if (!res.ok) throw new Error(`${new URL(url).host} antwortet mit ${res.status}`);
  return res.json();
}
const table = league => json(`https://api.openligadb.de/getbltable/${league}/${seasonOf(new Date())}`);
const games = league => json(`https://api.openligadb.de/getmatchdata/${league}/${seasonOf(new Date())}`);

export const HELP = [
  '<b>Das kann ich:</b>',
  '/heute – Spiele von heute, mit Live-Stand',
  '/naechstes – die nächsten Spiele deines Vereins, auch im Pokal (oder z. B. /naechstes Bayern)',
  '/tabelle – Tabelle der 1. Liga, /tabelle 2 für die 2. Liga',
  '/spieler Name – Steckbrief und Saisonwerte, z. B. /spieler Musiala',
  '/test – Testnachricht · /status – dein Abo · /stop – alles aus',
  '',
  `Mitteilungen einrichten: Glocke 🔔 auf ${PAGE}`
].join('\n');

async function tabelle(arg) {
  const league = /^2|zwei|2\.?\s*liga/i.test(arg) ? 'bl2' : 'bl1';
  const rows = await table(league);
  const width = Math.max(...rows.map(t => short(t).length));
  const lines = rows.map((t, i) => `${String(i + 1).padStart(2)}. ${short(t).padEnd(width)} ${String(t.matches).padStart(2)} ${(t.goalDiff > 0 ? '+' : '') + t.goalDiff}`.padEnd(width + 13) + String(t.points).padStart(3));
  return `🏆 <b>Tabelle ${LEAGUE[league]}</b>\n<pre>${html(`    ${'Verein'.padEnd(width)} Sp Diff  Pkt\n${lines.join('\n')}`)}</pre>`;
}

// Verein finden: zuerst nach Suchwort, sonst der Verein aus dem Abo.
async function findClub(arg, abo) {
  const [a, b] = await Promise.all([games('bl1'), games('bl2')]);
  const all = [['bl1', a], ['bl2', b]];
  const want = (arg || abo?.n || '').toLowerCase().trim();
  if (!want) return null;
  for (const [league, list] of all) {
    const teams = new Map(list.flatMap(m => [m.team1, m.team2]).map(t => [t.teamId, t]));
    const hit = [...teams.values()].find(t => t.teamName.toLowerCase() === want)
      ?? [...teams.values()].find(t => `${t.teamName} ${t.shortName}`.toLowerCase().includes(want));
    if (hit) return { league, team:hit, list };
  }
  return null;
}
async function naechstes(arg, abo) {
  const club = await findClub(arg, abo);
  if (!club) return arg ? `Keinen Verein zu „${html(arg)}“ gefunden. Versuch es z. B. mit /naechstes Bayern.`
    : `Ich weiß noch nicht, welcher dein Verein ist. Schreib z. B. /naechstes Dortmund oder wähle deinen Verein in der Glocke 🔔 auf ${PAGE}`;
  const { league, team, list } = club, id = team.teamId;
  const mine = list.filter(m => m.team1.teamId === id || m.team2.teamId === id).sort((x, y) => new Date(x.matchDateTimeUTC) - new Date(y.matchDateTimeUTC));
  // Die nächsten Spiele in allen Wettbewerben, auch Pokal und Europapokal; ersatzweise nur die Liga.
  const soon = m => !m.matchIsFinished && new Date(m.matchDateTimeUTC).getTime() > Date.now() - 3 * 3600e3;
  const every = await json(`https://api.openligadb.de/getmatchesbyteamid/${id}/0/10`).catch(() => mine);
  const coming = every.filter(m => soon(m) && REAL.test(m.leagueShortcut ?? league)).sort((x, y) => new Date(x.matchDateTimeUTC) - new Date(y.matchDateTimeUTC))
    .filter((m, i, all) => !all.slice(0, i).some(x => x.team1.teamId === m.team1.teamId && x.team2.teamId === m.team2.teamId && Math.abs(new Date(x.matchDateTimeUTC) - new Date(m.matchDateTimeUTC)) < 2 * 864e5)).slice(0, 3);
  const comp = m => { const k = Object.keys(CUP).find(k => (m.leagueShortcut ?? '').toLowerCase().startsWith(k)); return k ? `${CUP[k]}, ${m.group.groupName}` : m.group.groupName; };
  const next = coming[0] ?? mine.find(soon);
  const last = mine.filter(m => m.matchIsFinished && final(m)).slice(-3).map(m => {
    const r = final(m), home = m.team1.teamId === id, own = home ? r.pointsTeam1 : r.pointsTeam2, other = home ? r.pointsTeam2 : r.pointsTeam1;
    return `${own > other ? '✅' : own === other ? '➖' : '❌'} ${own}:${other} ${home ? 'gegen' : 'bei'} ${short(home ? m.team2 : m.team1)}`;
  });
  const rows = await table(league).catch(() => []);
  const place = tid => { const i = rows.findIndex(t => t.teamInfoId === tid); return i < 0 ? '' : ` (${i + 1}.)`; };
  const out = [`⚽ <b>${html(team.teamName)}</b>`];
  if (next) {
    const d = new Date(next.matchDateTimeUTC);
    out.push(`Nächstes Spiel, ${html(comp(next))}:`, `${day(d)}, ${time(d)} Uhr`,
      `<b>${html(short(next.team1))}${place(next.team1.teamId)} – ${html(short(next.team2))}${place(next.team2.teamId)}</b>`);
    if (coming.length > 1) out.push('', 'Danach:', ...coming.slice(1).map(m => { const e = new Date(m.matchDateTimeUTC), home = m.team1.teamId === id;
      return html(`${day(e)}, ${time(e)} Uhr ${home ? 'gegen' : 'bei'} ${short(home ? m.team2 : m.team1)} (${comp(m)})`); }));
  } else out.push('In dieser Saison steht kein Spiel mehr an.');
  if (last.length) out.push('', 'Zuletzt:', ...last.map(html));
  out.push('', `<a href="${PAGE}#${league}/verein/${id}">Mehr auf der Seite</a>`);
  return out.join('\n');
}

// Spieler über die ESPN-Suche, dazu Steckbrief und Saisonwerte.
const WEB = 'https://site.web.api.espn.com/apis/common/v3/';
const LAND = { Germany:'Deutschland', Austria:'Österreich', Switzerland:'Schweiz', France:'Frankreich', Spain:'Spanien', Italy:'Italien', Netherlands:'Niederlande', Belgium:'Belgien', Denmark:'Dänemark', Sweden:'Schweden', Norway:'Norwegen', Poland:'Polen', Czechia:'Tschechien', Croatia:'Kroatien', Serbia:'Serbien', Hungary:'Ungarn', Turkey:'Türkei', 'Türkiye':'Türkei', Brazil:'Brasilien', Argentina:'Argentinien', 'South Korea':'Südkorea', 'United States':'USA', Morocco:'Marokko', 'Ivory Coast':'Elfenbeinküste', Cameroon:'Kamerun', Slovakia:'Slowakei', Slovenia:'Slowenien', Greece:'Griechenland', Scotland:'Schottland', Ireland:'Irland', Finland:'Finnland', Iceland:'Island', Albania:'Albanien', Canada:'Kanada', Australia:'Australien', Colombia:'Kolumbien', Mexico:'Mexiko', Algeria:'Algerien', Tunisia:'Tunesien', Egypt:'Ägypten', Georgia:'Georgien', Romania:'Rumänien', Bulgaria:'Bulgarien', Luxembourg:'Luxemburg', Ukraine:'Ukraine', Japan:'Japan', England:'England', Portugal:'Portugal' };
const POS = { Forward:'Sturm', Midfielder:'Mittelfeld', Defender:'Abwehr', Goalkeeper:'Tor' };
const COMP = [[/2\. Bundesliga/, '2. Bundesliga'], [/Bundesliga/, 'Bundesliga'], [/German Cup/, 'DFB-Pokal'], [/Champions League/, 'Champions League'], [/Europa League/, 'Europa League'], [/Conference League/, 'Conference League'], [/Premier League/, 'Premier League'], [/Nations League/, 'Nations League'], [/World Cup Qual/, 'WM-Quali'], [/World Cup/, 'WM'], [/Friendly/, 'Testspiele']];
async function spieler(arg) {
  if (!arg) return 'Schreib den Namen dazu, z. B. /spieler Musiala';
  const found = await json(`${WEB}search?query=${encodeURIComponent(arg)}&limit=25&type=player`);
  const soccer = (found.items ?? []).filter(i => i.sport === 'soccer');
  // Spieler aus deutschen Wettbewerben zuerst, dann der Rest.
  const it = soccer.find(i => /^ger\./.test(i.defaultLeagueSlug ?? i.league ?? '')) ?? soccer[0];
  if (!it) return `Keinen Spieler zu „${html(arg)}“ gefunden.`;
  const slug = it.defaultLeagueSlug || it.league || 'ger.1';
  const [info, over] = await Promise.all([json(`${WEB}sports/soccer/${slug}/athletes/${it.id}`), json(`${WEB}sports/soccer/${slug}/athletes/${it.id}/overview`).catch(() => null)]);
  const a = info.athlete ?? {}, ft = /(\d+)'\s*(\d+)/.exec(a.displayHeight ?? '');
  const head = [POS[a.position?.displayName] ?? a.position?.displayName, a.jersey ? `Nr. ${a.jersey}` : '', a.team?.displayName].filter(Boolean).join(' · ');
  const body = [a.age ? `${a.age} Jahre` : '', ft ? `${Math.round(ft[1] * 30.48 + ft[2] * 2.54)} cm` : '', LAND[a.citizenship] ?? a.citizenship ?? ''].filter(Boolean).join(' · ');
  const st = over?.statistics, names = st?.names ?? [], v = (sp, k) => { const i = names.indexOf(k); return i < 0 ? null : Number(sp.stats?.[i] ?? 0); };
  const keeper = a.position?.abbreviation === 'G';
  const lines = (st?.splits ?? []).filter(sp => sp.stats?.length).map(sp => {
    const comp = String(sp.displayName ?? '').replace(/^\d{4}(-\d{2})?\s+/, ''), name = COMP.find(([re]) => re.test(comp))?.[1] ?? comp;
    const parts = keeper ? [`${v(sp, 'starts') ?? 0}× Startelf`, v(sp, 'saves') != null ? `${v(sp, 'saves')} Paraden` : '', v(sp, 'cleanSheet') != null ? `${v(sp, 'cleanSheet')}× zu null` : '']
      : [`${v(sp, 'totalGoals') ?? 0} ${v(sp, 'totalGoals') === 1 ? 'Tor' : 'Tore'}`, `${v(sp, 'goalAssists') ?? 0} ${v(sp, 'goalAssists') === 1 ? 'Vorlage' : 'Vorlagen'}`, `${v(sp, 'starts') ?? 0}× Startelf`];
    return `${html(name)}: ${parts.filter(Boolean).join(', ')}`;
  });
  const lg = slug === 'ger.2' ? 'bl2' : slug === 'uefa.champions' ? 'cl' : 'bl1';
  return [`👤 <b>${html(a.displayName ?? it.displayName)}</b>`, html(head), html(body), '', lines.length ? '<b>Diese Saison</b>' : '', ...lines, '', `<a href="${PAGE}#${lg}/spieler/${it.id}">Mehr auf der Seite</a>`].filter((l, i, arr) => l !== '' || arr[i - 1] !== '').join('\n');
}

async function heute() {
  const ymd = process.env.TAG ?? new Date().toLocaleDateString('sv-SE', { timeZone:TZ }).replace(/-/g, '');   // TAG nur zum Testen
  const leagues = [['ger.1', '1. Bundesliga'], ['ger.2', '2. Bundesliga'], ['ger.dfb_pokal', 'DFB-Pokal'], ['uefa.champions', 'Champions League']];
  const boards = await Promise.all(leagues.map(([l]) => json(`https://site.api.espn.com/apis/site/v2/sports/soccer/${l}/scoreboard?dates=${ymd}`).catch(() => null)));
  const out = ['📅 <b>Fußball heute</b>'];
  boards.forEach((b, i) => {
    const events = (b?.events ?? []).sort((x, y) => new Date(x.date) - new Date(y.date));
    if (!events.length) return;
    out.push('', `<b>${leagues[i][1]}</b>`);
    for (const e of events) {
      const c = e.competitions[0], home = c.competitors.find(x => x.homeAway === 'home'), away = c.competitors.find(x => x.homeAway === 'away');
      const st = (e.status ?? c.status)?.type ?? {}, h = html(home.team.shortDisplayName), a = html(away.team.shortDisplayName);
      if (st.state === 'pre') out.push(`${time(new Date(e.date))}  ${h} – ${a}`);
      else if (st.state === 'in') out.push(`🔴 ${html((e.status ?? c.status).displayClock ?? 'live')}  ${h} <b>${home.score}:${away.score}</b> ${a}`);
      else out.push(`Ende  ${h} ${home.score}:${away.score} ${a}${home.shootoutScore != null && away.shootoutScore != null ? ` (${home.shootoutScore}:${away.shootoutScore} i. E.)` : /AET/.test(st.name ?? '') ? ' (n. V.)' : ''}`);
    }
  });
  if (out.length === 1) out.push('Heute spielt niemand in der 1. und 2. Liga, im DFB-Pokal oder in der Champions League. Mit /naechstes siehst du, wann dein Verein wieder dran ist.');
  return out.join('\n');
}

// Antwort auf einen Befehl, oder null, wenn der Befehl hier nicht behandelt wird.
export async function answer(cmd, arg, abo) {
  const c = cmd.toLowerCase().replace(/@.*$/, '');
  try {
    if (c === '/tabelle') return await tabelle(arg);
    if (c === '/naechstes' || c === '/nächstes' || c === '/naechste' || c === '/verein') return await naechstes(arg, abo);
    if (c === '/heute' || c === '/live') return await heute();
    if (c === '/spieler') return await spieler(arg);
    if (c === '/hilfe' || c === '/help') return HELP;
  } catch (e) {
    console.log(`Befehl ${c} fehlgeschlagen: ${e.message}`);
    return 'Die Fußball-Daten sind gerade nicht erreichbar. Versuch es in ein paar Minuten noch einmal.';
  }
  return null;
}

if (process.argv[1]?.endsWith('befehle.mjs')) {
  const [cmd = '/hilfe', ...rest] = process.argv.slice(2);
  console.log(await answer(cmd, rest.join(' '), process.env.VEREIN ? { n:process.env.VEREIN } : null));
}
