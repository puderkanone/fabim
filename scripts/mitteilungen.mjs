// Schickt kurze Fußball-Mitteilungen über ntfy.sh (kostenlose App für Android und iPhone).
// Läuft per GitHub Actions nach Zeitplan:
//   Freitag:  wer am Wochenende in der 1. und 2. Bundesliga spielt
//   Montag:   Ergebnisse des Wochenendes und die Tabellenspitze der 1. Bundesliga
//   Dienstag: Champions-League-Spiele der Woche
// Aufruf: node scripts/mitteilungen.mjs [wochenende|ergebnisse|cl] [--probe]
//   --probe zeigt die Mitteilung nur an und schickt nichts.

const BASE = 'fb-25nfudw3zi';
const PAGE = 'https://puderkanone.github.io/fabim/';
const TZ = 'Europe/Berlin';

const args = process.argv.slice(2);
const probe = args.includes('--probe');
const now = process.env.NOW ? new Date(process.env.NOW) : new Date();   // NOW nur zum Testen
const weekday = now.toLocaleDateString('en-US', { timeZone:TZ, weekday:'short' });
const kind = args.find(a => !a.startsWith('--')) || { Fri:'wochenende', Mon:'ergebnisse', Tue:'cl' }[weekday];
if (!kind) { console.log(`Heute (${weekday}) ist nichts geplant.`); process.exit(0); }

const season = now.getUTCMonth() >= 6 ? now.getUTCFullYear() : now.getUTCFullYear() - 1;
const day = d => d.toLocaleDateString('de-DE', { timeZone:TZ, weekday:'short' }).replace('.', '');
const time = d => d.toLocaleTimeString('de-DE', { timeZone:TZ, hour:'2-digit', minute:'2-digit' });
const name = t => t.shortName || t.teamName;
const final = m => m.matchResults?.find(r => r.resultTypeID === 2);

async function json(url) {
  const res = await fetch(url);
  if (!res.ok) throw new Error(`${url} antwortet mit ${res.status}`);
  return res.json();
}
const games = league => json(`https://api.openligadb.de/getmatchdata/${league}/${season}`);

async function send(suffix, title, lines, tags) {
  const message = lines.join('\n');
  console.log(`--- ${BASE}-${suffix}: ${title}\n${message}\n`);
  if (probe) return;
  const res = await fetch('https://ntfy.sh/', {
    method:'POST',
    headers:{ 'Content-Type':'application/json' },
    body:JSON.stringify({ topic:`${BASE}-${suffix}`, title, message, tags, click:PAGE })
  });
  if (!res.ok) throw new Error(`ntfy antwortet mit ${res.status}`);
}

// Spiele zwischen jetzt und in vier Tagen, nach Anstoß sortiert, mit Tag und Uhrzeit.
function upcoming(list, days = 4) {
  const end = now.getTime() + days * 864e5;
  return list.filter(m => { const t = new Date(m.matchDateTimeUTC).getTime(); return t > now.getTime() && t < end; })
    .sort((a, b) => new Date(a.matchDateTimeUTC) - new Date(b.matchDateTimeUTC));
}
function schedule(list) {
  return list.map(m => { const d = new Date(m.matchDateTimeUTC); return `${day(d)} ${time(d)}  ${name(m.team1)} – ${name(m.team2)}`; });
}

if (kind === 'wochenende') {
  const [bl1, bl2] = await Promise.all([games('bl1'), games('bl2')]);
  const a = upcoming(bl1), b = upcoming(bl2);
  if (!a.length && !b.length) { console.log('Am Wochenende spielt niemand.'); process.exit(0); }
  const lines = [];
  if (a.length) lines.push(`1. Bundesliga, ${a[0].group.groupName}:`, ...schedule(a));
  if (b.length) lines.push('', `2. Bundesliga, ${b[0].group.groupName}:`, ...schedule(b));
  await send('wochenende', 'Das Fußball-Wochenende', lines, ['soccer']);
}

if (kind === 'ergebnisse') {
  const [bl1, table] = await Promise.all([games('bl1'), json(`https://api.openligadb.de/getbltable/bl1/${season}`)]);
  const from = now.getTime() - 4 * 864e5;
  const done = bl1.filter(m => m.matchIsFinished && final(m) && new Date(m.matchDateTimeUTC).getTime() > from)
    .sort((a, b) => new Date(a.matchDateTimeUTC) - new Date(b.matchDateTimeUTC));
  if (!done.length) { console.log('Keine neuen Ergebnisse.'); process.exit(0); }
  const lines = [`${done[0].group.groupName}:`, ...done.map(m => `${name(m.team1)} ${final(m).pointsTeam1}:${final(m).pointsTeam2} ${name(m.team2)}`),
    '', 'Tabellenspitze:', ...table.slice(0, 4).map((t, i) => `${i + 1}. ${t.shortName || t.teamName}  ${t.points} Pkt.`)];
  await send('ergebnisse', 'Ergebnisse 1. Bundesliga', lines, ['soccer', 'trophy']);
}

if (kind === 'cl') {
  const ymd = d => d.toLocaleDateString('sv-SE', { timeZone:TZ }).replace(/-/g, '');
  const days = [0, 1, 2].map(i => ymd(new Date(now.getTime() + i * 864e5)));
  const boards = await Promise.all(days.map(d => json(`https://site.api.espn.com/apis/site/v2/sports/soccer/uefa.champions/scoreboard?dates=${d}`)));
  const events = boards.flatMap(b => b.events ?? []).filter(e => new Date(e.date) > now)
    .sort((a, b) => new Date(a.date) - new Date(b.date));
  if (!events.length) { console.log('Diese Woche keine Champions League.'); process.exit(0); }
  const german = /bayern|dortmund|leverkusen|leipzig|frankfurt|stuttgart|freiburg|wolfsburg|gladbach|union|bremen|mainz|hoffenheim|hamburg/i;
  const lines = events.map(e => {
    const c = e.competitions[0].competitors, home = c.find(x => x.homeAway === 'home'), away = c.find(x => x.homeAway === 'away');
    const d = new Date(e.date), star = [home, away].some(x => german.test(x.team.displayName)) ? ' ★' : '';
    return `${day(d)} ${time(d)}  ${home.team.shortDisplayName} – ${away.team.shortDisplayName}${star}`;
  });
  await send('cl', 'Champions League diese Woche', [...lines, '', '★ mit deutschem Verein'], ['soccer', 'star']);
}
