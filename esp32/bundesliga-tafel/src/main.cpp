// Bundesliga-Tafel für das „Cheap Yellow Display“ (ESP32-2432S028R, 320 × 240, Touch)
//
// Zeigt den aktuellen Spieltag mit Live-Ergebnissen, die Tabelle (zwei Seiten) und „Mein Verein“.
// Bei einem Tor des eigenen Vereins: großer Hinweis, RGB-LED in Vereinsfarbe und Torjubel aus dem Lautsprecher.
// Daten: OpenLigaDB (frei, ohne Konto). Einrichtung (WLAN, Liga, Verein) über ein eigenes WLAN „Bundesliga-Tafel“.
//
// Bedienung: rechts antippen = nächste Ansicht, links antippen = vorherige.
// Einstellungen zurücksetzen: beim Einschalten die BOOT-Taste 3 Sekunden gedrückt halten.

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <time.h>
#include <initializer_list>
#include "certs.h"

// ---------- Anschlüsse des CYD ----------
#define XPT_CLK 25
#define XPT_MISO 39
#define XPT_MOSI 32
#define XPT_CS 33
#define XPT_IRQ 36
#define LED_R 4
#define LED_G 16
#define LED_B 17
#define SPEAKER 26
#define BOOT_BTN 0

// ---------- Farben ----------
#define C_BG     0x0841   // fast schwarz
#define C_INK    TFT_WHITE
#define C_MUTED  0x9CF3
#define C_LINE   0x2945
#define C_ACCENT 0xE8C4   // Signalrot der Website
#define C_LIVE   0x07E0
#define C_FAV    0x3186   // dezentes Grau-Blau für „Mein Verein“

TFT_eSPI tft;
SPIClass touchSpi(VSPI);
XPT2046_Touchscreen ts(XPT_CS, XPT_IRQ);
Preferences prefs;

String league = "bl1";     // bl1 oder bl2
String favName = "";       // z. B. „Dortmund“
bool soundOn = true;
bool insecure = false;     // nur per Schalter in den Einstellungen (dann steht oben rechts ein „!“)

struct Match {
  uint32_t id;
  char home[16], away[16];
  int homeId, awayId;
  time_t kickoff;
  int g1, g2;               // -1 = noch kein Ergebnis
  bool finished;
  char scorer[24];
  int minute;
};
struct Row { char name[18]; int id, pts, played, diff; };

Match matches[12];
int matchCount = 0;
Row rows[20];
int rowCount = 0;
int groupId = 0;
char groupName[24] = "";
char lastChange[32] = "";
int favId = 0;
String status = "";

enum Screen { S_DAY, S_TABLE1, S_TABLE2, S_FAV, S_COUNT };
int screen = S_DAY;
bool dirty = true;
unsigned long lastCheck = 0, lastTable = 0, lastGroup = 0, lastAuto = 0, touchPause = 0, overlayUntil = 0;

// ---------- Hilfsfunktionen ----------
// Die eingebauten Schriften kennen keine Umlaute: ä → ae usw.
String ascii(const char *s) {
  String o;
  if (!s) return o;
  for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
    if (*p < 0x80) { o += (char)*p; continue; }
    if (*p == 0xC3 && p[1]) {
      unsigned char c = *++p;
      switch (c) {
        case 0xA4: o += "ae"; break; case 0xB6: o += "oe"; break; case 0xBC: o += "ue"; break;
        case 0x84: o += "Ae"; break; case 0x96: o += "Oe"; break; case 0x9C: o += "Ue"; break;
        case 0x9F: o += "ss"; break;
        case 0xA0: case 0xA1: case 0xA2: case 0xA3: o += 'a'; break;
        case 0xA7: o += 'c'; break;
        case 0xA8: case 0xA9: case 0xAA: case 0xAB: o += 'e'; break;
        case 0xAD: case 0xAE: o += 'i'; break;
        case 0xB1: o += 'n'; break;
        case 0xB2: case 0xB3: case 0xB4: case 0xB8: o += 'o'; break;
        case 0xBA: case 0xBB: o += 'u'; break;
        default: o += '?';
      }
      continue;
    }
    while ((p[1] & 0xC0) == 0x80) p++;   // andere Sonderzeichen überspringen
    o += '?';
  }
  return o;
}
String lower(String s) { s.toLowerCase(); return s; }

// ISO-Zeit in UTC („2026-12-18T19:30:00Z“) in Sekunden seit 1970
time_t parseUtc(const char *s) {
  int Y, M, D, h, m, sec = 0;
  if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &sec) < 5) return 0;
  Y -= M <= 2;
  long era = (Y >= 0 ? Y : Y - 399) / 400;
  unsigned yoe = (unsigned)(Y - era * 400);
  unsigned doy = (153 * (M + (M > 2 ? -3 : 9)) + 2) / 5 + D - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  long days = era * 146097 + (long)doe - 719468;
  return (time_t)days * 86400 + h * 3600 + m * 60 + sec;
}
bool timeReady() { return time(nullptr) > 1700000000; }
int season() {
  time_t now = time(nullptr); struct tm t; localtime_r(&now, &t);
  int y = t.tm_year + 1900;
  return t.tm_mon + 1 >= 7 ? y : y - 1;
}
String clockText(time_t t) { struct tm l; localtime_r(&t, &l); char b[8]; strftime(b, sizeof b, "%H:%M", &l); return b; }
String dayText(time_t t) {
  static const char *wd[] = { "So", "Mo", "Di", "Mi", "Do", "Fr", "Sa" };
  struct tm l; localtime_r(&t, &l); char b[16]; snprintf(b, sizeof b, "%s %02d:%02d", wd[l.tm_wday], l.tm_hour, l.tm_min); return b;
}
bool isLive(const Match &m) { time_t now = time(nullptr); return !m.finished && now >= m.kickoff && now < m.kickoff + 3 * 3600; }
bool anyLive() { for (int i = 0; i < matchCount; i++) if (isLive(matches[i])) return true; return false; }

// RGB-LED (auf dem CYD: LOW = an)
void led(bool r, bool g, bool b) { digitalWrite(LED_R, !r); digitalWrite(LED_G, !g); digitalWrite(LED_B, !b); }
// Grobe Vereinsfarbe für die LED
void ledClub(const String &name) {
  String n = lower(name);
  if (n.indexOf("dortmund") >= 0 || n.indexOf("dresden") >= 0 || n.indexOf("braunschweig") >= 0) led(1, 1, 0);
  else if (n.indexOf("bremen") >= 0 || n.indexOf("wolfsburg") >= 0 || n.indexOf("gladbach") >= 0 || n.indexOf("fuerth") >= 0) led(0, 1, 0);
  else if (n.indexOf("schalke") >= 0 || n.indexOf("hoffenheim") >= 0 || n.indexOf("hertha") >= 0 || n.indexOf("hsv") >= 0 || n.indexOf("hamburg") >= 0 || n.indexOf("darmstadt") >= 0 || n.indexOf("bochum") >= 0) led(0, 0, 1);
  else led(1, 0, 0);   // die meisten Vereine sind rot
}

// Töne laufen nebenher (ohne delay), damit Touch und Anzeige nicht hängen.
struct Note { int f, ms; };
Note melody[8];
int melLen = 0, melPos = 0;
unsigned long melNext = 0;
void playMelody(std::initializer_list<Note> notes) {
  if (!soundOn) return;
  melLen = 0; for (const Note &n : notes) if (melLen < 8) melody[melLen++] = n;
  melPos = 0; melNext = 0;
}
void updateSound() {
  if (!melLen || millis() < melNext) return;
  if (melPos >= melLen) { noTone(SPEAKER); melLen = 0; return; }
  noTone(SPEAKER);
  if (melody[melPos].f) tone(SPEAKER, melody[melPos].f);
  melNext = millis() + melody[melPos].ms;
  melPos++;
}
void beep(int f, int ms) { playMelody({ { f, ms } }); }
void goalSound(bool ours) {
  if (ours) playMelody({ { 523, 140 }, { 659, 140 }, { 784, 140 }, { 1047, 220 }, { 0, 60 }, { 784, 140 }, { 1047, 360 } });
  else playMelody({ { 330, 250 }, { 262, 420 } });
}

// ---------- Daten holen ----------
bool fetchJson(const String &path, JsonDocument &doc, JsonDocument &filter) {
  WiFiClientSecure client;
  if (insecure) client.setInsecure(); else client.setCACert(ROOT_CA);
  HTTPClient http;
  http.useHTTP10(true);          // ohne „chunked“, damit ArduinoJson direkt aus dem Datenstrom lesen kann
  http.setTimeout(15000);
  if (!http.begin(client, "https://api.openligadb.de" + path)) { status = "keine Verbindung"; return false; }
  int code = http.GET();
  if (code <= 0) {
    // Ohne gültige Uhrzeit scheitert jede Zertifikatsprüfung; sonst ist es ein echter Verbindungs- oder Zertifikatsfehler.
    status = timeReady() ? "HTTPS-Fehler " + String(code) : "Uhrzeit fehlt";
    http.end(); return false;
  }
  if (code != 200) { status = "Fehler " + String(code); http.end(); return false; }
  DeserializationError err = deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
  http.end();
  if (err) { status = String("Daten: ") + err.c_str(); return false; }
  status = "";
  return true;
}

bool refreshGroup() {
  JsonDocument filter; filter["groupOrderID"] = true; filter["groupName"] = true;
  JsonDocument doc;
  if (!fetchJson("/getcurrentgroup/" + league, doc, filter)) return false;
  int g = doc["groupOrderID"] | 0;
  if (g && g != groupId) { groupId = g; matchCount = 0; lastChange[0] = 0; }   // neuer Spieltag: keine alten Ergebnisse vergleichen
  strlcpy(groupName, ascii(doc["groupName"] | "").c_str(), sizeof groupName);
  return true;
}

void showGoal(const Match &m, bool homeScored);

bool refreshMatches() {
  JsonDocument filter;
  JsonObject f = filter[0].to<JsonObject>();
  f["matchID"] = true; f["matchDateTimeUTC"] = true; f["matchIsFinished"] = true;
  for (const char *t : { "team1", "team2" }) { f[t]["teamId"] = true; f[t]["shortName"] = true; f[t]["teamName"] = true; }
  f["matchResults"][0]["resultTypeID"] = true; f["matchResults"][0]["pointsTeam1"] = true; f["matchResults"][0]["pointsTeam2"] = true;
  f["goals"][0]["scoreTeam1"] = true; f["goals"][0]["scoreTeam2"] = true; f["goals"][0]["goalGetterName"] = true; f["goals"][0]["matchMinute"] = true;
  JsonDocument doc;
  if (!fetchJson("/getmatchdata/" + league + "/" + season() + "/" + groupId, doc, filter)) return false;

  Match old[12]; int oldCount = matchCount;
  memcpy(old, matches, sizeof(Match) * oldCount);
  matchCount = 0;
  for (JsonObject m : doc.as<JsonArray>()) {
    if (matchCount >= 12) break;
    Match &x = matches[matchCount++];
    memset(&x, 0, sizeof x);
    x.id = m["matchID"] | 0;
    x.kickoff = parseUtc(m["matchDateTimeUTC"] | "");
    x.finished = m["matchIsFinished"] | false;
    String h = ascii(m["team1"]["shortName"] | ""), a = ascii(m["team2"]["shortName"] | "");
    if (!h.length()) h = ascii(m["team1"]["teamName"] | "");
    if (!a.length()) a = ascii(m["team2"]["teamName"] | "");
    strlcpy(x.home, h.c_str(), sizeof x.home); strlcpy(x.away, a.c_str(), sizeof x.away);
    x.homeId = m["team1"]["teamId"] | 0; x.awayId = m["team2"]["teamId"] | 0;
    x.g1 = x.g2 = -1;
    for (JsonObject r : m["matchResults"].as<JsonArray>()) if ((int)(r["resultTypeID"] | 0) == 2) { x.g1 = r["pointsTeam1"] | 0; x.g2 = r["pointsTeam2"] | 0; }
    JsonArray goals = m["goals"].as<JsonArray>();
    if (goals.size()) {
      JsonObject g = goals[goals.size() - 1].as<JsonObject>();
      if (!x.finished || x.g1 < 0) { x.g1 = g["scoreTeam1"] | 0; x.g2 = g["scoreTeam2"] | 0; }
      strlcpy(x.scorer, ascii(g["goalGetterName"] | "").c_str(), sizeof x.scorer);
      x.minute = g["matchMinute"] | 0;
    } else if (isLive(x) && x.g1 < 0) { x.g1 = 0; x.g2 = 0; }
    if (!favId && favName.length() && (lower(ascii(m["team1"]["teamName"] | "")).indexOf(lower(favName)) >= 0)) favId = x.homeId;
    if (!favId && favName.length() && (lower(ascii(m["team2"]["teamName"] | "")).indexOf(lower(favName)) >= 0)) favId = x.awayId;
  }
  // nach Anstoß sortieren
  for (int i = 1; i < matchCount; i++) for (int j = i; j > 0 && matches[j].kickoff < matches[j - 1].kickoff; j--) { Match t = matches[j]; matches[j] = matches[j - 1]; matches[j - 1] = t; }

  // Tore seit dem letzten Abruf erkennen
  for (int i = 0; i < matchCount; i++) for (int k = 0; k < oldCount; k++) {
    if (old[k].id != matches[i].id || old[k].g1 < 0 || matches[i].g1 < 0) continue;
    if (matches[i].g1 > old[k].g1) showGoal(matches[i], true);
    else if (matches[i].g2 > old[k].g2) showGoal(matches[i], false);
  }
  return true;
}

bool refreshTable() {
  JsonDocument filter;
  JsonObject f = filter[0].to<JsonObject>();
  f["teamInfoId"] = true; f["shortName"] = true; f["teamName"] = true; f["points"] = true; f["matches"] = true; f["goalDiff"] = true;
  JsonDocument doc;
  if (!fetchJson("/getbltable/" + league + "/" + season(), doc, filter)) return false;
  rowCount = 0;
  for (JsonObject t : doc.as<JsonArray>()) {
    if (rowCount >= 20) break;
    Row &r = rows[rowCount++];
    String n = ascii(t["shortName"] | ""); if (!n.length()) n = ascii(t["teamName"] | "");
    strlcpy(r.name, n.c_str(), sizeof r.name);
    r.id = t["teamInfoId"] | 0; r.pts = t["points"] | 0; r.played = t["matches"] | 0; r.diff = t["goalDiff"] | 0;
    if (!favId && favName.length() && lower(ascii(t["teamName"] | "")).indexOf(lower(favName)) >= 0) favId = r.id;
  }
  return true;
}

// Kleiner Abruf: hat sich am Spieltag etwas geändert? Nur dann alles neu laden.
bool changed() {
  WiFiClientSecure client;
  if (insecure) client.setInsecure(); else client.setCACert(ROOT_CA);
  HTTPClient http; http.setTimeout(10000);
  if (!http.begin(client, "https://api.openligadb.de/getlastchangedate/" + league + "/" + season() + "/" + groupId)) return true;
  int code = http.GET();
  String body = code == 200 ? http.getString() : "";
  http.end();
  if (!body.length() || body == lastChange) return code != 200;   // bei Fehler lieber neu laden
  strlcpy(lastChange, body.c_str(), sizeof lastChange);
  return true;
}

// ---------- Anzeige ----------
void header(const String &title, const String &right) {
  tft.fillRect(0, 0, 320, 28, C_ACCENT);
  tft.setTextColor(TFT_WHITE, C_ACCENT);
  tft.setTextDatum(TL_DATUM); tft.drawString(title, 6, 3, 4);
  tft.setTextDatum(TR_DATUM); tft.drawString(right, 314, 7, 2);
}
String standText() {
  if (status.length()) return status;
  return (insecure ? "! " : "") + String("Stand ") + clockText(time(nullptr));
}

void drawDay() {
  tft.fillScreen(C_BG);
  header(groupName[0] ? groupName : "Spieltag", standText());
  if (!matchCount) { tft.setTextDatum(MC_DATUM); tft.setTextColor(C_MUTED, C_BG); tft.drawString("Lade Spiele ...", 160, 130, 2); return; }
  int y = 32;
  for (int i = 0; i < matchCount && i < 9; i++, y += 23) {
    const Match &m = matches[i];
    bool fav = favId && (m.homeId == favId || m.awayId == favId), live = isLive(m);
    uint16_t bg = fav ? C_FAV : C_BG;
    tft.fillRect(0, y, 320, 22, bg);
    tft.setTextColor(live ? C_LIVE : C_MUTED, bg); tft.setTextDatum(TL_DATUM);
    tft.drawString(live ? "live" : m.finished ? "Ende" : dayText(m.kickoff), 4, y + 3, 2);
    tft.setTextColor(C_INK, bg);
    tft.setTextDatum(TR_DATUM); tft.drawString(m.home, 150, y + 3, 2);
    tft.setTextDatum(TL_DATUM); tft.drawString(m.away, 194, y + 3, 2);
    tft.setTextDatum(TC_DATUM); tft.setTextColor(live ? C_LIVE : C_INK, bg);
    tft.drawString(m.g1 >= 0 ? String(m.g1) + ":" + String(m.g2) : "-:-", 172, y + 3, 2);
    tft.drawFastHLine(0, y + 22, 320, C_LINE);
  }
}

uint16_t zoneColor(int pos) {
  if (league == "bl2") return pos <= 2 ? 0x07E0 : pos == 3 ? 0xFD20 : pos == 16 ? 0xFDB8 : pos >= 17 ? TFT_RED : C_BG;
  return pos <= 4 ? 0x249F : pos <= 6 ? 0xFD20 : pos == 16 ? 0xFDB8 : pos >= 17 ? TFT_RED : C_BG;
}
void drawTable(int page) {
  tft.fillScreen(C_BG);
  header(page ? "Tabelle 10-18" : "Tabelle 1-9", standText());
  if (!rowCount) { tft.setTextDatum(MC_DATUM); tft.setTextColor(C_MUTED, C_BG); tft.drawString("Lade Tabelle ...", 160, 130, 2); return; }
  tft.setTextColor(C_MUTED, C_BG); tft.setTextDatum(TR_DATUM);
  tft.drawString("Sp", 220, 31, 1); tft.drawString("Diff", 262, 31, 1); tft.drawString("Pkt", 312, 31, 1);
  int y = 41;
  for (int i = page * 9; i < rowCount && i < page * 9 + 9; i++, y += 22) {
    const Row &r = rows[i];
    bool fav = favId && r.id == favId;
    uint16_t bg = fav ? C_FAV : C_BG;
    tft.fillRect(0, y, 320, 21, bg);
    tft.fillRect(0, y, 4, 21, zoneColor(i + 1));
    tft.setTextColor(C_INK, bg);
    tft.setTextDatum(TR_DATUM); tft.drawString(String(i + 1) + ".", 34, y + 3, 2);
    tft.setTextDatum(TL_DATUM); tft.drawString(r.name, 42, y + 3, 2);
    tft.setTextDatum(TR_DATUM);
    tft.setTextColor(C_MUTED, bg); tft.drawString(String(r.played), 220, y + 3, 2);
    tft.drawString((r.diff > 0 ? "+" : "") + String(r.diff), 262, y + 3, 2);
    tft.setTextColor(C_INK, bg); tft.drawString(String(r.pts), 312, y + 3, 2);
  }
}

void drawFav() {
  tft.fillScreen(C_BG);
  header("Mein Verein", standText());
  tft.setTextDatum(MC_DATUM);
  if (!favName.length()) {
    tft.setTextColor(C_INK, C_BG); tft.drawString("Noch kein Verein gewaehlt", 160, 100, 2);
    tft.setTextColor(C_MUTED, C_BG); tft.drawString("BOOT-Taste beim Start 3 s halten,", 160, 130, 2); tft.drawString("dann im WLAN-Portal eintragen.", 160, 150, 2);
    return;
  }
  int place = 0; const Row *row = nullptr;
  for (int i = 0; i < rowCount; i++) if (rows[i].id == favId) { place = i + 1; row = &rows[i]; }
  tft.setTextColor(C_INK, C_BG);
  tft.drawString(row ? row->name : favName.c_str(), 160, 52, 4);
  if (row) { tft.setTextColor(C_ACCENT, C_BG); tft.drawString(String(place) + ". Platz  -  " + String(row->pts) + " Punkte", 160, 84, 4); }
  const Match *m = nullptr;
  for (int i = 0; i < matchCount; i++) if (matches[i].homeId == favId || matches[i].awayId == favId) m = &matches[i];
  if (!m) { tft.setTextColor(C_MUTED, C_BG); tft.drawString("An diesem Spieltag kein Spiel", 160, 150, 2); return; }
  tft.setTextColor(C_MUTED, C_BG);
  tft.drawString(isLive(*m) ? "Laeuft gerade" : m->finished ? "Letztes Spiel" : "Naechstes Spiel", 160, 122, 2);
  tft.setTextColor(C_INK, C_BG);
  tft.drawString(String(m->home) + "  -  " + m->away, 160, 148, 4);
  if (m->g1 >= 0) { tft.setTextColor(isLive(*m) ? C_LIVE : C_INK, C_BG); tft.drawString(String(m->g1) + ":" + String(m->g2), 160, 192, 7); }
  else {
    long s = (long)(m->kickoff - time(nullptr)), d = s / 86400, h = (s % 86400) / 3600, mi = (s % 3600) / 60;
    tft.setTextColor(C_ACCENT, C_BG);
    tft.drawString(dayText(m->kickoff) + " Uhr", 160, 180, 4);
    tft.setTextColor(C_MUTED, C_BG);
    tft.drawString(s > 0 ? "in " + (d ? String(d) + " T " : String("")) + String(h) + " Std " + String(mi) + " Min" : "gleich geht's los", 160, 212, 2);
  }
}

void draw() {
  if (screen == S_DAY) drawDay();
  else if (screen == S_TABLE1) drawTable(0);
  else if (screen == S_TABLE2) drawTable(1);
  else drawFav();
  dirty = false;
}

// Tor: großer Hinweis für ein paar Sekunden
void showGoal(const Match &m, bool homeScored) {
  int scorerTeam = homeScored ? m.homeId : m.awayId;
  bool favInvolved = favId && (m.homeId == favId || m.awayId == favId);
  bool ours = favId && scorerTeam == favId;
  uint16_t bg = ours ? 0x0560 : favInvolved ? 0xA000 : 0x18E3;
  tft.fillScreen(bg);
  tft.setTextColor(TFT_WHITE, bg); tft.setTextDatum(MC_DATUM);
  tft.setTextSize(2); tft.drawString(ours ? "TOR!" : favInvolved ? "Gegentor" : "Tor", 160, 60, 4); tft.setTextSize(1);
  tft.drawString(String(m.home) + "  " + String(m.g1) + ":" + String(m.g2) + "  " + m.away, 160, 130, 4);
  if (m.scorer[0]) tft.drawString(String(m.scorer) + (m.minute ? "  " + String(m.minute) + ". Min" : ""), 160, 172, 2);
  if (ours) ledClub(homeScored ? m.home : m.away); else if (favInvolved) led(1, 0, 0); else led(0, 0, 1);
  if (favInvolved || !favId) goalSound(ours || !favId); else beep(880, 80);
  overlayUntil = millis() + (favInvolved ? 15000 : 6000);
}

// ---------- Einrichtung ----------
WiFiManager wm;
WiFiManagerParameter pLeague("liga", "Liga (bl1 oder bl2)", "bl1", 4);
WiFiManagerParameter pFav("verein", "Mein Verein (z. B. Dortmund)", "", 30);
WiFiManagerParameter pSound("ton", "Ton bei Toren (1 = an, 0 = aus)", "1", 2);
WiFiManagerParameter pInsecure("unsicher", "Nur bei Problemen: HTTPS ohne Zertifikatsprüfung (1 = ja, 0 = nein)", "0", 2);

void saveParams() {
  String l = String(pLeague.getValue()); l.trim(); l.toLowerCase();
  league = l == "bl2" ? "bl2" : "bl1";
  favName = String(pFav.getValue()); favName.trim();
  soundOn = String(pSound.getValue()) != "0";
  insecure = String(pInsecure.getValue()) == "1";
  prefs.putString("liga", league); prefs.putString("verein", favName); prefs.putBool("ton", soundOn); prefs.putBool("unsicher", insecure);
  favId = 0;
}
void portalScreen(WiFiManager *) {
  tft.fillScreen(C_BG); header("Einrichtung", "");
  tft.setTextColor(C_INK, C_BG); tft.setTextDatum(TL_DATUM);
  tft.drawString("1. Am Handy mit dem WLAN", 12, 44, 2);
  tft.setTextColor(C_ACCENT, C_BG); tft.drawString("Bundesliga-Tafel", 28, 64, 4);
  tft.setTextColor(C_INK, C_BG);
  tft.drawString("   verbinden.", 12, 94, 2);
  tft.drawString("2. Die Einrichtungsseite oeffnet sich", 12, 120, 2);
  tft.drawString("   (sonst 192.168.4.1 aufrufen).", 12, 140, 2);
  tft.drawString("3. Heim-WLAN waehlen, Passwort,", 12, 166, 2);
  tft.drawString("   Liga und Verein eintragen.", 12, 186, 2);
}

void setup() {
  Serial.begin(115200);
  pinMode(LED_R, OUTPUT); pinMode(LED_G, OUTPUT); pinMode(LED_B, OUTPUT); led(0, 0, 0);
  pinMode(BOOT_BTN, INPUT_PULLUP);
  tft.init(); tft.setRotation(1);   // quer, USB-Anschluss rechts
  touchSpi.begin(XPT_CLK, XPT_MISO, XPT_MOSI, XPT_CS);
  ts.begin(touchSpi); ts.setRotation(1);

  prefs.begin("tafel", false);
  league = prefs.getString("liga", "bl1");
  favName = prefs.getString("verein", "");
  soundOn = prefs.getBool("ton", true);
  insecure = prefs.getBool("unsicher", false);
  pInsecure.setValue(insecure ? "1" : "0", 2);
  pLeague.setValue(league.c_str(), 4); pFav.setValue(favName.c_str(), 30); pSound.setValue(soundOn ? "1" : "0", 2);

  tft.fillScreen(C_BG); header("Bundesliga-Tafel", "");
  tft.setTextColor(C_INK, C_BG); tft.setTextDatum(MC_DATUM); tft.drawString("WLAN wird verbunden ...", 160, 130, 2);

  // BOOT-Taste beim Start gehalten: alles zurücksetzen
  unsigned long t0 = millis(); bool reset = false;
  while (digitalRead(BOOT_BTN) == LOW) { if (millis() - t0 > 3000) { reset = true; break; } delay(20); }
  if (reset) { wm.resetSettings(); prefs.clear(); tft.drawString("Einstellungen geloescht", 160, 160, 2); delay(1500); }

  wm.addParameter(&pLeague); wm.addParameter(&pFav); wm.addParameter(&pSound); wm.addParameter(&pInsecure);
  wm.setSaveParamsCallback(saveParams);
  wm.setAPCallback(portalScreen);
  wm.setConfigPortalTimeout(600);
  wm.setTitle("Bundesliga-Tafel");
  if (!wm.autoConnect("Bundesliga-Tafel")) { ESP.restart(); }

  configTzTime("CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org", "time.google.com");
  tft.fillScreen(C_BG); header("Bundesliga-Tafel", ""); tft.setTextColor(C_INK, C_BG); tft.setTextDatum(MC_DATUM);
  tft.drawString("Uhrzeit wird geholt ...", 160, 130, 2);
  for (int i = 0; i < 100 && !timeReady(); i++) delay(100);
  dirty = true;
}

void handleTouch() {
  static unsigned long last = 0;
  if (!ts.touched() || millis() - last < 350) return;
  last = millis();
  TS_Point p = ts.getPoint();
  int x = map(p.x, 200, 3800, 0, 320);
  if (overlayUntil) { overlayUntil = 0; led(0, 0, 0); dirty = true; return; }
  screen = (screen + (x < 160 ? S_COUNT - 1 : 1)) % S_COUNT;
  touchPause = millis(); dirty = true;
}

void loop() {
  updateSound();
  handleTouch();
  unsigned long now = millis();
  if (WiFi.status() == WL_CONNECTED && timeReady()) {
    if (!groupId || now - lastGroup > 15UL * 60000) { lastGroup = now; if (refreshGroup()) dirty = true; }
    // Während Live-Spielen alle 30 s nachsehen, sonst alle 15 Minuten
    unsigned long every = anyLive() ? 30000UL : 15UL * 60000;
    if (groupId && (!matchCount || now - lastCheck > every)) {
      lastCheck = now;
      if (!matchCount || changed()) { if (refreshMatches()) dirty = true; }
    }
    if (!rowCount || now - lastTable > (anyLive() ? 3UL : 30UL) * 60000) { lastTable = now; if (refreshTable()) dirty = true; }
  } else if (WiFi.status() != WL_CONNECTED) { status = "WLAN weg"; }

  if (overlayUntil) {
    if (now > overlayUntil) { overlayUntil = 0; led(0, 0, 0); dirty = true; }
    else { delay(20); return; }
  }
  // Ansichten wechseln automatisch alle 20 s (nach Antippen 60 s Pause)
  if (now - lastAuto > 20000 && now - touchPause > 60000) { lastAuto = now; screen = (screen + 1) % S_COUNT; dirty = true; }
  static int lastMinute = -1;
  int minute = (int)(time(nullptr) / 60);
  if (minute != lastMinute) { lastMinute = minute; dirty = true; }   // Uhrzeit und Countdown aktuell halten
  if (dirty) draw();
  delay(20);
}
