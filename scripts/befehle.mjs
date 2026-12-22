// Antworten des Bots auf Fragen: /heute, /naechstes, /spieltag, /tabelle, /torjaeger, /spieler, /hilfe,
// auf die Knöpfe unter dem Schreibfeld und auf einfache Namen wie „Bayern“ oder „Musiala“.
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

// Antworten eine Minute lang wiederverwenden. Bremst ein Dienst (429) oder stolpert er (5xx), noch einmal versuchen.
const kept = new Map();
export async function json(url, ms = 60e3) {
  const old = kept.get(url);
  if (old && Date.now() - old.time < ms) return old.body;
  let res;
  for (let i = 0; i < 2; i++) {
    res = await fetch(url, { signal:AbortSignal.timeout(15000) });
    if (res.status !== 429 && res.status < 500) break;
    if (!i) await new Promise(r => setTimeout(r, 2500));
  }
  if (!res.ok) throw new Error(`${new URL(url).host} antwortet mit ${res.status}`);
  const body = await res.json();
  if (kept.size > 40) kept.clear();
  kept.set(url, { time:Date.now(), body });
  return body;
}
const table = league => json(`https://api.openligadb.de/getbltable/${league}/${seasonOf(new Date())}`);
const games = league => json(`https://api.openligadb.de/getmatchdata/${league}/${seasonOf(new Date())}`);

export const HELP = [
  '<b>Das kann ich:</b>',
  '/heute – Spiele von heute, mit Live-Stand',
  '/naechstes – die nächsten Spiele deines Vereins, auch im Pokal (oder z. B. /naechstes Bayern)',
  '/spieltag – Ergebnisse und Termine, /spieltag 2 für die 2. Liga, /spieltag 12 für den 12. Spieltag',
  '/tabelle – Tabelle, /tabelle 2 für die 2. Liga',
  '/torjaeger – beste Torschützen und Vorlagengeber, /torjaeger 2 für die 2. Liga',
  '/spieler Name – Steckbrief und Saisonwerte, z. B. /spieler Musiala',
  'Oder schreib einfach einen Namen, z. B. Bayern oder Musiala.',
  '',
  '/test – Testnachricht · /status – dein Abo · /stop – alles aus',
  '',
  `Mitteilungen einrichten: Glocke 🔔 auf ${PAGE}`
].join('\n');

// Knöpfe unter dem Schreibfeld, wie in einer App.
const BUTTONS = { '📅 Heute':'/heute', '⚽ Mein Verein':'/naechstes', '🗓 Spieltag':'/spieltag', '🏆 Tabelle':'/tabelle', '🥇 Torjäger':'/torjaeger', '❓ Hilfe':'/hilfe' };
const keys = Object.keys(BUTTONS);
export const KEYBOARD = { keyboard:[keys.slice(0, 3), keys.slice(3)].map(row => row.map(text => ({ text }))), resize_keyboard:true, is_persistent:true };

// Der Vereinsname im Abo kommt ohne Umlaute und Punkte von der Seite („1 FC Koln“), deshalb beide Seiten vereinfachen.
const loose = s => String(s).toLowerCase().replace(/ß/g, 'ss').normalize('NFD').replace(/[\u0300-\u036f]/g, '').replace(/[^a-z0-9]+/g, ' ').trim();
const isMine = (t, abo) => !!abo?.n && loose(t.teamName) === loose(abo.n);
// Liga aus der Eingabe, sonst die Liga des eigenen Vereins, sonst die 1. Liga.
async function leagueFor(arg, abo) {
  if (/^2\b|zwei|2\.?\s*liga/i.test(arg)) return 'bl2';
  if (/^1\b|erste/i.test(arg) || !abo?.n) return 'bl1';
  return (await table('bl2').catch(() => [])).some(t => isMine(t, abo)) ? 'bl2' : 'bl1';
}
async function tabelle(arg, abo) {
  const league = await leagueFor(arg, abo), rows = await table(league);
  const width = Math.max(...rows.map(t => short(t).length));
  const lines = rows.map((t, i) => `${isMine(t, abo) ? '»' : ' '}${String(i + 1).padStart(2)}. ${short(t).padEnd(width)} ${String(t.matches).padStart(2)} ${(t.goalDiff > 0 ? '+' : '') + t.goalDiff}`.padEnd(width + 14) + String(t.points).padStart(3));
  return `🏆 <b>Tabelle ${LEAGUE[league]}</b>\n<pre>${html(`     ${'Verein'.padEnd(width)} Sp Diff  Pkt\n${lines.join('\n')}`)}</pre>`;
}

// Ergebnisse und Termine eines Spieltags. Ohne Nummer: der laufende oder letzte, kurz vor dem nächsten schon dieser.
async function spieltag(arg, abo) {
  const nums = (arg.match(/\d+/g) ?? []).map(Number);
  const league = nums[0] > 2 ? await leagueFor('', abo) : await leagueFor(arg, abo);
  const want = nums.find((n, i) => n > 2 || i > 0), list = await games(league), now = Date.now();
  const days = [...new Set(list.map(m => m.group.groupOrderID))].sort((a, b) => a - b);
  const of = d => list.filter(m => m.group.groupOrderID === d).sort((a, b) => new Date(a.matchDateTimeUTC) - new Date(b.matchDateTimeUTC));
  const start = m => new Date(m.matchDateTimeUTC).getTime();
  if (want && !days.includes(want)) return `Den ${want}. Spieltag gibt es nicht (1 bis ${days.at(-1)}).`;
  // Nachholspiele zählen nicht: Es gilt der Spieltag, dessen erstes Spiel am nächsten an heute liegt.
  const begun = days.filter(d => start(of(d)[0]) <= now).at(-1), coming = days.find(d => start(of(d)[0]) > now);
  const running = begun && of(begun).some(m => !m.matchIsFinished && start(m) > now - 3 * 3600e3 && start(m) < now + 2 * 864e5);
  const d = want ?? (begun && (running || !coming || start(of(coming)[0]) - now > 2 * 864e5) ? begun : coming), out = [`🗓 <b>${LEAGUE[league]}, ${d}. Spieltag</b>`];
  let last = '';
  for (const m of of(d)) {
    const k = new Date(m.matchDateTimeUTC), r = m.matchIsFinished && final(m);
    if (day(k) !== last) out.push('', `<b>${last = day(k)}</b>`);
    const mine = isMine(m.team1, abo) || isMine(m.team2, abo), a = html(short(m.team1)), b = html(short(m.team2));
    out.push(`${mine ? '» ' : ''}${r ? `${a} <b>${r.pointsTeam1}:${r.pointsTeam2}</b> ${b}` : `${time(k)}  ${a} – ${b}${start(m) < now ? ' (läuft, siehe /heute)' : ''}`}`);
  }
  if (!want && d === begun && coming && !running) { const k = new Date(of(coming)[0].matchDateTimeUTC); out.push('', `Weiter geht es am ${day(k)}, ${time(k)} Uhr: /spieltag ${coming <= 2 ? `1 ${coming}` : league === 'bl2' ? `2 ${coming}` : coming}`); }
  return out.join('\n');
}

async function torjaeger(arg, abo) {
  const league = await leagueFor(arg, abo);
  const body = await json(`https://site.api.espn.com/apis/site/v2/sports/soccer/${league === 'bl2' ? 'ger.2' : 'ger.1'}/statistics`, 600e3);
  const top = (key, title, one, many) => {
    const list = (body.stats?.find(s => s.name === key)?.leaders ?? []).slice(0, 10);
    if (!list.length) return [];
    // Gleiche Anzahl, gleicher Platz.
    return ['', `<b>${title}</b>`, ...list.map(l => `${list.findIndex(x => x.value === l.value) + 1}. ${html(l.athlete.displayName)} (${html(l.athlete.team?.abbreviation ?? l.athlete.team?.name ?? '')}) <b>${l.value}</b>${l === list[0] ? ` ${l.value === 1 ? one : many}` : ''}`)];
  };
  const lines = [...top('goalsLeaders', 'Tore', 'Tor', 'Tore'), ...top('assistsLeaders', 'Vorlagen', 'Vorlage', 'Vorlagen')];
  return lines.length ? [`🥇 <b>Torjäger ${LEAGUE[league]}</b>`, ...lines].join('\n') : 'Die Torjägerliste ist gerade leer.';
}

const plain = s => loose(String(s).toLowerCase().replace(/ä/g, 'ae').replace(/ö/g, 'oe').replace(/ü/g, 'ue'));
const NICK = { bvb:'dortmund', fcb:'bayern', sge:'frankfurt', svw:'bremen', fca:'augsburg', effzeh:'koeln', fck:'kaiserslautern', fcn:'nuernberg', bmg:'gladbach', schalke:'s04', hamburg:'hsv', hamburger:'hsv' };
// Verein finden: zuerst nach Suchwort, sonst der Verein aus dem Abo.
async function findClub(arg, abo) {
  const [a, b] = await Promise.all([games('bl1'), games('bl2')]);
  const all = [['bl1', a], ['bl2', b]];
  const typed = plain(arg || abo?.n || ''), want = NICK[typed] ?? typed;
  if (!want) return null;
  let best = null;
  for (const [league, list] of all) {
    const teams = new Map(list.flatMap(m => [m.team1, m.team2]).map(t => [t.teamId, t]));
    for (const t of teams.values()) {
      const names = [plain, loose].map(f => f(t.teamName)), text = [plain, loose].map(f => f(`${t.teamName} ${t.shortName}`)).join(' ');   // Köln, Koeln und Koln
      // Genauer Name vor ganzem Wort vor Wortteil, damit „Bayer“ nicht bei Bayern landet.
      const rank = names.includes(want) ? 3 : text.split(' ').includes(want) ? 2 : text.includes(want) ? 1 : 0;
      if (rank > (best?.rank ?? 0)) best = { rank, league, team:t, list };
    }
  }
  return best;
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
  const text = `${cmd} ${arg}`.trim();
  if (BUTTONS[text]) return answer(BUTTONS[text], '', abo);
  const c = cmd.toLowerCase().replace(/@.*$/, '');
  try {
    // Einfacher Text ohne „/“: Verein oder Spieler. Nur kurze Namen, keine ganzen Sätze.
    if (!c.startsWith('/')) {
      if (!/^[\p{L}\d.' -]{3,30}$/u.test(text) || text.split(/\s+/).length > 3 || /^(hallo|hey|moin|servus|danke|test|start|stop|hilfe)\b/i.test(text)) return null;
      if (await findClub(text)) return await naechstes(text, abo);
      const found = await spieler(text);
      return found.startsWith('👤') ? found : null;
    }
    if (c === '/tabelle') return await tabelle(arg, abo);
    if (c === '/spieltag') return await spieltag(arg, abo);
    if (c === '/torjaeger' || c === '/torjäger' || c === '/tore') return await torjaeger(arg, abo);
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
