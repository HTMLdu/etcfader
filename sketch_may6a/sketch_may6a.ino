#include <ETH.h>
#include <AsyncUDP.h>
#include <ArduinoOSC.h>
#include <Adafruit_MCP3008.h>
#include <Adafruit_MCP3008.h>
int lastRead[] = {0,0,0,0,0,0,0,0};
int adcRead[] = {0,0};
// ── WT32-ETH01 LAN8720 pin config ──────────────────────────────────────────
#define ETH_PHY_ADDR   1
#define ETH_PHY_TYPE   ETH_PHY_LAN8720
#define ETH_PHY_MDC    23
#define ETH_PHY_MDIO   18
#define ETH_PHY_POWER  16
#define ETH_CLK_MODE   ETH_CLOCK_GPIO0_IN

// ── Network config ─────────────────────────────────────────────────────────
#define USE_DHCP        true
IPAddress staticIP  (192, 168, 1, 100);
IPAddress gateway   (192, 168, 1,   1);
IPAddress subnet    (255, 255, 255, 0);
IPAddress dns       (8,   8,   8,   8);

// ── OSC config — edit these two lines ──────────────────────────────────────
IPAddress clientIP  (192, 168, 1,  50);   // <-- client machine IP
#define OSC_RX_PORT   8000                // port ESP listens on
#define OSC_TX_PORT   9000                // port on client to send to

// ── Timings ────────────────────────────────────────────────────────────────
#define HEARTBEAT_MS  2000

// ── Globals ────────────────────────────────────────────────────────────────
AsyncUDP udp;
bool     ethConnected = false;
uint32_t lastHeartbeat = 0;

// ══════════════════════════════════════════════════════════════════════════
//  OSC SEND
// ══════════════════════════════════════════════════════════════════════════

static size_t serialise(OSCMessage& msg, uint8_t* buf, size_t len) {
  if (msg.hasError()) return 0;
  msg.send(buf, len);
  return msg.bytes();
}

// Send to an explicit destination
void sendOSC(IPAddress ip, uint16_t port, OSCMessage& msg) {
  if (!ethConnected) return;
  uint8_t buf[256];
  size_t n = serialise(msg, buf, sizeof(buf));
  if (n) udp.writeTo(buf, n, ip, port);
}

// Send to the hardcoded client
void sendOSC(OSCMessage& msg) {
  sendOSC(clientIP, OSC_TX_PORT, msg);
}

// Reply to whoever sent a received packet
void replyOSC(AsyncUDPPacket& pkt, OSCMessage& msg) {
  sendOSC(pkt.remoteIP(), pkt.remotePort(), msg);
}

// Bundle send to hardcoded client
void sendBundle(OSCBundle& bundle) {
  if (!ethConnected) return;
  uint8_t buf[512];
  bundle.send(buf, sizeof(buf));
  size_t n = bundle.bytes();
  if (n) udp.writeTo(buf, n, clientIP, OSC_TX_PORT);
}

// Typed convenience helpers
void sendFloat (const char* addr, float       v) { OSCMessage m(addr); m.add(v); sendOSC(m); }
void sendInt   (const char* addr, int32_t     v) { OSCMessage m(addr); m.add(v); sendOSC(m); }
void sendString(const char* addr, const char* v) { OSCMessage m(addr); m.add(v); sendOSC(m); }

// ══════════════════════════════════════════════════════════════════════════
//  RECEIVE
// ══════════════════════════════════════════════════════════════════════════

void handleOSC(AsyncUDPPacket& pkt) {
  OSCMessage msg;
  for (size_t i = 0; i < pkt.length(); i++) msg.fill(pkt.data()[i]);

  if (msg.hasError()) {
    Serial.printf("[OSC] Parse error: %d\n", msg.getError());
    return;
  }

  Serial.printf("[OSC] ← %s:%u  %s\n",
    pkt.remoteIP().toString().c_str(),
    pkt.remotePort(),
    msg.getAddress());

  msg.dispatch("/1/fader1", [&pkt](OSCMessage& m) {
    float val = m.getFloat(0);
    Serial.printf("  fader1 = %.3f\n", val);
    OSCMessage ack("/1/fader1"); ack.add(val);
    replyOSC(pkt, ack);
  });

  msg.dispatch("/1/toggle1", [&pkt](OSCMessage& m) {
    int state = m.getInt(0);
    Serial.printf("  toggle1 = %d\n", state);
    digitalWrite(LED_BUILTIN, state);
    OSCMessage ack("/1/toggle1"); ack.add(state);
    replyOSC(pkt, ack);
  });

  msg.dispatch("/ping", [&pkt](OSCMessage& m) {
    OSCMessage pong("/pong");
    pong.add((int32_t)millis());
    replyOSC(pkt, pong);
    Serial.println("  /ping → /pong");
  });

  msg.dispatch("/text", [](OSCMessage& m) {
    char buf[64];
    m.getString(0, buf, sizeof(buf));
    Serial.printf("  text = %s\n", buf);
  });
}

// ══════════════════════════════════════════════════════════════════════════
//  HEARTBEAT
// ══════════════════════════════════════════════════════════════════════════

void sendHeartbeat() {
  OSCBundle bundle;
  bundle.add("/status/uptime").add((int32_t)(millis() / 1000));
  bundle.add("/status/ip").add(ETH.localIP().toString().c_str());
  sendBundle(bundle);
  Serial.printf("[OSC] → heartbeat to %s:%u\n",
    clientIP.toString().c_str(), OSC_TX_PORT);
}

// ══════════════════════════════════════════════════════════════════════════
//  ETH / UDP INIT
// ══════════════════════════════════════════════════════════════════════════

void startUDP() {
  if (udp.listen(OSC_RX_PORT)) {
    Serial.printf("[UDP] Listening on port %u\n", OSC_RX_PORT);
    udp.onPacket(handleOSC);
  } else {
    Serial.println("[UDP] Failed to bind port!");
  }
}

void onEthEvent(WiFiEvent_t event) {
  switch (event) {
    case ARDUINO_EVENT_ETH_START:
      Serial.println("[ETH] Started");
      ETH.setHostname("wt32-osc");
      break;
    case ARDUINO_EVENT_ETH_CONNECTED:
      Serial.println("[ETH] Cable connected");
      break;
    case ARDUINO_EVENT_ETH_GOT_IP:
      Serial.printf("[ETH] IP: %s\n", ETH.localIP().toString().c_str());
      Serial.printf("[OSC] Will send to %s:%u\n",
        clientIP.toString().c_str(), OSC_TX_PORT);
      ethConnected = true;
      startUDP();
      break;
    case ARDUINO_EVENT_ETH_DISCONNECTED:
      Serial.println("[ETH] Disconnected");
      ethConnected = false;
      break;
    case ARDUINO_EVENT_ETH_STOP:
      Serial.println("[ETH] Stopped");
      ethConnected = false;
      break;
  }
}

// ══════════════════════════════════════════════════════════════════════════
void pollFaders(){
  for (int chan=0; chan<8; chan++) {
    data = adc.readADC(chan);
    if data != lastRead[chan]{
      sendOSC("/eos/fader/1/" + String(chan + 1) + "/" + String(map(data,0,1023,0,100)));
      lastRead[chan] = data;
    }
  }

}
void pollBuiltPins(){
  for (int chan=32; chan<=33; chan++){
    data = analogRead(chan);
    if data != adcRead[chan - 32]{
      sendOSC("/eos/fader/1/" + String(chan - 23) + "/" + String(map(data,0,4095,0,100)));
      adcRead[chan - 32] = data;
    }
  }
}
void setup() {
  Serial.begin(115200);
  delay(500);
  pinMode(LED_BUILTIN, OUTPUT);

  WiFi.onEvent(onEthEvent);
  if (!USE_DHCP) ETH.config(staticIP, gateway, subnet, dns);

  ETH.begin(ETH_PHY_ADDR, ETH_PHY_POWER, ETH_PHY_MDC,
            ETH_PHY_MDIO, ETH_PHY_TYPE, ETH_CLK_MODE);

  Serial.println("[SYS] Waiting for Ethernet...");
  sendOSC("/eos/fader/1/config/1/10");
}

void loop() {
  pollFaders();
  pollBuiltPins();
}