#include <Arduino.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <LoRa.h>

// ============================================================
//  1. DIGITAL ID CARD PROFILE (Customize for each device)
// ============================================================
#define NODE_ID            0x01          // Unique 1-byte ID (0x01, 0x02, etc.)
#define CARD_NAME          "ALEX MERCER"
#define CARD_ROLE          "FIELD ENGINEER"
#define CARD_ORG           "APEX SYSTEMS"
#define CARD_BADGE_NO      "ID-2026-0412"
#define CARD_BLOOD_GRP     "O+"
#define CARD_INITIALS      "AM"

// ============================================================
//  2. LORA RA-02 (SX1278) 433MHz SETTINGS
// ============================================================
#define LORA_FREQ          433E6
#define LORA_SYNC_WORD     0xA5
#define LORA_TX_POWER      17
#define BEACON_INTERVAL_MS 15000

// ============================================================
//  3. RA-02 SX1278 LoRa PINS (HSPI) & 3 PUSH BUTTONS
// ============================================================
#define LORA_SCK           25
#define LORA_MISO          26
#define LORA_MOSI          27
#define LORA_SS            33
#define LORA_RST           32
#define LORA_DIO0          35

// Active-LOW push buttons wired between GPIO and GND (internal INPUT_PULLUP)
#define BTN_PREV           13            // UP / LEFT / PREVIOUS
#define BTN_NEXT           14            // DOWN / RIGHT / NEXT
#define BTN_SELECT         16            // OK / SELECT / ACTIVATE

// Portrait display geometry (TFT_eSPI rotation 0 = 240x320)
#define TFT_ROTATION       0
#define SCREEN_W           240
#define SCREEN_H           320

// ============================================================
//  COLOR PALETTE (RGB565)
// ============================================================
#define COL_BG             0x0841
#define COL_CARD           0x10A3
#define COL_HEADER         0x18E5
#define COL_BORDER         0x39E7
#define COL_ACCENT         0x05FF
#define COL_TEXT           0xFFFF
#define COL_MUTED          0x9CD3
#define COL_GREEN          0x2668
#define COL_YELLOW         0xFD20
#define COL_RED            0xF800

// ============================================================
//  TYPES & STATE
// ============================================================
enum ScreenTab { TAB_ID = 0, TAB_COMMS = 1, TAB_NODES = 2 };
enum UserStatus { ST_AVAIL = 0, ST_BUSY = 1, ST_SOS = 2 };

struct ChatMessage {
    uint8_t senderId;
    char senderName[16];
    char text[48];
    int rssi;
    bool isMe;
    bool isSOS;
};

struct PeerNode {
    bool active;
    uint8_t id;
    char name[16];
    char role[16];
    UserStatus status;
    int rssi;
    unsigned long lastSeenMs;
};

struct PushButton {
    uint8_t pin;
    bool allowRepeat;
    int lastRaw;
    int stableState;
    unsigned long lastDebounceMs;
    unsigned long pressStartMs;
    unsigned long lastRepeatMs;
};

TFT_eSPI tft = TFT_eSPI();
SPIClass loraSPI(HSPI);

ScreenTab currentTab = TAB_ID;
UserStatus myStatus = ST_AVAIL;
bool loraReady = false;
int lastRssi = 0;

constexpr int MAX_MSGS = 6;
ChatMessage msgs[MAX_MSGS];
int msgCount = 0;

constexpr int MAX_PEERS = 6;
PeerNode peers[MAX_PEERS];

// Button navigation focus state
int tabFocus = 0;
bool keyboardOpen = false;
int kbFocus = 0;
char draftMsg[44] = "";
int draftLen = 0;

bool sosAlertActive = false;
uint8_t sosSenderId = 0;
char sosSenderName[16] = "";

unsigned long lastBeaconMs = 0;
unsigned long lastNodeRefreshMs = 0;
bool needsRedraw = true;

PushButton buttons[3] = {
    { BTN_PREV,   true,  HIGH, HIGH, 0, 0, 0 },
    { BTN_NEXT,   true,  HIGH, HIGH, 0, 0, 0 },
    { BTN_SELECT, false, HIGH, HIGH, 0, 0, 0 }
};

constexpr unsigned long BTN_DEBOUNCE_MS     = 35;
constexpr unsigned long BTN_REPEAT_DELAY_MS = 420;
constexpr unsigned long BTN_REPEAT_RATE_MS  = 130;

// 8x5 character grid (40 keys) + 4 action buttons = 44 items
constexpr int KB_CHAR_COUNT = 40;
constexpr int KB_TOTAL_ITEMS = 44;
static const char kbChars[KB_CHAR_COUNT] = {
    'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H',
    'I', 'J', 'K', 'L', 'M', 'N', 'O', 'P',
    'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X',
    'Y', 'Z', '0', '1', '2', '3', '4', '5',
    '6', '7', '8', '9', '.', ',', '!', '?'
};

// ============================================================
//  FORWARD DECLARATIONS
// ============================================================
void drawScreen();
void drawTopBar();
void drawBottomNav(int contentItemCount);
void drawIdCardTab();
void drawCommsTab();
void drawNodesTab();
void drawKeyboard();
void drawKeyboardDraft();
void drawKeyboardKey(int idx, bool focused);
void drawSosOverlay();
void drawFocusFrame(int x, int y, int w, int h, bool focused);
void sendBeacon();
void sendChatMessage(uint8_t dstId, const char* text, bool isSOS = false);
void handleLoRaRx();
void handleButtons();
void onButtonPress(int btnIdx);
void handleSerialInput();

// ============================================================
//  HELPERS
// ============================================================
const char* statusLabel(UserStatus st) {
    switch (st) {
        case ST_AVAIL: return "AVAIL";
        case ST_BUSY:  return "BUSY";
        case ST_SOS:   return "SOS!";
    }
    return "AVAIL";
}

uint16_t statusColor(UserStatus st) {
    switch (st) {
        case ST_AVAIL: return COL_GREEN;
        case ST_BUSY:  return COL_YELLOW;
        case ST_SOS:   return COL_RED;
    }
    return COL_GREEN;
}

int countActivePeers() {
    int count = 0;
    for (int i = 0; i < MAX_PEERS; i++) {
        if (peers[i].active) count++;
    }
    return count;
}

int getTabContentCount(ScreenTab tab) {
    switch (tab) {
        case TAB_ID:    return 2; // STATUS, SOS
        case TAB_COMMS: return 4; // OK, MEET, HELP, TYPE
        case TAB_NODES: return countActivePeers();
    }
    return 0;
}

int getTabTotalItems(ScreenTab tab) {
    return getTabContentCount(tab) + 3; // + 3 bottom nav tabs
}

void drawFocusFrame(int x, int y, int w, int h, bool focused) {
    if (!focused) return;
    tft.drawRoundRect(x, y, w, h, 5, TFT_WHITE);
    tft.drawRoundRect(x + 1, y + 1, w - 2, h - 2, 4, TFT_WHITE);
}

void addMessage(uint8_t senderId, const char* name, const char* text, int rssi, bool isMe, bool isSOS) {
    if (msgCount < MAX_MSGS) {
        msgs[msgCount].senderId = senderId;
        strncpy(msgs[msgCount].senderName, name, 15);
        msgs[msgCount].senderName[15] = '\0';
        strncpy(msgs[msgCount].text, text, 47);
        msgs[msgCount].text[47] = '\0';
        msgs[msgCount].rssi = rssi;
        msgs[msgCount].isMe = isMe;
        msgs[msgCount].isSOS = isSOS;
        msgCount++;
    } else {
        for (int i = 0; i < MAX_MSGS - 1; i++) {
            msgs[i] = msgs[i + 1];
        }
        msgs[MAX_MSGS - 1].senderId = senderId;
        strncpy(msgs[MAX_MSGS - 1].senderName, name, 15);
        msgs[MAX_MSGS - 1].senderName[15] = '\0';
        strncpy(msgs[MAX_MSGS - 1].text, text, 47);
        msgs[MAX_MSGS - 1].text[47] = '\0';
        msgs[MAX_MSGS - 1].rssi = rssi;
        msgs[MAX_MSGS - 1].isMe = isMe;
        msgs[MAX_MSGS - 1].isSOS = isSOS;
    }
    if (currentTab == TAB_COMMS && !keyboardOpen && !sosAlertActive) {
        needsRedraw = true;
    }
}

void upsertPeer(uint8_t id, const char* name, const char* role, UserStatus st, int rssi) {
    if (id == NODE_ID) return;
    int emptyIdx = -1;
    for (int i = 0; i < MAX_PEERS; i++) {
        if (peers[i].active && peers[i].id == id) {
            strncpy(peers[i].name, name, 15);
            peers[i].name[15] = '\0';
            strncpy(peers[i].role, role, 15);
            peers[i].role[15] = '\0';
            peers[i].status = st;
            peers[i].rssi = rssi;
            peers[i].lastSeenMs = millis();
            if (currentTab == TAB_NODES && !keyboardOpen && !sosAlertActive) needsRedraw = true;
            return;
        }
        if (!peers[i].active && emptyIdx == -1) emptyIdx = i;
    }
    int idx = (emptyIdx != -1) ? emptyIdx : 0;
    peers[idx].active = true;
    peers[idx].id = id;
    strncpy(peers[idx].name, name, 15);
    peers[idx].name[15] = '\0';
    strncpy(peers[idx].role, role, 15);
    peers[idx].role[15] = '\0';
    peers[idx].status = st;
    peers[idx].rssi = rssi;
    peers[idx].lastSeenMs = millis();
    if (currentTab == TAB_NODES && !keyboardOpen && !sosAlertActive) needsRedraw = true;
}

// ============================================================
//  SETUP & LOOP
// ============================================================
void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.println("\n=== ESP32 Digital ID Card + LoRa RA-02 (Portrait / 3-Btn) ===");

    for (int i = 0; i < 3; i++) {
        pinMode(buttons[i].pin, INPUT_PULLUP);
    }

    tft.init();
    tft.setRotation(TFT_ROTATION);

    tft.fillScreen(COL_BG);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(COL_ACCENT, COL_BG);
    tft.drawString("DIGITAL ID", SCREEN_W / 2, 130, 4);
    tft.drawString("BADGE", SCREEN_W / 2, 160, 4);
    tft.setTextColor(COL_MUTED, COL_BG);
    tft.drawString("Initializing LoRa 433MHz...", SCREEN_W / 2, 196, 2);

    loraSPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_SS);
    LoRa.setSPI(loraSPI);
    LoRa.setPins(LORA_SS, LORA_RST, LORA_DIO0);

    if (LoRa.begin(LORA_FREQ)) {
        LoRa.setSyncWord(LORA_SYNC_WORD);
        LoRa.setTxPower(LORA_TX_POWER);
        LoRa.enableCrc();
        loraReady = true;
        Serial.println("[LoRa] SX1278 433MHz initialized OK.");
        sendBeacon();
    } else {
        loraReady = false;
        Serial.println("[LoRa] Init FAILED! Check wiring/3.3V/antenna.");
    }

    addMessage(NODE_ID, "SYSTEM", loraReady ? "LoRa 433MHz Ready" : "LoRa Offline (Wiring?)", 0, true, false);
    needsRedraw = true;
}

void loop() {
    handleLoRaRx();
    handleButtons();
    handleSerialInput();

    unsigned long now = millis();
    if (loraReady && (now - lastBeaconMs >= BEACON_INTERVAL_MS)) {
        lastBeaconMs = now;
        sendBeacon();
    }

    if (currentTab == TAB_NODES && !keyboardOpen && !sosAlertActive && (now - lastNodeRefreshMs >= 5000)) {
        lastNodeRefreshMs = now;
        needsRedraw = true;
    }

    if (needsRedraw) {
        needsRedraw = false;
        drawScreen();
    }
}

// ============================================================
//  LORA TX / RX
// ============================================================
void sendBeacon() {
    if (!loraReady) return;
    LoRa.beginPacket();
    LoRa.printf("B|%d|%d|%s|%s", NODE_ID, (int)myStatus, CARD_NAME, CARD_ROLE);
    LoRa.endPacket();
    Serial.printf("[TX Beacon] ID=%d Status=%s\n", NODE_ID, statusLabel(myStatus));
}

void sendChatMessage(uint8_t dstId, const char* text, bool isSOS) {
    if (!loraReady) {
        addMessage(NODE_ID, "ERR", "LoRa offline", 0, true, true);
        return;
    }
    LoRa.beginPacket();
    if (isSOS) {
        LoRa.printf("S|%d|%s", NODE_ID, CARD_NAME);
    } else {
        LoRa.printf("M|%d|%d|%s|%s", NODE_ID, dstId, CARD_NAME, text);
    }
    LoRa.endPacket();

    addMessage(NODE_ID, "ME", isSOS ? "SOS BROADCAST SENT!" : text, 0, true, isSOS);
    Serial.printf("[TX] %s\n", isSOS ? "SOS" : text);
}

void handleLoRaRx() {
    if (!loraReady) return;
    int packetSize = LoRa.parsePacket();
    if (packetSize == 0) return;

    char buf[128];
    int idx = 0;
    while (LoRa.available() && idx < (int)sizeof(buf) - 1) {
        buf[idx++] = (char)LoRa.read();
    }
    buf[idx] = '\0';
    lastRssi = LoRa.packetRssi();

    Serial.printf("[RX %ddBm] %s\n", lastRssi, buf);

    char* type = strtok(buf, "|");
    if (!type) return;

    if (strcmp(type, "B") == 0) {
        char* idStr = strtok(nullptr, "|");
        char* stStr = strtok(nullptr, "|");
        char* name  = strtok(nullptr, "|");
        char* role  = strtok(nullptr, "|");
        if (idStr && stStr && name && role) {
            uint8_t id = (uint8_t)atoi(idStr);
            UserStatus st = (UserStatus)constrain(atoi(stStr), 0, 2);
            upsertPeer(id, name, role, st, lastRssi);
            if (!keyboardOpen && !sosAlertActive) {
                drawTopBar();
            }
        }
    } else if (strcmp(type, "M") == 0) {
        char* srcStr = strtok(nullptr, "|");
        char* dstStr = strtok(nullptr, "|");
        char* name   = strtok(nullptr, "|");
        char* text   = strtok(nullptr, "");
        if (srcStr && dstStr && name && text) {
            uint8_t srcId = (uint8_t)atoi(srcStr);
            uint8_t dstId = (uint8_t)atoi(dstStr);
            if (dstId == 0xFF || dstId == NODE_ID) {
                addMessage(srcId, name, text, lastRssi, false, false);
                if (!keyboardOpen && !sosAlertActive) {
                    drawTopBar();
                }
            }
        }
    } else if (strcmp(type, "S") == 0) {
        char* srcStr = strtok(nullptr, "|");
        char* name   = strtok(nullptr, "|");
        if (srcStr && name) {
            sosSenderId = (uint8_t)atoi(srcStr);
            strncpy(sosSenderName, name, 15);
            sosSenderName[15] = '\0';
            sosAlertActive = true;
            addMessage(sosSenderId, name, "SOS EMERGENCY!", lastRssi, false, true);
            needsRedraw = true;
        }
    } else if (strcmp(type, "A") == 0) {
        char* srcStr = strtok(nullptr, "|");
        char* dstStr = strtok(nullptr, "|");
        char* name   = strtok(nullptr, "|");
        if (srcStr && dstStr && name && atoi(dstStr) == NODE_ID) {
            addMessage((uint8_t)atoi(srcStr), name, "ACK'd your SOS", lastRssi, false, false);
        }
    }
}

void handleSerialInput() {
    if (!Serial.available()) return;
    String line = Serial.readStringUntil('\n');
    line.trim();
    if (line.length() > 0) {
        sendChatMessage(0xFF, line.c_str(), false);
        if (currentTab == TAB_COMMS && !keyboardOpen && !sosAlertActive) {
            needsRedraw = true;
        }
    }
}

// ============================================================
//  UI RENDERING (240x320 PORTRAIT)
// ============================================================
void drawScreen() {
    if (sosAlertActive) {
        drawSosOverlay();
        return;
    }
    if (keyboardOpen) {
        drawKeyboard();
        return;
    }

    int totalItems = getTabTotalItems(currentTab);
    tabFocus = constrain(tabFocus, 0, totalItems - 1);

    tft.fillScreen(COL_BG);
    drawTopBar();

    switch (currentTab) {
        case TAB_ID:    drawIdCardTab(); break;
        case TAB_COMMS: drawCommsTab();  break;
        case TAB_NODES: drawNodesTab();  break;
    }

    drawBottomNav(getTabContentCount(currentTab));
}

void drawTopBar() {
    tft.fillRect(0, 0, SCREEN_W, 26, COL_HEADER);
    tft.drawFastHLine(0, 26, SCREEN_W, COL_BORDER);

    tft.fillCircle(12, 13, 5, loraReady ? COL_GREEN : COL_RED);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(COL_TEXT, COL_HEADER);
    char leftBuf[16];
    snprintf(leftBuf, sizeof(leftBuf), "NODE #%02X", NODE_ID);
    tft.drawString(leftBuf, 22, 13, 2);

    if (lastRssi != 0) {
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(COL_MUTED, COL_HEADER);
        char rssiBuf[16];
        snprintf(rssiBuf, sizeof(rssiBuf), "%ddBm", lastRssi);
        tft.drawString(rssiBuf, 128, 13, 2);
    }

    uint16_t stCol = statusColor(myStatus);
    tft.fillRoundRect(180, 4, 54, 18, 4, stCol);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_BLACK, stCol);
    tft.drawString(statusLabel(myStatus), 207, 13, 2);
}

void drawBottomNav(int contentItemCount) {
    tft.fillRect(0, 286, SCREEN_W, 34, COL_HEADER);
    tft.drawFastHLine(0, 286, SCREEN_W, COL_BORDER);

    const char* labels[3] = { "ID CARD", "COMMS", "NODES" };
    for (int i = 0; i < 3; i++) {
        int x = i * 80;
        int w = 80;
        bool active = ((int)currentTab == i);
        bool focused = (tabFocus == contentItemCount + i);
        uint16_t bg = active ? COL_ACCENT : COL_HEADER;
        uint16_t fg = active ? TFT_BLACK : COL_MUTED;
        tft.fillRoundRect(x + 2, 289, w - 4, 28, 4, bg);
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(fg, bg);
        tft.drawString(labels[i], x + w / 2, 303, 2);
        drawFocusFrame(x + 2, 289, w - 4, 28, focused);
    }
}

void drawQrPattern(int x, int y, int size) {
    tft.fillRect(x - 3, y - 3, size + 6, size + 6, TFT_WHITE);
    int cell = size / 7;
    uint32_t seed = NODE_ID * 2654435761UL;
    for (const char* p = CARD_BADGE_NO; *p; p++) {
        seed = seed * 31 + (uint8_t)(*p);
    }
    for (int r = 0; r < 7; r++) {
        for (int c = 0; c < 7; c++) {
            bool corner = (r < 2 && c < 2) || (r < 2 && c > 4) || (r > 4 && c < 2);
            bool bit = corner || ((seed >> ((r * 7 + c) % 31)) & 1);
            if (bit) {
                tft.fillRect(x + c * cell, y + r * cell, cell, cell, TFT_BLACK);
            }
        }
    }
}

void drawIdCardTab() {
    // Portrait badge card container
    tft.fillRoundRect(8, 32, 224, 248, 8, COL_CARD);
    tft.drawRoundRect(8, 32, 224, 248, 8, COL_ACCENT);

    // Top accent banner
    tft.fillRoundRect(8, 32, 224, 26, 8, COL_ACCENT);
    tft.fillRect(8, 46, 224, 12, COL_ACCENT);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(TFT_BLACK, COL_ACCENT);
    tft.drawString(CARD_ORG, 16, 45, 2);

    tft.setTextDatum(MR_DATUM);
    tft.drawString(CARD_BADGE_NO, 224, 45, 2);

    // Avatar initials centered
    tft.fillCircle(120, 88, 24, COL_HEADER);
    tft.drawCircle(120, 88, 24, COL_ACCENT);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(COL_ACCENT, COL_HEADER);
    tft.drawString(CARD_INITIALS, 120, 88, 4);

    // Name & role centered
    tft.setTextColor(COL_TEXT, COL_CARD);
    tft.drawString(CARD_NAME, 120, 127, 4);

    tft.setTextColor(COL_ACCENT, COL_CARD);
    tft.drawString(CARD_ROLE, 120, 148, 2);

    tft.drawFastHLine(18, 160, 204, COL_BORDER);

    // Metadata on left + QR code on right
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(COL_TEXT, COL_CARD);
    char bloodBuf[20];
    snprintf(bloodBuf, sizeof(bloodBuf), "BLOOD: %s", CARD_BLOOD_GRP);
    tft.drawString(bloodBuf, 18, 174, 2);

    tft.setTextColor(COL_MUTED, COL_CARD);
    char nodeBuf[20];
    snprintf(nodeBuf, sizeof(nodeBuf), "NODE : #%02X", NODE_ID);
    tft.drawString(nodeBuf, 18, 192, 2);
    tft.drawString("433MHz LORA", 18, 210, 2);

    drawQrPattern(168, 168, 49);

    // Selectable action buttons (0 = STATUS, 1 = SOS)
    uint16_t stCol = statusColor(myStatus);
    tft.fillRoundRect(16, 228, 128, 40, 6, stCol);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_BLACK, stCol);
    char btnBuf[24];
    snprintf(btnBuf, sizeof(btnBuf), "STATUS: %s", statusLabel(myStatus));
    tft.drawString(btnBuf, 80, 248, 2);
    drawFocusFrame(16, 228, 128, 40, tabFocus == 0);

    tft.fillRoundRect(150, 228, 74, 40, 6, COL_RED);
    tft.setTextColor(COL_TEXT, COL_RED);
    tft.drawString("SOS", 187, 248, 2);
    drawFocusFrame(150, 228, 74, 40, tabFocus == 1);
}

void drawCommsTab() {
    tft.fillRoundRect(8, 32, 224, 198, 6, COL_CARD);
    tft.drawRoundRect(8, 32, 224, 198, 6, COL_BORDER);

    int y = 37;
    tft.setTextDatum(TL_DATUM);
    for (int i = 0; i < msgCount; i++) {
        uint16_t col = msgs[i].isSOS ? COL_RED : (msgs[i].isMe ? COL_ACCENT : COL_GREEN);
        char fullLine[68];
        if (msgs[i].isMe) {
            snprintf(fullLine, sizeof(fullLine), "%s: %s", msgs[i].senderName, msgs[i].text);
        } else {
            snprintf(fullLine, sizeof(fullLine), "#%02X %s: %s", msgs[i].senderId, msgs[i].senderName, msgs[i].text);
        }

        // Split cleanly into up to 2 lines of max 27 chars to fit 212px width
        char line1[28];
        strncpy(line1, fullLine, 27);
        line1[27] = '\0';
        tft.setTextColor(col, COL_CARD);
        tft.drawString(line1, 14, y, 2);

        if (strlen(fullLine) > 27) {
            char line2[28];
            strncpy(line2, fullLine + 27, 27);
            line2[27] = '\0';
            tft.drawString(line2, 14, y + 14, 2);
        }
        y += 31;
    }

    const char* qLabels[4] = { "OK", "MEET", "HELP", "TYPE" };
    uint16_t qCols[4]    = { COL_GREEN, COL_ACCENT, COL_YELLOW, COL_HEADER };
    for (int i = 0; i < 4; i++) {
        int bx = 8 + i * 57;
        tft.fillRoundRect(bx, 236, 53, 42, 5, qCols[i]);
        tft.drawRoundRect(bx, 236, 53, 42, 5, COL_BORDER);
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(i == 3 ? COL_TEXT : TFT_BLACK, qCols[i]);
        tft.drawString(qLabels[i], bx + 26, 257, 2);
        drawFocusFrame(bx, 236, 53, 42, tabFocus == i);
    }
}

void drawNodesTab() {
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(COL_MUTED, COL_BG);
    tft.drawString("NEARBY BADGES (SEL=PING):", 10, 32, 2);

    int activeIdx = 0;
    int y = 52;
    unsigned long now = millis();
    for (int i = 0; i < MAX_PEERS; i++) {
        if (!peers[i].active) continue;
        tft.fillRoundRect(8, y, 224, 35, 5, COL_CARD);
        tft.drawRoundRect(8, y, 224, 35, 5, COL_BORDER);

        tft.fillCircle(18, y + 10, 4, statusColor(peers[i].status));
        tft.setTextDatum(ML_DATUM);
        tft.setTextColor(COL_TEXT, COL_CARD);
        char topLine[26];
        snprintf(topLine, sizeof(topLine), "#%02X %-12s", peers[i].id, peers[i].name);
        tft.drawString(topLine, 26, y + 10, 2);

        tft.setTextDatum(MR_DATUM);
        tft.setTextColor(COL_ACCENT, COL_CARD);
        char rssiBuf[12];
        snprintf(rssiBuf, sizeof(rssiBuf), "%ddBm", peers[i].rssi);
        tft.drawString(rssiBuf, 224, y + 10, 2);

        tft.setTextDatum(ML_DATUM);
        tft.setTextColor(COL_MUTED, COL_CARD);
        tft.drawString(peers[i].role, 26, y + 25, 2);

        tft.setTextDatum(MR_DATUM);
        char ageBuf[12];
        unsigned long ageSec = (now - peers[i].lastSeenMs) / 1000;
        snprintf(ageBuf, sizeof(ageBuf), "%lus", ageSec);
        tft.drawString(ageBuf, 224, y + 25, 2);

        drawFocusFrame(8, y, 224, 35, tabFocus == activeIdx);
        activeIdx++;
        y += 38;
    }

    if (activeIdx == 0) {
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(COL_MUTED, COL_BG);
        tft.drawString("Listening for 433MHz", SCREEN_W / 2, 145, 2);
        tft.drawString("beacons...", SCREEN_W / 2, 165, 2);
    }
}

void drawKeyboardDraft() {
    tft.fillRoundRect(6, 6, 228, 42, 5, COL_CARD);
    tft.drawRoundRect(6, 6, 228, 42, 5, COL_ACCENT);
    tft.setTextDatum(TL_DATUM);

    if (draftLen == 0) {
        tft.setTextColor(COL_MUTED, COL_CARD);
        tft.drawString("Select keys below...", 14, 19, 2);
        return;
    }

    tft.setTextColor(COL_TEXT, COL_CARD);
    char line1[27];
    strncpy(line1, draftMsg, 26);
    line1[26] = '\0';
    tft.drawString(line1, 14, 10, 2);

    if (draftLen > 26) {
        char line2[27];
        strncpy(line2, draftMsg + 26, 26);
        line2[26] = '\0';
        tft.drawString(line2, 14, 27, 2);
    }
}

void drawKeyboardKey(int idx, bool focused) {
    if (idx < KB_CHAR_COUNT) {
        int r = idx / 8;
        int c = idx % 8;
        int x = 4 + c * 29;
        int y = 56 + r * 38;
        uint16_t bg = focused ? COL_ACCENT : COL_HEADER;
        uint16_t fg = focused ? TFT_BLACK : COL_TEXT;
        tft.fillRoundRect(x, y, 27, 34, 4, bg);
        tft.drawRoundRect(x, y, 27, 34, 4, focused ? TFT_WHITE : COL_BORDER);
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(fg, bg);
        char ch[2] = { kbChars[idx], '\0' };
        tft.drawString(ch, x + 13, y + 17, 2);
        if (focused) {
            tft.drawRoundRect(x + 1, y + 1, 25, 32, 3, TFT_WHITE);
        }
        return;
    }

    struct ActionBtn {
        int x;
        int w;
        uint16_t bg;
        uint16_t fg;
        const char* label;
    };
    static const ActionBtn actions[4] = {
        {   4, 54, COL_RED,    COL_TEXT,  "BACK" },
        {  62, 54, COL_HEADER, COL_TEXT,  "SPC"  },
        { 120, 54, COL_YELLOW, TFT_BLACK, "DEL"  },
        { 178, 58, COL_GREEN,  TFT_BLACK, "SEND" }
    };
    int a = idx - KB_CHAR_COUNT;
    int y = 252;
    int h = 44;
    tft.fillRoundRect(actions[a].x, y, actions[a].w, h, 5, actions[a].bg);
    tft.drawRoundRect(actions[a].x, y, actions[a].w, h, 5, focused ? TFT_WHITE : COL_BORDER);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(actions[a].fg, actions[a].bg);
    tft.drawString(actions[a].label, actions[a].x + actions[a].w / 2, y + h / 2, 2);
    drawFocusFrame(actions[a].x, y, actions[a].w, h, focused);
}

void drawKeyboard() {
    tft.fillScreen(COL_BG);
    drawKeyboardDraft();

    for (int i = 0; i < KB_TOTAL_ITEMS; i++) {
        drawKeyboardKey(i, i == kbFocus);
    }

    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(COL_MUTED, COL_BG);
    tft.drawString("PREV/NEXT: Move   SEL: Type", SCREEN_W / 2, 308, 2);
}

void drawSosOverlay() {
    tft.fillScreen(COL_RED);
    tft.drawRect(6, 6, SCREEN_W - 12, SCREEN_H - 12, TFT_WHITE);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, COL_RED);
    tft.drawString("!! SOS ALERT !!", SCREEN_W / 2, 72, 4);

    tft.drawString("FROM:", SCREEN_W / 2, 122, 2);
    tft.drawString(sosSenderName, SCREEN_W / 2, 150, 4);

    char idBuf[16];
    snprintf(idBuf, sizeof(idBuf), "NODE #%02X", sosSenderId);
    tft.drawString(idBuf, SCREEN_W / 2, 180, 2);

    tft.fillRoundRect(25, 224, 190, 50, 8, TFT_WHITE);
    tft.setTextColor(COL_RED, TFT_WHITE);
    tft.drawString("ACK & DISMISS", SCREEN_W / 2, 249, 2);
    drawFocusFrame(25, 224, 190, 50, true);

    tft.setTextColor(TFT_WHITE, COL_RED);
    tft.drawString("Press SELECT to ACK", SCREEN_W / 2, 292, 2);
}

// ============================================================
//  3-BUTTON INPUT HANDLING (PREV=13, NEXT=14, SELECT=16)
// ============================================================
void handleButtons() {
    unsigned long now = millis();
    for (int i = 0; i < 3; i++) {
        int raw = digitalRead(buttons[i].pin);
        if (raw != buttons[i].lastRaw) {
            buttons[i].lastRaw = raw;
            buttons[i].lastDebounceMs = now;
        }

        if ((now - buttons[i].lastDebounceMs) >= BTN_DEBOUNCE_MS) {
            if (raw != buttons[i].stableState) {
                buttons[i].stableState = raw;
                if (raw == LOW) {
                    buttons[i].pressStartMs = now;
                    buttons[i].lastRepeatMs = now;
                    onButtonPress(i);
                }
            } else if (raw == LOW && buttons[i].allowRepeat) {
                if ((now - buttons[i].pressStartMs) >= BTN_REPEAT_DELAY_MS &&
                    (now - buttons[i].lastRepeatMs) >= BTN_REPEAT_RATE_MS) {
                    buttons[i].lastRepeatMs = now;
                    onButtonPress(i);
                }
            }
        }
    }
}

void onButtonPress(int btnIdx) {
    // 1. SOS alert overlay
    if (sosAlertActive) {
        if (btnIdx == 2) { // BTN_SELECT
            if (loraReady) {
                LoRa.beginPacket();
                LoRa.printf("A|%d|%d|%s", NODE_ID, sosSenderId, CARD_NAME);
                LoRa.endPacket();
            }
            sosAlertActive = false;
            needsRedraw = true;
        }
        return;
    }

    // 2. Portrait on-screen keyboard
    if (keyboardOpen) {
        if (btnIdx == 0) { // BTN_PREV
            int prev = kbFocus;
            kbFocus = (kbFocus + KB_TOTAL_ITEMS - 1) % KB_TOTAL_ITEMS;
            drawKeyboardKey(prev, false);
            drawKeyboardKey(kbFocus, true);
        } else if (btnIdx == 1) { // BTN_NEXT
            int prev = kbFocus;
            kbFocus = (kbFocus + 1) % KB_TOTAL_ITEMS;
            drawKeyboardKey(prev, false);
            drawKeyboardKey(kbFocus, true);
        } else if (btnIdx == 2) { // BTN_SELECT
            if (kbFocus < KB_CHAR_COUNT) {
                if (draftLen < (int)sizeof(draftMsg) - 1) {
                    draftMsg[draftLen++] = kbChars[kbFocus];
                    draftMsg[draftLen] = '\0';
                    drawKeyboardDraft();
                }
            } else if (kbFocus == KB_CHAR_COUNT) { // BACK
                keyboardOpen = false;
                needsRedraw = true;
            } else if (kbFocus == KB_CHAR_COUNT + 1) { // SPC
                if (draftLen < (int)sizeof(draftMsg) - 1) {
                    draftMsg[draftLen++] = ' ';
                    draftMsg[draftLen] = '\0';
                    drawKeyboardDraft();
                }
            } else if (kbFocus == KB_CHAR_COUNT + 2) { // DEL
                if (draftLen > 0) {
                    draftMsg[--draftLen] = '\0';
                    drawKeyboardDraft();
                }
            } else { // SEND
                if (draftLen > 0) {
                    sendChatMessage(0xFF, draftMsg, false);
                    draftLen = 0;
                    draftMsg[0] = '\0';
                }
                keyboardOpen = false;
                needsRedraw = true;
            }
        }
        return;
    }

    // 3. Normal tab navigation & selection
    int contentCount = getTabContentCount(currentTab);
    int totalItems = contentCount + 3;

    if (btnIdx == 0) { // BTN_PREV
        tabFocus = (tabFocus + totalItems - 1) % totalItems;
        needsRedraw = true;
        return;
    }
    if (btnIdx == 1) { // BTN_NEXT
        tabFocus = (tabFocus + 1) % totalItems;
        needsRedraw = true;
        return;
    }

    // BTN_SELECT
    if (tabFocus >= contentCount) {
        ScreenTab next = (ScreenTab)(tabFocus - contentCount);
        if (next != currentTab) {
            currentTab = next;
            tabFocus = 0;
            needsRedraw = true;
        }
        return;
    }

    if (currentTab == TAB_ID) {
        if (tabFocus == 0) {
            myStatus = (UserStatus)((myStatus + 1) % 3);
            sendBeacon();
            if (myStatus == ST_SOS) sendChatMessage(0xFF, "", true);
            needsRedraw = true;
        } else if (tabFocus == 1) {
            myStatus = ST_SOS;
            sendBeacon();
            sendChatMessage(0xFF, "", true);
            needsRedraw = true;
        }
    } else if (currentTab == TAB_COMMS) {
        if (tabFocus == 0)      { sendChatMessage(0xFF, "OK / COPY"); needsRedraw = true; }
        else if (tabFocus == 1) { sendChatMessage(0xFF, "MEET ME");   needsRedraw = true; }
        else if (tabFocus == 2) { sendChatMessage(0xFF, "NEED HELP"); needsRedraw = true; }
        else if (tabFocus == 3) {
            keyboardOpen = true;
            kbFocus = 0;
            needsRedraw = true;
        }
    } else if (currentTab == TAB_NODES) {
        int idx = 0;
        for (int i = 0; i < MAX_PEERS; i++) {
            if (!peers[i].active) continue;
            if (idx == tabFocus) {
                sendChatMessage(peers[i].id, "PING!");
                currentTab = TAB_COMMS;
                tabFocus = 0;
                needsRedraw = true;
                break;
            }
            idx++;
        }
    }
}
