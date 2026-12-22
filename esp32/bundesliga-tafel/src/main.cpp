// Bundesliga-Tafel für das „Cheap Yellow Display“ (ESP32-2432S028R, 320 × 240, Touch)
//
// Zeigt den aktuellen Spieltag mit Live-Ergebnissen, die Tabelle (zwei Seiten) und „Mein Verein“.
// Bei einem Tor des eigenen Vereins: großer Hinweis, RGB-LED in Vereinsfarbe und Torjubel aus dem Lautsprecher.
// Daten: OpenLigaDB (Spielplan, Tabelle) und ESPN (Live-Stände, Aufstellungen), beide ohne Konto. Einrichtung (WLAN, Liga, Verein) über ein eigenes WLAN „Bundesliga-Tafel“.
//
// Bedienung: rote Kopfzeile antippen = Menü mit allen Ansichten (wie Apps auf dem Handy),
// ein Spiel antippen = Aufstellung, sonst rechts = nächste Ansicht, links = vorherige, lange drücken = Gerätetest.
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
  bool official;            // laut OpenLigaDB beendet, steckt also schon in der Tabelle
  char scorer[24];
  int minute;
  unsigned long goalAt;     // millis() des letzten erkannten Tors (0 = keins)
  bool goalHome;
  long espnId;              // Spielnummer bei ESPN (für die Aufstellung)
  bool espn, live;          // espn = Stand kommt von ESPN, live = läuft laut ESPN
  char clock[8];            // Spielminute („63'“) oder „HZ“
  unsigned long espnAt;
};
struct Row { char name[18]; int id, pts, played, diff, goals; bool live; };

#define MAX_MATCH 32       // erste Pokalrunde: 32 Spiele
struct Plan { time_t kickoff; char home[16], away[16]; bool atHome; char comp[8]; int lg; };   // lg = Wettbewerb bei ESPN, -1 = unbekannt
struct Espn { long id; time_t t; char home[18], away[18], hn[44], an[44]; int g1, g2, p1, p2; char state; char clock[8]; int lg; char scorer[24]; int minute; };   // p1/p2 = Elfmeterschießen; state: V vorher, L live, E Ende, X fällt aus
struct Player { int nr; char name[16]; char pos[7]; bool start, in, out; int goals, yellow, red; };
struct Lineup { char team[20]; char formation[12]; Player p[28]; int n; };
Plan plan[5];              // die nächsten Spiele des eigenen Vereins, alle Wettbewerbe
int planCount = 0;
Match matches[MAX_MATCH];
int matchCount = 0;
Row rows[20];              // offizielle Tabelle
Row shown[20];             // angezeigte Tabelle: offizielle plus laufende Spiele (Blitztabelle)
bool blitz = false;
int rowCount = 0;
int groupId = 0;
char groupName[24] = "";
char lastChange[32] = "";
int favId = 0;
String status = "";

enum Screen { S_DAY, S_TABLE1, S_TABLE2, S_FAV, S_PLAN, S_CLOCK, S_COUNT, S_TEST, S_HOME, S_PICK, S_KONF, S_LINEUP };   // ab S_TEST nur auf Wunsch
bool isCup() { return league == "dfb"; }
int leagueIdx() { return isCup() ? 2 : league == "bl2" ? 1 : 0; }
bool viewOk(int v) { return !(isCup() && (v == S_TABLE1 || v == S_TABLE2)); }   // im Pokal gibt es keine Tabelle
int prevScreen = S_DAY, rotIdx = 0;
unsigned long nextAuto = 0;
int screen = S_DAY;
bool dirty = true;
unsigned long lastCheck = 0, lastTable = 0, lastGroup = 0, lastPlan = 0, retryAt = 0, touchPause = 0, overlayUntil = 0;
bool overlayFav = false, overlayBlink = false;
uint16_t overlayBg = 0;
const char *ESPN_SLUG[] = { "ger.1", "ger.2", "ger.dfb_pokal", "uefa.champions", "uefa.europa", "uefa.europa.conf" };
Espn espnList[24];         // Zwischenspeicher für einen Tag eines Wettbewerbs
Espn konf[24];             // Konferenz: alle deutschen Spiele von heute
int konfCount = 0; bool konfLoaded = false; time_t konfAt = 0;
Match favGame;             // laufendes Spiel des eigenen Vereins in einem anderen Wettbewerb als dem angezeigten
Lineup lineup[2];          // 0 = Heim, 1 = Gast
int lineSide = 0, lineLg = 0, lineBack = 0; long lineId = 0; bool lineLive = false;
char lineScore[24] = "", lineTeam[2][18];
bool espnOk = false;
time_t freshAt = 0;                  // wann zuletzt Daten ankamen (für „Stand 15:42“)
unsigned long offSince = 0, wifiTry = 0; int wifiTries = 0;   // WLAN-Ausfall: seit wann, letzter Versuch
unsigned long lastLive = 0, lastFavGame = 0, lastKonf = 0, lastLine = 0;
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
bool isLive(const Match &m) { if (m.espn) return m.live; time_t now = time(nullptr); return !m.finished && now >= m.kickoff && now < m.kickoff + 3 * 3600; }
bool favLive() { return favGame.espn && favGame.live && time(nullptr) - favGame.kickoff < 4 * 3600; }
// Blitztabelle: laufende und gerade beendete Spiele einrechnen, die in der offiziellen Tabelle noch fehlen.
void buildTable() {
  memcpy(shown, rows, sizeof rows); blitz = false;
  for (int i = 0; i < rowCount; i++) shown[i].live = false;
  for (int i = 0; i < matchCount; i++) {
    const Match &m = matches[i];
    if (m.official || m.g1 < 0 || m.g2 < 0 || !(isLive(m) || m.finished)) continue;
    int h = -1, a = -1;
    for (int k = 0; k < rowCount; k++) { if (rows[k].id == m.homeId) h = k; if (rows[k].id == m.awayId) a = k; }
    if (h < 0 || a < 0) continue;
    if (!demo && (rows[h].played >= groupId || rows[a].played >= groupId)) continue;   // schon mitgezählt
    Row &x = shown[h], &y = shown[a];
    x.played++; y.played++; x.diff += m.g1 - m.g2; y.diff += m.g2 - m.g1; x.goals += m.g1; y.goals += m.g2;
    if (m.g1 > m.g2) x.pts += 3; else if (m.g1 < m.g2) y.pts += 3; else { x.pts++; y.pts++; }
    x.live = y.live = isLive(m); blitz = true;
  }
  if (!blitz) return;
  for (int i = 1; i < rowCount; i++) {   // nach Punkten, Tordifferenz, Toren; bei Gleichstand bleibt die alte Reihenfolge
    Row r = shown[i]; int k = i;
    for (; k > 0; k--) {
      const Row &o = shown[k - 1];
      if (r.pts != o.pts ? r.pts < o.pts : r.diff != o.diff ? r.diff < o.diff : r.goals <= o.goals) break;
      shown[k] = o;
    }
    shown[k] = r;
  }
}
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
// path beginnt mit „/“ = OpenLigaDB, sonst ganze Adresse. quiet: Fehler nicht oben rechts anzeigen (ESPN ist nur eine Ergänzung).
bool fetchJson(const String &path, JsonDocument &doc, JsonDocument &filter, bool quiet = false) {
  auto fail = [&](const String &why) { if (!quiet) status = why; else Serial.println("ESPN: " + why); return false; };
  WiFiClientSecure client;
  if (insecure) client.setInsecure(); else client.setCACert(ROOT_CA);
  HTTPClient http;
  http.useHTTP10(true);          // ohne „chunked“, damit ArduinoJson direkt aus dem Datenstrom lesen kann
  http.setTimeout(15000);
  if (!http.begin(client, path[0] == '/' ? "https://api.openligadb.de" + path : path)) return fail("keine Verbindung");
  int code = http.GET();
  if (code <= 0) {
    // Ohne gültige Uhrzeit scheitert jede Zertifikatsprüfung; sonst ist es ein echter Verbindungs- oder Zertifikatsfehler.
    http.end(); return fail(timeReady() ? "HTTPS-Fehler " + String(code) : String("Uhrzeit fehlt"));
  }
  if (code != 200) { http.end(); return fail("Fehler " + String(code)); }
  // ESPN ist tiefer verschachtelt als die Standardgrenze von ArduinoJson (10)
  DeserializationError err = deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter), DeserializationOption::NestingLimit(30));
  http.end();
  if (err) return fail(String("Daten: ") + err.c_str());
  if (!quiet) status = "";
  freshAt = time(nullptr);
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

// Vergleicht alten und neuen Stand eines Spiels: Tor, zurückgenommenes Tor, Abpfiff
void compareMatch(const Match &o, Match &m) {
  if (o.finished || o.g1 < 0 || m.g1 < 0) return;
  if (m.g1 < o.g1 || m.g2 < o.g2) { m.goalAt = 0; return; }   // Tor zurückgenommen
  if (m.g1 > o.g1) { m.goalAt = millis(); m.goalHome = true; showGoal(m, true); }
  else if (m.g2 > o.g2) { m.goalAt = millis(); m.goalHome = false; showGoal(m, false); }
  else if (m.finished) showFullTime(m);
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
    x.finished = x.official = m["matchIsFinished"] | false;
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
  for (int i = 0; i < matchCount; i++) for (int k = 0; k < oldCount; k++) {
    const Match &o = old[k]; Match &m = matches[i];
    if (o.id != m.id) continue;
    m.goalAt = o.goalAt; m.goalHome = o.goalHome; m.espnId = o.espnId;
    if (m.official && !o.official) lastTable = 0;   // Spiel zu Ende: offizielle Tabelle gleich neu holen
    if (o.espn && !m.finished) {   // ESPN ist schneller: diesen Stand behalten, bis OpenLigaDB das Endergebnis hat
      m.g1 = o.g1; m.g2 = o.g2; m.finished = o.finished; m.live = o.live; m.espn = true; m.espnAt = o.espnAt; m.minute = o.minute;
      strlcpy(m.clock, o.clock, sizeof m.clock); strlcpy(m.scorer, o.scorer, sizeof m.scorer);
    } else compareMatch(o, m);
  }
  lastLive = 0;   // gleich mit ESPN abgleichen
  return true;
}

bool refreshTable() {
  JsonDocument filter;
  JsonObject f = filter[0].to<JsonObject>();
  f["teamInfoId"] = true; f["shortName"] = true; f["teamName"] = true; f["points"] = true; f["matches"] = true; f["goalDiff"] = true; f["goals"] = true;
  JsonDocument doc;
  if (!fetchJson("/getbltable/" + league + "/" + season(), doc, filter)) return false;
  rowCount = 0;
  for (JsonObject t : doc.as<JsonArray>()) {
    if (rowCount >= 20) break;
    Row &r = rows[rowCount++];
    String n = ascii(t["shortName"] | ""); if (!n.length()) n = ascii(t["teamName"] | "");
    strlcpy(r.name, n.c_str(), sizeof r.name);
    r.id = t["teamInfoId"] | 0; r.pts = t["points"] | 0; r.played = t["matches"] | 0; r.diff = t["goalDiff"] | 0; r.goals = t["goals"] | 0;
    if (!favId && isFavName(t["teamName"] | "", t["shortName"] | "")) foundFav(r.id);
  }
  return true;
}

// Wettbewerb zum Kürzel von OpenLigaDB, z. B. „ucl2026“ → „CL“. Private Ligen („bl2h“) und Frauenteams („dfbf“) ergeben "".
const char *compName(const char *shortcut) {
  static const char *keys[] = { "bl1", "bl2", "dfb", "ucl", "uel", "uecl" }, *names[] = { "Liga", "2. Liga", "Pokal", "CL", "EL", "ECL" };
  String l = String(shortcut); l.toLowerCase();
  for (int i = 0; i < 6; i++) {
    if (!l.startsWith(keys[i])) continue;
    String rest = l.substring(strlen(keys[i])); bool year = rest.length() == 4;
    for (unsigned k = 0; k < rest.length(); k++) if (!isDigit(rest[k])) year = false;
    if (!rest.length() || year) return names[i];
  }
  return "";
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
    if ((m["matchIsFinished"] | false) || k < now - 3 * 3600) continue;
    const char *c = compName(m["leagueShortcut"] | "");
    if (!*c) continue;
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
    strlcpy(p.comp, c, sizeof p.comp);
    static const char *comps[] = { "Liga", "2. Liga", "Pokal", "CL", "EL", "ECL" };
    p.lg = -1; for (int i = 0; i < 6; i++) if (!strcmp(c, comps[i])) p.lg = i;
  }
  return true;
}

// ---------- ESPN: Live-Stände und Aufstellungen ----------
// OpenLigaDB wird von Freiwilligen gepflegt; laufende Stände (vor allem der 2. Liga) fehlen dort manchmal.
int num(JsonVariant v) { return v.is<const char *>() ? atoi(v.as<const char *>()) : v.as<int>(); }
String dayStamp(time_t t) { struct tm l; localtime_r(&t, &l); char b[12]; strftime(b, sizeof b, "%Y%m%d", &l); return b; }
// Namen vergleichbar machen: ohne Umlaute, klein, „ue“ = „u“
String norm(const char *name) {
  String t = lower(ascii(name)), o;
  for (unsigned i = 0; i < t.length(); i++) {
    char c = t.charAt(i), p = o.length() ? o.charAt(o.length() - 1) : ' ';
    if (c == 'e' && (p == 'a' || p == 'o' || p == 'u')) continue;
    o += c;
  }
  return o;
}
// Kurzer Schlüssel, der auch im ESPN-Namen vorkommt
String teamKey(const char *name) {
  String n = norm(name);
  static const char *alias[][2] = { { "hsv", "hamb" }, { "s04", "scha" }, { "koln", "colo" }, { "gladbach", "glad" }, { "bayern", "bayern" } };
  for (auto &a : alias) if (n.startsWith(a[0])) return a[1];
  for (unsigned i = 0; i < n.length();) {
    while (i < n.length() && !isalpha((unsigned char)n.charAt(i))) i++;
    unsigned from = i; while (i < n.length() && isalpha((unsigned char)n.charAt(i))) i++;
    if (i - from >= 4) return n.substring(from, from + 4);
  }
  return "";
}
// Alle Spiele eines Tages in einem Wettbewerb, angehängt an list
bool loadEspn(int lg, const String &day, Espn *list, int max, int &n) {
  JsonDocument filter;
  JsonObject e = filter["events"][0].to<JsonObject>();
  e["id"] = true; e["date"] = true;
  e["status"]["displayClock"] = true; e["status"]["type"]["state"] = true; e["status"]["type"]["completed"] = true; e["status"]["type"]["shortDetail"] = true;
  JsonObject c = e["competitions"][0].to<JsonObject>();
  JsonObject t = c["competitors"][0].to<JsonObject>();
  t["homeAway"] = true; t["score"] = true; t["shootoutScore"] = true; t["team"]["shortDisplayName"] = true; t["team"]["displayName"] = true;
  JsonObject d = c["details"][0].to<JsonObject>();
  d["scoringPlay"] = true; d["shootout"] = true; d["clock"]["displayValue"] = true; d["athletesInvolved"][0]["shortName"] = true;
  JsonDocument doc;
  if (!fetchJson(String("https://site.api.espn.com/apis/site/v2/sports/soccer/") + ESPN_SLUG[lg] + "/scoreboard?dates=" + day, doc, filter, true)) return false;
  for (JsonObject ev : doc["events"].as<JsonArray>()) {
    if (n >= max) break;
    Espn &x = list[n]; memset(&x, 0, sizeof x);
    x.id = atol(ev["id"] | "0"); x.t = parseUtc(ev["date"] | ""); x.lg = lg;
    const char *st = ev["status"]["type"]["state"] | "pre";
    x.state = !strcmp(st, "in") ? 'L' : strcmp(st, "post") ? 'V' : (ev["status"]["type"]["completed"] | false) ? 'E' : 'X';
    strlcpy(x.clock, strcmp(ev["status"]["type"]["shortDetail"] | "", "HT") ? (ev["status"]["displayClock"] | "") : "HZ", sizeof x.clock);
    JsonObject co = ev["competitions"][0];
    for (JsonObject tm : co["competitors"].as<JsonArray>()) {
      const char *kurz = tm["team"]["shortDisplayName"] | "";
      String all = norm(tm["team"]["displayName"] | "") + " " + norm(kurz), shortName = ascii(kurz);
      if (!strcmp(tm["homeAway"] | "", "home")) { strlcpy(x.home, shortName.c_str(), sizeof x.home); strlcpy(x.hn, all.c_str(), sizeof x.hn); x.g1 = num(tm["score"]); x.p1 = num(tm["shootoutScore"]); }
      else { strlcpy(x.away, shortName.c_str(), sizeof x.away); strlcpy(x.an, all.c_str(), sizeof x.an); x.g2 = num(tm["score"]); x.p2 = num(tm["shootoutScore"]); }
    }
    for (JsonObject g : co["details"].as<JsonArray>()) {   // das letzte Tor
      if (!(g["scoringPlay"] | false) || (g["shootout"] | false)) continue;
      x.minute = atoi(g["clock"]["displayValue"] | "0");
      strlcpy(x.scorer, ascii(g["athletesInvolved"][0]["shortName"] | "").c_str(), sizeof x.scorer);
    }
    n++;
  }
  return true;
}
int findEspn(const Espn *list, int n, const char *home, const char *away, time_t kickoff) {
  String h = teamKey(home), a = teamKey(away);
  int best = -1, points = 0;
  for (int i = 0; i < n; i++) {
    if (labs((long)(list[i].t - kickoff)) > 1800) continue;
    int p = (h.length() && strstr(list[i].hn, h.c_str()) ? 1 : 0) + (a.length() && strstr(list[i].an, a.c_str()) ? 1 : 0);
    if (p > points) { points = p; best = i; }
  }
  return best;
}
void applyEspn(Match &m, const Espn &e) {
  m.espnId = e.id;
  if (e.state != 'L' && e.state != 'E') return;
  Match o = m;
  m.espn = true; m.espnAt = millis(); m.live = e.state == 'L'; m.finished = e.state == 'E';
  m.g1 = e.g1; m.g2 = e.g2; m.minute = e.minute;
  strlcpy(m.clock, e.clock, sizeof m.clock); strlcpy(m.scorer, e.scorer, sizeof m.scorer);
  if (m.finished && (e.p1 || e.p2)) {   // nach Elfmeterschießen zusammenzählen wie OpenLigaDB, aber keine Tore melden
    m.g1 += e.p1; m.g2 += e.p2;
    if (o.espn && !o.finished) showFullTime(m);
    return;
  }
  if (o.espn) compareMatch(o, m);   // der erste Abruf ist nur der Ausgangsstand, kein Tor
}
// 2 = angepfiffen und noch offen, 1 = älteres Spiel ohne Ergebnis, 0 = nichts offen
int openGames() {
  int state = 0; time_t now = time(nullptr);
  for (int i = 0; i < matchCount; i++) {
    const Match &m = matches[i];
    if (m.finished || !m.kickoff || m.kickoff > now) continue;
    if (now - m.kickoff < 4 * 3600) return 2;
    if (now - m.kickoff < 5 * 86400) state = 1;
  }
  return state;
}
// ESPN kennt nur einzelne Tage: jeden Tag abfragen, an dem ein Spiel offen ist
bool refreshLive() {
  String days[4]; int dayCount = 0; time_t now = time(nullptr);
  for (int i = 0; i < matchCount; i++) {
    if (matches[i].finished || matches[i].kickoff > now || now - matches[i].kickoff > 5 * 86400) continue;
    String d = dayStamp(matches[i].kickoff); bool seen = false;
    for (int k = 0; k < dayCount; k++) if (days[k] == d) seen = true;
    if (!seen && dayCount < 4) days[dayCount++] = d;
  }
  bool ok = dayCount > 0;
  for (int k = 0; k < dayCount; k++) {
    int n = 0;
    if (!loadEspn(leagueIdx(), days[k], espnList, 24, n)) { ok = false; continue; }
    for (int i = 0; i < matchCount; i++) {
      Match &m = matches[i];
      if (m.finished || m.kickoff > now || dayStamp(m.kickoff) != days[k]) continue;
      int j = findEspn(espnList, n, m.home, m.away, m.kickoff);
      if (j >= 0) applyEspn(m, espnList[j]);
    }
  }
  for (int i = 0; i < matchCount; i++) if (matches[i].espn && matches[i].live && millis() - matches[i].espnAt > 600000UL) matches[i].espn = false;   // ESPN antwortet nicht mehr
  return ok;
}
// Spielt der eigene Verein gerade in einem anderen Wettbewerb als dem angezeigten?
bool favGameDue() {
  if (!planCount || plan[0].lg < 0 || plan[0].lg == leagueIdx()) return false;
  long age = (long)(time(nullptr) - plan[0].kickoff);
  return age >= 0 && age < 3 * 3600 && !(favGame.kickoff == plan[0].kickoff && favGame.finished);
}
bool refreshFavGame() {
  const Plan &p = plan[0];
  if (favGame.kickoff != p.kickoff) {
    memset(&favGame, 0, sizeof favGame);
    favGame.id = 1; favGame.kickoff = p.kickoff; favGame.g1 = favGame.g2 = -1;
    strlcpy(favGame.home, p.home, sizeof favGame.home); strlcpy(favGame.away, p.away, sizeof favGame.away);
    favGame.homeId = p.atHome ? favId : -1; favGame.awayId = p.atHome ? -1 : favId;
  }
  int n = 0;
  if (!loadEspn(p.lg, dayStamp(p.kickoff), espnList, 24, n)) return false;
  int j = findEspn(espnList, n, p.home, p.away, p.kickoff);
  if (j >= 0) applyEspn(favGame, espnList[j]);
  return true;
}
// Konferenz: 1. Liga, 2. Liga und Pokal von heute; laufende Spiele zuerst
bool refreshKonf() {
  static String emptyOn[3];   // Wettbewerbe ohne Spiele heute nicht immer wieder abfragen
  static Espn fresh[24];
  String today = dayStamp(time(nullptr)); int n = 0; bool ok = true;
  for (int lg = 0; lg < 3; lg++) {
    if (emptyOn[lg] == today) continue;
    int had = n;
    if (!loadEspn(lg, today, fresh, 24, n)) ok = false;
    else if (n == had) emptyOn[lg] = today;
  }
  if (!ok && !n) return false;
  auto rank = [](const Espn &e) { return e.state == 'L' ? 0 : e.state == 'V' ? 1 : 2; };
  for (int i = 1; i < n; i++) for (int j = i; j > 0 && (rank(fresh[j]) < rank(fresh[j - 1]) || (rank(fresh[j]) == rank(fresh[j - 1]) && fresh[j].t < fresh[j - 1].t)); j--) { Espn t = fresh[j]; fresh[j] = fresh[j - 1]; fresh[j - 1] = t; }
  memcpy(konf, fresh, sizeof konf); konfCount = n; konfLoaded = true; konfAt = time(nullptr);
  return true;
}
bool konfLive() { for (int i = 0; i < konfCount; i++) if (konf[i].state == 'L') return true; return false; }

bool loadLineup() {
  JsonDocument filter;
  JsonObject r = filter["rosters"][0].to<JsonObject>();
  r["homeAway"] = true; r["formation"] = true; r["team"]["shortDisplayName"] = true;
  JsonObject p = r["roster"][0].to<JsonObject>();
  p["jersey"] = true; p["starter"] = true; p["subbedIn"] = true; p["subbedOut"] = true;
  p["position"]["abbreviation"] = true; p["athlete"]["lastName"] = true; p["athlete"]["shortName"] = true;
  p["stats"][0]["name"] = true; p["stats"][0]["value"] = true;
  JsonObject h = filter["header"]["competitions"][0].to<JsonObject>();
  h["status"]["displayClock"] = true; h["status"]["type"]["state"] = true; h["status"]["type"]["shortDetail"] = true;
  h["competitors"][0]["homeAway"] = true; h["competitors"][0]["score"] = true;
  JsonDocument doc;
  if (!fetchJson(String("https://site.api.espn.com/apis/site/v2/sports/soccer/") + ESPN_SLUG[lineLg] + "/summary?event=" + String(lineId), doc, filter, true)) return false;
  lineup[0].n = lineup[1].n = 0;
  for (JsonObject ro : doc["rosters"].as<JsonArray>()) {
    Lineup &l = lineup[strcmp(ro["homeAway"] | "", "home") ? 1 : 0];
    strlcpy(l.team, ascii(ro["team"]["shortDisplayName"] | "").c_str(), sizeof l.team);
    strlcpy(l.formation, ro["formation"] | "", sizeof l.formation);
    for (JsonObject pl : ro["roster"].as<JsonArray>()) {
      if (l.n >= 28) break;
      Player &x = l.p[l.n++]; memset(&x, 0, sizeof x);
      x.nr = num(pl["jersey"]);
      const char *name = pl["athlete"]["lastName"] | ""; if (!*name) name = pl["athlete"]["shortName"] | "";
      strlcpy(x.name, ascii(name).c_str(), sizeof x.name);
      strlcpy(x.pos, pl["position"]["abbreviation"] | "", sizeof x.pos);
      x.start = pl["starter"] | false; x.in = pl["subbedIn"] | false; x.out = pl["subbedOut"] | false;
      for (JsonObject st : pl["stats"].as<JsonArray>()) {
        const char *what = st["name"] | ""; int v = (int)(st["value"] | 0.0f);
        if (!strcmp(what, "totalGoals")) x.goals = v; else if (!strcmp(what, "yellowCards")) x.yellow = v; else if (!strcmp(what, "redCards")) x.red = v;
      }
    }
  }
  JsonObject c = doc["header"]["competitions"][0];
  const char *st = c["status"]["type"]["state"] | "";
  int g1 = 0, g2 = 0;
  for (JsonObject t : c["competitors"].as<JsonArray>()) { if (!strcmp(t["homeAway"] | "", "home")) g1 = num(t["score"]); else g2 = num(t["score"]); }
  String score = String(g1) + ":" + String(g2) + " ";
  if (!strcmp(st, "in")) score += strcmp(c["status"]["type"]["shortDetail"] | "", "HT") ? String(c["status"]["displayClock"] | "") : String("HZ");
  else if (!strcmp(st, "post")) score += "Ende";
  else score = "";
  strlcpy(lineScore, score.c_str(), sizeof lineScore);
  lineLive = strcmp(st, "post") != 0;   // auch vor dem Anpfiff weiter nachsehen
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
  if (code == 200) freshAt = time(nullptr);
  if (!body.length() || body == lastChange) return code != 200 && code != 429;   // bei Fehler lieber neu laden, außer der Dienst bremst gerade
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
  return (insecure ? "! " : "") + String("Stand ") + clockText(freshAt ? freshAt : time(nullptr));
}

int dayFrom() {   // passen nicht alle Spiele auf den Schirm: beendete zuerst weglassen
  int from = 0; while (matchCount - from > 9 && matches[from].finished) from++; return from;
}
void drawDay() {
  tft.fillScreen(C_BG);
  header(groupName[0] ? groupName : "Spieltag", standText());
  if (!matchCount) { tft.setTextDatum(MC_DATUM); tft.setTextColor(C_MUTED, C_BG); tft.drawString("Lade Spiele ...", 160, 130, 2); return; }
  int y = 32;
  int from = dayFrom();
  for (int i = from; i < matchCount && i < from + 9; i++, y += 23) {
    const Match &m = matches[i];
    bool fav = favId && (m.homeId == favId || m.awayId == favId), live = isLive(m);
    bool fresh = m.goalAt && millis() - m.goalAt < GOAL_MARK_MS;   // hier ist gerade ein Tor gefallen
    uint16_t bg = fresh ? C_GOAL : fav ? C_FAV : C_BG;
    tft.fillRect(0, y, 320, 22, bg);
    tft.setTextDatum(TL_DATUM);
    if (fresh) { tft.setTextColor(TFT_YELLOW, bg); tft.drawString(m.minute ? "TOR " + String(m.minute) + "'" : String("TOR"), 4, y + 3, 2); }
    else { tft.setTextColor(live ? C_LIVE : C_MUTED, bg); tft.drawString(live ? String(m.clock[0] ? m.clock : "live") : m.finished ? String("Ende") : dayText(m.kickoff), 4, y + 3, 2); }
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
  buildTable();
  header(blitz ? (page ? "Blitz 10-18" : "Blitz 1-9") : (page ? "Tabelle 10-18" : "Tabelle 1-9"), standText());
  if (!rowCount) { tft.setTextDatum(MC_DATUM); tft.setTextColor(C_MUTED, C_BG); tft.drawString(isCup() ? "Im Pokal gibt es keine Tabelle" : "Lade Tabelle ...", 160, 130, 2); return; }
  tft.setTextColor(C_MUTED, C_BG); tft.setTextDatum(TR_DATUM);
  tft.drawString("Sp", 220, 31, 1); tft.drawString("Diff", 262, 31, 1); tft.drawString("Pkt", 312, 31, 1);
  int y = 41;
  for (int i = page * 9; i < rowCount && i < page * 9 + 9; i++, y += 22) {
    const Row &r = shown[i];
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
    tft.setTextColor(r.live ? C_LIVE : C_INK, bg); tft.drawString(String(r.pts), 312, y + 3, 2);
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
  buildTable();
  for (int i = 0; i < rowCount; i++) if (shown[i].id == favId) { place = i + 1; row = &shown[i]; }
  tft.setTextColor(C_INK, C_BG);
  tft.setTextDatum(TL_DATUM); drawFit(row ? String(row->name) : ascii(favName.c_str()), 8, 36, 236); tft.setTextDatum(MC_DATUM);
  if (row) { tft.setTextColor(C_ACCENT, C_BG); tft.drawString(String(row->live ? "Jetzt " : "") + String(place) + ". Platz  -  " + String(row->pts) + " Punkte", 160, 80, 4); }
  const Match *m = nullptr;
  for (int i = 0; i < matchCount; i++) if (favId && (matches[i].homeId == favId || matches[i].awayId == favId)) m = &matches[i];
  if (favLive()) m = &favGame;   // spielt gerade in einem anderen Wettbewerb
  if (m && (m->g1 >= 0 || !planCount)) {   // Spiel des aktuellen Spieltags
    bool live = isLive(*m);
    tft.setTextColor(live ? C_LIVE : C_MUTED, C_BG);
    tft.drawString(live ? String("Laeuft gerade  ") + m->clock : m->finished ? String("Letztes Spiel") : String("Naechstes Spiel"), 160, 110, 2);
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

// Konferenz: alle deutschen Spiele von heute auf einen Blick
void drawKonf() {
  tft.fillScreen(C_BG);
  header("Konferenz", demo ? String("DEMO") : konfCount > 9 ? "+" + String(konfCount - 9) + " weitere" : konfAt ? "Stand " + clockText(konfAt) : String(""));
  if (demo || !konfCount) {
    tft.setTextDatum(MC_DATUM); tft.setTextColor(C_MUTED, C_BG);
    tft.drawString(demo ? "Nur mit WLAN" : konfLoaded ? "Heute keine Spiele" : "Lade Spiele ...", 160, 130, 2); return;
  }
  String mine = favName.length() ? teamKey(favName.c_str()) : String("");
  for (int i = 0; i < konfCount && i < 9; i++) {
    const Espn &e = konf[i]; int y = 32 + i * 23;
    bool live = e.state == 'L', fav = mine.length() && (strstr(e.hn, mine.c_str()) || strstr(e.an, mine.c_str()));
    uint16_t bg = fav ? C_FAV : C_BG;
    tft.fillRect(0, y, 320, 22, bg);
    tft.setTextDatum(TL_DATUM); tft.setTextColor(live ? C_LIVE : C_MUTED, bg);
    tft.drawString(live ? String(e.clock) : e.state == 'E' ? String("Ende") : e.state == 'X' ? String("abgesagt") : clockText(e.t), 4, y + 3, 2);
    tft.setTextColor(C_INK, bg);
    tft.setTextDatum(TR_DATUM); tft.drawString(e.home, 150, y + 3, 2);
    tft.setTextDatum(TL_DATUM); tft.drawString(e.away, 194, y + 3, 2);
    tft.setTextDatum(TC_DATUM); tft.setTextColor(live ? C_LIVE : C_INK, bg);
    tft.drawString(live || e.state == 'E' ? String(e.g1) + ":" + String(e.g2) : String("-:-"), 172, y + 3, 2);
    tft.drawFastHLine(0, y + 22, 320, C_LINE);
  }
}

// Aufstellung auf dem Spielfeld, quer: Tor links, Angriff rechts
int posLine(const char *p) {   // 0 Tor, 1 Abwehr, 2 defensives, 3 zentrales, 4 offensives Mittelfeld, 5 Sturm
  if (!strcmp(p, "G") || !strcmp(p, "GK")) return 0;
  if (strchr(p, 'B') || !strcmp(p, "D") || !strncmp(p, "CD", 2) || !strcmp(p, "SW")) return 1;   // auch LWB und RWB
  if (!strncmp(p, "DM", 2)) return 2;
  if (!strncmp(p, "AM", 2) || !strncmp(p, "LW", 2) || !strncmp(p, "RW", 2)) return 4;
  if (p[0] == 'F' || !strncmp(p, "CF", 2) || !strncmp(p, "ST", 2) || !strncmp(p, "LF", 2) || !strncmp(p, "RF", 2)) return 5;
  return 3;
}
int posSide(const char *p) {   // 0 links außen, 1 halblinks, 2 Mitte, 3 halbrechts, 4 rechts außen
  int n = strlen(p);
  if (n >= 2 && p[n - 2] == '-') return p[n - 1] == 'L' ? 1 : p[n - 1] == 'R' ? 3 : 2;
  return p[0] == 'L' ? 0 : p[0] == 'R' ? 4 : 2;
}
void drawPlayer(int x, int y, const Player &p, uint16_t color, int maxW) {
  uint16_t c = p.out ? 0x7BEF : color;
  tft.fillCircle(x, y, 10, c); tft.drawCircle(x, y, 10, TFT_WHITE);
  tft.setTextDatum(MC_DATUM); tft.setTextColor(TFT_WHITE, c); tft.drawString(String(p.nr), x, y + 1, 2);
  String n = p.name; while (n.length() > 2 && tft.textWidth(n, 1) > maxW) n.remove(n.length() - 1);
  tft.setTextColor(TFT_WHITE); tft.drawString(n, x, y + 15, 1);
  for (int g = 0; g < p.goals && g < 3; g++) { tft.fillCircle(x + 10 + g * 6, y - 8, 3, TFT_WHITE); tft.drawCircle(x + 10 + g * 6, y - 8, 3, TFT_BLACK); }
  if (p.red || p.yellow) tft.fillRect(x - 15, y - 11, 5, 7, p.red ? TFT_RED : TFT_YELLOW);
  if (p.out) tft.fillTriangle(x + 7, y + 4, x + 14, y + 4, x + 10, y + 9, TFT_RED);   // ausgewechselt
}
void drawLineup() {
  const Lineup &l = lineup[lineSide];
  tft.fillScreen(C_BG);
  tft.fillRect(0, 0, 320, 28, C_ACCENT); tft.fillTriangle(6, 14, 16, 6, 16, 22, TFT_WHITE);   // zurück
  tft.setTextColor(TFT_WHITE, C_ACCENT); tft.setTextDatum(ML_DATUM);
  tft.drawString(String(l.team[0] ? l.team : lineTeam[lineSide]) + "  " + l.formation, 26, 14, 2);
  tft.setTextDatum(MR_DATUM); tft.drawString(lineScore, 314, 14, 2);
  const uint16_t G1 = 0x12C3, G2 = 0x1B65, CHALK = 0xBDF7;
  for (int i = 0; i < 8; i++) tft.fillRect(i * 40, 28, 40, 188, i % 2 ? G2 : G1);
  tft.drawRect(3, 31, 314, 182, CHALK); tft.drawFastVLine(160, 31, 182, CHALK); tft.drawCircle(160, 122, 22, CHALK);
  tft.drawRect(3, 80, 32, 84, CHALK); tft.drawRect(285, 80, 32, 84, CHALK);
  tft.setTextDatum(MC_DATUM); tft.setTextColor(TFT_WHITE);
  if (demo || !lineId) { tft.drawString(demo ? "Aufstellungen nur mit WLAN" : "Keine Daten fuer dieses Spiel", 160, 100, 2); return; }
  if (!l.n) { tft.drawString("Aufstellung noch nicht da", 160, 96, 2); tft.drawString("(kommt etwa 1 Stunde vor Anpfiff)", 160, 146, 2); return; }
  int row[6][11], count[6] = {};
  for (int i = 0; i < l.n; i++) if (l.p[i].start) { int k = posLine(l.p[i].pos); if (count[k] < 11) row[k][count[k]++] = i; }
  for (int k = 0; k < 6; k++) for (int i = 1; i < count[k]; i++)
    for (int j = i; j > 0 && posSide(l.p[row[k][j]].pos) < posSide(l.p[row[k][j - 1]].pos); j--) { int t = row[k][j]; row[k][j] = row[k][j - 1]; row[k][j - 1] = t; }
  int used = 0; for (int k = 0; k < 6; k++) if (count[k]) used++;
  int step = used > 1 ? 264 / (used - 1) : 0, at = 0;
  for (int k = 0; k < 6; k++) {
    if (!count[k]) continue;
    int x = 28 + step * at++;
    for (int i = 0; i < count[k]; i++) drawPlayer(x, 26 + 180 * (i + 1) / (count[k] + 1), l.p[row[k][i]], lineSide ? 0xC2A0 : 0x1B7A, step ? step - 4 : 60);
  }
  // unten: Einwechslungen, sonst die Bank
  bool subs = false; for (int i = 0; i < l.n; i++) if (l.p[i].in) subs = true;
  String t = subs ? "Ein: " : "Bank: ";
  for (int i = 0; i < l.n; i++) if (!l.p[i].start && (!subs || l.p[i].in)) t += String(l.p[i].nr) + " " + l.p[i].name + (l.p[i].goals ? "(T), " : ", ");
  if (t.endsWith(", ")) t.remove(t.length() - 2);
  tft.setTextDatum(TL_DATUM); tft.setTextColor(subs ? C_LIVE : C_MUTED, C_BG);
  for (int line = 0; line < 2 && t.length(); line++) {
    int len = t.length(); while (len > 1 && tft.textWidth(t.substring(0, len), 1) > 312) len--;
    if (len < (int)t.length()) { int sp = t.lastIndexOf(' ', len); if (sp > 0) len = sp; }
    tft.drawString(t.substring(0, len), 4, 219 + line * 11, 1);
    t = t.substring(len); t.trim();
  }
}
void openLineup(int lg, long id, time_t kickoff, const char *home, const char *away, int side) {
  tft.fillScreen(C_BG); header("Aufstellung", "", false);
  tft.setTextDatum(MC_DATUM); tft.setTextColor(C_MUTED, C_BG); tft.drawString("Lade Aufstellung ...", 160, 130, 2);
  if (screen != S_LINEUP) lineBack = screen;
  strlcpy(lineTeam[0], home, sizeof lineTeam[0]); strlcpy(lineTeam[1], away, sizeof lineTeam[1]);
  for (Lineup &l : lineup) { l.n = 0; l.team[0] = l.formation[0] = 0; }
  lineScore[0] = 0; lineLg = lg; lineSide = side; lineLive = true;
  if (!demo && !id) { int n = 0; if (loadEspn(lg, dayStamp(kickoff), espnList, 24, n)) { int j = findEspn(espnList, n, home, away, kickoff); if (j >= 0) id = espnList[j].id; } }
  lineId = id;
  if (id && !demo) loadLineup();
  lastLine = millis(); screen = S_LINEUP; touchPause = millis(); dirty = true;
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
    m.kickoff = now + start[i] * 60; m.g1 = g1[i]; m.g2 = g2[i]; m.finished = m.official = start[i] < -180;
  }
  sortMatches();
  rowCount = 18;
  for (int i = 0; i < 18; i++) { Row &r = rows[i]; strlcpy(r.name, DEMO_TEAMS[i], sizeof r.name); r.id = i + 1; r.pts = DEMO_PTS[i]; r.played = 14; r.diff = DEMO_DIFF[i]; r.goals = 0; r.live = false; }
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
enum Tile { T_LIVE, T_KONF, T_TABLE, T_FAV, T_PLAN, T_CLOCK, T_LEAGUE, T_GOALS, T_SOUND, T_LIGHT, T_ROTATE, T_SETUP, TILES };
const int TILE_W = 74, TILE_H = 65;
int tileX(int i) { return 3 + (i % 4) * (TILE_W + 6); }
int tileY(int i) { return 33 + (i / 4) * (TILE_H + 4); }
void setupPortalScreen();
String clip(const String &t, int n) { return t.length() > (unsigned)n ? t.substring(0, n - 1) + "." : t; }
uint16_t tileColor(int i) {
  switch (i) {
    case T_LIVE: return C_ACCENT;
    case T_KONF: return 0x9009;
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
    case T_KONF: for (int k = 0; k < 4; k++) tft.fillRoundRect(cx - 13 + (k % 2) * 14, cy - 11 + (k / 2) * 12, 12, 10, 2, w); break;   // vier Bildschirme
    default:
      for (int k = 0; k < 8; k++) { float a = k * 0.785f; tft.fillCircle(cx + (int)(11 * cosf(a)), cy + (int)(11 * sinf(a)), 3, w); }
      tft.fillCircle(cx, cy, 9, w); tft.fillCircle(cx, cy, 4, bg);
  }
}
void drawTile(int i, const String &sub) {
  static const char *names[] = { "Live", "Konferenz", "Tabelle", "Verein", "Plan", "Uhr", "Liga", "Tore", "Ton", "Licht", "Wechsel", "Optionen" };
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
  buildTable();
  int place = 0; for (int i = 0; i < rowCount; i++) if (favId && shown[i].id == favId) place = i + 1;
  drawTile(T_LIVE, live ? String(live) + " live" : next ? dayText(next->kickoff) : String("Spieltag"));
  drawTile(T_KONF, konfLive() ? "live" : "heute");
  drawTile(T_TABLE, isCup() ? String("nur Liga") : rowCount ? "1. " + String(shown[0].name) : String("laedt ..."));
  drawTile(T_FAV, place ? String(place) + ". Platz" : favName.length() ? ascii(favName.c_str()) : String("waehlen"));
  drawTile(T_PLAN, planCount ? dateText(plan[0].kickoff).substring(0, 9) : String("-"));
  drawTile(T_CLOCK, clockText(time(nullptr)));
  drawTile(T_LEAGUE, isCup() ? "DFB-Pokal" : league == "bl2" ? "2. Liga" : "1. Liga");
  drawTile(T_GOALS, onlyFav ? "nur Verein" : "alle Spiele");
  drawTile(T_SOUND, soundOn ? "an" : "aus");
  drawTile(T_LIGHT, lightMode == 0 ? "nachts aus" : lightMode == 1 ? "hell" : "gedimmt");
  drawTile(T_ROTATE, rotate ? "automatisch" : "aus");
  drawTile(T_SETUP, "Version " + versionText());
  if (live) tft.fillCircle(tileX(0) + TILE_W - 9, tileY(0) + 9, 4, C_LIVE);   // grüner Punkt: es läuft gerade etwas
}
void openView(int v) { screen = v; touchPause = millis(); rotIdx = 0; nextAuto = 0; dirty = true; }
void nextLeague() {   // 1. Liga → 2. Liga → Pokal
  if (demo) return;
  league = league == "bl1" ? "bl2" : league == "bl2" ? "dfb" : "bl1";
  prefs.putString("liga", league);
  groupId = 0; matchCount = 0; rowCount = 0; lastChange[0] = 0; groupName[0] = 0; status = "";
  lastGroup = lastCheck = lastTable = lastLive = retryAt = 0;
}
void homeTap(int x, int y) {
  if (y < 30) { screen = prevScreen; dirty = true; return; }   // Kopfzeile: zurück
  for (int i = 0; i < TILES; i++) {
    if (x < tileX(i) || x > tileX(i) + TILE_W || y < tileY(i) || y > tileY(i) + TILE_H) continue;
    dirty = true;
    switch (i) {
      case T_LIVE: openView(S_DAY); break;
      case T_KONF: lastKonf = 0; openView(S_KONF); break;
      case T_TABLE: openView(isCup() ? S_DAY : S_TABLE1); break;
      case T_FAV: openView(favId || favName.length() ? S_FAV : S_PICK); break;
      case T_PLAN: openView(S_PLAN); break;
      case T_CLOCK: openView(S_CLOCK); break;
      case T_LEAGUE: nextLeague(); beep(1200, 60); break;
      case T_GOALS: onlyFav = !onlyFav; prefs.putBool("nurVerein", onlyFav); beep(1200, 60); break;
      case T_SOUND: soundOn = !soundOn; prefs.putBool("ton", soundOn); beep(1200, 60); break;
      case T_LIGHT: lightMode = (lightMode + 1) % 3; prefs.putInt("licht", lightMode); break;
      case T_ROTATE: rotate = !rotate; prefs.putBool("rundlauf", rotate); break;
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
  dimmed = nightMode() && !awake && !overlayUntil && !anyLive() && !favLive();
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
    case S_KONF: drawKonf(); break;
    case S_LINEUP: drawLineup(); break;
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
  if (screen == S_LINEUP) {   // Kopfzeile: zurück, Spielfeld: das andere Team
    if (y < 30) { screen = lineBack; dirty = true; return; }
    lineSide = !lineSide; dirty = true; return;
  }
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
  int row = (y - 32) / 23;   // ein Spiel antippen: Aufstellung (links Heim, rechts Gast)
  if (screen == S_KONF) {
    if (y >= 32 && row < 9 && row < konfCount && !demo) { const Espn e = konf[row]; openLineup(e.lg, e.id, e.t, e.home, e.away, x > 172); }
    return;
  }
  if (screen == S_DAY && y >= 32 && row < 9 && dayFrom() + row < matchCount) {
    const Match &m = matches[dayFrom() + row]; openLineup(leagueIdx(), m.espnId, m.kickoff, m.home, m.away, x > 172); return;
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
    if (offSince) {   // WLAN ist wieder da: Hinweis weg und alles sofort nachsehen
      offSince = 0; status = ""; lastGroup = lastCheck = lastTable = lastLive = lastFavGame = lastPlan = retryAt = 0; dirty = true;
    }
    // Nach einem Fehler 20 Sekunden Pause, damit Touch bedienbar bleibt und OpenLigaDB nicht überrannt wird
    auto due = [&](unsigned long &last, unsigned long every) { if ((retryAt && (long)(now - retryAt) < 0) || (last && now - last < every)) return false; last = now; return true; };
    auto done = [&](bool ok, unsigned long &last) { if (ok) dirty = true; else { last = 0; retryAt = millis() + 20000; } };
    bool live = anyLive();
    if (due(lastGroup, 15UL * 60000)) done(refreshGroup(), lastGroup);
    // Während Live-Spielen alle 30 s nachsehen, sonst alle 15 Minuten
    if (groupId && due(lastCheck, live ? (espnOk ? 120000UL : 30000UL) : matchCount ? 15UL * 60000 : 60000UL) && (!matchCount || changed())) {
      bool ok = refreshMatches(); if (!ok) lastChange[0] = 0;
      done(ok, lastCheck);
    }
    // Live-Stände von ESPN: alle 30 s, ältere Spiele ohne Ergebnis alle 15 Minuten
    int open = openGames();
    if (open && due(lastLive, open == 2 ? 30000UL : 15UL * 60000)) { espnOk = refreshLive(); dirty = true; }
    if (favGameDue() && due(lastFavGame, 30000UL) && refreshFavGame()) dirty = true;
    if (screen == S_KONF && !dimmed && due(lastKonf, konfLive() ? 45000UL : konfLoaded ? 5UL * 60000 : 20000UL) && refreshKonf()) dirty = true;
    if (screen == S_LINEUP && lineId && lineLive && due(lastLine, 60000UL) && loadLineup()) dirty = true;
    if (!isCup() && due(lastTable, (live ? 3UL : 30UL) * 60000)) done(refreshTable(), lastTable);
    if (favId && due(lastPlan, 3UL * 3600000)) done(refreshPlan(), lastPlan);
    if (planCount && plan[0].kickoff < time(nullptr) - 3 * 3600) { for (int i = 1; i < planCount; i++) plan[i - 1] = plan[i]; planCount--; dirty = true; }
    kickoffReminder();
    // Neue Version: kurz nach dem Start und dann einmal am Tag, nie während Live-Spielen oder eines Tor-Hinweises
    static unsigned long lastUpd = 0; static bool updChecked = false;
    if (autoUpdate && !anyLive() && !favLive() && !overlayUntil && ((!updChecked && now > 90000) || (updChecked && now - lastUpd > 24UL * 3600000))) {
      updChecked = true; lastUpd = now; checkUpdate(false);
    }
  } else if (WiFi.status() != WL_CONNECTED) {
    // Die letzten Daten bleiben stehen. Jede Minute neu verbinden, jedes fünfte Mal ganz von vorn.
    if (!offSince) { offSince = now | 1; wifiTry = now; wifiTries = 0; status = "WLAN weg"; dirty = true; }
    if (now - wifiTry > 60000) { wifiTry = now; if (++wifiTries % 5) WiFi.reconnect(); else { WiFi.disconnect(); delay(100); WiFi.begin(); } }
  }

  if (overlayUntil) {
    if (millis() > overlayUntil) afterGoal();
    else { blinkOverlay(now); delay(20); return; }
  }
  // Ansichten wechseln automatisch (nach Antippen 60 s Pause); Menü und Gerätetest schließen sich von selbst
  if (screen == S_TEST && now - touchPause > 300000) { screen = S_DAY; led(0, 0, 0); dirty = true; }
  if ((screen == S_HOME || screen == S_PICK) && now - touchPause > 60000) { screen = screen == S_HOME ? prevScreen : S_FAV; dirty = true; }
  if (screen == S_LINEUP && now - touchPause > 10UL * 60000) { screen = lineBack; dirty = true; }
  autoAdvance(now);
  static int lastMinute = -1;
  int minute = (int)(time(nullptr) / 60);
  if (minute != lastMinute) { lastMinute = minute; dirty = true; }   // Uhrzeit und Countdown aktuell halten
  if (dirty) draw();
  delay(20);
}
