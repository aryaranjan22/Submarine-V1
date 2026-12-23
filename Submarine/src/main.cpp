#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
namespace {
constexpr char AP_SSID[] = "SUB-RC-WIFI";
constexpr char AP_PASS[] = "12345678";

constexpr uint8_t PINS[4] = {25, 26, 27, 14}; // L, R, Fill, Empty (one-way only)
enum Pump : uint8_t { P_LEFT = 0, P_RIGHT = 1, P_FILL = 2, P_EMPTY = 3 };

constexpr uint32_t PWM_FREQ = 5000;
constexpr uint8_t  PWM_RES  = 8;
constexpr uint8_t  MAX_PWM  = 200;        // ~78% cap for 3-5V brushless via L298N
constexpr uint32_t FAILSAFE_MS = 1200;    // auto-stop if client stops pinging

WebServer server(80);
uint8_t speedPct = 100;
uint32_t lastCmdMs = 0;
const char* stateLabel = "IDLE";

inline uint8_t duty() {
  return static_cast<uint8_t>((static_cast<uint16_t>(MAX_PWM) * speedPct) / 100);
}

inline void writePump(Pump p, uint8_t val) {
  ledcWrite(PINS[p], val > MAX_PWM ? MAX_PWM : val);
}

void setDrive(uint8_t l, uint8_t r, const char* label) {
  writePump(P_LEFT, l);
  writePump(P_RIGHT, r);
  stateLabel = label;
  lastCmdMs = millis();
}

void setBallast(uint8_t fill, uint8_t empty, const char* label) {
  writePump(P_FILL, fill);
  writePump(P_EMPTY, empty);
  stateLabel = label;
  lastCmdMs = millis();
}

void stopAll(const char* label = "IDLE") {
  for (uint8_t pin : PINS) ledcWrite(pin, 0);
  stateLabel = label;
}

constexpr char INDEX_HTML[] PROGMEM = R"rawliteral(
<!doctype html><meta name=viewport content="width=device-width,initial-scale=1,user-scalable=no">
<title>SUB-RC</title>
<style>
*{box-sizing:border-box;user-select:none;-webkit-user-select:none;touch-action:manipulation}
body{margin:0;padding:16px;background:#000;color:#fbbf24;font:600 14px system-ui,sans-serif;display:grid;place-items:center;min-height:100dvh}
.ui{width:100%;max-width:340px;display:grid;gap:10px}
.top{display:flex;justify-content:space-between;align-items:center;border:1px solid #262626;padding:8px 12px;background:#0a0a0a;font-size:12px}
#st{color:#a3a3a3}
.g3{display:grid;grid-template-columns:repeat(3,1fr);gap:8px}
.g2{display:grid;grid-template-columns:1fr 1fr;gap:8px}
button{background:#0d0d0d;color:#fbbf24;border:1px solid #3f3f46;border-radius:4px;padding:18px 8px;font:inherit;cursor:pointer}
button.on,button:active{background:#f59e0b;color:#000;border-color:#fbbf24}
.stop{border-color:#7f1d1d;color:#f87171;background:#120505;padding:14px}
.box{border:1px solid #262626;background:#0a0a0a;padding:10px 12px;font-size:12px;color:#a3a3a3}
input{width:100%;accent-color:#f59e0b;margin-top:6px}
</style>
<div class=ui>
  <div class=top><span>SUB-RC</span><span id=st>IDLE</span></div>
  <div class=g3>
    <span></span><button data-c=fwd data-l=FWD>FWD</button><span></span>
    <button data-c=left data-l=LEFT>LEFT</button>
    <button data-c=sdrive data-l=HALT>HALT</button>
    <button data-c=right data-l=RIGHT>RIGHT</button>
  </div>
  <div class=g2>
    <button data-c=fill data-l=DIVE>FILL</button>
    <button data-c=empty data-l=SURFACE>EMPTY</button>
  </div>
  <div class=box>
    <div style="display:flex;justify-content:space-between"><span>LIMIT</span><span id=v>100%</span></div>
    <input id=spd type=range min=40 max=100 value=100>
  </div>
  <button class=stop id=stop>STOP ALL</button>
</div>
<script>
const st = document.getElementById('st'), v = document.getElementById('v'), spd = document.getElementById('spd');
let ac = null, hb = null;
const hit = (url) => {
  if (ac) ac.abort();
  ac = new AbortController();
  fetch(url, {signal: ac.signal, keepalive: true}).catch(() => {});
};
const send = (c, l) => { st.textContent = l; hit('/cmd?c=' + c); };
spd.oninput = () => { v.textContent = spd.value + '%'; hit('/speed?v=' + spd.value); };
document.querySelectorAll('[data-c]').forEach(b => {
  const {c, l} = b.dataset, isB = c === 'fill' || c === 'empty';
  const down = e => { e.preventDefault(); b.classList.add('on'); send(c, l); clearInterval(hb); hb = setInterval(() => hit('/ping'), 400); };
  const up   = e => { e.preventDefault(); b.classList.remove('on'); clearInterval(hb); send(isB ? 'sballast' : 'sdrive', 'IDLE'); };
  for (const ev of ['pointerdown']) b.addEventListener(ev, down);
  for (const ev of ['pointerup','pointercancel','pointerleave']) b.addEventListener(ev, up);
});
document.getElementById('stop').onclick = () => { clearInterval(hb); send('stop', 'STOPPED'); };
</script>
)rawliteral";

void handleCmd() {
  const String c = server.arg("c");
  const uint8_t p = duty(); 
  if      (c == "fwd")      setDrive(p, p, "FWD");
  else if (c == "left")     setDrive(0, p, "LEFT");
  else if (c == "right")    setDrive(p, 0, "RIGHT");
  else if (c == "sdrive")   setDrive(0, 0, "IDLE");
  else if (c == "fill")     setBallast(p, 0, "DIVE");
  else if (c == "empty")    setBallast(0, p, "SURFACE");
  else if (c == "sballast") setBallast(0, 0, "IDLE");
  else                      stopAll("STOPPED");
  server.send(200, "text/plain", stateLabel);
}
} // namespace

void setup() {
  Serial.begin(115200);
  for (uint8_t pin : PINS) {
    ledcAttach(pin, PWM_FREQ, PWM_RES);
    ledcWrite(pin, 0);
  }

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  Serial.println(WiFi.softAPIP());

  server.on("/", []() { server.send_P(200, "text/html", INDEX_HTML); });
  server.on("/cmd", handleCmd);
  server.on("/ping", []() { lastCmdMs = millis(); server.send(200, "text/plain", "ok"); });
  server.on("/speed", []() {
    speedPct = constrain(server.arg("v").toInt(), 40, 100);
    lastCmdMs = millis();
    server.send(200, "text/plain", String(speedPct));
  });
  server.begin();
}

void loop() {
  server.handleClient();
  if (lastCmdMs && (millis() - lastCmdMs > FAILSAFE_MS)) {
    lastCmdMs = 0;
    stopAll("FAILSAFE");
  }
}
//Finished actual code time 1:40 Min but it was in Ardiuno IDE and it didnt had Hackatime so i switched to it and got 40 min.