#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLE2902.h>

const int RELAY_PIN = 26;              // relay IN wire
const bool RELAY_ON_LEVEL = LOW;       // most relay modules are active-low

#define SVC "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
#define RXU "6e400002-b5a3-f393-e0a9-e50e24dcca9e"
#define TXU "6e400003-b5a3-f393-e0a9-e50e24dcca9e"

BLECharacteristic *tx;
uint8_t cmd[11]; volatile size_t cmdLen = 0;
uint32_t timerAt, timerMs, skipAt, skipMs, syncAt, syncSec, holdAt, lastSend;
bool synced = false, holding = false;
uint16_t from[10], to[10]; int count = 0;

void relay(bool on) { digitalWrite(RELAY_PIN, on ? RELAY_ON_LEVEL : !RELAY_ON_LEVEL); }
uint32_t u32(const uint8_t *p) { return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3]; }
uint32_t remain(uint32_t at, uint32_t ms) { uint32_t e = millis() - at; return e < ms ? (ms - e) / 1000 : 0; }

// seconds left in the active alarm window; next = seconds until the next start
uint32_t window(uint32_t &next) {
  uint32_t best = 0; next = 0;
  if (!synced) return 0;
  uint32_t now = (syncSec + (millis() - syncAt) / 1000) % 86400;
  for (int i = 0; i < count; i++) {
    uint32_t s = from[i] * 60UL, len = (to[i] * 60UL + 86400 - s) % 86400;
    uint32_t in = (now + 86400 - s) % 86400;
    if (in < len) best = max(best, len - in);
    uint32_t wait = 86400 - in;
    if (!next || wait < next) next = wait;
  }
  return best;
}

class Rx : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) {
    size_t n = c->getLength();
    if (cmdLen == 0 && n >= 3 && n <= sizeof(cmd)) { memcpy(cmd, c->getData(), n); cmdLen = n; }
  }
};
class Srv : public BLEServerCallbacks {
  void onDisconnect(BLEServer *s) { s->getAdvertising()->start(); }
};

void handle(size_t n) {
  uint8_t x = 0;
  for (size_t i = 0; i < n; i++) { x ^= cmd[i]; Serial.printf("%02X ", cmd[i]); }
  Serial.println();
  if (cmd[0] != 0xAA || x != 0) return;
  uint32_t next;
  if (cmd[1] == 1 && n == 7) {                    // start timer
    uint32_t d = u32(cmd + 2);
    if (d > 0 && d <= 86400) { timerAt = millis(); timerMs = d * 1000; skipMs = 0; }
  } else if (cmd[1] == 3 && n == 3) {             // stop, also skips the current alarm
    timerMs = 0; skipAt = millis(); skipMs = window(next) * 1000;
  } else if (cmd[1] == 4 && n == 7) {             // set clock
    syncSec = u32(cmd + 2);   // real local time, Unix seconds syncAt = millis(); synced = true;
  } else if (cmd[1] == 5 && n == 3) {             // clear alarms
    count = 0; holdAt = millis(); holding = true;
  } else if (cmd[1] == 6 && n == 7 && count < 10) { // add alarm
    uint16_t s = cmd[2] << 8 | cmd[3], e = cmd[4] << 8 | cmd[5];
    if (s < 1440 && e < 1440) { from[count] = s; to[count] = e; count++; }
  }
}

void setup() {
  digitalWrite(RELAY_PIN, !RELAY_ON_LEVEL);
  pinMode(RELAY_PIN, OUTPUT);
  relay(false);
  Serial.begin(115200);
  BLEDevice::init("SmartCharger");
  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new Srv());
  BLEService *svc = server->createService(SVC);
  tx = svc->createCharacteristic(TXU, BLECharacteristic::PROPERTY_NOTIFY);
  tx->addDescriptor(new BLE2902());
  svc->createCharacteristic(RXU, BLECharacteristic::PROPERTY_WRITE)->setCallbacks(new Rx());
  svc->start();
  server->getAdvertising()->addServiceUUID(SVC);
  server->getAdvertising()->start();
}

void loop() {
  if (cmdLen) { handle(cmdLen); cmdLen = 0; }
  if (holding && millis() - holdAt >= 1000) holding = false;  // no relay flicker while alarms resend
  if (millis() - syncAt >= 86400000UL) { syncAt += 86400000UL; syncSec += 86400; }
  if (timerMs && millis() - timerAt >= timerMs) timerMs = 0;
  if (skipMs && millis() - skipAt >= skipMs) skipMs = 0;
  uint32_t next, w = window(next);
  if (skipMs) w = 0;
  uint32_t t = timerMs ? remain(timerAt, timerMs) : 0;
  bool on = timerMs || w;
  if (!holding) relay(on);
  if (millis() - lastSend >= 1000) {
    lastSend = millis();
    uint8_t state = on ? 2 : (next ? 1 : 0);
    uint32_t left = on ? max(t, w) : next;
    uint8_t p[7] = {0xBB, state, uint8_t(left>>24), uint8_t(left>>16), uint8_t(left>>8), uint8_t(left), 0};
    for (int i = 0; i < 6; i++) p[6] ^= p[i];
    tx->setValue(p, 7); tx->notify();
  }
}
