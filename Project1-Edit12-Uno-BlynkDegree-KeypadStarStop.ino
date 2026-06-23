// Project1-Edit13-Uno-RAMLite-NoMPUDisplay.ino
// UNO คุมมอเตอร์ + Keypad + LCD + LED Status + รับคำสั่งจาก ESP8266/Blynk
// เวอร์ชันนี้ปรับลด RAM:
// 1) ไม่ใช้ String
// 2) ไม่เก็บ/ไม่แปลงค่า MPU แล้ว
// 3) ถ้า ESP ส่ง X:174.50 มา UNO จะรับแล้วทิ้ง
// 4) Serial ปริ้นเฉพาะจังหวะสำคัญ
// 5) ปุ่ม D และ * = Stop
// 6) รองรับ Blynk Degree: ESP ส่ง 1/2/3/4 แล้วส่ง # อัตโนมัติ

#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Keypad.h>
#include <SoftwareSerial.h>
#include <avr/pgmspace.h>

// ================= LCD I2C =================
LiquidCrystal_I2C lcd(0x27, 16, 2);

// ================= Serial From ESP8266 =================
// UNO D12 = RX รับจาก ESP8266 TX
// UNO D13 = TX ส่งไป ESP8266 RX
SoftwareSerial espSerial(12, 13);  // RX, TX

// ใช้ char buffer แทน String เพื่อลด RAM
const byte ESP_LINE_SIZE = 24;
char espLine[ESP_LINE_SIZE];
byte espIndex = 0;

// ================= Keypad 4x4 =================
const byte ROWS = 4;
const byte COLS = 4;

char keys[ROWS][COLS] = {
  {'D', 'C', 'B', 'A'},
  {'#', '9', '6', '3'},
  {'0', '8', '5', '2'},
  {'*', '7', '4', '1'}
};

byte rowPins[ROWS] = {2, 3, 4, 5};
byte colPins[COLS] = {6, 7, 8, 9};

Keypad keypad = Keypad(makeKeymap(keys), rowPins, colPins, ROWS, COLS);

// ================= BTS7650 / BTS7960 =================
#define RPWM_PIN 11
#define LPWM_PIN 10

int motorSpeed = 200;

// ================= LED Status Module =================
// IN1 -> A0 = ไฟแดง
// IN2 -> A1 = ไฟเขียว
#define RED_LED_PIN   A0
#define GREEN_LED_PIN A1

const byte LED_ON  = HIGH;
const byte LED_OFF = LOW;

// ================= Time Setting =================
const unsigned long COUNTDOWN_TIME = 3000;

const unsigned long AUTO_IN_TIME   = 28000;  // มอเตอร์หมุน IN 28 วินาที
const unsigned long AUTO_OUT_TIME  = 22000;  // มอเตอร์หมุน OUT 22 วินาที

// ================= Degree Time Setting =================
const int MAX_DEGREE_SETTING = 40;
const unsigned long MAX_DEGREE_RUN_TIME = 28000;

// false = ใช้ MOTOR OUT, true = ใช้ MOTOR IN
const bool DEGREE_TIME_USE_MOTOR_IN = true;

unsigned long modeStartTime = 0;
unsigned long modeDuration = 0;
unsigned long pauseRemainTime = 0;
unsigned long lastLcdUpdate = 0;
unsigned long lcdHoldUntil = 0;

int selectedDegree = 0;
int runningTargetDegree = 0;
unsigned long runningDegreeTimeMs = 0;

// ================= Mode =================
enum MotorMode {
  MODE_STOP,
  MODE_MANUAL_IN,
  MODE_MANUAL_OUT,
  MODE_COUNTDOWN,
  MODE_AUTO_IN,
  MODE_AUTO_OUT,
  MODE_PAUSE,
  MODE_DEGREE_TIME_MOVE
};

MotorMode currentMode = MODE_STOP;
MotorMode pauseBeforeMode = MODE_STOP;

// ================= LCD Center =================
void clearLcdRow(byte row) {
  lcd.setCursor(0, row);
  lcd.print(F("                "));
}

void printCenterRaw(byte row, const char *text) {
  byte len = strlen(text);
  int position = (16 - len) / 2;

  if (position < 0) {
    position = 0;
  }

  clearLcdRow(row);
  lcd.setCursor(position, row);
  lcd.print(text);
}

void printCenterF(byte row, const __FlashStringHelper *text) {
  char buffer[17];
  strncpy_P(buffer, (PGM_P)text, 16);
  buffer[16] = '\0';

  printCenterRaw(row, buffer);
}

// ================= Motor Basic =================
void motorStopOnly() {
  analogWrite(RPWM_PIN, 0);
  analogWrite(LPWM_PIN, 0);
}

void motorInRun() {
  analogWrite(RPWM_PIN, motorSpeed);
  analogWrite(LPWM_PIN, 0);
}

void motorOutRun() {
  analogWrite(RPWM_PIN, 0);
  analogWrite(LPWM_PIN, motorSpeed);
}

void motorDegreeTimeRun() {
  if (DEGREE_TIME_USE_MOTOR_IN) {
    motorInRun();
  }
  else {
    motorOutRun();
  }
}

// ================= Helper =================
int getRemainSec() {
  unsigned long elapsedTime = millis() - modeStartTime;

  if (elapsedTime >= modeDuration) {
    return 0;
  }

  return (modeDuration - elapsedTime + 999) / 1000;
}

unsigned long calculateDegreeTimeMs(int degree) {
  degree = constrain(degree, 0, MAX_DEGREE_SETTING);
  return (unsigned long)degree * MAX_DEGREE_RUN_TIME / MAX_DEGREE_SETTING;
}

void holdLcdMessage(unsigned long holdTime) {
  lcdHoldUntil = millis() + holdTime;
}

// ================= LCD Degree Display =================
void showSetDegreeDisplay(int degree) {
  char text[17];

  snprintf(text, sizeof(text), "SET %d DEG", degree);
  printCenterRaw(0, text);
  printCenterF(1, F("PRESS # START"));
}

void showRunDegreeDisplay(int degree) {
  char text[17];

  snprintf(text, sizeof(text), "RUN %d DEG", degree);
  printCenterRaw(0, text);

  snprintf(text, sizeof(text), "LEFT %d SEC", getRemainSec());
  printCenterRaw(1, text);
}

// ================= LED Status Control =================
void setStatusLedReady() {
  digitalWrite(RED_LED_PIN, LED_OFF);
  digitalWrite(GREEN_LED_PIN, LED_ON);
}

void setStatusLedBusy() {
  digitalWrite(RED_LED_PIN, LED_ON);
  digitalWrite(GREEN_LED_PIN, LED_OFF);
}

void updateStatusLedByMode() {
  if (currentMode == MODE_STOP) {
    setStatusLedReady();
  }
  else {
    setStatusLedBusy();
  }
}

// ================= Setup =================
void setup() {
  Serial.begin(9600);
  espSerial.begin(9600);

  pinMode(RPWM_PIN, OUTPUT);
  pinMode(LPWM_PIN, OUTPUT);

  pinMode(RED_LED_PIN, OUTPUT);
  pinMode(GREEN_LED_PIN, OUTPUT);

  motorStopOnly();
  setStatusLedReady();

  lcd.begin();
  lcd.backlight();

  lcd.clear();
  printCenterF(0, F("SYSTEM READY"));
  printCenterF(1, F("1-4 SET C AUTO"));

  Serial.println(F("System Ready"));
  Serial.println(F("A=IN B=OUT C=AUTO D/*=STOP"));
  Serial.println(F("1-4=Degree  #=Start"));
  Serial.println(F("MPU X line ignored"));
}

// ================= Loop =================
void loop() {
  readKeypad();
  readEspCommand();
  runAutoMode();
  runDegreeTimeMode();
  updatePauseLcd();
  updateSelectedDegreeLcd();
  updateMainLcdOnStop();
  updateStatusLedByMode();
}

// ================= Read Keypad =================
void readKeypad() {
  char key = keypad.getKey();

  if (key) {
    Serial.print(F("KEY: "));
    Serial.println(key);
    handleCommand(key);
  }
}

// ================= Read ESP8266 Line =================
void readEspCommand() {
  while (espSerial.available()) {
    char ch = espSerial.read();

    if (ch == '\n' || ch == '\r') {
      if (espIndex > 0) {
        espLine[espIndex] = '\0';
        processEspLine(espLine);
        espIndex = 0;
      }
    }
    else {
      if (espIndex < ESP_LINE_SIZE - 1) {
        espLine[espIndex] = ch;
        espIndex++;
      }
      else {
        // ข้อความยาวเกิน ให้ทิ้ง เพื่อกัน buffer ล้น
        espIndex = 0;
      }
    }
  }
}

// ================= Process ESP8266 Line =================
void processEspLine(const char *line) {
  // ถ้า ESP ส่งค่า MPU เช่น X:174.50
  // เวอร์ชันนี้ไม่ใช้ MPU แล้ว จึงรับแล้วทิ้งทันที ไม่ปริ้น ไม่แปลงค่า
  if (line[0] == 'X' && line[1] == ':') {
    return;
  }

  // รับคำสั่งจาก ESP8266/Blynk เช่น A B C D 1 2 3 4 #
  if (line[0] != '\0' && line[1] == '\0') {
    char cmd = line[0];

    Serial.print(F("ESP CMD: "));
    Serial.println(cmd);

    handleCommand(cmd);
  }
}

// ================= Command Center =================
void handleCommand(char cmd) {
  if (cmd == 'A') {
    motorInManual();
  }
  else if (cmd == 'B') {
    motorOutManual();
  }
  else if (cmd == 'C') {
    handleCButton();
  }
  else if (cmd == 'D' || cmd == '*') {
    stopMotor();
  }
  else if (cmd == '1') {
    selectDegree(10);
  }
  else if (cmd == '2') {
    selectDegree(20);
  }
  else if (cmd == '3') {
    selectDegree(30);
  }
  else if (cmd == '4') {
    selectDegree(40);
  }
  else if (cmd == '#') {
    confirmDegreeTimeMove();
  }
}

// ================= Select Degree =================
void selectDegree(int degree) {
  selectedDegree = degree;

  motorStopOnly();

  if (currentMode != MODE_PAUSE) {
    currentMode = MODE_STOP;
  }

  updateStatusLedByMode();

  lcd.clear();
  showSetDegreeDisplay(selectedDegree);

  Serial.print(F("SET DEG: "));
  Serial.println(selectedDegree);
}

// ================= Confirm Degree Time Move =================
void confirmDegreeTimeMove() {
  if (selectedDegree <= 0) {
    motorStopOnly();
    currentMode = MODE_STOP;
    updateStatusLedByMode();

    lcd.clear();
    printCenterF(0, F("SELECT 1-4"));
    printCenterF(1, F("THEN PRESS #"));
    holdLcdMessage(1500);

    Serial.println(F("NO DEG SELECT"));
    return;
  }

  runningTargetDegree = selectedDegree;
  runningDegreeTimeMs = calculateDegreeTimeMs(runningTargetDegree);

  currentMode = MODE_DEGREE_TIME_MOVE;
  modeStartTime = millis();
  modeDuration = runningDegreeTimeMs;
  lastLcdUpdate = 0;

  motorDegreeTimeRun();
  updateStatusLedByMode();

  lcd.clear();
  showRunDegreeDisplay(runningTargetDegree);

  Serial.print(F("RUN DEG: "));
  Serial.println(runningTargetDegree);
}

// ================= Run Degree Time Mode =================
void runDegreeTimeMode() {
  if (currentMode != MODE_DEGREE_TIME_MOVE) {
    return;
  }

  unsigned long elapsedTime = millis() - modeStartTime;

  if (millis() - lastLcdUpdate >= 500) {
    lastLcdUpdate = millis();
    showRunDegreeDisplay(runningTargetDegree);
  }

  if (elapsedTime >= modeDuration) {
    motorStopOnly();
    currentMode = MODE_STOP;
    updateStatusLedByMode();

    char text[17];
    snprintf(text, sizeof(text), "DONE %d DEG", runningTargetDegree);

    lcd.clear();
    printCenterRaw(0, text);
    printCenterF(1, F("MOTOR STOP"));
    holdLcdMessage(2000);

    Serial.println(F("DEG DONE"));

    selectedDegree = 0;
    runningTargetDegree = 0;
    runningDegreeTimeMs = 0;
  }
}

// ================= C Button =================
void handleCButton() {
  if (currentMode == MODE_COUNTDOWN || currentMode == MODE_AUTO_IN || currentMode == MODE_AUTO_OUT) {
    pauseAutoMode();
    return;
  }

  if (currentMode == MODE_PAUSE) {
    resumeAutoMode();
    return;
  }

  selectedDegree = 0;
  startCountdown(COUNTDOWN_TIME);
}

// ================= Countdown =================
void startCountdown(unsigned long durationTime) {
  selectedDegree = 0;
  currentMode = MODE_COUNTDOWN;
  modeStartTime = millis();
  modeDuration = durationTime;
  lastLcdUpdate = 0;

  motorStopOnly();
  updateStatusLedByMode();

  lcd.clear();
  printCenterF(0, F("AUTO START"));

  char text[17];
  snprintf(text, sizeof(text), "WAIT %d SEC", getRemainSec());
  printCenterRaw(1, text);

  Serial.println(F("AUTO START"));
}

// ================= Pause / Resume =================
void pauseAutoMode() {
  unsigned long elapsedTime = millis() - modeStartTime;

  if (elapsedTime >= modeDuration) {
    pauseRemainTime = 0;
  }
  else {
    pauseRemainTime = modeDuration - elapsedTime;
  }

  pauseBeforeMode = currentMode;
  currentMode = MODE_PAUSE;

  motorStopOnly();
  updateStatusLedByMode();

  lcd.clear();
  printCenterF(0, F("AUTO PAUSE"));

  char text[17];
  snprintf(text, sizeof(text), "%d SEC LEFT", (int)((pauseRemainTime + 999) / 1000));
  printCenterRaw(1, text);

  Serial.println(F("AUTO PAUSE"));
}

void resumeAutoMode() {
  if (pauseRemainTime <= 0) {
    pauseRemainTime = 1;
  }

  currentMode = pauseBeforeMode;
  modeStartTime = millis();
  modeDuration = pauseRemainTime;
  lastLcdUpdate = 0;
  updateStatusLedByMode();

  lcd.clear();
  printCenterF(0, F("RESUME"));

  if (currentMode == MODE_COUNTDOWN) {
    motorStopOnly();
    printCenterF(1, F("COUNTDOWN"));
  }
  else if (currentMode == MODE_AUTO_IN) {
    motorInRun();
    printCenterF(1, F("AUTO IN"));
  }
  else if (currentMode == MODE_AUTO_OUT) {
    motorOutRun();
    printCenterF(1, F("AUTO OUT"));
  }

  Serial.println(F("AUTO RESUME"));
}

// ================= Auto Mode =================
void runAutoMode() {
  if (currentMode == MODE_COUNTDOWN) {
    unsigned long elapsedTime = millis() - modeStartTime;

    if (millis() - lastLcdUpdate >= 300) {
      lastLcdUpdate = millis();

      char text[17];
      printCenterF(0, F("AUTO START"));
      snprintf(text, sizeof(text), "WAIT %d SEC", getRemainSec());
      printCenterRaw(1, text);
    }

    if (elapsedTime >= modeDuration) {
      startAutoIn(AUTO_IN_TIME);
    }
  }

  else if (currentMode == MODE_AUTO_IN) {
    unsigned long elapsedTime = millis() - modeStartTime;

    if (millis() - lastLcdUpdate >= 1000) {
      lastLcdUpdate = millis();

      char text[17];
      printCenterF(0, F("AUTO LOOP"));
      snprintf(text, sizeof(text), "IN %d SEC", getRemainSec());
      printCenterRaw(1, text);
    }

    if (elapsedTime >= modeDuration) {
      startAutoOut(AUTO_OUT_TIME);
    }
  }

  else if (currentMode == MODE_AUTO_OUT) {
    unsigned long elapsedTime = millis() - modeStartTime;

    if (millis() - lastLcdUpdate >= 1000) {
      lastLcdUpdate = millis();

      char text[17];
      printCenterF(0, F("AUTO LOOP"));
      snprintf(text, sizeof(text), "OUT %d SEC", getRemainSec());
      printCenterRaw(1, text);
    }

    if (elapsedTime >= modeDuration) {
      startAutoIn(AUTO_IN_TIME);
    }
  }
}

// ================= Auto Step =================
void startAutoIn(unsigned long durationTime) {
  currentMode = MODE_AUTO_IN;
  modeStartTime = millis();
  modeDuration = durationTime;
  lastLcdUpdate = 0;

  motorInRun();
  updateStatusLedByMode();

  lcd.clear();
  printCenterF(0, F("AUTO LOOP"));

  char text[17];
  snprintf(text, sizeof(text), "IN %d SEC", getRemainSec());
  printCenterRaw(1, text);

  Serial.println(F("AUTO IN"));
}

void startAutoOut(unsigned long durationTime) {
  currentMode = MODE_AUTO_OUT;
  modeStartTime = millis();
  modeDuration = durationTime;
  lastLcdUpdate = 0;

  motorOutRun();
  updateStatusLedByMode();

  lcd.clear();
  printCenterF(0, F("AUTO LOOP"));

  char text[17];
  snprintf(text, sizeof(text), "OUT %d SEC", getRemainSec());
  printCenterRaw(1, text);

  Serial.println(F("AUTO OUT"));
}

// ================= Manual Motor =================
void motorInManual() {
  selectedDegree = 0;
  currentMode = MODE_MANUAL_IN;

  motorInRun();
  updateStatusLedByMode();

  lcd.clear();
  printCenterF(0, F("MANUAL MODE"));
  printCenterF(1, F("MOTOR IN"));

  Serial.println(F("MOTOR IN"));
}

void motorOutManual() {
  selectedDegree = 0;
  currentMode = MODE_MANUAL_OUT;

  motorOutRun();
  updateStatusLedByMode();

  lcd.clear();
  printCenterF(0, F("MANUAL MODE"));
  printCenterF(1, F("MOTOR OUT"));

  Serial.println(F("MOTOR OUT"));
}

void stopMotor() {
  selectedDegree = 0;
  runningTargetDegree = 0;
  runningDegreeTimeMs = 0;
  currentMode = MODE_STOP;

  motorStopOnly();
  updateStatusLedByMode();

  lcd.clear();
  printCenterF(0, F("MOTOR STOP"));
  printCenterF(1, F("SYSTEM READY"));
  holdLcdMessage(1500);

  Serial.println(F("MOTOR STOP"));
}

// ================= Selected Degree LCD =================
void updateSelectedDegreeLcd() {
  if (currentMode != MODE_STOP) {
    return;
  }

  if (selectedDegree <= 0) {
    return;
  }

  if (millis() < lcdHoldUntil) {
    return;
  }

  if (millis() - lastLcdUpdate < 700) {
    return;
  }

  lastLcdUpdate = millis();
  showSetDegreeDisplay(selectedDegree);
}

// ================= Main LCD Display =================
void updateMainLcdOnStop() {
  if (currentMode != MODE_STOP) {
    return;
  }

  if (selectedDegree > 0) {
    return;
  }

  if (millis() < lcdHoldUntil) {
    return;
  }

  if (millis() - lastLcdUpdate < 700) {
    return;
  }

  lastLcdUpdate = millis();

  printCenterF(0, F("SYSTEM READY"));
  printCenterF(1, F("1-4 SET C AUTO"));
}

// ================= Pause LCD =================
void updatePauseLcd() {
  if (currentMode != MODE_PAUSE) {
    return;
  }

  if (millis() - lastLcdUpdate < 1000) {
    return;
  }

  lastLcdUpdate = millis();

  char text[17];

  printCenterF(0, F("AUTO PAUSE"));
  snprintf(text, sizeof(text), "%d SEC LEFT", (int)((pauseRemainTime + 999) / 1000));
  printCenterRaw(1, text);
}
