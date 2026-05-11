#include <ETH.h>
#include <AsyncUDP.h>
#include <OSCMessage.h>
#include <Adafruit_MCP3008.h>
static int lastRead[] = {0,0,0,0,0,0,0,0};
static int _adcRead[] = {0,0};
Adafruit_MCP3008 adc;
static bool ran = false;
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
IPAddress clientIP  (192, 168, 0,  230);   // <-- client machine IP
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

class BufPrint : public Print {
public:
  uint8_t* buf; size_t pos, cap;
  BufPrint(uint8_t* b, size_t c) : buf(b), pos(0), cap(c) {}
  size_t write(uint8_t b) override { if (pos < cap) buf[pos++] = b; return 1; }
  size_t write(const uint8_t* b, size_t n) override {
    for (size_t i = 0; i < n && pos < cap; i++) buf[pos++] = b[i];
    return n;
  }
};

void sendOSC(IPAddress ip, uint16_t port, OSCMessage& msg) {
  if (!ethConnected || msg.hasError()) return;
  uint8_t buf[256];
  BufPrint bp(buf, sizeof(buf));
  msg.send(bp);
  if (bp.pos) udp.writeTo(buf, bp.pos, ip, port);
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

}

// ══════════════════════════════════════════════════════════════════════════
//  HEARTBEAT
// ══════════════════════════════════════════════════════════════════════════


// ══════════════════════════════════════════════════════════════════════════
//  ETH / UDP INIT
// ══════════════════════════════════════════════════════════════════════════

void startUDP() {
  if (udp.listen(OSC_RX_PORT)) {
    Serial.printf("[UDP] Listening on port %u\n", OSC_RX_PORT);
    udp.onPacket(handleOSC);
  } 
  else {
    Serial.println("[UDP] Failed to bind port!");
  }
}

void onEthEvent(arduino_event_id_t event) {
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
void pollFaders() {
  for (int chan = 0; chan < 8; chan++) {
    int data = adc.readADC(chan);
    if (map(data, 0, 1023, 0, 100) != lastRead[chan]) {
      char addr[32];
      snprintf(addr, sizeof(addr), "/eos/fader/1/%d", chan + 1);
      sendFloat(addr, map(data, 0, 1023, 0, 100) / 100.0f);
      Serial.println(addr);
      lastRead[chan] = map(data, 0, 1023, 0, 100);
      Serial.println("fader changed");  
    }
  }
}

void pollBuiltPins() {
  for (int chan = 32; chan <= 33; chan++) {
    int data = analogRead(chan);
    if (map(data, 0, 4095, 0, 100) != _adcRead[chan - 32]) {
      char addr[32];
      snprintf(addr, sizeof(addr), "/eos/fader/1/%d", chan - 23);
      sendFloat(addr, map(data, 0, 1023, 0, 100) / 100.0f);
      //Serial.println(addr);
      Serial.println(data);
      _adcRead[chan - 32] = map(data, 0, 4095, 0, 100);
    }
  }
}
void setup() {
  Serial.begin(115200);
  delay(500);
  analogReadResolution(10);
  Network.onEvent(onEthEvent);
  adc.begin(14, 17, 15, 5);
    // (sck, mosi, miso, cs);
  ETH.begin(ETH_PHY_TYPE, ETH_PHY_ADDR, 23, 18, 16, ETH_CLOCK_GPIO0_IN);

  Serial.println("[SYS] Waiting for Ethernet...");
  
}

void loop() {
  if (ran == false & millis()>5000){
    sendInt("/eos/fader/1/config/10", 1);
    ran = true;
  }
  pollFaders();
  pollBuiltPins();
}