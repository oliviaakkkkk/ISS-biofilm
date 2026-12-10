/*
 * ============================================================
 *  BIOFILM CUBELAB — MISSION FIRMWARE
 * ------------------------------------------------------------
 *    hour  0   growth medium in
 *    hour 48   treatment in
 *    hour 72   dye in
 *    hour 76   final read, done
 *
 *  Clock comes from MicroLab.getMissionTime(), which the
 *  dashboard starts, stops and resets. To test the whole
 *  schedule, set the mission clock from the dashboard.
 *
 *  Your pump, SHT30 and AS7341 code is unchanged.
 * ============================================================
 */

#include <Wire.h>
#include <MicroLab.h>

// ---------- pump (your pins) ----------
const uint8_t PIN_EN  = 4;
const uint8_t PIN_DIR = 5;
const uint8_t PIN_STP = 6;
const uint8_t PIN_RST = 7;
const uint8_t PIN_M2  = 26;
const uint8_t PIN_M1  = 28;

const unsigned int STEP_PULSE_US    = 10;
const unsigned int STEP_INTERVAL_US = 1200;

const uint8_t DIR_DISPENSE = HIGH;
const uint8_t DIR_RETRACT  = LOW;

// ---------- SHT30 (your address) ----------
const uint8_t SHT30_ADDR = 0x44;

// ---------- AS7341 ----------
// Your file had SDA 4 / SCL 5 — the pump's ENABLE and
// DIRECTION pins. 10/11 is what your file's own comment says
// and what the board is wired to. Nothing else uses them.
const uint8_t SDA_PIN = 10;
const uint8_t SCL_PIN = 11;
const uint8_t ADDR    = 0x39;

// ---------- schedule, in ms of mission time ----------
const uint64_t T_TREATMENT = 48ULL * 3600000ULL;
const uint64_t T_DYE       = 72ULL * 3600000ULL;
const uint64_t T_END       = 76ULL * 3600000ULL;

// steps per fluid event — calibrate on the bench
const long STEPS_MEDIUM    = 1600;
const long STEPS_TREATMENT = 1600;
const long STEPS_DYE       = 1600;

// ---------- state ----------
bool didPrime = false, didTreat = false, didDye = false, didEnd = false;
bool colorReady = false;
uint32_t lastLogMin = 0xFFFFFFFF;

// your SHT30 globals
float tempC    = NAN;
float humidity = NAN;


// ============================================================
//  SETUP
// ============================================================
void setup() {
  MicroLab.beginDebugSerial(115200);   // shows [API_WARN] on silent failures
  MicroLab.begin();                    // required first; blocks ~1 s

  // GPIO 2 and 3 belong to I2C1
  Wire1.setSDA(2);
  Wire1.setSCL(3);
  Wire1.begin();

  initPump();
  colorReady = initColorSensor();

  // After a reset mid-mission, don't re-run events already done.
  uint64_t t = MicroLab.getMissionTime();
  didPrime = (t > 60000ULL);
  didTreat = (t >= T_TREATMENT);
  didDye   = (t >= T_DYE);
  didEnd   = (t >= T_END);
}


// ============================================================
//  LOOP
// ============================================================
void loop() {
  MicroLab.doBackgroundTasks();        // required at the top

  uint64_t t = MicroLab.getMissionTime();

  // ---- the four scheduled events ----
  if (!didPrime) {
    moveSteps(STEPS_MEDIUM, DIR_DISPENSE);
    MicroLab.write("pump_event", "medium");
    didPrime = true;
    return;
  }
  if (!didTreat && t >= T_TREATMENT) {
    moveSteps(STEPS_TREATMENT, DIR_DISPENSE);
    MicroLab.write("pump_event", "treatment");
    didTreat = true;
    return;
  }
  if (!didDye && t >= T_DYE) {
    moveSteps(STEPS_DYE, DIR_DISPENSE);
    MicroLab.write("pump_event", "dye");
    didDye = true;
    return;
  }
  if (!didEnd && t >= T_END) {
    MicroLab.write("pump_event", "complete");
    didEnd = true;
  }

  // ---- log once a minute: 4 topics, far under the 20/s cap ----
  uint32_t minute = (uint32_t)(t / 60000ULL);
  if (minute != lastLogMin) {
    lastLogMin = minute;

    if (sht30Read()) {
      MicroLab.write("temp_c", tempC);
      MicroLab.write("humidity", humidity);
    }

    if (colorReady) {
      float f555, f590;
      if (readResazurin(&f555, &f590) && f590 > 0) {
        MicroLab.write("dye_ratio", f555 / f590);
      }
    }
  }
}


/* ============================================================
 *  PUMP — your code
 * ============================================================ */

void initPump() {
  pinMode(PIN_EN,  OUTPUT);
  pinMode(PIN_DIR, OUTPUT);
  pinMode(PIN_STP, OUTPUT);
  pinMode(PIN_RST, OUTPUT);
  pinMode(PIN_M1,  OUTPUT);
  pinMode(PIN_M2,  OUTPUT);

  digitalWrite(PIN_M1, LOW);    // full step
  digitalWrite(PIN_M2, LOW);
  digitalWrite(PIN_RST, HIGH);  // driver awake
  digitalWrite(PIN_EN, HIGH);   // motor off for now
}

void moveSteps(long steps, uint8_t direction) {
  if (steps <= 0) return;

  digitalWrite(PIN_DIR, direction);
  delayMicroseconds(5);

  //digitalWrite(PIN_EN, LOW);   // motor on
  delay(5);

  for (long i = 0; i < steps; i++) {
    digitalWrite(PIN_STP, HIGH);
    delayMicroseconds(STEP_PULSE_US);
    digitalWrite(PIN_STP, LOW);
    delayMicroseconds(STEP_INTERVAL_US);
  }

  digitalWrite(PIN_EN, HIGH);  // motor off
}


/* ============================================================
 *  SHT30 — your code
 * ============================================================ */

bool sht30Read() {
  Wire1.beginTransmission(SHT30_ADDR);

  Wire1.write(0x24);
  Wire1.write(0x00);

  uint8_t error = Wire1.endTransmission();

  if (error != 0) {
    MicroLab.serial.print("I2C transmission error: ");
    MicroLab.serial.println(error);
    return false;
  }

  delay(20);

  uint8_t received = Wire1.requestFrom(
    (uint8_t)SHT30_ADDR,
    (uint8_t)6
  );

  if (received != 6) {
    MicroLab.serial.print("Bytes received: ");
    MicroLab.serial.println(received);
    return false;
  }

  uint8_t data[6];

  for (uint8_t i = 0; i < 6; i++) {
    data[i] = Wire1.read();
  }

  uint16_t rawTemp = ((uint16_t)data[0] << 8) | data[1];
  uint16_t rawHum = ((uint16_t)data[3] << 8) | data[4];

  tempC = -45.0 + 175.0 * ((float)rawTemp / 65535.0);
  humidity = 100.0 * ((float)rawHum / 65535.0);

  return true;
}


/* ============================================================
 *  AS7341 — your code
 *
 *  Two changes, both so the payload cannot hang:
 *   - init returns false where you had `while (true) {}`
 *   - the two waits have timeouts
 *
 *  One addition: readResazurin() loads the second SMUX map for
 *  F5 (555 nm) and F6 (590 nm). Your map only covers F1-F4, and
 *  the dye's colour shift is at 555/590.
 * ============================================================ */

// ---------- I2C by hand (bit-banged) ----------
void wait()    { delayMicroseconds(5); }
void sdaHigh() { pinMode(SDA_PIN, INPUT_PULLUP); }
void sdaLow()  { pinMode(SDA_PIN, OUTPUT); digitalWrite(SDA_PIN, LOW); }
void sclHigh() { pinMode(SCL_PIN, INPUT_PULLUP); }
void sclLow()  { pinMode(SCL_PIN, OUTPUT); digitalWrite(SCL_PIN, LOW); }

void start() { sdaHigh(); sclHigh(); wait(); sdaLow(); wait(); sclLow(); wait(); }
void stop()  { sdaLow(); wait(); sclHigh(); wait(); sdaHigh(); wait(); }

bool sendByte(uint8_t b) {
  for (int i = 0; i < 8; i++) {
    if (b & 0x80) sdaHigh(); else sdaLow();
    wait(); sclHigh(); wait(); sclLow(); wait();
    b <<= 1;
  }
  sdaHigh(); wait(); sclHigh(); wait();
  bool ack = (digitalRead(SDA_PIN) == LOW);   // sensor pulls SDA low = "got it"
  sclLow(); wait();
  return ack;
}

uint8_t readByte(bool more) {
  uint8_t b = 0;
  sdaHigh();
  for (int i = 0; i < 8; i++) {
    sclHigh(); wait();
    b = (b << 1) | (digitalRead(SDA_PIN) ? 1 : 0);
    sclLow(); wait();
  }
  if (more) sdaLow(); else sdaHigh();         // ACK if we want more bytes
  wait(); sclHigh(); wait(); sclLow(); wait();
  sdaHigh();
  return b;
}

// ---------- register read/write ----------
bool writeReg(uint8_t reg, uint8_t val) {
  start();
  bool ok = sendByte(ADDR << 1) && sendByte(reg) && sendByte(val);
  stop();
  return ok;
}

bool readRegs(uint8_t reg, uint8_t *buf, uint8_t n) {
  start();
  if (!sendByte(ADDR << 1) || !sendByte(reg)) { stop(); return false; }
  start();
  if (!sendByte((ADDR << 1) | 1)) { stop(); return false; }
  for (uint8_t i = 0; i < n; i++) buf[i] = readByte(i < n - 1);
  stop();
  return true;
}

uint8_t readReg(uint8_t reg) {
  uint8_t v = 0;
  readRegs(reg, &v, 1);
  return v;
}

// ---------- SMUX maps ----------
// Yours: F1 415, F2 445, F3 480, F4 515, Clear, NIR
const uint8_t SMUX_LOW[20] = {
  0x30,0x01,0x00,0x00,0x00,0x42,0x00,0x00,0x50,0x00,
  0x00,0x00,0x20,0x04,0x00,0x30,0x01,0x50,0x00,0x06
};
// Added: F5 555, F6 590, F7 630, F8 680, Clear, NIR
const uint8_t SMUX_HIGH[20] = {
  0x00,0x00,0x00,0x40,0x02,0x00,0x10,0x03,0x50,0x10,
  0x03,0x00,0x00,0x00,0x24,0x00,0x00,0x50,0x00,0x06
};

bool loadSMUX(const uint8_t *map) {
  for (uint8_t i = 0; i < 20; i++) {
    if (!writeReg(i, map[i])) return false;
  }
  if (!writeReg(0xAF, 0x10)) return false;    // CFG6: "write SMUX config"
  if (!writeReg(0x80, 0x11)) return false;    // ENABLE: PON + SMUXEN

  uint32_t t0 = millis();
  while (readReg(0x80) & 0x10) {              // wait until SMUX is done
    if (millis() - t0 > 200) return false;
  }
  return true;
}

bool measure6(uint16_t *out6) {
  if (!writeReg(0x80, 0x03)) return false;    // ENABLE: PON + SP_EN

  uint32_t t0 = millis();
  while (!(readReg(0xA3) & 0x40)) {           // wait for AVALID
    if (millis() - t0 > 1000) { writeReg(0x80, 0x01); return false; }
  }

  uint8_t d[13];
  bool ok = readRegs(0x94, d, 13);            // ASTATUS + 6 channels x 2
  writeReg(0x80, 0x01);                       // stop measuring
  if (!ok) return false;

  for (int ch = 0; ch < 6; ch++) {
    out6[ch] = d[1 + ch * 2] | (d[2 + ch * 2] << 8);
  }
  return true;
}

bool initColorSensor() {
  sdaHigh(); sclHigh();
  delay(10);

  uint8_t id;
  if (!readRegs(0x92, &id, 1)) return false;
  if ((id & 0xFC) != 0x24) return false;      // expect 0x24

  writeReg(0x80, 0x01);                       // ENABLE: PON
  delay(10);

  writeReg(0x81, 29);                         // ATIME
  writeReg(0xCA, 599 & 0xFF);                 // ASTEP low byte
  writeReg(0xCB, 599 >> 8);                   // ASTEP high byte
  writeReg(0xAA, 7);                          // CFG1: gain 64x

  return loadSMUX(SMUX_LOW);
}

// Your original six: 415, 445, 480, 515, Clear, NIR
bool readLowChannels(uint16_t *out6) {
  if (!loadSMUX(SMUX_LOW)) return false;
  return measure6(out6);
}

// The dye measurement. Use the ratio, not either value alone.
bool readResazurin(float *f555, float *f590) {
  *f555 = NAN;
  *f590 = NAN;

  uint16_t ch[6];
  if (!loadSMUX(SMUX_HIGH)) return false;
  if (!measure6(ch))        return false;

  *f555 = (float)ch[0];    // F5
  *f590 = (float)ch[1];    // F6
  return true;
}
