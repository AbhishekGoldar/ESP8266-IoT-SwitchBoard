#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
#include <time.h>

// Credentials

const char* WIFI_SSID = "Your_SSID";
const char* WIFI_PASSWORD = "Your Password";

const char* HTTP_USER = "admin";
const char* HTTP_PASS = "admin";

IPAddress local_IP(192, 168, 1, 184);
IPAddress gateway(192, 168, 1, 1);
IPAddress subnet(255, 255, 255, 0);

const char* MDNS_NAME = "home";    // home.local

const long GMT_OFFSET_SEC = 5 * 3600 + 1800; // Adjust for your timezone
const int DST_OFFSET_SEC = 0;
const char* NTP_SERVER = "pool.ntp.org";

// PIN DEFINATION

#define RELAY1_PIN 5
#define RELAY2_PIN 4
#define RELAY3_PIN 14

#define SWITCH1_PIN 12
#define SWITCH2_PIN 13
#define SWITCH3_PIN 16 // external pulldown required

#define RELAY_ON LOW
#define RELAY_OFF HIGH
const uint8_t relayPins[3] = {RELAY1_PIN, RELAY2_PIN, RELAY3_PIN};
const uint8_t switchPins[3] = {SWITCH1_PIN, SWITCH2_PIN, SWITCH3_PIN};

struct RelayCtl
{
    bool state = false;

    bool rawSwitch = true;
    bool stableSwitch = true;
    unsigned long lastDebounce = 0;

    bool timerActive = false;
    unsigned long timerEndMillis = 0;
    bool timerThenState = false;

    bool schedEnabled = false;
    int8_t sched0nH = -1;
    int8_t sched0nM  = -1;
    int8_t sched0ffH = -1;
    int8_t sched0ffM = -1;
};

RelayCtl relays[3];
ESP8266WebServer server(80);
bool timeSynced = false;
int lastCheckedMinute = -1;

//helpers
void applyRelay(int i, bool on) {
    relays[i].state = on;
    digitalWrite(relayPins[i], on ? RELAY_ON : RELAY_OFF);
}

void cancelTimer(int i){
    relays[i].timerActive = false;
}

bool checkAuth() {
    if (!server.authenticate(HTTP_USER, HTTP_PASS)){
        server.requestAuthentication();
        return false;
    }
    return true;
}

bool getNow(struct tm &timeinfo)
{
    if (!timeSynced) return false;
    time_t now = time (nullptr);
    if (now < 1000000) return false;
    localtime_r(&now, &timeinfo);
    return true;
};

String statusJson() {
    struct tm ti;
    char timeStr[9] = "--:--:--";
    if (getNow(ti)) strftime(timeStr, sizeof(timeStr), "%H:%M:%S", &ti );

    String j = "{\"time\":\"" + String(timeStr) + "\",\"relays\":[";
    for (int i = 0; i < 3; i++) {
        long remain = 0;
        if  (relays[i].timerActive) {
            long diff = (long)(relays[i].timerEndMills - millis());
            remain = diff > 0 ? diff / 1000 : 0;
        }
        j += "{";
        j += "\"state\":" + String(relays[i].state ? "true" : "false") + ",";
        j += "\"timerActive\":" + String(relay[i].timerActive ? "true" : "false") + ",";
        j += "\"timerRemainSec\":" + String(remain) + ",";
        j += "\"timerThenOn\":" + String(relay[i].timerThenState ? "true" : "false") + ",";
        j += "\"schedEnabled\":" + String(relay[i].schedEnabled ? "true" : "false") + ",";
        j += "\"schedOnH\":" + String(relay[i].sched0nH) + ",";
        j += "\"schedOnM\":" + String(relay[i].sched0nM) + ",";
        j += "\"schedOffH\":" + String(relay[i].sched0ffH) + ",";
        j += "\"schedOffM\":" + String(relay[i].sched0ffM);
        j += "}";
        if (i < 2) j += ",";
    }

    j += "]}";
    return j;
}

// HTML PAGE
String relayBlock(int i) {
    String n = String(i);
    String h = "<div class='card'>";
    h += "<h2>Appliance " + String(i + 1) + "</h2>";
    h += "<div class='row'><span>Status: <b id='st" + n + "'>-</b></span>";
    h += "<button onclick=\"toggle(" + n + ")\">Toggle</button></div>";

    h += "<div class='row'><input type='number' id='onmin" + n + "' min='1' value='30' style='width:70px'> min";
    h += "<button onclick=\"runFor(" + n + ",'on_for')\">Turn ON for X min</button></div>";

    h += "<div class='row'><input type='number' id='offmin" + n + "' min='1' value='30' style='width:70px'> min";
    h += "<button onclick=\"runFor(" + n + ",'off_for')\">Turn OFF for X min</button></div>";

    h += "<div class='row'><span id='timer" + n + "'></span>";
    h += "<button onclick=\"cancelTimer(" + n + ")\">Cancel timer</button></div>";

    h += "<hr><div class='row'><label><input type='checkbox' id='schedEn" + n + "'> Daily schedule</label></div>";
    h += "<div class='row'>ON at <input type='time' id='onTime" + n + "'> &nbsp; OFF at <input type='time' id='offTime" + n + "'></div>";
    h += "<div class='row'><button onclick=\"saveSched(" + n + ")\">Save schedule</button></div>";
    h += "</div>";
    return h;
}

void handleRoot() {
  if (!checkAuth()) return;
  String page = "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>";
  page += "<title>Home Control</title><style>";
  page += "body{font-family:Arial,sans-serif;background:#111;color:#eee;margin:0;padding:16px}";
  page += "h1{font-size:20px}.card{background:#1d1d1d;border-radius:10px;padding:14px;margin-bottom:14px}";
  page += ".row{display:flex;align-items:center;gap:8px;margin:6px 0;flex-wrap:wrap}";
  page += "button{background:#f2b705;border:none;color:#111;padding:8px 12px;border-radius:6px;font-weight:bold}";
  page += "input{padding:4px;border-radius:4px;border:1px solid #555;background:#222;color:#eee}";
  page += "#clock{font-size:14px;color:#aaa}</style></head><body>";
  page += "<h1>Home Control</h1><div id='clock'>Device time: --:--:--</div><br>";
  page += relayBlock(0) + relayBlock(1) + relayBlock(2);

  page += "<script>";
  page += "function toggle(r){fetch('/toggle?r='+r).then(refresh)}";
  page += "function runFor(r,mode){let id=mode=='on_for'?'onmin':'offmin';let m=document.getElementById(id+r).value;"
          "fetch('/timer?r='+r+'&mode='+mode+'&mins='+m).then(refresh)}";
  page += "function cancelTimer(r){fetch('/canceltimer?r='+r).then(refresh)}";
  page += "function saveSched(r){let on=document.getElementById('onTime'+r).value;let off=document.getElementById('offTime'+r).value;"
          "let en=document.getElementById('schedEn'+r).checked?1:0;"
          "if(!on||!off){alert('set both times');return}"
          "let [oh,om]=on.split(':');let [fh,fm]=off.split(':');"
          "fetch('/schedule?r='+r+'&onH='+oh+'&onM='+om+'&offH='+fh+'&offM='+fm+'&enabled='+en).then(refresh)}";
  page += "function fmt(s){let m=Math.floor(s/60),sec=s%60;return m+'m '+sec+'s'}";
  page += "function refresh(){fetch('/status').then(r=>r.json()).then(d=>{";
  page += "document.getElementById('clock').innerText='Device time: '+d.time;";
  page += "for(let i=0;i<3;i++){let rl=d.relays[i];";
  page += "document.getElementById('st'+i).innerText=rl.state?'ON':'OFF';";
  page += "document.getElementById('st'+i).style.color=rl.state?'#4caf50':'#e53935';";
  page += "document.getElementById('timer'+i).innerText=rl.timerActive?('Timer: '+fmt(rl.timerRemainSec)+' -> then '+(rl.timerThenOn?'ON':'OFF')):'No active timer';";
  page += "document.getElementById('schedEn'+i).checked=rl.schedEnabled;";
  page += "if(rl.schedOnH>=0)document.getElementById('onTime'+i).value=String(rl.schedOnH).padStart(2,'0')+':'+String(rl.schedOnM).padStart(2,'0');";
  page += "if(rl.schedOffH>=0)document.getElementById('offTime'+i).value=String(rl.schedOffH).padStart(2,'0')+':'+String(rl.schedOffM).padStart(2,'0');";
  page += "}})}";
  page += "setInterval(refresh,2000);refresh();";
  page += "</script></body></html>";

  server.send(200, "text/html", page);
}

// API HANDLERS
void handleStatus() {
    if (!checkAuth()) return;
    server.send(200, "application/json" , statusJson());
}

void handleToggle() {
    if (!checkAuth()) return;
    if (!server.hasArg("r")) {
        server.send(400, "text/plain", "Missing r");
        return;
    }
    int r = server.arg("r").toInt();
    if (r < 0 || r > 2) {
        server.send(400, "text/plain", "bad r");
        return;
    }
    applyRelay(r, !relays[r].state);
    cancelTimer(r);
    server.send(200, "text/plain", "ok");
}

void handleTimer() {
  if (!checkAuth()) return;
  if (!server.hasArg("r") || !server.hasArg("mode") || !server.hasArg("mins")) {
    server.send(400, "text/plain", "missing args"); return;
  }
  int r = server.arg("r").toInt();
  long mins = server.arg("mins").toInt();
  String mode = server.arg("mode");
  if (r < 0 || r > 2 || mins <= 0) { server.send(400, "text/plain", "bad args"); return; }

  if (mode == "on_for") {
    applyRelay(r, true);
    relays[r].timerThenState = false;
  } else if (mode == "off_for") {
    applyRelay(r, false);
    relays[r].timerThenState = true;
  } else {
    server.send(400, "text/plain", "bad mode"); return;
  }
  relays[r].timerActive = true;
  relays[r].timerEndMillis = millis() + mins * 60000UL;
  server.send(200, "text/plain", "ok");
}

void handleCancelTimer(){
    if (!checkAuth()) return;
    if (!server.hasArg("r")) { server.send(400, "text/plain", "missing r"); return; }
    int r = server.arg("r").toInt();
    if (r < 0 || r > 2) { server.send(400, "text/plain", "bad r"); return; }
    cancelTimer(r);
    server.send(200, "text/plain", "ok");
}

void handleSchedule() {
  if (!checkAuth()) return;
  const char* needed[] = {"r", "onH", "onM", "offH", "offM", "enabled"};
  for (auto k : needed) if (!server.hasArg(k)) { server.send(400, "text/plain", "missing args"); return; }

  int r = server.arg("r").toInt();
  if (r < 0 || r > 2) { server.send(400, "text/plain", "bad r"); return; }

  relays[r].schedOnH   = server.arg("onH").toInt();
  relays[r].schedOnM   = server.arg("onM").toInt();
  relays[r].schedOffH  = server.arg("offH").toInt();
  relays[r].schedOffM  = server.arg("offM").toInt();
  relays[r].schedEnabled = server.arg("enabled").toInt() == 1;

  server.send(200, "text/plain", "ok");
}

void handleNotFound() {
  server.send(404, "text/plain", "Not found");
}


// SETUP

void connectWifi() {
    WiFi.mode(WIFI_STA);
    WiFi.config(local_IP, gateway, subnet);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    Serial.print("Connecting to WiFi");
      unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("Connected, IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("WiFi connect failed, will keep retrying in loop()");
  }
}

void time(nullptr)() {
  configTime(GMT_OFFSET_SEC, DST_OFFSET_SEC, NTP_SERVER);
  Serial.print("Syncing time");
  struct tm ti;
  unsigned long start = millis();
  while (!getLocalTime(&ti, 1000) && millis() - start < 15000) {
    Serial.print(".");
  }
  Serial.println();
  if (getLocalTime(&ti)) {
    timeSynced = true;
    Serial.println("Time synced.");
  } else {
    Serial.println("Time sync failed (schedules disabled until it succeeds).");
  }
}

void setup() {
  Serial.begin(115200);
  delay(200);

  for (int i = 0; i < 3; i++) {
    pinMode(relayPins[i], OUTPUT);
    applyRelay(i, false);
    pinMode(switchPins[i], (i < 2) ? INPUT_PULLUP : INPUT); // switch 3 uses external pull-up
    relays[i].rawSwitch = digitalRead(switchPins[i]);
    relays[i].stableSwitch = relays[i].rawSwitch;
  }

  connectWifi();

  if (MDNS.begin(MDNS_NAME)) {
    Serial.println("mDNS started: http://" + String(MDNS_NAME) + ".local");
  }
  MDNS.addService("http", "tcp", 80);

  syncTime();

  server.on("/", handleRoot);
  server.on("/status", handleStatus);
  server.on("/toggle", handleToggle);
  server.on("/timer", handleTimer);
  server.on("/canceltimer", handleCancelTimer);
  server.on("/schedule", handleSchedule);
  server.onNotFound(handleNotFound);
  server.begin();
  Serial.println("HTTP server started");
}

// loopz

void checkSwitches() {
  for (int i = 0; i < 3; i++) {
    bool raw = digitalRead(switchPins[i]);
    if (raw != relays[i].rawSwitch) {
      relays[i].rawSwitch = raw;
      relays[i].lastDebounce = millis();
    }
    if (millis() - relays[i].lastDebounce > 50 && raw != relays[i].stableSwitch) {
      relays[i].stableSwitch = raw;
      // switch closed (LOW) = relay ON
      bool wantOn = (raw == LOW);
      if (wantOn != relays[i].state) {
        cancelTimer(i);
        applyRelay(i, wantOn);
      }
    }
  }
}

void checkTimers() {
  unsigned long now = millis();
  for (int i = 0; i < 3; i++) {
    if (relays[i].timerActive && (long)(now - relays[i].timerEndMillis) >= 0) {
      applyRelay(i, relays[i].timerThenState);
      relays[i].timerActive = false;
    }
  }
}

void checkSchedules() {
  struct tm ti;
  if (!getNow(ti)) return;
  int curH = ti.tm_hour, curM = ti.tm_min;
  if (curM == lastCheckedMinute) return;  // only act once per minute
  lastCheckedMinute = curM;

  for (int i = 0; i < 3; i++) {
    if (!relays[i].schedEnabled) continue;
    if (curH == relays[i].schedOnH && curM == relays[i].schedOnM) {
      cancelTimer(i);
      applyRelay(i, true);
    }
    if (curH == relays[i].schedOffH && curM == relays[i].schedOffM) {
      cancelTimer(i);
      applyRelay(i, false);
    }
  }
}

void loop() {
  MDNS.update();
  server.handleClient();
  checkSwitches();
  checkTimers();
  checkSchedules();

  if (WiFi.status() != WL_CONNECTED) {
    static unsigned long lastRetry = 0;
    if (millis() - lastRetry > 15000) {
      lastRetry = millis();
      connectWifi();
    }
  }
}