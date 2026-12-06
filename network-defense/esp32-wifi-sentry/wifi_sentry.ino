/*
 * WiFi Sentry  —  ESP32 Wi-Fi attack detector (DEFENSIVE)
 * ---------------------------------------------------------
 * Passively listens to the 2.4 GHz air around YOUR network and warns you about
 * two of the most common attacks people run against home/office Wi-Fi:
 *
 *   1. Deauthentication / disassociation floods  (someone trying to kick your
 *      devices off the network — the first step of most Wi-Fi attacks).
 *   2. Rogue / "evil-twin" access points broadcasting YOUR SSID from a MAC
 *      address that isn't your real router (someone trying to get your devices
 *      to connect to them instead).
 *
 * It never transmits, never deauths anyone, never connects to anything.
 * It only listens and raises an alarm (Serial log + LED + optional buzzer).
 *
 * Use this only on a network you own or administer.
 *
 * Board:   any ESP32 dev board (ESP32-WROOM etc). 2.4 GHz only.
 * IDE:     Arduino IDE with the "esp32" boards package, or arduino-cli.
 * No external libraries required.
 */

#include <WiFi.h>
#include "esp_wifi.h"
#include <string.h>

// ============================ CONFIG ============================

// The network you want to protect. Set this to your Wi-Fi name exactly.
const char* HOME_SSID = "YOUR_WIFI_NAME";

// Known-good access-point MAC addresses (BSSIDs) for HOME_SSID.
// Add your router + any mesh nodes / extenders / guest-network radios.
//
// Don't know them? Leave this empty, flash the sketch, set HOME_SSID, and open
// the Serial Monitor: Sentry runs in LEARN MODE and prints every BSSID it sees
// broadcasting your SSID. Copy those lines in here, then re-flash.
uint8_t KNOWN_BSSIDS[][6] = {
  // { 0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x33 },
  // { 0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x34 },
};
const int KNOWN_BSSID_COUNT = sizeof(KNOWN_BSSIDS) / 6;

// 0  = hop across all channels (good general coverage)
// 1-13 = lock to your router's channel (best deauth-flood coverage).
const int HOME_CHANNEL = 0;

const int           DEAUTH_ALERT_THRESHOLD = 5;    // deauth+disassoc frames in a window to alarm
const unsigned long WINDOW_MS              = 2000; // detection window length
const unsigned long CHANNEL_HOP_MS         = 300;  // dwell time per channel when hopping
const unsigned long HEARTBEAT_MS           = 10000;// "still alive" status line interval

const int LED_PIN    = 2;    // onboard LED on most ESP32 dev boards
const int BUZZER_PIN = -1;   // set to a GPIO (e.g. 4) for an active buzzer, or -1 to disable

// ================================================================

uint8_t       currentChannel = 1;
unsigned long lastHop        = 0;
unsigned long windowStart    = 0;
unsigned long lastHeartbeat  = 0;

volatile uint32_t deauthWindowCount = 0;
uint32_t          totalDeauth       = 0;
uint32_t          totalRogue        = 0;

// filled by the sniffer callback, consumed in loop() (keeps the callback tiny)
volatile bool rogueFlag    = false;
uint8_t       rogueBSSID[6];
volatile uint8_t rogueChannel = 0;
volatile int8_t  rogueRSSI    = 0;

volatile bool learnFlag   = false;
uint8_t       learnBSSID[6];
uint8_t       learnSeen[12][6];
int           learnSeenCount = 0;

static bool macEq(const uint8_t* a, const uint8_t* b) {
  for (int i = 0; i < 6; i++) if (a[i] != b[i]) return false;
  return true;
}

static bool isKnownBSSID(const uint8_t* b) {
  for (int i = 0; i < KNOWN_BSSID_COUNT; i++)
    if (macEq(KNOWN_BSSIDS[i], b)) return true;
  return false;
}

static void printMac(const uint8_t* m) {
  char buf[18];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
           m[0], m[1], m[2], m[3], m[4], m[5]);
  Serial.print(buf);
}

static void alarm(int flashes) {
  for (int i = 0; i < flashes; i++) {
    digitalWrite(LED_PIN, HIGH);
    if (BUZZER_PIN >= 0) digitalWrite(BUZZER_PIN, HIGH);
    delay(80);
    digitalWrite(LED_PIN, LOW);
    if (BUZZER_PIN >= 0) digitalWrite(BUZZER_PIN, LOW);
    delay(80);
  }
}

// Called by the Wi-Fi driver for every management frame. Keep it SMALL:
// just bump counters / copy a few bytes and flag loop() to do the talking.
static void sniffer(void* buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT) return;
  const wifi_promiscuous_pkt_t* pkt = (const wifi_promiscuous_pkt_t*)buf;
  const uint8_t* p   = pkt->payload;
  const int      len = pkt->rx_ctrl.sig_len;
  if (len < 24) return;

  const uint8_t ftype   = (p[0] >> 2) & 0x03;
  const uint8_t subtype = (p[0] >> 4) & 0x0F;
  if (ftype != 0) return;                 // management frames only

  // ---- Deauth (0x0C) / Disassoc (0x0A) ----
  if (subtype == 0x0C || subtype == 0x0A) {
    deauthWindowCount++;
    totalDeauth++;
    return;
  }

  // ---- Beacon (0x08) / Probe Response (0x05): look for SSID spoofing ----
  if (subtype == 0x08 || subtype == 0x05) {
    if (len < 38) return;
    const uint8_t* bssid = p + 16;        // addr3 = transmitter/BSSID
    const uint8_t* tags  = p + 36;        // tagged params start after fixed params
    const int      tlen  = len - 36;

    int i = 0;
    while (i + 2 <= tlen) {
      const uint8_t id  = tags[i];
      const uint8_t sl  = tags[i + 1];
      if (i + 2 + sl > tlen) break;
      if (id == 0) {                       // SSID element
        char ssid[33];
        int n = sl > 32 ? 32 : sl;
        memcpy(ssid, &tags[i + 2], n);
        ssid[n] = '\0';
        if (strcmp(ssid, HOME_SSID) == 0) {
          if (KNOWN_BSSID_COUNT == 0) {    // LEARN MODE
            if (!learnFlag) { memcpy(learnBSSID, bssid, 6); learnFlag = true; }
          } else if (!isKnownBSSID(bssid)) {
            if (!rogueFlag) {              // ROGUE AP
              memcpy(rogueBSSID, bssid, 6);
              rogueChannel = pkt->rx_ctrl.channel;
              rogueRSSI    = pkt->rx_ctrl.rssi;
              rogueFlag    = true;
            }
          }
        }
        break;
      }
      i += 2 + sl;
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);
  if (BUZZER_PIN >= 0) { pinMode(BUZZER_PIN, OUTPUT); digitalWrite(BUZZER_PIN, LOW); }

  Serial.println();
  Serial.println(F("==================================================="));
  Serial.println(F("  WiFi Sentry — ESP32 Wi-Fi attack detector"));
  Serial.print  (F("  Protecting SSID : ")); Serial.println(HOME_SSID);
  if (KNOWN_BSSID_COUNT == 0) {
    Serial.println(F("  Mode            : LEARN (no known BSSIDs set)"));
    Serial.println(F("  -> Copy the BSSID lines below into KNOWN_BSSIDS, then re-flash."));
  } else {
    Serial.print  (F("  Known BSSIDs    : ")); Serial.println(KNOWN_BSSID_COUNT);
    Serial.println(F("  Mode            : GUARD (watching for deauth + rogue APs)"));
  }
  Serial.println(F("===================================================\n"));

  // Bring up the radio in station mode but NEVER associate — we only listen.
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_promiscuous(false);
  wifi_promiscuous_filter_t filter;
  filter.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT;   // management frames only
  esp_wifi_set_promiscuous_filter(&filter);
  esp_wifi_set_promiscuous_rx_cb(&sniffer);
  esp_wifi_set_promiscuous(true);

  currentChannel = (HOME_CHANNEL > 0) ? HOME_CHANNEL : 1;
  esp_wifi_set_channel(currentChannel, WIFI_SECOND_CHAN_NONE);

  windowStart = lastHeartbeat = millis();
}

void loop() {
  const unsigned long nowMs = millis();

  // Channel hopping (only when HOME_CHANNEL == 0)
  if (HOME_CHANNEL == 0 && nowMs - lastHop >= CHANNEL_HOP_MS) {
    currentChannel = (currentChannel >= 13) ? 1 : currentChannel + 1;
    esp_wifi_set_channel(currentChannel, WIFI_SECOND_CHAN_NONE);
    lastHop = nowMs;
  }

  // Evaluate the deauth window
  if (nowMs - windowStart >= WINDOW_MS) {
    uint32_t c = deauthWindowCount;
    deauthWindowCount = 0;
    windowStart = nowMs;
    if (c >= (uint32_t)DEAUTH_ALERT_THRESHOLD) {
      Serial.print(F("\n[!!] DEAUTH ATTACK  — "));
      Serial.print(c);
      Serial.print(F(" deauth/disassoc frames in "));
      Serial.print(WINDOW_MS); Serial.println(F(" ms. Someone is trying to knock devices offline.\n"));
      alarm(8);
    }
  }

  // Rogue AP flagged by the sniffer
  if (rogueFlag) {
    totalRogue++;
    Serial.print(F("\n[!!] ROGUE AP  — a device is broadcasting \""));
    Serial.print(HOME_SSID);
    Serial.print(F("\" from an UNKNOWN BSSID "));
    printMac(rogueBSSID);
    Serial.print(F("  (ch ")); Serial.print(rogueChannel);
    Serial.print(F(", ")); Serial.print(rogueRSSI); Serial.println(F(" dBm). Possible evil-twin.\n"));
    alarm(5);
    rogueFlag = false;
  }

  // Learn mode: print each new BSSID seen for HOME_SSID
  if (learnFlag) {
    bool seen = false;
    for (int i = 0; i < learnSeenCount; i++)
      if (macEq(learnSeen[i], learnBSSID)) { seen = true; break; }
    if (!seen && learnSeenCount < 12) {
      memcpy(learnSeen[learnSeenCount++], learnBSSID, 6);
      Serial.print(F("  { 0x"));
      for (int i = 0; i < 6; i++) {
        char b[3]; snprintf(b, sizeof(b), "%02X", learnBSSID[i]);
        Serial.print(b);
        Serial.print(i < 5 ? F(", 0x") : F(" },   // <- your AP for "));
      }
      Serial.println(HOME_SSID);
    }
    learnFlag = false;
  }

  // Heartbeat
  if (nowMs - lastHeartbeat >= HEARTBEAT_MS) {
    lastHeartbeat = nowMs;
    Serial.print(F("[ok] ch "));
    Serial.print(currentChannel);
    Serial.print(F(" | uptime "));
    Serial.print(nowMs / 1000); Serial.print(F("s | deauth seen "));
    Serial.print(totalDeauth); Serial.print(F(" | rogue alerts "));
    Serial.println(totalRogue);
  }
}
