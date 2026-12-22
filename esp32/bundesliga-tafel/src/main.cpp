// Bundesliga-Tafel für das „Cheap Yellow Display“ (ESP32-2432S028R, 320 × 240, Touch)
//
// Zeigt den aktuellen Spieltag mit Live-Ergebnissen, die Tabelle (zwei Seiten) und „Mein Verein“.
// Bei einem Tor des eigenen Vereins: großer Hinweis, RGB-LED in Vereinsfarbe und Torjubel aus dem Lautsprecher.
// Daten: OpenLigaDB (frei, ohne Konto). Einrichtung (WLAN, Liga, Verein) über ein eigenes WLAN „Bundesliga-Tafel“.
//
// Bedienung: rote Kopfzeile antippen = Menü mit allen Ansichten (wie Apps auf dem Handy),
// rechts antippen = nächste Ansicht, links antippen = vorherige, lange drücken = Gerätetest.
// Ohne WLAN ausprobieren: beim Start den Bildschirm antippen (Demo-Modus).
// Einstellungen zurücksetzen: beim Einschalten die BOOT-Taste 3 Sekunden gedrückt halten.
// Neue Versionen spielt die Tafel selbst über WLAN ein (abschaltbar in der Einrichtung).

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <time.h>
#include <sys/time.h>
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

// ---------- Version (setzt der Bau auf GitHub; selbst gebaut = „dev“) ----------
#ifndef FW_BUILD
#define FW_BUILD 0
#endif
#ifndef FW_VARIANT
#define FW_VARIANT 1
#endif
#define STR2(x) #x
#define STR(x) STR2(x)
const char FW_TAG[] = "Bundesliga-Tafel Build " STR(FW_BUILD);   // prüft der Bau auf GitHub
const char *VARIANT = FW_VARIANT == 2 ? "cyd-usbc" : FW_VARIANT == 3 ? "cyd-st7789" : "cyd";
#define FW_BASE "https://puderkanone.github.io/fabim/esp32/firmware/"
String versionText() { return FW_BUILD ? String(FW_BUILD) : String("dev"); }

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

String league = "bl1";     // bl1, bl2 oder dfb (Pokal)
String favName = "";       // z. B. „Dortmund“
bool soundOn = true;
bool insecure = false;     // nur per Schalter in den Einstellungen (dann steht oben rechts ein „!“)
bool autoUpdate = true;    // einmal am Tag nach einer neuen Version sehen (immer mit Zertifikatsprüfung)
bool demo = false;         // Demo-Modus ohne WLAN
unsigned long demoRestartAt = 0;
String updateState = "", touchMsg = "";
int calX0 = 200, calX1 = 3800, calY0 = 240, calY1 = 3800;   // Touch-Kalibrierung: Rohwerte an den Bildschirmrändern
int calStep = 0, ledStep = 0;
bool rotate = true;        // Ansichten automatisch wechseln (im Menü abschaltbar)
bool onlyFav = false;      // Tor-Hinweis nur bei Spielen des eigenen Vereins
int lightMode = 0;         // 0 = automatisch (nachts dunkel), 1 = immer hell, 2 = gedimmt
bool dimmed = false;       // Bildschirm ist gerade nachts abgedunkelt
bool forceSound = false;   // Gerätetest: Ton auch nachts
#define BL_CHANNEL 7       // PWM für die Hintergrundbeleuchtung (tone() benutzt Kanal 0)
#define C_GOAL 0x0320      // dunkles Grün: Spiel mit frischem Tor
#define GOAL_MARK_MS 180000UL   // so lange bleibt ein Tor im Spieltag markiert

struct Match {
  uint32_t id;
  char home[16], away[16];
  int homeId, awayId;
  time_t kickoff;
  int g1, g2;               // -1 = noch kein Ergebnis
  bool finished;
  char scorer[24];
  int minute;
  unsigned long goalAt;     // millis() des letzten erkannten Tors (0 = keins)
  bool goalHome;
};
struct Row { char name[18]; int id, pts, played, diff; };

#define MAX_MATCH 32       // erste Pokalrunde: 32 Spiele
struct Plan { time_t kickoff; char home[16], away[16]; bool atHome; char comp[8]; };
Plan plan[5];              // die nächsten Spiele des eigenen Vereins, alle Wettbewerbe
int planCount = 0;
Match matches[MAX_MATCH];
int matchCount = 0;
Row rows[20];
int rowCount = 0;
int groupId = 0;
char groupName[24] = "";
char lastChange[32] = "";
int favId = 0;
String status = "";

enum Screen { S_DAY, S_TABLE1, S_TABLE2, S_FAV, S_PLAN, S_CLOCK, S_COUNT, S_TEST, S_HOME, S_PICK };   // ab S_TEST nur auf Wunsch
bool isCup() { return league == "dfb"; }
bool viewOk(int v) { return !(isCup() && (v == S_TABLE1 || v == S_TABLE2)); }   // im Pokal gibt es keine Tabelle
int prevScreen = S_DAY, rotIdx = 0;
unsigned long nextAuto = 0;
int screen = S_DAY;
bool dirty = true;
unsigned long lastCheck = 0, lastTable = 0, lastGroup = 0, lastPlan = 0, retryAt = 0, touchPause = 0, overlayUntil = 0;
bool overlayFav = false, overlayBlink = false;
uint16_t overlayBg = 0;
time_t remindedFor = 0;    // für diesen Anstoß wurde schon erinnert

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
String dateText(time_t t) {
  struct tm l; localtime_r(&t, &l); char b[8]; snprintf(b, sizeof b, "%02d.%02d.", l.tm_mday, l.tm_mon + 1);
  return dayText(t).substring(0, 3) + b + " " + clockText(t);
}
bool isNight() {
  if (demo || !timeReady()) return false;
  time_t now = time(nullptr); struct tm l; localtime_r(&now, &l); return l.tm_hour >= 23 || l.tm_hour < 7;
}
bool nightMode() { return lightMode == 0 && isNight(); }
bool isLive(const Match &m) { time_t now = time(nullptr); return !m.finished && now >= m.kickoff && now < m.kickoff + 3 * 3600; }
bool anyLive() { for (int i = 0; i < matchCount; i++) if (isLive(matches[i])) return true; return false; }

// RGB-LED (auf dem CYD: LOW = an)
void led(bool r, bool g, bool b) { digitalWrite(LED_R, !r); digitalWrite(LED_G, !g); digitalWrite(LED_B, !b); }
// Grobe Vereinsfarbe für die LED
void ledClub(const String &name) {
  String n = lower(name);
  if (n.indexOf("dortmund") >= 0 || n.indexOf("dresden") >= 0 || n.indexOf("braunschweig") >= 0) led(1, 1, 0);
  else if (n.indexOf("bremen") >= 0 || n.indexOf("wolfsburg") >= 0 || n.indexOf("gladbach") >= 0 || n.indexOf("fuerth") >= 0) led(0, 1, 0);
  else if (n.indexOf("schalke") >= 0 || n.indexOf("s04") >= 0 || n.indexOf("hoffenheim") >= 0 || n.indexOf("hertha") >= 0 || n.indexOf("hsv") >= 0 || n.indexOf("hamburg") >= 0 || n.indexOf("darmstadt") >= 0 || n.indexOf("bochum") >= 0) led(0, 0, 1);
  else led(1, 0, 0);   // die meisten Vereine sind rot
}

// Töne laufen nebenher (ohne delay), damit Touch und Anzeige nicht hängen.
struct Note { int f, ms; };
Note melody[8];
int melLen = 0, melPos = 0;
unsigned long melNext = 0;
void playMelody(std::initializer_list<Note> notes) {
  if (!soundOn || (nightMode() && !forceSound)) return;   // nachts bleibt es still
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
  if (g && g != groupId) { groupId = g; matchCount = 0; lastChange[0] = 0; lastCheck = 0; }   // neuer Spieltag: keine alten Ergebnisse vergleichen
  strlcpy(groupName, ascii(doc["groupName"] | "").c_str(), sizeof groupName);
  return true;
}

void showGoal(const Match &m, bool homeScored);
void showFullTime(const Match &m);
void foundFav(int id) { if (!id || favId == id) return; favId = id; lastPlan = 0; if (!demo) prefs.putInt("vereinId", id); }
// Passt der eingetragene Name zum langen oder kurzen Vereinsnamen? („Dortmund“, „HSV“)
bool isFavName(const char *longName, const char *shortName) {
  if (!favName.length()) return false;
  String f = lower(ascii(favName.c_str()));
  return lower(ascii(longName)).indexOf(f) >= 0 || lower(ascii(shortName)) == f;
}
// nach Anstoß sortieren
void sortMatches() {
  for (int i = 1; i < matchCount; i++) for (int j = i; j > 0 && matches[j].kickoff < matches[j - 1].kickoff; j--) { Match t = matches[j]; matches[j] = matches[j - 1]; matches[j - 1] = t; }
}

bool refreshMatches() {
  JsonDocument filter;
  JsonObject f = filter[0].to<JsonObject>();
  f["matchID"] = true; f["matchDateTimeUTC"] = true; f["matchIsFinished"] = true;
  for (const char *t : { "team1", "team2" }) { f[t]["teamId"] = true; f[t]["shortName"] = true; f[t]["teamName"] = true; }
  f["matchResults"][0]["resultTypeID"] = true; f["matchResults"][0]["pointsTeam1"] = true; f["matchResults"][0]["pointsTeam2"] = true;
  f["goals"][0]["scoreTeam1"] = true; f["goals"][0]["scoreTeam2"] = true; f["goals"][0]["goalGetterName"] = true; f["goals"][0]["matchMinute"] = true;
  JsonDocument doc;
  if (!fetchJson("/getmatchdata/" + league + "/" + season() + "/" + groupId, doc, filter)) return false;

  static Match old[MAX_MATCH]; int oldCount = matchCount;
  memcpy(old, matches, sizeof(Match) * oldCount);
  matchCount = 0;
  for (JsonObject m : doc.as<JsonArray>()) {
    if (matchCount >= MAX_MATCH) break;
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
    int best = 0;   // 2 = Endergebnis, 4 = nach Verlängerung, 5 = nach Elfmeterschießen
    for (JsonObject r : m["matchResults"].as<JsonArray>()) {
      int t = r["resultTypeID"] | 0;
      if ((t == 2 || t == 4 || t == 5) && t > best) { best = t; x.g1 = r["pointsTeam1"] | 0; x.g2 = r["pointsTeam2"] | 0; }
    }
    JsonArray goals = m["goals"].as<JsonArray>();
    if (goals.size()) {
      JsonObject g = goals[goals.size() - 1].as<JsonObject>();
      if (!x.finished || x.g1 < 0) { x.g1 = g["scoreTeam1"] | 0; x.g2 = g["scoreTeam2"] | 0; }
      strlcpy(x.scorer, ascii(g["goalGetterName"] | "").c_str(), sizeof x.scorer);
      x.minute = g["matchMinute"] | 0;
    } else if (isLive(x) && x.g1 < 0) { x.g1 = 0; x.g2 = 0; }
    if (!favId && isFavName(m["team1"]["teamName"] | "", m["team1"]["shortName"] | "")) foundFav(x.homeId);
    if (!favId && isFavName(m["team2"]["teamName"] | "", m["team2"]["shortName"] | "")) foundFav(x.awayId);
  }
  sortMatches();
  for (int i = 0; i < matchCount; i++) for (int k = 0; k < oldCount; k++)
    if (old[k].id == matches[i].id) { matches[i].goalAt = old[k].goalAt; matches[i].goalHome = old[k].goalHome; }

  // Tore seit dem letzten Abruf erkennen
  for (int i = 0; i < matchCount; i++) for (int k = 0; k < oldCount; k++) {
    if (old[k].id != matches[i].id || old[k].g1 < 0 || matches[i].g1 < 0) continue;
    if (matches[i].g1 < old[k].g1 || matches[i].g2 < old[k].g2) { matches[i].goalAt = 0; continue; }   // Tor zurückgenommen
    if (matches[i].g1 > old[k].g1) { matches[i].goalAt = millis(); matches[i].goalHome = true; showGoal(matches[i], true); }
    else if (matches[i].g2 > old[k].g2) { matches[i].goalAt = millis(); matches[i].goalHome = false; showGoal(matches[i], false); }
    else if (matches[i].finished && !old[k].finished) showFullTime(matches[i]);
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
    if (!favId && isFavName(t["teamName"] | "", t["shortName"] | "")) foundFav(r.id);
  }
  return true;
}

// Die nächsten Spiele des eigenen Vereins in allen Wettbewerben
bool refreshPlan() {
  JsonDocument filter;
  JsonObject f = filter[0].to<JsonObject>();
  f["matchDateTimeUTC"] = true; f["matchIsFinished"] = true; f["leagueShortcut"] = true;
  for (const char *t : { "team1", "team2" }) { f[t]["teamId"] = true; f[t]["shortName"] = true; f[t]["teamName"] = true; }
  JsonDocument doc;
  if (!fetchJson("/getmatchesbyteamid/" + String(favId) + "/0/10", doc, filter)) return false;
  planCount = 0;
  time_t now = time(nullptr);
  for (JsonObject m : doc.as<JsonArray>()) {
    time_t k = parseUtc(m["matchDateTimeUTC"] | "");
    if ((m["matchIsFinished"] | false) || k < now - 2 * 3600) continue;
    bool twice = false; for (int i = 0; i < planCount; i++) if (plan[i].kickoff == k) twice = true;
    if (twice) continue;
    // nach Datum einsortieren, die fünf nächsten behalten
    int at = planCount; while (at > 0 && plan[at - 1].kickoff > k) at--;
    if (at >= 5) continue;
    if (planCount < 5) planCount++;
    for (int i = planCount - 1; i > at; i--) plan[i] = plan[i - 1];
    Plan &p = plan[at]; memset(&p, 0, sizeof p);
    p.kickoff = k; p.atHome = (int)(m["team1"]["teamId"] | 0) == favId;
    String h = ascii(m["team1"]["shortName"] | ""), a = ascii(m["team2"]["shortName"] | "");
    if (!h.length()) h = ascii(m["team1"]["teamName"] | "");
    if (!a.length()) a = ascii(m["team2"]["teamName"] | "");
    strlcpy(p.home, h.c_str(), sizeof p.home); strlcpy(p.away, a.c_str(), sizeof p.away);
    String l = String(m["leagueShortcut"] | ""); l.toLowerCase();
    const char *c = l.startsWith("bl1") ? "Liga" : l.startsWith("bl2") ? "2. Liga" : l.startsWith("dfb") ? "Pokal" : l.startsWith("uecl") ? "ECL"
                  : l.startsWith("ucl") || l.startsWith("cl") ? "CL" : l.startsWith("uel") || l.startsWith("el") ? "EL" : "";
    strlcpy(p.comp, c, sizeof p.comp);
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
void header(const String &title, const String &right, bool menu = true) {
  tft.fillRect(0, 0, 320, 28, C_ACCENT);
  tft.setTextColor(TFT_WHITE, C_ACCENT);
  int tx = 6;
  if (menu) { for (int i = 0; i < 3; i++) tft.fillRect(7, 7 + i * 6, 15, 3, TFT_WHITE); tx = 30; }   // Menü-Symbol: hier antippen
  tft.setTextDatum(TL_DATUM); tft.drawString(title, tx, 3, 4);
  tft.setTextDatum(TR_DATUM); tft.drawString(right, 314, 7, 2);
}
// Große Schrift, wenn der Text passt, sonst die kleinere
void drawFit(const String &t, int x, int y, int maxW) { tft.drawString(t, x, y, tft.textWidth(t, 4) <= maxW ? 4 : 2); }
String countdownText(time_t k) {
  long s = (long)(k - time(nullptr));
  if (s <= 0) return "laeuft";
  long d = s / 86400, h = (s % 86400) / 3600, mi = (s % 3600) / 60;
  if (d >= 3) return "in " + String(d) + " Tagen";
  return "in " + (d ? String(d) + " T " : String("")) + String(h) + " Std " + String(mi) + " Min";
}
String standText() {
  if (demo) return "DEMO " + clockText(time(nullptr));
  if (status.length()) return status;
  return (insecure ? "! " : "") + String("Stand ") + clockText(time(nullptr));
}

void drawDay() {
  tft.fillScreen(C_BG);
  header(groupName[0] ? groupName : "Spieltag", standText());
  if (!matchCount) { tft.setTextDatum(MC_DATUM); tft.setTextColor(C_MUTED, C_BG); tft.drawString("Lade Spiele ...", 160, 130, 2); return; }
  int y = 32;
  int from = 0;   // passen nicht alle Spiele auf den Schirm: beendete zuerst weglassen
  while (matchCount - from > 9 && matches[from].finished) from++;
  for (int i = from; i < matchCount && i < from + 9; i++, y += 23) {
    const Match &m = matches[i];
    bool fav = favId && (m.homeId == favId || m.awayId == favId), live = isLive(m);
    bool fresh = m.goalAt && millis() - m.goalAt < GOAL_MARK_MS;   // hier ist gerade ein Tor gefallen
    uint16_t bg = fresh ? C_GOAL : fav ? C_FAV : C_BG;
    tft.fillRect(0, y, 320, 22, bg);
    tft.setTextDatum(TL_DATUM);
    if (fresh) { tft.setTextColor(TFT_YELLOW, bg); tft.drawString(m.minute ? "TOR " + String(m.minute) + "'" : String("TOR"), 4, y + 3, 2); }
    else { tft.setTextColor(live ? C_LIVE : C_MUTED, bg); tft.drawString(live ? "live" : m.finished ? "Ende" : dayText(m.kickoff), 4, y + 3, 2); }
    tft.setTextColor(fresh && m.goalHome ? TFT_YELLOW : C_INK, bg);
    tft.setTextDatum(TR_DATUM); tft.drawString(m.home, 150, y + 3, 2);
    tft.setTextColor(fresh && !m.goalHome ? TFT_YELLOW : C_INK, bg);
    tft.setTextDatum(TL_DATUM); tft.drawString(m.away, 194, y + 3, 2);
    tft.setTextDatum(TC_DATUM); tft.setTextColor(fresh ? TFT_YELLOW : live ? C_LIVE : C_INK, bg);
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
  if (!rowCount) { tft.setTextDatum(MC_DATUM); tft.setTextColor(C_MUTED, C_BG); tft.drawString(isCup() ? "Im Pokal gibt es keine Tabelle" : "Lade Tabelle ...", 160, 130, 2); return; }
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

void drawPickButton() {
  tft.fillRoundRect(252, 33, 64, 24, 5, C_LINE);
  tft.setTextDatum(MC_DATUM); tft.setTextColor(C_INK, C_LINE); tft.drawString("aendern", 284, 45, 2);
}
void drawFav() {
  tft.fillScreen(C_BG);
  header("Mein Verein", standText());
  drawPickButton();
  tft.setTextDatum(MC_DATUM);
  if (!favName.length() && !favId) {
    tft.setTextColor(C_INK, C_BG); tft.drawString("Noch kein Verein gewaehlt", 160, 110, 2);
    tft.setTextColor(C_MUTED, C_BG); tft.drawString("Oben rechts auf \"aendern\" tippen", 160, 140, 2);
    return;
  }
  int place = 0; const Row *row = nullptr;
  for (int i = 0; i < rowCount; i++) if (rows[i].id == favId) { place = i + 1; row = &rows[i]; }
  tft.setTextColor(C_INK, C_BG);
  tft.setTextDatum(TL_DATUM); drawFit(row ? String(row->name) : ascii(favName.c_str()), 8, 36, 236); tft.setTextDatum(MC_DATUM);
  if (row) { tft.setTextColor(C_ACCENT, C_BG); tft.drawString(String(place) + ". Platz  -  " + String(row->pts) + " Punkte", 160, 80, 4); }
  const Match *m = nullptr;
  for (int i = 0; i < matchCount; i++) if (favId && (matches[i].homeId == favId || matches[i].awayId == favId)) m = &matches[i];
  if (m && (m->g1 >= 0 || !planCount)) {   // Spiel des aktuellen Spieltags
    bool live = isLive(*m);
    tft.setTextColor(live ? C_LIVE : C_MUTED, C_BG);
    tft.drawString(live ? "Laeuft gerade" : m->finished ? "Letztes Spiel" : "Naechstes Spiel", 160, 110, 2);
    tft.setTextColor(C_INK, C_BG);
    drawFit(String(m->home) + "  -  " + m->away, 160, 134, 312);
    if (m->g1 >= 0) { tft.setTextColor(live ? C_LIVE : C_INK, C_BG); tft.drawString(String(m->g1) + ":" + String(m->g2), 160, 178, 7); }
    else { tft.setTextColor(C_ACCENT, C_BG); tft.drawString(dateText(m->kickoff), 160, 176, 4); }
    if (planCount && !live) { tft.setTextColor(C_MUTED, C_BG); tft.drawString("Dann " + dateText(plan[0].kickoff) + (plan[0].atHome ? " gegen " : " bei ") + (plan[0].atHome ? plan[0].away : plan[0].home), 160, 222, 2); }
    return;
  }
  if (planCount) {
    tft.setTextColor(C_MUTED, C_BG); tft.drawString("Naechstes Spiel", 160, 116, 2);
    tft.setTextColor(C_INK, C_BG); drawFit(String(plan[0].home) + "  -  " + plan[0].away, 160, 144, 312);
    tft.setTextColor(C_ACCENT, C_BG); tft.drawString(dateText(plan[0].kickoff), 160, 180, 4);
    tft.setTextColor(C_MUTED, C_BG); tft.drawString(countdownText(plan[0].kickoff), 160, 212, 2);
    return;
  }
  tft.setTextColor(C_MUTED, C_BG); tft.drawString("Kein Spiel gefunden", 160, 150, 2);
}

// Die nächsten fünf Spiele des eigenen Vereins
void drawPlan() {
  tft.fillScreen(C_BG);
  header("Spielplan", standText());
  if (!planCount) {
    tft.setTextDatum(MC_DATUM); tft.setTextColor(C_MUTED, C_BG);
    tft.drawString(favId ? "Keine Spiele in den naechsten Wochen" : "Erst unter \"Verein\" einen Verein waehlen", 160, 130, 2);
    return;
  }
  int y = 32;
  for (int i = 0; i < planCount; i++, y += 41) {
    const Plan &p = plan[i];
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(i ? C_MUTED : C_ACCENT, C_BG); tft.drawString(dateText(p.kickoff), 8, y, 2);
    tft.setTextDatum(TR_DATUM); tft.setTextColor(C_MUTED, C_BG); tft.drawString(p.comp, 312, y, 2);
    tft.setTextDatum(TL_DATUM); tft.setTextColor(C_INK, C_BG);
    tft.drawString(p.atHome ? "gegen" : "bei", 8, y + 19, 2);
    tft.drawString(p.atHome ? p.away : p.home, 56, y + 15, 4);
    tft.drawFastHLine(0, y + 38, 320, C_LINE);
  }
}

// Große Uhr mit dem nächsten Spiel
void drawClock() {
  static const char *days[] = { "Sonntag", "Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag" };
  time_t now = time(nullptr); struct tm l; localtime_r(&now, &l);
  char b[8]; snprintf(b, sizeof b, "%02d.%02d.", l.tm_mday, l.tm_mon + 1);
  tft.fillScreen(C_BG);
  header(String(days[l.tm_wday]) + ", " + b, demo ? "DEMO" : status.length() ? "offline" : "");
  tft.setTextDatum(MC_DATUM); tft.setTextColor(C_INK, C_BG);
  tft.setTextSize(2); tft.drawString(clockText(now), 160, 92, 7); tft.setTextSize(1);
  const char *h = nullptr, *a = nullptr; time_t k = 0;
  if (planCount) { h = plan[0].home; a = plan[0].away; k = plan[0].kickoff; }
  else for (int i = 0; i < matchCount && !h; i++) if (matches[i].kickoff > now) { h = matches[i].home; a = matches[i].away; k = matches[i].kickoff; }
  if (!h) return;
  tft.setTextColor(C_MUTED, C_BG); tft.drawString("Naechstes Spiel " + countdownText(k), 160, 164, 2);
  tft.setTextColor(C_INK, C_BG); drawFit(String(h) + "  -  " + a, 160, 190, 312);
  tft.setTextColor(C_ACCENT, C_BG); tft.drawString(dateText(k) + " Uhr", 160, 220, 2);
}

// Vereinsauswahl: 18 Vereine der Tabelle in zwei Spalten
void drawPick() {
  tft.fillScreen(C_BG);
  header("Verein waehlen", "");
  if (!rowCount) {
    tft.setTextDatum(MC_DATUM); tft.setTextColor(C_MUTED, C_BG);
    tft.drawString(isCup() ? "Bitte zuerst im Menue die 1. oder 2. Liga waehlen" : "Lade Vereine ...", 160, 130, 2); return;
  }
  for (int i = 0; i < rowCount && i < 18; i++) {
    int x = i < 9 ? 3 : 162, y = 32 + (i % 9) * 23;
    uint16_t c = rows[i].id == favId ? C_ACCENT : C_LINE;
    tft.fillRoundRect(x, y, 155, 21, 4, c);
    tft.setTextDatum(ML_DATUM); tft.setTextColor(C_INK, c); tft.drawString(rows[i].name, x + 8, y + 10, 2);
  }
}

// ---------- Update über WLAN ----------
int updPct = -1;
void updateScreen(const String &line, int pct) {
  if (pct < 0 || updPct < 0) {
    tft.fillScreen(C_BG); header("Update", "Version " + versionText(), false);
    tft.setTextDatum(MC_DATUM); tft.setTextColor(C_INK, C_BG); tft.drawString(line, 160, 96, 2);
    tft.setTextColor(C_MUTED, C_BG); tft.drawString("Bitte nicht ausschalten", 160, 180, 2);
    tft.drawRect(30, 128, 260, 24, C_MUTED);
  }
  if (pct >= 0) tft.fillRect(32, 130, 256 * pct / 100, 20, C_ACCENT);
  updPct = pct;
}
// Sieht nach, ob es eine neuere Version gibt, und spielt sie ein (danach startet die Tafel neu).
// Immer mit Zertifikatsprüfung, auch wenn sie für die Fußballdaten abgeschaltet ist.
void checkUpdate(bool byHand) {
  if (demo || WiFi.status() != WL_CONNECTED) { updateState = "kein WLAN"; return; }
  WiFiClientSecure client; client.setCACert(ROOT_CA);
  HTTPClient http; http.useHTTP10(true); http.setTimeout(10000);
  if (!http.begin(client, String(FW_BASE) + "version.json?t=" + String(millis()))) { updateState = "keine Verbindung"; return; }
  int code = http.GET();
  if (code != 200) { http.end(); updateState = "Pruefung: Fehler " + String(code); return; }
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, http.getStream());
  http.end();
  if (err) { updateState = "Pruefung: Daten"; return; }
  int latest = doc["build"] | 0;
  if (latest <= FW_BUILD) { updateState = "aktuell (neueste: " + String(latest) + ")"; return; }
  if (!FW_BUILD && !byHand) { updateState = "selbst gebaut, Update von Hand"; return; }
  updPct = -1;
  updateScreen("Neue Version " + String(latest) + " wird geladen ...", -1);
  led(0, 0, 1);
  httpUpdate.onProgress([](int done, int total) {
    int pct = total > 0 ? (int)(100LL * done / total) : 0;
    if (pct != updPct) updateScreen("", pct);
  });
  httpUpdate.rebootOnUpdate(true);
  WiFiClientSecure fw; fw.setCACert(ROOT_CA);
  t_httpUpdate_return r = httpUpdate.update(fw, String(FW_BASE) + VARIANT + "/firmware.bin?v=" + String(latest));
  led(0, 0, 0);
  updateState = r == HTTP_UPDATE_FAILED ? "Fehler: " + httpUpdate.getLastErrorString() : String("aktuell");
  dirty = true;
}

// ---------- Gerätetest (lange drücken) ----------
String uptimeText() { unsigned long m = millis() / 60000; return String(m / 60) + " Std " + String(m % 60) + " Min"; }
const char *TEST_BTN[] = { "LED", "Ton", "Touch", "Update", "Zurueck" };
void drawTest() {
  tft.fillScreen(C_BG);
  header("Geraetetest", "Version " + versionText());
  int y = 33;
  auto line = [&](const char *k, const String &v) {
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(C_MUTED, C_BG); tft.drawString(k, 8, y, 2);
    tft.setTextColor(C_INK, C_BG); tft.drawString(v, 84, y, 2);
    y += 19;
  };
  line("Variante", String(VARIANT));
  if (demo) line("WLAN", "aus (Demo-Modus)");
  else {
    long r = WiFi.RSSI();
    line("WLAN", WiFi.SSID() + "  " + String(r) + " dBm  " + (r > -60 ? "gut" : r > -72 ? "mittel" : "schwach"));
    line("Adresse", WiFi.localIP().toString());
  }
  line("Speicher", String(ESP.getFreeHeap() / 1024) + " KB frei");
  line("Laufzeit", uptimeText());
  line("Daten", demo ? String("Beispieldaten") : status.length() ? status : matchCount ? String("OpenLigaDB ok") : String("noch keine"));
  line("Update", updateState.length() ? updateState : autoUpdate ? String("automatisch") : String("aus"));
  tft.setTextDatum(TL_DATUM); tft.setTextColor(C_MUTED, C_BG);
  tft.drawString(touchMsg.length() ? touchMsg : String("Irgendwo antippen: Punkt zeigt die Touch-Stelle"), 8, 172, 2);
  for (int i = 0; i < 5; i++) {
    int x = 2 + i * 64; uint16_t c = i == 4 ? C_ACCENT : C_LINE;
    tft.fillRoundRect(x, 196, 60, 40, 5, c);
    tft.setTextDatum(MC_DATUM); tft.setTextColor(C_INK, c); tft.drawString(TEST_BTN[i], x + 30, 216, 2);
  }
}
void drawCross(int x, int y) { tft.drawFastHLine(x - 12, y, 25, C_ACCENT); tft.drawFastVLine(x, y - 12, 25, C_ACCENT); tft.drawCircle(x, y, 5, C_INK); }
void calScreen() {
  tft.fillScreen(C_BG);
  tft.setTextDatum(MC_DATUM); tft.setTextColor(C_INK, C_BG);
  tft.drawString(calStep == 1 ? "Kreuz oben links genau antippen" : "Jetzt das Kreuz unten rechts", 160, 120, 2);
  if (calStep == 1) drawCross(20, 20); else drawCross(300, 220);
}

// ---------- Demo ohne WLAN (zum Ausprobieren der Hardware) ----------
const char *DEMO_TEAMS[] = { "Bayern", "Leverkusen", "Dortmund", "Leipzig", "Stuttgart", "Frankfurt", "Freiburg", "Wolfsburg", "Gladbach",
                             "Mainz", "Bremen", "Union Berlin", "Augsburg", "Hoffenheim", "St. Pauli", "Heidenheim", "Koeln", "HSV" };
const int DEMO_PTS[] = { 35, 31, 29, 27, 25, 24, 22, 21, 20, 19, 17, 16, 15, 14, 12, 11, 9, 7 };
const int DEMO_DIFF[] = { 24, 15, 12, 9, 6, 5, 2, 1, 0, -1, -3, -4, -6, -7, -9, -11, -14, -19 };
unsigned long demoNextGoal = 0;
int demoStep = 0;
void startDemo(bool byTap) {
  demo = true;
  if (!byTap) demoRestartAt = millis() + 30UL * 60000;   // kein WLAN gefunden: in 30 Minuten noch einmal versuchen
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1); tzset();
  time_t now = parseUtc("2026-12-19T14:47:00Z");          // ein Samstag, 15:47 Uhr
  struct timeval tv = { now, 0 }; settimeofday(&tv, nullptr);
  // Der eigene Verein kommt zuerst, damit er gerade live spielt
  int fav = -1;
  for (int i = 0; i < 18 && fav < 0; i++) if (favName.length() && lower(String(DEMO_TEAMS[i])).indexOf(lower(favName)) >= 0) fav = i;
  if (fav < 0) fav = 2;
  int order[18], n = 0;
  order[n++] = fav; for (int i = 0; i < 18; i++) if (i != fav) order[n++] = i;
  favId = fav + 1;
  strlcpy(groupName, "15. Spieltag", sizeof groupName);
  // Anstoß in Minuten ab „jetzt“: live, live, Freitagabend, live, live, live, Samstagabend, Sonntag, Sonntag
  const long start[] = { -17, -17, -(19 * 60 + 17), -17, -17, -17, 163, 24 * 60 - 17, 26 * 60 - 17 };
  const int g1[] = { 0, 1, 2, 2, 0, 1, -1, -1, -1 }, g2[] = { 0, 0, 1, 2, 1, 1, -1, -1, -1 };
  matchCount = 9;
  for (int i = 0; i < 9; i++) {
    Match &m = matches[i]; memset(&m, 0, sizeof m);
    m.id = i + 1; m.homeId = order[2 * i] + 1; m.awayId = order[2 * i + 1] + 1;
    strlcpy(m.home, DEMO_TEAMS[order[2 * i]], sizeof m.home); strlcpy(m.away, DEMO_TEAMS[order[2 * i + 1]], sizeof m.away);
    m.kickoff = now + start[i] * 60; m.g1 = g1[i]; m.g2 = g2[i]; m.finished = start[i] < -180;
  }
  sortMatches();
  rowCount = 18;
  for (int i = 0; i < 18; i++) { Row &r = rows[i]; strlcpy(r.name, DEMO_TEAMS[i], sizeof r.name); r.id = i + 1; r.pts = DEMO_PTS[i]; r.played = 14; r.diff = DEMO_DIFF[i]; }
  static const char *opp[] = { "Bayern", "Leipzig", "Freiburg" };
  planCount = 3;
  for (int i = 0; i < 3; i++) {
    Plan &p = plan[i]; memset(&p, 0, sizeof p);
    p.atHome = i != 1; p.kickoff = now + (long)(i + 1) * 7 * 86400 - 17 * 60;
    const char *o = strcmp(opp[i], DEMO_TEAMS[fav]) ? opp[i] : "Stuttgart";
    strlcpy(p.home, p.atHome ? DEMO_TEAMS[fav] : o, sizeof p.home); strlcpy(p.away, p.atHome ? o : DEMO_TEAMS[fav], sizeof p.away);
    strlcpy(p.comp, i == 2 ? "Pokal" : "Liga", sizeof p.comp);
  }
  status = ""; demoNextGoal = millis() + 12000; dirty = true;
}
// Alle 25 Sekunden fällt ein Tor, das erste für den eigenen Verein: so lassen sich Anzeige, LED und Ton prüfen.
void demoTick(unsigned long now) {
  if (demoRestartAt && now > demoRestartAt) ESP.restart();
  if (overlayUntil || now < demoNextGoal) return;
  demoNextGoal = now + 25000;
  int live[MAX_MATCH], n = 0;
  for (int i = 0; i < matchCount; i++) if (isLive(matches[i])) live[n++] = i;
  if (!n) return;
  Match *m = nullptr; bool home = true;
  if (demoStep == 0) for (int i = 0; i < matchCount; i++) if (matches[i].id == 1) m = &matches[i];
  if (!m) { m = &matches[live[demoStep % n]]; home = demoStep % 3 != 1; }
  demoStep++;
  if (home) m->g1++; else m->g2++;
  m->goalAt = millis(); m->goalHome = home;
  snprintf(m->scorer, sizeof m->scorer, "Nr. %d", 7 + (demoStep * 5) % 23);
  m->minute = (int)((time(nullptr) - m->kickoff) / 60);
  showGoal(*m, home);
}

// ---------- Menü: Ansichten wie Apps auf dem Handy ----------
enum Tile { T_LIVE, T_TABLE, T_FAV, T_PLAN, T_CLOCK, T_LEAGUE, T_GOALS, T_SOUND, T_LIGHT, T_ROTATE, T_TEST, T_SETUP, TILES };
const int TILE_W = 74, TILE_H = 65;
int tileX(int i) { return 3 + (i % 4) * (TILE_W + 6); }
int tileY(int i) { return 33 + (i / 4) * (TILE_H + 4); }
void setupPortalScreen();
String clip(const String &t, int n) { return t.length() > (unsigned)n ? t.substring(0, n - 1) + "." : t; }
uint16_t tileColor(int i) {
  switch (i) {
    case T_LIVE: return C_ACCENT;
    case T_TABLE: return 0x1B7A;
    case T_FAV: return 0xD3A0;
    case T_PLAN: return 0x0410;
    case T_CLOCK: return 0x4A6D;
    case T_LEAGUE: return 0x0400;
    case T_GOALS: return onlyFav ? 0xD3A0 : 0x780F;
    case T_SOUND: return soundOn ? 0x780F : C_LINE;
    case T_LIGHT: return lightMode == 2 ? C_LINE : 0x9320;
    case T_ROTATE: return rotate ? 0x4A69 : C_LINE;
    default: return 0x4208;
  }
}
void drawIcon(int i, int cx, int cy) {
  uint16_t w = TFT_WHITE, bg = tileColor(i);
  switch (i) {
    case T_LIVE: tft.drawCircle(cx, cy, 12, w); tft.drawCircle(cx, cy, 11, w); tft.fillCircle(cx, cy, 6, w); break;
    case T_TABLE: for (int k = 0; k < 4; k++) { tft.fillRect(cx - 13, cy - 11 + k * 6, 4, 4, w); tft.fillRect(cx - 6, cy - 11 + k * 6, 19, 4, w); } break;
    case T_FAV: tft.fillRoundRect(cx - 11, cy - 12, 22, 14, 3, w); tft.fillTriangle(cx - 11, cy, cx + 10, cy, cx, cy + 13, w); break;
    case T_PLAN:   // Kalenderblatt
      tft.fillRoundRect(cx - 12, cy - 10, 24, 22, 3, w); tft.fillRect(cx - 9, cy - 4, 18, 13, bg);
      tft.fillRect(cx - 7, cy - 13, 3, 6, w); tft.fillRect(cx + 4, cy - 13, 3, 6, w); tft.fillRect(cx - 6, cy - 1, 5, 4, w); tft.fillRect(cx + 2, cy + 3, 5, 4, w); break;
    case T_CLOCK: tft.fillCircle(cx, cy, 12, w); tft.fillCircle(cx, cy, 10, bg); tft.fillRect(cx - 1, cy - 7, 2, 8, w); tft.fillRect(cx, cy, 6, 2, w); break;
    case T_LEAGUE:
      tft.drawCircle(cx, cy, 13, w); tft.drawCircle(cx, cy, 12, w);
      tft.setTextDatum(MC_DATUM); tft.setTextColor(w, bg); tft.drawString(isCup() ? "P" : league == "bl2" ? "2" : "1", cx, cy + 1, 4); break;
    case T_GOALS:   // Tor mit Ball
      tft.drawRect(cx - 14, cy - 11, 28, 22, w); tft.drawRect(cx - 13, cy - 10, 26, 21, w); tft.fillCircle(cx + 3, cy + 3, 5, w); break;
    case T_SOUND:
      tft.fillRect(cx - 13, cy - 4, 7, 9, w); tft.fillTriangle(cx - 8, cy, cx + 1, cy - 11, cx + 1, cy + 11, w);
      if (soundOn) { tft.drawFastVLine(cx + 6, cy - 4, 9, w); tft.drawFastVLine(cx + 11, cy - 8, 17, w); }
      else { tft.drawLine(cx + 5, cy - 5, cx + 14, cy + 5, w); tft.drawLine(cx + 14, cy - 5, cx + 5, cy + 5, w); }
      break;
    case T_LIGHT:   // Mond bei Automatik, sonst Sonne
      if (lightMode == 0) { tft.fillCircle(cx, cy, 11, w); tft.fillCircle(cx + 6, cy - 4, 10, bg); }
      else { tft.fillCircle(cx, cy, 6, w); for (int k = 0; k < 8; k++) { float a = k * 0.785f; tft.fillCircle(cx + (int)(11 * cosf(a)), cy + (int)(11 * sinf(a)), 1, w); } }
      break;
    case T_ROTATE:
      tft.drawCircle(cx, cy, 11, w); tft.drawCircle(cx, cy, 10, w); tft.drawCircle(cx, cy, 9, w);
      tft.fillRect(cx + 2, cy - 13, 13, 10, bg); tft.fillTriangle(cx + 2, cy - 15, cx + 2, cy - 5, cx + 9, cy - 10, w); break;
    case T_TEST: tft.drawCircle(cx, cy, 12, w); tft.drawCircle(cx, cy, 11, w); tft.fillRect(cx - 2, cy - 2, 4, 9, w); tft.fillRect(cx - 2, cy - 7, 4, 4, w); break;
    default:
      for (int k = 0; k < 8; k++) { float a = k * 0.785f; tft.fillCircle(cx + (int)(11 * cosf(a)), cy + (int)(11 * sinf(a)), 3, w); }
      tft.fillCircle(cx, cy, 9, w); tft.fillCircle(cx, cy, 4, bg);
  }
}
void drawTile(int i, const String &sub) {
  static const char *names[] = { "Live", "Tabelle", "Verein", "Plan", "Uhr", "Liga", "Tore", "Ton", "Licht", "Wechsel", "Test", "Optionen" };
  int x = tileX(i), y = tileY(i); uint16_t c = tileColor(i);
  tft.fillRoundRect(x, y, TILE_W, TILE_H, 8, c);
  drawIcon(i, x + TILE_W / 2, y + 18);
  tft.setTextDatum(MC_DATUM); tft.setTextColor(TFT_WHITE, c);
  tft.drawString(names[i], x + TILE_W / 2, y + 42, 2);
  tft.drawString(clip(sub, 12), x + TILE_W / 2, y + 57, 1);
}
void drawHome() {
  tft.fillScreen(C_BG);
  header("Menue", clockText(time(nullptr)), false);
  int live = 0; const Match *next = nullptr;
  for (int i = 0; i < matchCount; i++) { if (isLive(matches[i])) live++; else if (!matches[i].finished && matches[i].g1 < 0 && !next) next = &matches[i]; }
  int place = 0; for (int i = 0; i < rowCount; i++) if (favId && rows[i].id == favId) place = i + 1;
  drawTile(T_LIVE, live ? String(live) + " live" : next ? dayText(next->kickoff) : String("Spieltag"));
  drawTile(T_TABLE, isCup() ? String("nur Liga") : rowCount ? "1. " + String(rows[0].name) : String("laedt ..."));
  drawTile(T_FAV, place ? String(place) + ". Platz" : favName.length() ? ascii(favName.c_str()) : String("waehlen"));
  drawTile(T_PLAN, planCount ? dateText(plan[0].kickoff).substring(0, 9) : String("-"));
  drawTile(T_CLOCK, clockText(time(nullptr)));
  drawTile(T_LEAGUE, isCup() ? "DFB-Pokal" : league == "bl2" ? "2. Liga" : "1. Liga");
  drawTile(T_GOALS, onlyFav ? "nur Verein" : "alle Spiele");
  drawTile(T_SOUND, soundOn ? "an" : "aus");
  drawTile(T_LIGHT, lightMode == 0 ? "nachts aus" : lightMode == 1 ? "hell" : "gedimmt");
  drawTile(T_ROTATE, rotate ? "automatisch" : "aus");
  drawTile(T_TEST, "Version " + versionText());
  drawTile(T_SETUP, "WLAN");
  if (live) tft.fillCircle(tileX(0) + TILE_W - 9, tileY(0) + 9, 4, C_LIVE);   // grüner Punkt: es läuft gerade etwas
}
void openView(int v) { screen = v; touchPause = millis(); rotIdx = 0; nextAuto = 0; dirty = true; }
void nextLeague() {   // 1. Liga → 2. Liga → Pokal
  if (demo) return;
  league = league == "bl1" ? "bl2" : league == "bl2" ? "dfb" : "bl1";
  prefs.putString("liga", league);
  groupId = 0; matchCount = 0; rowCount = 0; lastChange[0] = 0; groupName[0] = 0; status = "";
  lastGroup = lastCheck = lastTable = retryAt = 0;
}
void homeTap(int x, int y) {
  if (y < 30) { screen = prevScreen; dirty = true; return; }   // Kopfzeile: zurück
  for (int i = 0; i < TILES; i++) {
    if (x < tileX(i) || x > tileX(i) + TILE_W || y < tileY(i) || y > tileY(i) + TILE_H) continue;
    dirty = true;
    switch (i) {
      case T_LIVE: openView(S_DAY); break;
      case T_TABLE: openView(isCup() ? S_DAY : S_TABLE1); break;
      case T_FAV: openView(favId || favName.length() ? S_FAV : S_PICK); break;
      case T_PLAN: openView(S_PLAN); break;
      case T_CLOCK: openView(S_CLOCK); break;
      case T_LEAGUE: nextLeague(); beep(1200, 60); break;
      case T_GOALS: onlyFav = !onlyFav; prefs.putBool("nurVerein", onlyFav); beep(1200, 60); break;
      case T_SOUND: soundOn = !soundOn; prefs.putBool("ton", soundOn); beep(1200, 60); break;
      case T_LIGHT: lightMode = (lightMode + 1) % 3; prefs.putInt("licht", lightMode); break;
      case T_ROTATE: rotate = !rotate; prefs.putBool("rundlauf", rotate); break;
      case T_TEST: touchMsg = ""; openView(S_TEST); break;
      default: setupPortalScreen();
    }
    return;
  }
}
void pickTap(int x, int y) {
  int i = (y - 32) / 23 + (x >= 160 ? 9 : 0);
  if (y < 32 || (y - 32) / 23 > 8 || i >= rowCount) return;
  favName = rows[i].name; favId = 0; planCount = 0; foundFav(rows[i].id);
  if (!demo) prefs.putString("verein", favName);
  beep(1200, 60); openView(S_FAV);
}
// Automatischer Wechsel: sonst alle 20 s reihum; bei Live-Spielen öfter und länger der Spieltag; nachts nur die Uhr
void autoAdvance(unsigned long now) {
  if (!rotate || screen >= S_COUNT || (touchPause && now - touchPause < 60000) || now < nextAuto) return;
  static const int normal[] = { S_DAY, S_TABLE1, S_TABLE2, S_FAV, S_PLAN, S_CLOCK };
  static const int liveSeq[] = { S_DAY, S_TABLE1, S_DAY, S_FAV, S_DAY, S_TABLE2 };
  bool live = anyLive();
  if (nightMode() && !live) { if (screen != S_CLOCK) { screen = S_CLOCK; dirty = true; } nextAuto = now + 20000; return; }
  if (nextAuto) for (int tries = 0; tries < 6; tries++) {
    rotIdx = (rotIdx + 1) % 6;
    int v = live ? liveSeq[rotIdx] : normal[rotIdx];
    if (!viewOk(v) || ((v == S_FAV || v == S_PLAN) && !favId)) continue;   // nichts zu zeigen
    screen = v; dirty = true; break;
  }
  nextAuto = now + (live ? (screen == S_DAY ? 30000 : 10000) : 20000);
}
// Hintergrundlicht: nachts stark gedimmt, außer bei Live-Spielen, Hinweisen oder nach dem Antippen
void updateLight(unsigned long now) {
  static int cur = -1;
  bool awake = touchPause && now - touchPause < 30000;
  dimmed = nightMode() && !awake && !overlayUntil && !anyLive();
  int target = dimmed ? 6 : lightMode == 2 && !awake && !overlayUntil ? 60 : 255;
  if (target != cur) { ledcWrite(BL_CHANNEL, target); cur = target; }
}
// Nach einem Hinweis: Spieltag zeigen, damit man sieht, wo das Tor gefallen ist
void afterGoal() {
  overlayUntil = 0; overlayFav = overlayBlink = false; led(0, 0, 0); dirty = true;
  if (rotate && screen < S_COUNT) { screen = S_DAY; rotIdx = 0; nextAuto = millis() + 30000; }
}

void draw() {
  switch (screen) {
    case S_DAY: drawDay(); break;
    case S_TABLE1: drawTable(0); break;
    case S_TABLE2: drawTable(1); break;
    case S_PLAN: drawPlan(); break;
    case S_CLOCK: drawClock(); break;
    case S_TEST: drawTest(); break;
    case S_HOME: drawHome(); break;
    case S_PICK: drawPick(); break;
    default: drawFav();
  }
  dirty = false;
}

// ---------- Große Hinweise ----------
// Hinweise zum eigenen Verein werden nicht von anderen Spielen verdrängt.
bool showOverlay(const String &title, const String &line, const String &sub, uint16_t bg, bool fav, unsigned long ms) {
  if (screen == S_PICK || (overlayUntil && overlayFav && !fav)) return false;
  tft.fillScreen(bg);
  tft.setTextColor(TFT_WHITE, bg); tft.setTextDatum(MC_DATUM);
  tft.setTextSize(2); tft.drawString(title, 160, 64, tft.textWidth(title, 4) <= 300 ? 4 : 2); tft.setTextSize(1);
  drawFit(line, 160, 130, 300);
  if (sub.length()) tft.drawString(sub, 160, 172, 2);
  overlayUntil = millis() + ms; overlayFav = fav; overlayBlink = false; overlayBg = bg;
  return true;
}
String scoreLine(const Match &m) { return String(m.home) + "  " + String(m.g1) + ":" + String(m.g2) + "  " + m.away; }
void showGoal(const Match &m, bool homeScored) {
  bool favInvolved = favId && (m.homeId == favId || m.awayId == favId);
  bool ours = favInvolved && (homeScored ? m.homeId : m.awayId) == favId;
  if (onlyFav && favId && !favInvolved) return;   // im Spieltag wird das Tor trotzdem markiert
  String sub = m.scorer[0] ? String(m.scorer) + (m.minute ? "  " + String(m.minute) + ". Min" : String("")) : String("");
  if (!showOverlay(ours ? "TOR!" : favInvolved ? "Gegentor" : "Tor", scoreLine(m), sub, ours ? 0x0560 : favInvolved ? 0xA000 : 0x18E3, favInvolved, favInvolved ? 15000 : 6000)) return;
  overlayBlink = ours;
  if (ours) ledClub(homeScored ? m.home : m.away); else if (favInvolved) led(1, 0, 0); else led(0, 0, 1);
  if (favInvolved || !favId) goalSound(ours || !favId); else beep(880, 80);
}
// Abpfiff beim eigenen Verein
void showFullTime(const Match &m) {
  if (!favId || (m.homeId != favId && m.awayId != favId) || (overlayUntil && overlayFav)) return;
  int d = m.homeId == favId ? m.g1 - m.g2 : m.g2 - m.g1;
  if (!showOverlay(d > 0 ? "Sieg!" : d < 0 ? "Verloren" : "Remis", scoreLine(m), "Abpfiff", d > 0 ? 0x0560 : d < 0 ? 0xA000 : 0x4208, true, 20000)) return;
  if (d > 0) { overlayBlink = true; ledClub(m.homeId == favId ? m.home : m.away); }
  playMelody({ { 988, 180 }, { 0, 80 }, { 988, 180 }, { 0, 80 }, { 988, 600 } });
}
// Eine Viertelstunde vor Anpfiff des eigenen Vereins erinnern (alle Wettbewerbe)
void kickoffReminder() {
  if (!planCount || overlayUntil) return;
  long s = (long)(plan[0].kickoff - time(nullptr));
  if (s <= 0 || s > 900 || remindedFor == plan[0].kickoff) return;
  if (!showOverlay("Gleich!", String(plan[0].home) + "  -  " + plan[0].away, "Anpfiff um " + clockText(plan[0].kickoff) + " Uhr", 0x1B7A, true, 20000)) return;
  remindedFor = plan[0].kickoff;
  playMelody({ { 784, 120 }, { 988, 120 }, { 1175, 240 } });
}
// Tor oder Sieg des eigenen Vereins: Rahmen und LED blinken
void blinkOverlay(unsigned long now) {
  static unsigned long next = 0; static bool on = false;
  if (!overlayBlink || now < next) return;
  next = now + 350; on = !on;
  uint16_t c = on ? TFT_WHITE : overlayBg;
  tft.fillRect(0, 0, 320, 8, c); tft.fillRect(0, 232, 320, 8, c); tft.fillRect(0, 0, 8, 240, c); tft.fillRect(312, 0, 8, 240, c);
  if (on) ledClub(favName); else led(0, 0, 0);
}

// ---------- Einrichtung ----------
WiFiManager wm;
WiFiManagerParameter pLeague("liga", "Liga (bl1, bl2 oder dfb)", "bl1", 4);
WiFiManagerParameter pFav("verein", "Mein Verein (z. B. Dortmund)", "", 30);
WiFiManagerParameter pSound("ton", "Ton bei Toren (1 = an, 0 = aus)", "1", 2);
WiFiManagerParameter pAuto("auto", "Neue Versionen automatisch einspielen (1 = an, 0 = aus)", "1", 2);
WiFiManagerParameter pInsecure("unsicher", "Nur bei Problemen: HTTPS ohne Zertifikatsprüfung (1 = ja, 0 = nein)", "0", 2);

void saveParams() {
  String l = String(pLeague.getValue()); l.trim(); l.toLowerCase();
  league = l == "bl2" || l == "dfb" ? l : String("bl1");
  String f = String(pFav.getValue()); f.trim();
  if (f != favName) { favName = f; favId = 0; planCount = 0; prefs.remove("vereinId"); }
  soundOn = String(pSound.getValue()) != "0";
  insecure = String(pInsecure.getValue()) == "1";
  autoUpdate = String(pAuto.getValue()) != "0";
  prefs.putBool("auto", autoUpdate);
  prefs.putString("liga", league); prefs.putString("verein", favName); prefs.putBool("ton", soundOn); prefs.putBool("unsicher", insecure);
}
void portalScreen(WiFiManager *) {
  tft.fillScreen(C_BG); header("Einrichtung", "", false);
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
  ledcSetup(BL_CHANNEL, 5000, 8); ledcAttachPin(TFT_BL, BL_CHANNEL); ledcWrite(BL_CHANNEL, 255);
  touchSpi.begin(XPT_CLK, XPT_MISO, XPT_MOSI, XPT_CS);
  ts.begin(touchSpi); ts.setRotation(1);

  prefs.begin("tafel", false);
  league = prefs.getString("liga", "bl1");
  favName = prefs.getString("verein", "");
  soundOn = prefs.getBool("ton", true);
  rotate = prefs.getBool("rundlauf", true);
  onlyFav = prefs.getBool("nurVerein", false);
  lightMode = constrain(prefs.getInt("licht", 0), 0, 2);
  favId = prefs.getInt("vereinId", 0);
  insecure = prefs.getBool("unsicher", false);
  autoUpdate = prefs.getBool("auto", true);
  pAuto.setValue(autoUpdate ? "1" : "0", 2);
  calX0 = prefs.getInt("tx0", 200); calX1 = prefs.getInt("tx1", 3800); calY0 = prefs.getInt("ty0", 240); calY1 = prefs.getInt("ty1", 3800);
  pInsecure.setValue(insecure ? "1" : "0", 2);
  pLeague.setValue(league.c_str(), 4); pFav.setValue(favName.c_str(), 30); pSound.setValue(soundOn ? "1" : "0", 2);

  Serial.println(FW_TAG);
  tft.fillScreen(C_BG); header("Bundesliga-Tafel", "Version " + versionText(), false);
  tft.setTextColor(C_INK, C_BG); tft.setTextDatum(MC_DATUM); tft.drawString("WLAN wird verbunden ...", 160, 110, 2);
  tft.setTextColor(C_MUTED, C_BG); tft.drawString("Ohne WLAN ausprobieren: jetzt antippen", 160, 150, 2);

  // BOOT-Taste beim Start gehalten: alles zurücksetzen
  unsigned long t0 = millis(); bool reset = false;
  while (digitalRead(BOOT_BTN) == LOW) { if (millis() - t0 > 3000) { reset = true; break; } delay(20); }
  if (reset) { wm.resetSettings(); prefs.clear(); favName = ""; favId = 0; league = "bl1"; pFav.setValue("", 30); pLeague.setValue("bl1", 4); tft.setTextColor(C_ACCENT, C_BG); tft.drawString("Einstellungen geloescht", 160, 190, 2); delay(1500); }

  // 2,5 Sekunden auf Antippen warten: Demo ohne WLAN (zweimal prüfen, damit ein Störsignal nicht reicht)
  for (int i = 0; i < 125 && !reset; i++) {
    if (ts.touched()) { delay(60); if (ts.touched()) { startDemo(true); while (ts.touched()) delay(10); return; } }
    delay(20);
  }

  wm.addParameter(&pLeague); wm.addParameter(&pFav); wm.addParameter(&pSound); wm.addParameter(&pAuto); wm.addParameter(&pInsecure);
  wm.setSaveParamsCallback(saveParams);
  wm.setAPCallback(portalScreen);
  wm.setConfigPortalTimeout(600);
  wm.setTitle("Bundesliga-Tafel");
  if (!wm.autoConnect("Bundesliga-Tafel")) { startDemo(false); return; }   // kein WLAN: Demo, später neuer Versuch

  configTzTime("CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org", "time.google.com");
  tft.fillScreen(C_BG); header("Bundesliga-Tafel", "", false); tft.setTextColor(C_INK, C_BG); tft.setTextDatum(MC_DATUM);
  tft.drawString("Uhrzeit wird geholt ...", 160, 130, 2);
  for (int i = 0; i < 100 && !timeReady(); i++) delay(100);
  dirty = true;
}

int touchX(const TS_Point &p) { return constrain(map(p.x, calX0, calX1, 0, 320), 0, 319); }
int touchY(const TS_Point &p) { return constrain(map(p.y, calY0, calY1, 0, 240), 0, 239); }
TS_Point calA;

void onTap(int x, int y, const TS_Point &raw) {
  touchPause = millis();
  if (dimmed) return;   // nachts: erstes Antippen macht nur das Licht an
  if (calStep == 1) { calA = raw; calStep = 2; calScreen(); beep(1200, 50); return; }
  if (calStep == 2) {
    calStep = 0;
    int dx = raw.x - calA.x, dy = raw.y - calA.y;
    if (abs(dx) > 800 && abs(dy) > 600) {
      calX0 = calA.x - dx * 20 / 280; calX1 = raw.x + dx * 20 / 280;
      calY0 = calA.y - dy * 20 / 200; calY1 = raw.y + dy * 20 / 200;
      prefs.putInt("tx0", calX0); prefs.putInt("tx1", calX1); prefs.putInt("ty0", calY0); prefs.putInt("ty1", calY1);
      touchMsg = "Touch kalibriert und gespeichert";
    } else touchMsg = "Kalibrierung ungueltig, bitte wiederholen";
    dirty = true; return;
  }
  if (overlayUntil) { afterGoal(); return; }
  if (screen == S_HOME) { homeTap(x, y); return; }
  if (screen == S_FAV && x > 244 && y >= 30 && y < 62) { openView(S_PICK); return; }
  if (y < 30) {   // Kopfzeile: Menü öffnen
    if (screen == S_TEST) { led(0, 0, 0); ledStep = 0; }
    prevScreen = screen >= S_COUNT ? S_DAY : screen; screen = S_HOME; dirty = true; beep(1000, 30); return;
  }
  if (screen == S_PICK) { pickTap(x, y); return; }
  if (screen == S_TEST) {
    if (y < 190) {   // Touch-Stelle anzeigen
      tft.fillCircle(x, y, 4, C_LIVE);
      tft.fillRect(0, 170, 320, 20, C_BG); tft.setTextDatum(TL_DATUM); tft.setTextColor(C_INK, C_BG);
      tft.drawString("Touch x " + String(x) + "  y " + String(y) + "   (roh " + String(raw.x) + " / " + String(raw.y) + ")", 8, 172, 2);
      return;
    }
    int b = x / 64;
    if (b == 0) { ledStep = (ledStep + 1) % 5; led(ledStep == 1 || ledStep == 4, ledStep == 2 || ledStep == 4, ledStep == 3 || ledStep == 4);
                  static const char *names[] = { "aus", "rot", "gruen", "blau", "weiss" }; touchMsg = String("LED: ") + names[ledStep]; }
    else if (b == 1) { bool on = soundOn; soundOn = forceSound = true; goalSound(true); soundOn = on; forceSound = false; touchMsg = "Ton: Torjubel"; }
    else if (b == 2) { calStep = 1; calScreen(); return; }
    else if (b == 3) { updateState = "wird geprueft ..."; drawTest(); checkUpdate(true); }
    else { screen = S_DAY; led(0, 0, 0); ledStep = 0; touchMsg = ""; }
    dirty = true; return;
  }
  do screen = (screen + (x < 160 ? S_COUNT - 1 : 1)) % S_COUNT; while (!viewOk(screen));
  dirty = true;
}
void onLongPress() {
  if (calStep || screen == S_TEST) return;
  overlayUntil = 0; screen = S_TEST; touchMsg = ""; touchPause = millis(); dirty = true; beep(1400, 60);
}
// Erkennt Tippen (beim Loslassen) und langes Drücken (1,2 s). Kurze Aussetzer des Touch-Signals zählen nicht als Loslassen.
void handleTouch() {
  static bool down = false, longDone = false;
  static unsigned long since = 0, seen = 0;
  static TS_Point last;
  if (ts.touched()) {
    last = ts.getPoint(); seen = millis();
    if (!down) { down = true; longDone = false; since = seen; }
    if (!longDone && !calStep && seen - since > 1200) { longDone = true; onLongPress(); }
    return;
  }
  if (down && millis() - seen > 80) {
    down = false;
    if (!longDone) onTap(touchX(last), touchY(last), last);
  }
}

// Menü „Optionen“: Einrichtungsseite öffnen, ohne etwas zu löschen (Verein, Liga, Ton, WLAN ändern)
void setupPortalScreen() {
  if (demo) { tft.fillScreen(C_BG); tft.setTextDatum(MC_DATUM); tft.setTextColor(C_INK, C_BG); tft.drawString("Im Demo-Modus nicht moeglich", 160, 120, 2); delay(1500); dirty = true; return; }
  pLeague.setValue(league.c_str(), 4); pFav.setValue(favName.c_str(), 30); pSound.setValue(soundOn ? "1" : "0", 2);
  wm.setConfigPortalTimeout(300);
  portalScreen(&wm);
  tft.setTextColor(C_MUTED, C_BG); tft.setTextDatum(TL_DATUM); tft.drawString("Abbrechen: 5 Minuten warten", 12, 214, 2);
  wm.startConfigPortal("Bundesliga-Tafel");
  ESP.restart();   // mit den neuen Einstellungen frisch starten
}

void loop() {
  updateSound();
  handleTouch();
  if (calStep) { delay(10); return; }   // Kalibrierung: Bildschirm nicht überschreiben
  unsigned long now = millis();
  updateLight(now);
  if (demo) demoTick(now);
  else if (WiFi.status() == WL_CONNECTED && timeReady()) {
    // Nach einem Fehler 20 Sekunden Pause, damit Touch bedienbar bleibt und OpenLigaDB nicht überrannt wird
    auto due = [&](unsigned long &last, unsigned long every) { if (now < retryAt || (last && now - last < every)) return false; last = now; return true; };
    auto done = [&](bool ok, unsigned long &last) { if (ok) dirty = true; else { last = 0; retryAt = millis() + 20000; } };
    bool live = anyLive();
    if (due(lastGroup, 15UL * 60000)) done(refreshGroup(), lastGroup);
    // Während Live-Spielen alle 30 s nachsehen, sonst alle 15 Minuten
    if (groupId && due(lastCheck, live ? 30000UL : matchCount ? 15UL * 60000 : 60000UL) && (!matchCount || changed())) {
      bool ok = refreshMatches(); if (!ok) lastChange[0] = 0;
      done(ok, lastCheck);
    }
    if (!isCup() && due(lastTable, (live ? 3UL : 30UL) * 60000)) done(refreshTable(), lastTable);
    if (favId && due(lastPlan, 3UL * 3600000)) done(refreshPlan(), lastPlan);
    if (planCount && plan[0].kickoff < time(nullptr) - 2 * 3600) { for (int i = 1; i < planCount; i++) plan[i - 1] = plan[i]; planCount--; dirty = true; }
    kickoffReminder();
    // Neue Version: kurz nach dem Start und dann einmal am Tag, nie während Live-Spielen oder eines Tor-Hinweises
    static unsigned long lastUpd = 0; static bool updChecked = false;
    if (autoUpdate && !anyLive() && !overlayUntil && ((!updChecked && now > 90000) || (updChecked && now - lastUpd > 24UL * 3600000))) {
      updChecked = true; lastUpd = now; checkUpdate(false);
    }
  } else if (WiFi.status() != WL_CONNECTED) { status = "WLAN weg"; }

  if (overlayUntil) {
    if (millis() > overlayUntil) afterGoal();
    else { blinkOverlay(now); delay(20); return; }
  }
  // Ansichten wechseln automatisch (nach Antippen 60 s Pause); Menü und Gerätetest schließen sich von selbst
  if (screen == S_TEST && now - touchPause > 300000) { screen = S_DAY; led(0, 0, 0); dirty = true; }
  if ((screen == S_HOME || screen == S_PICK) && now - touchPause > 60000) { screen = screen == S_HOME ? prevScreen : S_FAV; dirty = true; }
  autoAdvance(now);
  static int lastMinute = -1;
  int minute = (int)(time(nullptr) / 60);
  if (minute != lastMinute) { lastMinute = minute; dirty = true; }   // Uhrzeit und Countdown aktuell halten
  if (dirty) draw();
  delay(20);
}
