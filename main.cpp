#include <Arduino.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <EEPROM.h>

const int PIN_BTN1 = 2;
const int PIN_BTN2 = 3;
const int PIN_BUZZ = 4;
const int PIN_LED  = 8;

const int TICKS_BOOT      = 150;
const int TICKS_DEBOUNCE  = 30;
const int TICKS_WAIT_MIN  = 150;
const int TICKS_WAIT_MAX  = 400;
const int TICKS_GO_LIMIT  = 200;
const int TICKS_ROUND_END = 250;
const int TICKS_GAME_OVER = 500;

const byte     EEPROM_MAGIC   = 0xC4;
const byte     EEPROM_VERSION = 1;
const uint16_t NO_RECORD      = 9999;

LiquidCrystal_I2C lcd(0x27, 16, 2);

struct Record {
  char     name[8];
  uint16_t ms;
};

struct SavedData {
  byte   magic;
  byte   version;
  byte   winsNeeded;
  char   names[2][8];
  Record top[3];
  byte   checksum;
};

enum class State {
  BOOT,
  IDLE,
  WAIT,
  GO,
  ROUND_END,
  GAME_OVER
};

enum class RoundResult {
  WIN,
  FALSE_START,
  NO_PRESS
};

struct RoundInfo {
  RoundResult result;
  int         player;
  int         recordPlace;
  uint16_t    ms;
};

SavedData     data;
bool          eepromOk  = false;
State         state     = State::BOOT;
RoundInfo     lastRound = { RoundResult::NO_PRESS, 0, 0, 0 };

unsigned int  stateTime = 0;
int           waitTicks = 0;
unsigned long goMicros  = 0;
int           score[2]  = { 0, 0 };

String        inputLine = "";

volatile bool          tickFlag         = false;
volatile bool          buttonPressed[2] = { false, false };
volatile unsigned long buttonTime[2]    = { 0, 0 };

ISR(TIMER1_COMPA_vect) {
  tickFlag = true;
}

void recordButtonPress(int playerIndex) {
  if (!buttonPressed[playerIndex]) {
    buttonTime[playerIndex]    = micros();
    buttonPressed[playerIndex] = true;
  }
}

void player1ISR() { recordButtonPress(0); }
void player2ISR() { recordButtonPress(1); }

void clearPresses() {
  noInterrupts();
  buttonPressed[0] = false;
  buttonPressed[1] = false;
  interrupts();
}

int getFirstPress(unsigned long &pressTimeOut) {
  noInterrupts();
  bool          p1Pressed = buttonPressed[0];
  bool          p2Pressed = buttonPressed[1];
  unsigned long p1Time    = buttonTime[0];
  unsigned long p2Time    = buttonTime[1];
  interrupts();

  if (!p1Pressed && !p2Pressed) {
    return -1;
  }

  int firstPlayer;
  if (p1Pressed && p2Pressed) {
    if ((long)(p1Time - p2Time) <= 0) {
      firstPlayer = 0;
    } else {
      firstPlayer = 1;
    }
  } else if (p1Pressed) {
    firstPlayer = 0;
  } else {
    firstPlayer = 1;
  }

  if (firstPlayer == 0) {
    pressTimeOut = p1Time;
  } else {
    pressTimeOut = p2Time;
  }

  return firstPlayer;
}

byte calcChecksum() {
  const byte *bytes = (const byte *)&data;
  byte sum = 0;

  for (size_t i = 0; i < sizeof(SavedData) - 1; i++) {
    sum ^= bytes[i];
  }
  return sum;
}

void saveData() {
  data.checksum = calcChecksum();
  EEPROM.put(0, data);
}

void clearTopRecords() {
  for (int i = 0; i < 3; i++) {
    strcpy(data.top[i].name, "---");
    data.top[i].ms = NO_RECORD;
  }
}

bool loadData() {
  EEPROM.get(0, data);

  bool valid = (data.magic == EEPROM_MAGIC) &&
               (data.version == EEPROM_VERSION) &&
               (data.checksum == calcChecksum()) &&
               (data.winsNeeded >= 1 && data.winsNeeded <= 9);

  if (!valid) {
    data.magic      = EEPROM_MAGIC;
    data.version    = EEPROM_VERSION;
    data.winsNeeded = 3;
    strcpy(data.names[0], "P1");
    strcpy(data.names[1], "P2");
    clearTopRecords();
    saveData();
  }

  data.names[0][7] = '\0';
  data.names[1][7] = '\0';
  return valid;
}

int addRecord(int playerIndex, uint16_t ms) {
  if (ms >= data.top[2].ms) {
    return 0;
  }

  int pos = 0;
  while (pos < 2 && ms >= data.top[pos].ms) {
    pos++;
  }

  for (int i = 2; i > pos; i--) {
    data.top[i] = data.top[i - 1];
  }

  strcpy(data.top[pos].name, data.names[playerIndex]);
  data.top[pos].ms = ms;
  saveData();

  return pos + 1;
}

int getMatchWinner() {
  if (score[0] > score[1]) {
    return 0;
  }
  return 1;
}

void printLcdLine(int row, const char *text) {
  lcd.setCursor(0, row);
  int n = 0;
  while (text[n] != '\0' && n < 16) {
    lcd.print(text[n]);
    n++;
  }
  while (n < 16) {
    lcd.print(' ');
    n++;
  }
}

void makeScoreLine(char *line) {
  sprintf(line, "%.6s %d:%d %.6s", data.names[0], score[0], score[1], data.names[1]);
}

void showScreen() {
  char line1[24] = "";
  char line2[24] = "";

  switch (state) {
    case State::BOOT:
      strcpy(line1, "Reakcijos zaid.");
      if (eepromOk) {
        strcpy(line2, "EEPROM OK");
      } else {
        strcpy(line2, "EEPROM default");
      }
      break;

    case State::IDLE:
      sprintf(line1, "Iki %d pergaliu", data.winsNeeded);
      strcpy(line2, "Spausk pradeti");
      break;

    case State::WAIT:
      strcpy(line1, "Pasiruosk...");
      makeScoreLine(line2);
      break;

    case State::GO:
      strcpy(line1, ">>> SPAUSK! <<<");
      makeScoreLine(line2);
      break;

    case State::ROUND_END:
      if (lastRound.result == RoundResult::WIN) {
        sprintf(line1, "%s %u ms", data.names[lastRound.player], lastRound.ms);
        if (lastRound.recordPlace > 0) {
          sprintf(line2, "REKORDAS #%d!", lastRound.recordPlace);
        } else {
          makeScoreLine(line2);
        }
      } else if (lastRound.result == RoundResult::FALSE_START) {
        sprintf(line1, "%s anksti!", data.names[lastRound.player]);
        makeScoreLine(line2);
      } else {
        strcpy(line1, "Niekas nespaude");
        makeScoreLine(line2);
      }
      break;

    case State::GAME_OVER: {
      int winner = getMatchWinner();
      sprintf(line1, "Laimejo %s", data.names[winner]);
      sprintf(line2, "Rezultatas %d:%d", score[0], score[1]);
      break;
    }
  }

  printLcdLine(0, line1);
  printLcdLine(1, line2);
}

void setState(State newState) {
  state     = newState;
  stateTime = 0;
  showScreen();
}

void startRound() {
  digitalWrite(PIN_LED, LOW);
  waitTicks = random(TICKS_WAIT_MIN, TICKS_WAIT_MAX);
  clearPresses();
  setState(State::WAIT);
}

void finishRound(RoundResult res, int player, uint16_t ms, int recordPlace) {
  lastRound.result      = res;
  lastRound.player      = player;
  lastRound.ms          = ms;
  lastRound.recordPlace = recordPlace;

  if (res == RoundResult::WIN) {
    Serial.print(data.names[player]);
    Serial.print(F(" laimi rounda: "));
    Serial.print(ms);
    Serial.print(F(" ms"));
    if (recordPlace > 0) {
      Serial.print(F("  NAUJAS REKORDAS #"));
      Serial.print(recordPlace);
    }
    Serial.println();
  } else if (res == RoundResult::FALSE_START) {
    Serial.print(data.names[player]);
    Serial.println(F(" paspaude per anksti"));
  } else {
    Serial.println(F("Niekas nespaude"));
  }

  Serial.print(F("Rezultatas: "));
  Serial.print(score[0]);
  Serial.print(':');
  Serial.println(score[1]);
  setState(State::ROUND_END);
}

void updateGame() {
  stateTime++;

  unsigned long pressTime = 0;
  int firstPlayer = getFirstPress(pressTime);

  switch (state) {
    case State::BOOT:
      if (stateTime >= TICKS_BOOT) {
        clearPresses();
        setState(State::IDLE);
      }
      break;

    case State::IDLE:
      if (firstPlayer >= 0) {
        score[0] = 0;
        score[1] = 0;
        Serial.println(F("--- Naujas zaidimas ---"));
        startRound();
      }
      break;

    case State::WAIT:
      if (stateTime < TICKS_DEBOUNCE) {
        clearPresses();
        break;
      }

      if (firstPlayer >= 0) {
        int opponent = 1 - firstPlayer;
        score[opponent]++;
        tone(PIN_BUZZ, 300, 300);
        finishRound(RoundResult::FALSE_START, firstPlayer, 0, 0);
      } else if (stateTime >= waitTicks) {
        noInterrupts();
        buttonPressed[0] = false;
        buttonPressed[1] = false;
        digitalWrite(PIN_LED, HIGH);
        goMicros = micros();
        interrupts();

        tone(PIN_BUZZ, 2000, 80);
        setState(State::GO);
      }
      break;

    case State::GO:
      if (firstPlayer >= 0) {
        digitalWrite(PIN_LED, LOW);
        score[firstPlayer]++;

        long diffMicros = (long)(pressTime - goMicros);
        uint16_t reactionMs = 0;
        if (diffMicros > 0) {
          reactionMs = diffMicros / 1000;
        }

        int recordPlace = addRecord(firstPlayer, reactionMs);

        if (recordPlace > 0) {
          tone(PIN_BUZZ, 2500, 150);
        } else {
          tone(PIN_BUZZ, 1500, 150);
        }

        finishRound(RoundResult::WIN, firstPlayer, reactionMs, recordPlace);
      } else if (stateTime >= TICKS_GO_LIMIT) {
        digitalWrite(PIN_LED, LOW);
        finishRound(RoundResult::NO_PRESS, 0, 0, 0);
      }
      break;

    case State::ROUND_END:
      if (stateTime >= TICKS_ROUND_END) {
        bool someoneWon = (score[0] >= data.winsNeeded) || (score[1] >= data.winsNeeded);
        if (someoneWon) {
          int winner = getMatchWinner();
          Serial.print(F("=== Laimejo "));
          Serial.print(data.names[winner]);
          Serial.println(F(" ==="));
          tone(PIN_BUZZ, 1800, 600);
          setState(State::GAME_OVER);
        } else {
          startRound();
        }
      }
      break;

    case State::GAME_OVER:
      if (stateTime >= TICKS_GAME_OVER) {
        clearPresses();
        setState(State::IDLE);
      }
      break;
  }
}

void printTop() {
  Serial.println(F("TOP 3:"));
  for (int i = 0; i < 3; i++) {
    Serial.print(i + 1);
    Serial.print(F(". "));
    if (data.top[i].ms == NO_RECORD) {
      Serial.println(F("---"));
    } else {
      Serial.print(data.top[i].name);
      Serial.print(' ');
      Serial.print(data.top[i].ms);
      Serial.println(F(" ms"));
    }
  }
}

void printHelp() {
  Serial.println(F(
    "\n--- KOMANDOS ------------------------\n"
    "NAME 1|2 <vardas> - vardas (max 7)\n"
    "WINS <1-9>        - pergaliu skaicius\n"
    "TOP               - TOP 3 rekordai\n"
    "SCORE             - rezultatas\n"
    "CLEAR             - istrinti rekordus\n"
    "HELP              - pagalba\n"
    "-------------------------------------"
  ));
  Serial.print(F("P1: "));    Serial.print(data.names[0]);
  Serial.print(F(" | P2: ")); Serial.print(data.names[1]);
  Serial.print(F(" | Iki ")); Serial.print(data.winsNeeded);
  Serial.println(F(" perg.\n-------------------------------------"));
}

void processCommand(String &line) {
  line.trim();

  String command = line;
  String args    = "";
  int spaceIndex = line.indexOf(' ');
  if (spaceIndex != -1) {
    command = line.substring(0, spaceIndex);
    args    = line.substring(spaceIndex + 1);
    args.trim();
  }

  command.toUpperCase();

  if (command == "HELP") {
    printHelp();
  }
  else if (command == "NAME") {
    int secondSpace = args.indexOf(' ');
    if (secondSpace != -1) {
      int playerNum  = args.substring(0, secondSpace).toInt();
      String newName = args.substring(secondSpace + 1);
      newName.trim();

      if ((playerNum == 1 || playerNum == 2) && newName.length() > 0) {
        int playerIndex = playerNum - 1;
        newName.toCharArray(data.names[playerIndex], 8);
        saveData();
        Serial.print(F("OK: P"));
        Serial.print(playerNum);
        Serial.print(F(" = "));
        Serial.println(data.names[playerIndex]);
      } else {
        Serial.println(F("Klaida. Pvz.: NAME 1 Kipras"));
      }
    } else {
      Serial.println(F("Klaida. Pvz.: NAME 1 Kipras"));
    }
  }
  else if (command == "WINS") {
    int newWins = args.toInt();
    if (newWins >= 1 && newWins <= 9) {
      data.winsNeeded = newWins;
      saveData();
      Serial.print(F("OK: iki "));
      Serial.print(newWins);
      Serial.println(F(" pergaliu"));
    } else {
      Serial.println(F("Klaida. Rasyk 1..9, pvz.: WINS 5"));
    }
  }
  else if (command == "TOP") {
    printTop();
  }
  else if (command == "SCORE") {
    Serial.print(data.names[0]);
    Serial.print(' ');
    Serial.print(score[0]);
    Serial.print(':');
    Serial.print(score[1]);
    Serial.print(' ');
    Serial.println(data.names[1]);
  }
  else if (command == "CLEAR") {
    clearTopRecords();
    saveData();
    Serial.println(F("OK: rekordai istrinti"));
  }
  else {
    Serial.print(F("Nezinoma komanda: "));
    Serial.println(line);
    Serial.println(F("Rasyk HELP."));
  }

  if (state == State::IDLE) {
    showScreen();
  }
}

void readSerial() {
  while (Serial.available() > 0) {
    char c = Serial.read();

    if (c == '\n' || c == '\r') {
      if (inputLine.length() > 0) {
        processCommand(inputLine);
        inputLine = "";
      }
    } else if (inputLine.length() < 32) {
      inputLine += c;
    }
  }
}

void setupTimer1() {
  TCCR1A = 0;
  TCCR1B = 0;
  bitSet(TCCR1B, WGM12);
  bitSet(TCCR1B, CS11);
  bitSet(TCCR1B, CS10);
  OCR1A = 2499;
  bitSet(TIMSK1, OCIE1A);
}

void setup() {
  Serial.begin(9600);
  inputLine.reserve(32);

  pinMode(PIN_BTN1, INPUT_PULLUP);
  pinMode(PIN_BTN2, INPUT_PULLUP);
  pinMode(PIN_BUZZ, OUTPUT);
  pinMode(PIN_LED,  OUTPUT);
  digitalWrite(PIN_LED, LOW);

  lcd.init();
  lcd.backlight();

  randomSeed(analogRead(A0));

  eepromOk = loadData();
  Serial.println(F("HW4 reakcijos zaidimas"));
  if (eepromOk) {
    Serial.println(F("EEPROM OK"));
  } else {
    Serial.println(F("EEPROM default"));
  }
  printTop();
  printHelp();

  noInterrupts();
  setupTimer1();
  interrupts();

  attachInterrupt(digitalPinToInterrupt(PIN_BTN1), player1ISR, FALLING);
  attachInterrupt(digitalPinToInterrupt(PIN_BTN2), player2ISR, FALLING);

  setState(State::BOOT);
}

void loop() {
  readSerial();

  if (tickFlag) {
    tickFlag = false;
    updateGame();
  }
}
