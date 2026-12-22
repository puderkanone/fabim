// Bedienbare Vorschau der Bundesliga-Tafel: gleicher Aufbau und gleiche Farben wie bundesliga-tafel/src/main.cpp,
// Daten live von OpenLigaDB und ESPN. Tippen wie auf dem Gerät: links oben = Menü, ein Spiel = Aufstellung, sonst nächste Ansicht.
(() => {
  const cv = document.getElementById('tafel'), say = document.getElementById('tafel-text');
  const g = cv.getContext('2d'), S = 3;
  cv.width = 320 * S; cv.height = 240 * S; g.scale(S, S);
  const rgb = c => `rgb(${Math.round((c >> 11) * 255 / 31)},${Math.round((c >> 5 & 63) * 255 / 63)},${Math.round((c & 31) * 255 / 31)})`;
  const BG = 0x0841, INK = 0xFFFF, MUTED = 0x9CF3, LINE = 0x2945, ACCENT = 0xE8C4, LIVE = 0x07E0, FAV = 0x3186, GOAL = 0x0320, YELLOW = 0xFFE0;
  const mem = { get:(k, d) => { try { return JSON.parse(localStorage.getItem('tafel-' + k)) ?? d; } catch { return d; } }, set:(k, v) => { try { localStorage.setItem('tafel-' + k, JSON.stringify(v)); } catch {} } };
  const ascii = s => String(s ?? '').replace(/ä/g, 'ae').replace(/ö/g, 'oe').replace(/ü/g, 'ue').replace(/Ä/g, 'Ae').replace(/Ö/g, 'Oe').replace(/Ü/g, 'Ue').replace(/ß/g, 'ss').normalize('NFD').replace(/[^\x20-\x7e]/g, '');
  const st = { view:'day', league:mem.get('liga', 'bl1'), fav:mem.get('verein', 0), sound:true, onlyFav:false, light:0, rotate:true, rows:[], games:[], plan:[], group:'', msg:'Lade Daten ...', stand:null, overlay:null, touched:0, konf:null, line:null };
  if (!['bl1', 'bl2', 'dfb'].includes(st.league)) st.league = 'bl1';

  // ---------- Zeichnen ----------
  const font = f => f === 1 ? '600 8.5px Arial, sans-serif' : f === 2 ? '500 13.5px Arial, sans-serif' : f === 4 ? '500 21px Arial, sans-serif' : f === 7 ? '700 48px "Courier New", monospace' : `700 ${f}px Arial, sans-serif`;
  const width = (t, f) => { g.font = font(f); return g.measureText(t).width; };
  const text = (t, x, y, f, c, align = 'left', mid = false) => {
    g.font = font(f); g.fillStyle = rgb(c); g.textAlign = align; g.textBaseline = 'middle';
    const h = f === 1 ? 8 : f === 2 ? 16 : f === 4 ? 24 : 0;
    g.fillText(String(t), x, mid ? y : y + h / 2);
  };
  const rect = (x, y, w, h, c) => { g.fillStyle = rgb(c); g.fillRect(x, y, w, h); };
  const round = (x, y, w, h, r, c) => { g.fillStyle = rgb(c); g.beginPath(); g.roundRect(x, y, w, h, r); g.fill(); };
  const disc = (x, y, r, c) => { g.fillStyle = rgb(c); g.beginPath(); g.arc(x, y, r, 0, 7); g.fill(); };
  const ring = (x, y, r, w, c) => { g.strokeStyle = rgb(c); g.lineWidth = w; g.beginPath(); g.arc(x, y, r, 0, 7); g.stroke(); };
  const tri = (c, ...p) => { g.fillStyle = rgb(c); g.beginPath(); g.moveTo(p[0], p[1]); g.lineTo(p[2], p[3]); g.lineTo(p[4], p[5]); g.fill(); };
  const fit = (t, x, y, max, c, align = 'center') => text(t, x, y, width(t, 4) <= max ? 4 : 2, c, align, align === 'center');
  const two = n => String(n).padStart(2, '0');
  const hm = d => `${two(d.getHours())}:${two(d.getMinutes())}`;
  const WD = ['So', 'Mo', 'Di', 'Mi', 'Do', 'Fr', 'Sa'], DAYS = ['Sonntag', 'Montag', 'Dienstag', 'Mittwoch', 'Donnerstag', 'Freitag', 'Samstag'];
  const dayText = d => `${WD[d.getDay()]} ${hm(d)}`;
  const dateText = d => `${WD[d.getDay()]} ${two(d.getDate())}.${two(d.getMonth() + 1)}. ${hm(d)}`;
  const until = d => {
    const s = (d - Date.now()) / 1000; if (s <= 0) return 'laeuft';
    const dd = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60);
    return dd >= 3 ? `in ${dd} Tagen` : `in ${dd ? dd + ' T ' : ''}${h} Std ${m} Min`;
  };
  const cup = () => st.league === 'dfb';
  const isLive = m => !m.done && Date.now() >= m.at && Date.now() < +m.at + 3 * 3600e3;
  const stand = () => st.stand ? `Stand ${hm(st.stand)}` : '';
  const header = (title, right, menu = true) => {
    rect(0, 0, 320, 28, ACCENT);
    if (menu) for (let i = 0; i < 3; i++) rect(7, 7 + i * 6, 15, 3, INK);
    text(title, menu ? 30 : 6, 3, 4, INK); text(right, 314, 6, 2, INK, 'right');
  };
  const wait = t => text(t, 160, 130, 2, MUTED, 'center', true);

  const VIEWS = {
    day() {
      header(st.group || 'Spieltag', stand());
      if (!st.games.length) return wait(st.msg);
      let from = 0; while (st.games.length - from > 9 && st.games[from].done) from++;
      st.games.slice(from, from + 9).forEach((m, i) => {
        const y = 32 + i * 23, live = isLive(m), fresh = m.goalAt && Date.now() - m.goalAt < 90000;
        const bg = fresh ? GOAL : st.fav && (m.hid === st.fav || m.aid === st.fav) ? FAV : BG;
        rect(0, y, 320, 22, bg);
        text(fresh ? 'TOR' : live ? m.clock || 'live' : m.done ? 'Ende' : dayText(m.at), 4, y + 3, 2, fresh ? YELLOW : live ? LIVE : MUTED);
        text(m.home, 150, y + 3, 2, fresh && m.goalHome ? YELLOW : INK, 'right');
        text(m.away, 194, y + 3, 2, fresh && !m.goalHome ? YELLOW : INK);
        text(m.g1 >= 0 ? `${m.g1}:${m.g2}` : '-:-', 172, y + 3, 2, fresh ? YELLOW : live ? LIVE : INK, 'center');
        rect(0, y + 22, 320, 1, LINE);
      });
    },
    table1() { table(0); }, table2() { table(1); },
    fav() {
      header('Mein Verein', stand());
      round(252, 33, 64, 24, 5, LINE); text('aendern', 284, 45, 2, INK, 'center', true);
      const i = st.rows.findIndex(r => r.id === st.fav), row = st.rows[i];
      if (!row) { text('Noch kein Verein gewaehlt', 160, 110, 2, INK, 'center', true); return text('Oben rechts auf "aendern" tippen', 160, 140, 2, MUTED, 'center', true); }
      fit(row.name, 8, 36, 236, INK, 'left');
      text(`${i + 1}. Platz  -  ${row.pts} Punkte`, 160, 80, 4, ACCENT, 'center', true);
      const p = st.plan[0]; if (!p) return;
      text('Naechstes Spiel', 160, 116, 2, MUTED, 'center', true); fit(`${p.home}  -  ${p.away}`, 160, 144, 312, INK);
      text(dateText(p.at), 160, 180, 4, ACCENT, 'center', true); text(until(p.at), 160, 212, 2, MUTED, 'center', true);
    },
    plan() {
      header('Spielplan', stand());
      if (!st.plan.length) return wait(st.fav ? 'Keine Spiele in den naechsten Wochen' : 'Erst unter "Verein" einen Verein waehlen');
      st.plan.forEach((p, i) => {
        const y = 32 + i * 41;
        text(dateText(p.at), 8, y, 2, i ? MUTED : ACCENT); text(p.comp, 312, y, 2, MUTED, 'right');
        text(p.atHome ? 'gegen' : 'bei', 8, y + 19, 2, INK); text(p.atHome ? p.away : p.home, 56, y + 15, 4, INK); rect(0, y + 38, 320, 1, LINE);
      });
    },
    clock() {
      const n = new Date(); header(`${DAYS[n.getDay()]}, ${two(n.getDate())}.${two(n.getMonth() + 1)}.`, '');
      text(hm(n), 160, 96, 92, INK, 'center', true);
      const p = st.plan[0] ?? st.games.find(m => m.at > n); if (!p) return;
      text(`Naechstes Spiel ${until(p.at)}`, 160, 164, 2, MUTED, 'center', true); fit(`${p.home}  -  ${p.away}`, 160, 190, 312, INK); text(`${dateText(p.at)} Uhr`, 160, 220, 2, ACCENT, 'center', true);
    },
    konf() {
      const k = st.konf;
      header('Konferenz', k ? (k.length > 9 ? `+${k.length - 9} weitere` : stand()) : '');
      if (!k?.length) return wait(k ? 'Heute keine Spiele' : 'Lade Spiele ...');
      const fav = teamKey(st.rows.find(r => r.id === st.fav)?.name ?? '');
      k.slice(0, 9).forEach((e, i) => {
        const y = 32 + i * 23, live = e.state === 'L', known = live || e.state === 'E';
        rect(0, y, 320, 22, fav && (e.hn.includes(fav) || e.an.includes(fav)) ? FAV : BG);
        text(live ? e.clock : e.state === 'E' ? 'Ende' : e.state === 'X' ? 'abgesagt' : hm(e.at), 4, y + 3, 2, live ? LIVE : MUTED);
        text(e.home, 150, y + 3, 2, INK, 'right'); text(e.away, 194, y + 3, 2, INK);
        text(known ? `${e.g1}:${e.g2}` : '-:-', 172, y + 3, 2, live ? LIVE : INK, 'center'); rect(0, y + 22, 320, 1, LINE);
      });
    },
    line() {
      const l = st.line, t = l.teams?.[l.side], WHITE = INK;
      rect(0, 0, 320, 28, ACCENT); tri(WHITE, 6, 14, 16, 6, 16, 22);
      text(`${t?.name || l.names[l.side]}  ${t?.formation ?? ''}`, 26, 14, 2, WHITE, 'left', true); text(l.score ?? '', 314, 14, 2, WHITE, 'right', true);
      for (let i = 0; i < 8; i++) rect(i * 40, 28, 40.5, 188, i % 2 ? 0x1B65 : 0x12C3);
      g.strokeStyle = rgb(0xBDF7); g.lineWidth = 1;
      g.strokeRect(3.5, 31.5, 313, 181); g.strokeRect(3.5, 80.5, 31, 83); g.strokeRect(285.5, 80.5, 31, 83);
      g.beginPath(); g.moveTo(160.5, 31); g.lineTo(160.5, 213); g.stroke(); ring(160.5, 122, 22, 1, 0xBDF7);
      if (!t?.players.length) return text(l.teams ? 'Aufstellung noch nicht da' : l.msg, 160, 96, 2, WHITE, 'center', true);
      const cols = [[], [], [], [], [], []];
      t.players.filter(p => p.start).forEach(p => cols[posLine(p.pos)].push(p));
      const used = cols.filter(c => c.length), step = used.length > 1 ? 264 / (used.length - 1) : 0;
      used.forEach((c, k) => c.sort((a, b) => posSide(a.pos) - posSide(b.pos)).forEach((p, i) => {
        const x = 28 + step * k, y = 26 + 180 * (i + 1) / (c.length + 1);
        disc(x, y, 10, p.out ? 0x7BEF : l.side ? 0xC2A0 : 0x1B7A); ring(x, y, 10, 1, WHITE); text(p.nr, x, y + 1, 2, WHITE, 'center', true);
        let n = p.name; while (n.length > 2 && width(n, 1) > step - 4) n = n.slice(0, -1); text(n, x, y + 15, 1, WHITE, 'center', true);
        for (let q = 0; q < Math.min(p.goals, 3); q++) { disc(x + 10 + q * 6, y - 8, 3, WHITE); ring(x + 10 + q * 6, y - 8, 3, .8, 0); }
        if (p.red || p.yellow) rect(x - 15, y - 11, 5, 7, p.red ? 0xF800 : YELLOW);
        if (p.out) tri(0xF800, x + 7, y + 4, x + 14, y + 4, x + 10, y + 9);
      }));
      const subs = t.players.some(p => p.in), words = ((subs ? 'Ein: ' : 'Bank: ') + t.players.filter(p => !p.start && (!subs || p.in)).map(p => `${p.nr} ${p.name}${p.goals ? '(T)' : ''}`).join(', ')).split(' ');
      rect(0, 216, 320, 24, BG);
      for (let r = 0; r < 2 && words.length; r++) { let s = words.shift(); while (words.length && width(`${s} ${words[0]}`, 1) <= 312) s += ' ' + words.shift(); text(s, 4, 219 + r * 11, 1, subs ? LIVE : MUTED); }
    },
    pick() {
      header('Verein waehlen', '');
      if (!st.rows.length) return wait(cup() ? 'Bitte zuerst im Menue die 1. oder 2. Liga waehlen' : st.msg);
      st.rows.slice(0, 18).forEach((r, i) => { const x = i < 9 ? 3 : 162, y = 32 + i % 9 * 23; round(x, y, 155, 21, 4, r.id === st.fav ? ACCENT : LINE); text(r.name, x + 8, y + 11, 2, INK, 'left', true); });
    },
    home() {
      header('Menue', hm(new Date()), false);
      const live = st.games.filter(isLive).length, next = st.games.find(m => !m.done && m.g1 < 0), place = st.rows.findIndex(r => r.id === st.fav) + 1;
      const subs = [live ? `${live} live` : next ? dayText(next.at) : 'Spieltag', st.konf?.some(e => e.state === 'L') ? 'live' : 'heute', cup() ? 'nur Liga' : st.rows[0] ? `1. ${st.rows[0].name}` : 'laedt ...', place ? `${place}. Platz` : 'waehlen', st.plan[0] ? dateText(st.plan[0].at).slice(0, 9) : '-',
        hm(new Date()), cup() ? 'DFB-Pokal' : st.league === 'bl2' ? '2. Liga' : '1. Liga', st.onlyFav ? 'nur Verein' : 'alle Spiele', st.sound ? 'an' : 'aus', ['nachts aus', 'hell', 'gedimmt'][st.light], st.rotate ? 'automatisch' : 'aus', 'WLAN'];
      NAMES.forEach((name, i) => {
        const x = tx(i), y = ty(i), c = tileColor(i);
        round(x, y, 74, 65, 8, c); icon(i, x + 37, y + 18, c);
        text(name, x + 37, y + 42, 2, INK, 'center', true);
        text(subs[i].length > 12 ? subs[i].slice(0, 11) + '.' : subs[i], x + 37, y + 57, 1, INK, 'center', true);
      });
      if (live) disc(tx(0) + 65, ty(0) + 9, 4, LIVE);
    },
  };
  const NAMES = ['Live', 'Konferenz', 'Tabelle', 'Verein', 'Plan', 'Uhr', 'Liga', 'Tore', 'Ton', 'Licht', 'Wechsel', 'Optionen'];
  const tx = i => 3 + i % 4 * 80, ty = i => 33 + Math.floor(i / 4) * 69;
  const tileColor = i => [ACCENT, 0x9009, 0x1B7A, 0xD3A0, 0x0410, 0x4A6D, 0x0400, st.onlyFav ? 0xD3A0 : 0x780F, st.sound ? 0x780F : LINE, st.light === 2 ? LINE : 0x9320, st.rotate ? 0x4A69 : LINE, 0x4208][i];
  function icon(i, x, y, bg) {
    const w = INK, rays = (n, r) => { for (let k = 0; k < 8; k++) disc(x + n * Math.cos(k * .785), y + n * Math.sin(k * .785), r, w); };
    [() => { ring(x, y, 11.5, 2, w); disc(x, y, 6, w); },
      () => { for (let k = 0; k < 4; k++) round(x - 13 + k % 2 * 14, y - 11 + (k >> 1) * 12, 12, 10, 2, w); },
      () => { for (let k = 0; k < 4; k++) { rect(x - 13, y - 11 + k * 6, 4, 4, w); rect(x - 6, y - 11 + k * 6, 19, 4, w); } },
      () => { round(x - 11, y - 12, 22, 14, 3, w); tri(w, x - 11, y, x + 11, y, x, y + 13); },
      () => { round(x - 12, y - 10, 24, 22, 3, w); rect(x - 9, y - 4, 18, 13, bg); rect(x - 7, y - 13, 3, 6, w); rect(x + 4, y - 13, 3, 6, w); rect(x - 6, y - 1, 5, 4, w); rect(x + 2, y + 3, 5, 4, w); },
      () => { ring(x, y, 11, 2, w); rect(x - 1, y - 7, 2, 8, w); rect(x, y, 6, 2, w); },
      () => { ring(x, y, 12.5, 2, w); text(cup() ? 'P' : st.league === 'bl2' ? '2' : '1', x, y + 1, 4, w, 'center', true); },
      () => { g.strokeStyle = rgb(w); g.lineWidth = 2; g.strokeRect(x - 13, y - 10, 26, 20); disc(x + 3, y + 3, 5, w); },
      () => { rect(x - 13, y - 4, 7, 9, w); tri(w, x - 8, y, x + 1, y - 11, x + 1, y + 11); if (st.sound) { rect(x + 6, y - 4, 1, 9, w); rect(x + 11, y - 8, 1, 17, w); } else { g.strokeStyle = rgb(w); g.lineWidth = 1.2; g.beginPath(); g.moveTo(x + 5, y - 5); g.lineTo(x + 14, y + 5); g.moveTo(x + 14, y - 5); g.lineTo(x + 5, y + 5); g.stroke(); } },
      () => { if (!st.light) { disc(x, y, 11, w); disc(x + 6, y - 4, 10, bg); } else { disc(x, y, 6, w); rays(11, 1.3); } },
      () => { ring(x, y, 10, 3, w); rect(x + 2, y - 13, 13, 10, bg); tri(w, x + 2, y - 15, x + 2, y - 5, x + 9, y - 10); },
      () => { rays(11, 3); disc(x, y, 9, w); disc(x, y, 4, bg); }][i]();
  }
  // Blitztabelle wie auf der Tafel: laufende und gerade beendete Spiele einrechnen, die offiziell noch fehlen
  function blitz() {
    const list = st.rows.map(r => ({ ...r })), by = new Map(list.map(r => [r.id, r]));
    let on = false;
    for (const m of st.games) {
      const h = by.get(m.hid), a = by.get(m.aid);
      if (m.official || m.g1 < 0 || !h || !a || st.rows.find(r => r.id === m.hid).sp >= st.groupNo || st.rows.find(r => r.id === m.aid).sp >= st.groupNo) continue;
      h.sp++; a.sp++; h.diff += m.g1 - m.g2; a.diff += m.g2 - m.g1; h.goals += m.g1; a.goals += m.g2;
      if (m.g1 > m.g2) h.pts += 3; else if (m.g1 < m.g2) a.pts += 3; else { h.pts++; a.pts++; }
      h.live = a.live = !m.done; on = true;
    }
    return { on, list:on ? list.sort((x, y) => y.pts - x.pts || y.diff - x.diff || y.goals - x.goals) : list };
  }
  function table(page) {
    const b = blitz();
    header(`${b.on ? 'Blitz' : 'Tabelle'} ${page ? '10-18' : '1-9'}`, stand());
    if (!st.rows.length) return wait(cup() ? 'Im Pokal gibt es keine Tabelle' : st.msg);
    text('Sp', 220, 31, 1, MUTED, 'right'); text('Diff', 262, 31, 1, MUTED, 'right'); text('Pkt', 312, 31, 1, MUTED, 'right');
    b.list.slice(page * 9, page * 9 + 9).forEach((r, k) => {
      const i = page * 9 + k, y = 41 + k * 22, pos = i + 1, bl2 = st.league === 'bl2';
      rect(0, y, 320, 21, r.id === st.fav ? FAV : BG);
      rect(0, y, 4, 21, bl2 ? (pos <= 2 ? LIVE : pos === 3 ? 0xFD20 : pos === 16 ? 0xFDB8 : pos >= 17 ? 0xF800 : BG) : pos <= 4 ? 0x249F : pos <= 6 ? 0xFD20 : pos === 16 ? 0xFDB8 : pos >= 17 ? 0xF800 : BG);
      text(`${pos}.`, 34, y + 3, 2, INK, 'right'); text(r.name, 42, y + 3, 2, INK);
      text(r.sp, 220, y + 3, 2, MUTED, 'right'); text((r.diff > 0 ? '+' : '') + r.diff, 262, y + 3, 2, MUTED, 'right'); text(r.pts, 312, y + 3, 2, r.live ? LIVE : INK, 'right');
    });
  }
  function draw() {
    const o = st.overlay;
    if (o && Date.now() > o.until) { st.overlay = null; st.view = 'day'; describe(); }
    if (st.overlay) {
      rect(0, 0, 320, 240, o.bg);
      text(o.title, 160, 64, 44, INK, 'center', true); fit(o.line, 160, 130, 300, INK); text(o.sub, 160, 172, 2, INK, 'center', true);
      if (o.blink && Math.floor(Date.now() / 450) % 2) { g.strokeStyle = '#fff'; g.lineWidth = 8; g.strokeRect(4, 4, 312, 232); }
      return;
    }
    rect(0, 0, 320, 240, BG); VIEWS[st.view]();
  }

  // ---------- Daten ----------
  const api = p => fetch('https://api.openligadb.de/' + p).then(r => { if (!r.ok) throw new Error(r.status); return r.json(); });
  const name = t => ascii(t.shortName || t.teamName);
  const season = () => { const d = new Date(); return d.getMonth() >= 6 ? d.getFullYear() : d.getFullYear() - 1; };
  let turn = 0;
  async function load() {
    const my = ++turn, league = st.league;
    try {
      const [grp, rows] = await Promise.all([api('getcurrentgroup/' + league), league === 'dfb' ? [] : api(`getbltable/${league}/${season()}`)]);
      const games = await api(`getmatchdata/${league}/${season()}/${grp.groupOrderID}`);
      if (my !== turn) return;
      st.group = ascii(grp.groupName); st.stand = new Date();
      st.rows = rows.map(r => ({ id:r.teamInfoId, name:name(r), sp:r.matches, diff:r.goalDiff, pts:r.points, goals:r.goals })); st.groupNo = grp.groupOrderID;
      st.games = games.map(m => {
        const best = [5, 4, 2].map(t => m.matchResults.find(r => r.resultTypeID === t)).find(Boolean), last = m.goals.at(-1), at = new Date(m.matchDateTimeUTC);
        const run = !m.matchIsFinished && at < Date.now();
        return { at, done:m.matchIsFinished, official:m.matchIsFinished, home:name(m.team1), away:name(m.team2), hid:m.team1.teamId, aid:m.team2.teamId,
          g1:m.matchIsFinished && best ? best.pointsTeam1 : run ? last?.scoreTeam1 ?? 0 : -1, g2:m.matchIsFinished && best ? best.pointsTeam2 : run ? last?.scoreTeam2 ?? 0 : -1 };
      }).sort((a, b) => a.at - b.at);
      st.msg = 'Keine Spiele gefunden'; await mergeLive(st.games, lgIdx());
    } catch { if (my !== turn) return; st.msg = 'Keine Verbindung zu OpenLigaDB'; }
    await loadPlan(); describe();
  }
  async function loadPlan() {
    const id = st.fav; if (!id) { st.plan = []; return; }
    try {
      const list = await api(`getmatchesbyteamid/${id}/0/10`);
      if (id !== st.fav) return;
      const real = m => /^(bl1|bl2|dfb|ucl|uel|uecl)(\d{4})?$/i.exec(m.leagueShortcut ?? '')?.[1].toLowerCase();   // keine privaten Ligen, keine Frauenteams
      st.plan = list.filter(m => real(m) && new Date(m.matchDateTimeUTC) > Date.now() && !m.matchIsFinished).sort((a, b) => a.matchDateTimeUTC < b.matchDateTimeUTC ? -1 : 1).filter((m, i, all) => !i || all[i - 1].matchDateTimeUTC !== m.matchDateTimeUTC).slice(0, 5)
        .map(m => ({ at:new Date(m.matchDateTimeUTC), home:name(m.team1), away:name(m.team2), atHome:m.team1.teamId === id, comp:({ bl1:'Liga', bl2:'2. Liga', dfb:'Pokal', ucl:'CL', uel:'EL', uecl:'ECL' })[real(m)] }));
    } catch { st.plan = []; }
  }

  // ---------- ESPN: Live-Stände, Konferenz, Aufstellungen (gleiche Zuordnung wie in der Firmware) ----------
  const SLUG = ['ger.1', 'ger.2', 'ger.dfb_pokal'], lgIdx = () => cup() ? 2 : st.league === 'bl2' ? 1 : 0;
  const norm = s => ascii(s).toLowerCase().replace(/([aou])e/g, '$1');
  const teamKey = s => { const n = norm(s), a = [['hsv', 'hamb'], ['s04', 'scha'], ['koln', 'colo'], ['gladbach', 'glad'], ['bayern', 'bayern']].find(x => n.startsWith(x[0])); return a ? a[1] : (n.match(/[a-z]{4,}/)?.[0] ?? '').slice(0, 4); };
  const stamp = d => `${d.getFullYear()}${two(d.getMonth() + 1)}${two(d.getDate())}`;
  const espn = (lg, path) => fetch(`https://site.api.espn.com/apis/site/v2/sports/soccer/${SLUG[lg]}/${path}`).then(r => { if (!r.ok) throw new Error(r.status); return r.json(); });
  const espnDay = async (lg, day) => (await espn(lg, 'scoreboard?dates=' + day)).events.map(e => {
    const s = e.status.type, c = Object.fromEntries(e.competitions[0].competitors.map(t => [t.homeAway, t])), all = t => norm(`${t.team.displayName} ${t.team.shortDisplayName}`);
    return { id:e.id, lg, at:new Date(e.date), state:s.state === 'in' ? 'L' : s.state !== 'post' ? 'V' : s.completed ? 'E' : 'X', clock:s.shortDetail === 'HT' ? 'HZ' : e.status.displayClock,
      home:ascii(c.home.team.shortDisplayName), away:ascii(c.away.team.shortDisplayName), hn:all(c.home), an:all(c.away), g1:+c.home.score, g2:+c.away.score };
  });
  const findEspn = (list, m) => { const h = teamKey(m.home), a = teamKey(m.away); return list.filter(e => Math.abs(e.at - m.at) <= 18e5).map(e => [(h && e.hn.includes(h) ? 1 : 0) + (a && e.an.includes(a) ? 1 : 0), e]).filter(x => x[0]).sort((x, y) => y[0] - x[0])[0]?.[1]; };
  async function mergeLive(games, lg) {
    const open = games.filter(m => !m.done && m.at < Date.now() && Date.now() - m.at < 5 * 864e5);
    for (const day of new Set(open.map(m => stamp(m.at)))) try {
      const list = await espnDay(lg, day);
      for (const m of open) { const e = stamp(m.at) === day && findEspn(list, m); if (e && 'LE'.includes(e.state)) Object.assign(m, { g1:e.g1, g2:e.g2, done:e.state === 'E', clock:e.clock }); }
    } catch {}
  }
  async function loadKonf() {
    const parts = await Promise.allSettled([0, 1, 2].map(lg => espnDay(lg, stamp(new Date()))));
    const rank = e => e.state === 'L' ? 0 : e.state === 'V' ? 1 : 2;
    st.konf = parts.flatMap(p => p.value ?? []).sort((a, b) => rank(a) - rank(b) || a.at - b.at); draw();
  }
  const posLine = p => p === 'G' || p === 'GK' ? 0 : p.includes('B') || p === 'D' || p.startsWith('CD') || p === 'SW' ? 1 : p.startsWith('DM') ? 2 : /^(AM|LW|RW)/.test(p) ? 4 : /^(F|CF|ST|LF|RF)/.test(p) ? 5 : 3;
  const posSide = p => /-.$/.test(p) ? { L:1, R:3 }[p.at(-1)] ?? 2 : p[0] === 'L' ? 0 : p[0] === 'R' ? 4 : 2;
  async function openLine(lg, id, m, side) {
    const l = st.line = { side, names:[m.home, m.away], msg:'Lade Aufstellung ...', back:st.view }; show('line');
    try {
      id ??= findEspn(await espnDay(lg, stamp(m.at)), m)?.id;
      if (!id) throw 0;
      const d = await espn(lg, 'summary?event=' + id), c = d.header.competitions[0], s = c.status.type, g = Object.fromEntries(c.competitors.map(t => [t.homeAway, t.score]));
      l.score = s.state === 'pre' ? '' : `${g.home}:${g.away} ${s.state === 'post' ? 'Ende' : s.shortDetail === 'HT' ? 'HZ' : c.status.displayClock}`;
      l.teams = ['home', 'away'].map(w => { const r = d.rosters?.find(x => x.homeAway === w), stat = (p, n) => p.stats?.find(x => x.name === n)?.value ?? 0;
        return { name:ascii(r?.team.shortDisplayName), formation:r?.formation ?? '', players:(r?.roster ?? []).map(p => ({ nr:p.jersey ?? '', name:ascii(p.athlete.lastName || p.athlete.shortName).slice(0, 15), pos:p.position?.abbreviation ?? '', start:p.starter, in:p.subbedIn, out:p.subbedOut, goals:stat(p, 'totalGoals'), yellow:stat(p, 'yellowCards'), red:stat(p, 'redCards') })) }; });
    } catch { l.msg = 'Keine Daten fuer dieses Spiel'; }
    if (st.line === l) { draw(); describe(); }
  }

  // ---------- Bedienung ----------
  const LABEL = { day:'Spieltag', table1:'Tabelle Platz 1 bis 9', table2:'Tabelle Platz 10 bis 18', fav:'Mein Verein', plan:'Spielplan', clock:'Uhr', pick:'Verein wählen', home:'Menü', konf:'Konferenz', line:'Aufstellung' };
  function describe() {
    const top = st.view === 'line' ? ` ${st.line.teams?.[st.line.side].name || st.line.names[st.line.side]}` : st.view === 'table1' && st.rows.length ? ': ' + st.rows.slice(0, 3).map((r, i) => `${i + 1}. ${r.name}, ${r.pts} Punkte`).join('; ') : '';
    say.textContent = st.overlay ? `${st.overlay.title} ${st.overlay.line}` : `Ansicht: ${LABEL[st.view]}${top}`;
    document.querySelectorAll('[data-tafel]').forEach(b => b.setAttribute('aria-pressed', !st.overlay && (b.dataset.tafel === st.view || (b.dataset.tafel === 'table1' && st.view === 'table2'))));
  }
  const show = v => { if (v === 'konf' && st.view !== 'line') loadKonf(); st.overlay = null; st.view = v; st.touched = Date.now(); draw(); describe(); };
  const ORDER = () => ['day', ...(cup() ? [] : ['table1', 'table2']), 'fav', 'plan', 'clock'];
  function goal() {
    const row = st.rows.find(r => r.id === st.fav), m = st.games.find(x => row && (x.hid === st.fav || x.aid === st.fav)) ?? st.games[0];
    const home = !row || !m || m.hid === st.fav;
    st.overlay = { title:'TOR!', line:m ? `${m.home}  ${home ? '1:0' : '0:1'}  ${m.away}` : 'Dortmund  1:0  Mainz', sub:'Nr. 9  63. Min  (Probe)', bg:0x0560, blink:!matchMedia('(prefers-reduced-motion: reduce)').matches, until:Date.now() + 6000 };
    if (m) { m.goalAt = Date.now(); m.goalHome = home; }
    st.touched = Date.now(); draw(); describe();
  }
  function tile(i) {
    if (i < 6) return show(['day', 'konf', cup() ? 'day' : 'table1', st.fav ? 'fav' : 'pick', 'plan', 'clock'][i]);
    if (i === 6) { st.league = { bl1:'bl2', bl2:'dfb', dfb:'bl1' }[st.league]; mem.set('liga', st.league); st.rows = []; st.games = []; st.msg = 'Lade Daten ...'; load(); }
    else if (i === 7) st.onlyFav = !st.onlyFav;
    else if (i === 8) st.sound = !st.sound;
    else if (i === 9) st.light = (st.light + 1) % 3;
    else if (i === 10) st.rotate = !st.rotate;
    st.touched = Date.now(); draw();
  }
  function tap(x, y) {
    if (st.overlay) return show('day');
    if (st.view === 'home') { const i = NAMES.findIndex((_, k) => x >= tx(k) && x < tx(k) + 74 && y >= ty(k) && y < ty(k) + 65); return i >= 0 ? tile(i) : undefined; }
    if (st.view === 'line') { if (y < 30) return show(st.line.back); st.line.side = 1 - st.line.side; return show('line'); }
    if (y < 30) return show('home');
    const row = Math.floor((y - 32) / 23), side = x > 172 ? 1 : 0;
    if (st.view === 'konf') { const e = row >= 0 && row < 9 && st.konf?.[row]; return e ? openLine(e.lg, e.id, e, side) : undefined; }
    if (st.view === 'day' && row >= 0 && row < 9) { let from = 0; while (st.games.length - from > 9 && st.games[from].done) from++; const m = st.games[from + row]; if (m) return openLine(lgIdx(), null, m, side); }
    if (st.view === 'fav' && x > 240 && y < 64) return show('pick');
    if (st.view === 'pick') {
      const i = (x < 160 ? 0 : 9) + Math.floor((y - 32) / 23), r = y >= 32 && st.rows[i];
      if (r) { st.fav = r.id; mem.set('verein', r.id); st.plan = []; loadPlan().then(describe); show('fav'); }
      return;
    }
    const o = ORDER(), i = o.indexOf(st.view); show(o[(i + (x < 160 ? o.length - 1 : 1)) % o.length]);
  }
  let hold = 0, held = false;
  cv.addEventListener('pointerdown', () => { held = false; hold = setTimeout(() => { held = true; show('home'); }, 700); });
  for (const e of ['pointerup', 'pointerleave', 'pointercancel']) cv.addEventListener(e, () => clearTimeout(hold));
  cv.addEventListener('click', e => { if (held) { held = false; return; } const b = cv.getBoundingClientRect(); tap((e.clientX - b.left) / b.width * 320, (e.clientY - b.top) / b.height * 240); });
  cv.addEventListener('contextmenu', e => e.preventDefault());
  document.querySelectorAll('[data-tafel]').forEach(b => b.addEventListener('click', () => b.dataset.tafel === 'goal' ? goal() : show(b.dataset.tafel)));

  setInterval(() => {
    if (document.hidden) return;
    if (st.rotate && !st.overlay && !['home', 'pick', 'konf', 'line'].includes(st.view) && Date.now() - st.touched > 20000) { const o = ORDER().filter(v => st.fav || (v !== 'fav' && v !== 'plan')); show(o[(o.indexOf(st.view) + 1) % o.length]); }
    draw();
  }, 450);
  setInterval(() => { if (document.hidden) return; load(); if (st.view === 'konf') loadKonf(); }, 60000);
  st.touched = Date.now(); draw(); describe(); load();

  fetch('firmware/version.json', { cache:'no-store' }).then(r => r.json()).then(v => {
    document.getElementById('fw').textContent = `Aktuell: Version ${v.build} vom ${new Date(v.date).toLocaleDateString('de-DE', { day:'numeric', month:'long', year:'numeric' })}`;
  }).catch(() => {});
})();
