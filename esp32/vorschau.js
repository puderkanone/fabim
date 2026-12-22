// Bedienbare Vorschau der Bundesliga-Tafel: gleicher Aufbau und gleiche Farben wie bundesliga-tafel/src/main.cpp,
// Daten live von OpenLigaDB. Tippen wie auf dem Gerät: links oben oder langer Druck = Menü, sonst nächste Ansicht.
(() => {
  const cv = document.getElementById('tafel'), say = document.getElementById('tafel-text');
  const g = cv.getContext('2d'), S = 3;
  cv.width = 320 * S; cv.height = 240 * S; g.scale(S, S);
  const rgb = c => `rgb(${Math.round((c >> 11) * 255 / 31)},${Math.round((c >> 5 & 63) * 255 / 63)},${Math.round((c & 31) * 255 / 31)})`;
  const BG = 0x0841, INK = 0xFFFF, MUTED = 0x9CF3, LINE = 0x2945, ACCENT = 0xE8C4, LIVE = 0x07E0, FAV = 0x3186, GOAL = 0x0320, YELLOW = 0xFFE0;
  const mem = { get:(k, d) => { try { return JSON.parse(localStorage.getItem('tafel-' + k)) ?? d; } catch { return d; } }, set:(k, v) => { try { localStorage.setItem('tafel-' + k, JSON.stringify(v)); } catch {} } };
  const ascii = s => String(s ?? '').replace(/ä/g, 'ae').replace(/ö/g, 'oe').replace(/ü/g, 'ue').replace(/Ä/g, 'Ae').replace(/Ö/g, 'Oe').replace(/Ü/g, 'Ue').replace(/ß/g, 'ss').normalize('NFD').replace(/[^\x20-\x7e]/g, '');
  const st = { view:'day', league:mem.get('liga', 'bl1'), fav:mem.get('verein', 0), sound:true, onlyFav:false, light:0, rotate:true, rows:[], games:[], plan:[], group:'', msg:'Lade Daten ...', stand:null, overlay:null, touched:0 };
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
        text(fresh ? 'TOR' : live ? 'live' : m.done ? 'Ende' : dayText(m.at), 4, y + 3, 2, fresh ? YELLOW : live ? LIVE : MUTED);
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
    pick() {
      header('Verein waehlen', '');
      if (!st.rows.length) return wait(cup() ? 'Bitte zuerst im Menue die 1. oder 2. Liga waehlen' : st.msg);
      st.rows.slice(0, 18).forEach((r, i) => { const x = i < 9 ? 3 : 162, y = 32 + i % 9 * 23; round(x, y, 155, 21, 4, r.id === st.fav ? ACCENT : LINE); text(r.name, x + 8, y + 11, 2, INK, 'left', true); });
    },
    home() {
      header('Menue', hm(new Date()), false);
      const live = st.games.filter(isLive).length, next = st.games.find(m => !m.done && m.g1 < 0), place = st.rows.findIndex(r => r.id === st.fav) + 1;
      const subs = [live ? `${live} live` : next ? dayText(next.at) : 'Spieltag', cup() ? 'nur Liga' : st.rows[0] ? `1. ${st.rows[0].name}` : 'laedt ...', place ? `${place}. Platz` : 'waehlen', st.plan[0] ? dateText(st.plan[0].at).slice(0, 9) : '-',
        hm(new Date()), cup() ? 'DFB-Pokal' : st.league === 'bl2' ? '2. Liga' : '1. Liga', st.onlyFav ? 'nur Verein' : 'alle Spiele', st.sound ? 'an' : 'aus', ['nachts aus', 'hell', 'gedimmt'][st.light], st.rotate ? 'automatisch' : 'aus', 'Probe-Tor', 'WLAN'];
      NAMES.forEach((name, i) => {
        const x = tx(i), y = ty(i), c = tileColor(i);
        round(x, y, 74, 65, 8, c); icon(i, x + 37, y + 18, c);
        text(name, x + 37, y + 42, 2, INK, 'center', true);
        text(subs[i].length > 12 ? subs[i].slice(0, 11) + '.' : subs[i], x + 37, y + 57, 1, INK, 'center', true);
      });
      if (live) disc(tx(0) + 65, ty(0) + 9, 4, LIVE);
    },
  };
  const NAMES = ['Live', 'Tabelle', 'Verein', 'Plan', 'Uhr', 'Liga', 'Tore', 'Ton', 'Licht', 'Wechsel', 'Test', 'Optionen'];
  const tx = i => 3 + i % 4 * 80, ty = i => 33 + Math.floor(i / 4) * 69;
  const tileColor = i => [ACCENT, 0x1B7A, 0xD3A0, 0x0410, 0x4A6D, 0x0400, st.onlyFav ? 0xD3A0 : 0x780F, st.sound ? 0x780F : LINE, st.light === 2 ? LINE : 0x9320, st.rotate ? 0x4A69 : LINE, 0x4208, 0x4208][i];
  function icon(i, x, y, bg) {
    const w = INK, rays = (n, r) => { for (let k = 0; k < 8; k++) disc(x + n * Math.cos(k * .785), y + n * Math.sin(k * .785), r, w); };
    [() => { ring(x, y, 11.5, 2, w); disc(x, y, 6, w); },
      () => { for (let k = 0; k < 4; k++) { rect(x - 13, y - 11 + k * 6, 4, 4, w); rect(x - 6, y - 11 + k * 6, 19, 4, w); } },
      () => { round(x - 11, y - 12, 22, 14, 3, w); tri(w, x - 11, y, x + 11, y, x, y + 13); },
      () => { round(x - 12, y - 10, 24, 22, 3, w); rect(x - 9, y - 4, 18, 13, bg); rect(x - 7, y - 13, 3, 6, w); rect(x + 4, y - 13, 3, 6, w); rect(x - 6, y - 1, 5, 4, w); rect(x + 2, y + 3, 5, 4, w); },
      () => { ring(x, y, 11, 2, w); rect(x - 1, y - 7, 2, 8, w); rect(x, y, 6, 2, w); },
      () => { ring(x, y, 12.5, 2, w); text(cup() ? 'P' : st.league === 'bl2' ? '2' : '1', x, y + 1, 4, w, 'center', true); },
      () => { g.strokeStyle = rgb(w); g.lineWidth = 2; g.strokeRect(x - 13, y - 10, 26, 20); disc(x + 3, y + 3, 5, w); },
      () => { rect(x - 13, y - 4, 7, 9, w); tri(w, x - 8, y, x + 1, y - 11, x + 1, y + 11); if (st.sound) { rect(x + 6, y - 4, 1, 9, w); rect(x + 11, y - 8, 1, 17, w); } else { g.strokeStyle = rgb(w); g.lineWidth = 1.2; g.beginPath(); g.moveTo(x + 5, y - 5); g.lineTo(x + 14, y + 5); g.moveTo(x + 14, y - 5); g.lineTo(x + 5, y + 5); g.stroke(); } },
      () => { if (!st.light) { disc(x, y, 11, w); disc(x + 6, y - 4, 10, bg); } else { disc(x, y, 6, w); rays(11, 1.3); } },
      () => { ring(x, y, 10, 3, w); rect(x + 2, y - 13, 13, 10, bg); tri(w, x + 2, y - 15, x + 2, y - 5, x + 9, y - 10); },
      () => { ring(x, y, 11.5, 2, w); rect(x - 2, y - 2, 4, 9, w); rect(x - 2, y - 7, 4, 4, w); },
      () => { rays(11, 3); disc(x, y, 9, w); disc(x, y, 4, bg); }][i]();
  }
  function table(page) {
    header(page ? 'Tabelle 10-18' : 'Tabelle 1-9', stand());
    if (!st.rows.length) return wait(cup() ? 'Im Pokal gibt es keine Tabelle' : st.msg);
    text('Sp', 220, 31, 1, MUTED, 'right'); text('Diff', 262, 31, 1, MUTED, 'right'); text('Pkt', 312, 31, 1, MUTED, 'right');
    st.rows.slice(page * 9, page * 9 + 9).forEach((r, k) => {
      const i = page * 9 + k, y = 41 + k * 22, pos = i + 1, bl2 = st.league === 'bl2';
      rect(0, y, 320, 21, r.id === st.fav ? FAV : BG);
      rect(0, y, 4, 21, bl2 ? (pos <= 2 ? LIVE : pos === 3 ? 0xFD20 : pos === 16 ? 0xFDB8 : pos >= 17 ? 0xF800 : BG) : pos <= 4 ? 0x249F : pos <= 6 ? 0xFD20 : pos === 16 ? 0xFDB8 : pos >= 17 ? 0xF800 : BG);
      text(`${pos}.`, 34, y + 3, 2, INK, 'right'); text(r.name, 42, y + 3, 2, INK);
      text(r.sp, 220, y + 3, 2, MUTED, 'right'); text((r.diff > 0 ? '+' : '') + r.diff, 262, y + 3, 2, MUTED, 'right'); text(r.pts, 312, y + 3, 2, INK, 'right');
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
      st.rows = rows.map(r => ({ id:r.teamInfoId, name:name(r), sp:r.matches, diff:r.goalDiff, pts:r.points }));
      st.games = games.map(m => {
        const best = [5, 4, 2].map(t => m.matchResults.find(r => r.resultTypeID === t)).find(Boolean), last = m.goals.at(-1), at = new Date(m.matchDateTimeUTC);
        const run = !m.matchIsFinished && at < Date.now();
        return { at, done:m.matchIsFinished, home:name(m.team1), away:name(m.team2), hid:m.team1.teamId, aid:m.team2.teamId,
          g1:m.matchIsFinished && best ? best.pointsTeam1 : run ? last?.scoreTeam1 ?? 0 : -1, g2:m.matchIsFinished && best ? best.pointsTeam2 : run ? last?.scoreTeam2 ?? 0 : -1 };
      }).sort((a, b) => a.at - b.at);
      st.msg = 'Keine Spiele gefunden';
    } catch { if (my !== turn) return; st.msg = 'Keine Verbindung zu OpenLigaDB'; }
    await loadPlan(); describe();
  }
  async function loadPlan() {
    const id = st.fav; if (!id) { st.plan = []; return; }
    try {
      const list = await api(`getmatchesbyteamid/${id}/0/10`);
      if (id !== st.fav) return;
      st.plan = list.filter(m => new Date(m.matchDateTimeUTC) > Date.now() && !m.matchIsFinished).sort((a, b) => a.matchDateTimeUTC < b.matchDateTimeUTC ? -1 : 1).slice(0, 5)
        .map(m => ({ at:new Date(m.matchDateTimeUTC), home:name(m.team1), away:name(m.team2), atHome:m.team1.teamId === id, comp:({ bl1:'Liga', bl2:'Liga', dfb:'Pokal', ucl:'CL' })[m.leagueShortcut] ?? '' }));
    } catch { st.plan = []; }
  }

  // ---------- Bedienung ----------
  const LABEL = { day:'Spieltag', table1:'Tabelle Platz 1 bis 9', table2:'Tabelle Platz 10 bis 18', fav:'Mein Verein', plan:'Spielplan', clock:'Uhr', pick:'Verein wählen', home:'Menü' };
  function describe() {
    const top = st.view === 'table1' && st.rows.length ? ': ' + st.rows.slice(0, 3).map((r, i) => `${i + 1}. ${r.name}, ${r.pts} Punkte`).join('; ') : '';
    say.textContent = st.overlay ? `${st.overlay.title} ${st.overlay.line}` : `Ansicht: ${LABEL[st.view]}${top}`;
    document.querySelectorAll('[data-tafel]').forEach(b => b.setAttribute('aria-pressed', !st.overlay && (b.dataset.tafel === st.view || (b.dataset.tafel === 'table1' && st.view === 'table2'))));
  }
  const show = v => { st.overlay = null; st.view = v; st.touched = Date.now(); draw(); describe(); };
  const ORDER = () => ['day', ...(cup() ? [] : ['table1', 'table2']), 'fav', 'plan', 'clock'];
  function goal() {
    const row = st.rows.find(r => r.id === st.fav), m = st.games.find(x => row && (x.hid === st.fav || x.aid === st.fav)) ?? st.games[0];
    const home = !row || !m || m.hid === st.fav;
    st.overlay = { title:'TOR!', line:m ? `${m.home}  ${home ? '1:0' : '0:1'}  ${m.away}` : 'Dortmund  1:0  Mainz', sub:'Nr. 9  63. Min  (Probe)', bg:0x0560, blink:!matchMedia('(prefers-reduced-motion: reduce)').matches, until:Date.now() + 6000 };
    if (m) { m.goalAt = Date.now(); m.goalHome = home; }
    st.touched = Date.now(); draw(); describe();
  }
  function tile(i) {
    if (i < 5) return show(['day', cup() ? 'day' : 'table1', st.fav ? 'fav' : 'pick', 'plan', 'clock'][i]);
    if (i === 5) { st.league = { bl1:'bl2', bl2:'dfb', dfb:'bl1' }[st.league]; mem.set('liga', st.league); st.rows = []; st.games = []; st.msg = 'Lade Daten ...'; load(); }
    else if (i === 6) st.onlyFav = !st.onlyFav;
    else if (i === 7) st.sound = !st.sound;
    else if (i === 8) st.light = (st.light + 1) % 3;
    else if (i === 9) st.rotate = !st.rotate;
    else if (i === 10) return goal();
    st.touched = Date.now(); draw();
  }
  function tap(x, y) {
    if (st.overlay) return show('day');
    if (st.view === 'home') { const i = NAMES.findIndex((_, k) => x >= tx(k) && x < tx(k) + 74 && y >= ty(k) && y < ty(k) + 65); return i >= 0 ? tile(i) : undefined; }
    if (y < 32 && x < 110) return show('home');
    if (st.view === 'fav' && x > 240 && y < 64) return show('pick');
    if (st.view === 'pick') {
      const i = (x < 160 ? 0 : 9) + Math.floor((y - 32) / 23), r = y >= 32 && st.rows[i];
      if (r) { st.fav = r.id; mem.set('verein', r.id); st.plan = []; loadPlan().then(describe); show('fav'); }
      return;
    }
    const o = ORDER(), i = o.indexOf(st.view); show(o[(i + (x < 160 && y > 32 ? o.length - 1 : 1)) % o.length]);
  }
  let hold = 0, held = false;
  cv.addEventListener('pointerdown', () => { held = false; hold = setTimeout(() => { held = true; show('home'); }, 700); });
  for (const e of ['pointerup', 'pointerleave', 'pointercancel']) cv.addEventListener(e, () => clearTimeout(hold));
  cv.addEventListener('click', e => { if (held) { held = false; return; } const b = cv.getBoundingClientRect(); tap((e.clientX - b.left) / b.width * 320, (e.clientY - b.top) / b.height * 240); });
  cv.addEventListener('contextmenu', e => e.preventDefault());
  document.querySelectorAll('[data-tafel]').forEach(b => b.addEventListener('click', () => b.dataset.tafel === 'goal' ? goal() : show(b.dataset.tafel)));

  setInterval(() => {
    if (document.hidden) return;
    if (st.rotate && !st.overlay && !['home', 'pick'].includes(st.view) && Date.now() - st.touched > 20000) { const o = ORDER().filter(v => st.fav || (v !== 'fav' && v !== 'plan')); show(o[(o.indexOf(st.view) + 1) % o.length]); }
    draw();
  }, 450);
  setInterval(() => { if (!document.hidden) load(); }, 60000);
  st.touched = Date.now(); draw(); describe(); load();

  fetch('firmware/version.json', { cache:'no-store' }).then(r => r.json()).then(v => {
    document.getElementById('fw').textContent = `Aktuell: Version ${v.build} vom ${new Date(v.date).toLocaleDateString('de-DE', { day:'numeric', month:'long', year:'numeric' })}`;
  }).catch(() => {});
})();
