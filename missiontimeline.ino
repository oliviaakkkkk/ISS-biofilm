/*
 * ============================================================
 *  BIOFILM CUBELAB — COMPLETE MISSION FIRMWARE
 *  Everything in one file. Upload this and nothing else.
 * ------------------------------------------------------------
 *  MISSION TIMELINE
 *    hour  0        prime chamber with growth medium
 *    hour  0 - 48   biofilm grows
 *    hour 48        flush medium, flood with treatment
 *    hour 48 - 72   treatment exposure
 *    hour 72        flush treatment, flood with dye
 *    hour 72 - 76   dye settles
 *    hour 76        final 555/590 read, mission ends
 *
 *  Sensors logged every 60 s throughout. No heater.
 *
 *  YOUR CODE IS UNCHANGED except where marked [CHANGED].
 *  There are three such places, all listed at the top of
 *  their sections, with the reason.
 * ============================================================
 */

#include <Wire.h>
#include <MicroLab.h>

// ============================================================
//  CONFIG
// ============================================================

// 1 = real time (76 h).  60 = ~76 min.  3600 = ~76 s.
// Run the whole sequence at 3600 on the bench first.
// SET BACK TO 1 BEFORE FLIGHT.
#define TIME_SCALE 1

// Your two sketches opened serial differently. Only one can
// run here. If the monitor stays blank, flip this to 0.
#define USE_DEBUG_SERIAL 1

// Mission milestones, in minutes
const uint32_t T_TREATMENT_MIN = 48UL * 60UL;   // 2880
const uint32_t T_DYE_MIN       = 72UL * 60UL;   // 4320
const uint32_t T_END_MIN       = 76UL * 60UL;   // 4560

// Background job rates, real milliseconds
const uint32_t SENSOR_PERIOD_MS = 60000UL;
const uint32_t STATUS_PERIOD_MS = 10000UL;

// Steps per fluid event — CALIBRATE on the bench:
// dispense a known count, measure what comes out, adjust.
const long STEPS_MEDIUM    = 1600;
const long STEPS_TREATMENT = 1600;
const long STEPS_DYE       = 1600;


// ============================================================
//  PIN MAP  (all three subsystems in one place)
// ============================================================

// ---- Pump (your values, untouched) ----
const uint8_t PIN_EN  = 4;   // enable
const uint8_t PIN_DIR = 5;   // direction
const uint8_t PIN_STP = 6;   // step
const uint8_t PIN_RST = 7;   // reset
const uint8_t PIN_M2  = 26;
const uint8_t PIN_M1  = 28;

const unsigned int STEP_PULSE_US    = 10;    // pulse width
const unsigned int STEP_INTERVAL_US = 1200;  // speed

const uint8_t DIR_DISPENSE = HIGH;
const uint8_t DIR_RETRACT  = LOW;

// ---- SHT30 on hardware I2C1, GPIO 2/3 (your values) ----
const uint8_t SHT30_ADDR = 0x44;

// ---- AS7341, bit-banged ----
// [CHANGED]  Your file said SDA_PIN = 4, SCL_PIN = 5.
// Those are the pump's ENABLE and DIRECTION pins. Separately
// the two sketches are fine; in one program they fight, and
// whichever writes last wins.
//
// 10 and 11 are what your file's own header comment says, and
// what you told me the board is wired to. Nothing else uses
// them. The bit-banging below is otherwise untouched.
//
// If the sensor really is on 4/5, set these back — but then
// the pump has to move instead.
const uint8_t SDA_PIN = 10;
const uint8_t SCL_PIN = 11;
const uint8_t ADDR    = 0x39;   // AS7341 I2C address (fixed)


// ============================================================
//  STATE
// ============================================================

enum Phase { PH_GROWTH, PH_TREATMENT, PH_DYE, PH_COMPLETE };
Phase phase = PH_GROWTH;

uint32_t bootMs = 0;

bool didPrime     = false;
bool didTreatment = false;
bool didDye       = false;

bool tempOK = false;
bool optOK  = false;

// SHT30 results (your globals, unchanged)
float tempC    = NAN;
float humidity = NAN;


// ============================================================
//  MISSION CLOCK
//  Subtracting millis() this way is also correct across the
//  49-day rollover. Our mission is 3 days, but it costs nothing.
// ============================================================
uint32_t missionMinutes() {
  uint32_t msPerMinute = 60000UL / TIME_SCALE;
  if (msPerMinute == 0) msPerMinute = 1;
  return (millis() - bootMs) / msPerMinute;
}


// ============================================================
//  SETUP
// ============================================================
void setup() {
#if USE_DEBUG_SERIAL
  MicroLab.beginDebugSerial(9600);
#else
  MicroLab.serial.begin(9600);
#endif
  delay(1000);
  MicroLab.serial.println(F("Biofilm CubeLab starting"));

  // SHT30 bus — GPIO 2 and 3 belong to I2C1
  Wire1.setSDA(2);
  Wire1.setSCL(3);
  Wire1.begin();

  initPump();
  tempOK = initTempSensor();
  optOK  = initColorSensor();

  if (!tempOK) MicroLab.serial.println(F("WARN: SHT30 not responding"));
  if (!optOK)  MicroLab.serial.println(F("WARN: AS7341 not responding"));

  bootMs = millis();
  logEvent("MISSION_START", 0);

  MicroLab.serial.println(F("elapsed_min,temp_c,humidity,ratio_555_590,phase"));
}


// ============================================================
//  LOOP — the scheduler
//  Three jobs. Each checks the clock and decides for itself
//  whether it is due. Nothing blocks waiting on anything else.
// ============================================================
void loop() {
  uint32_t nowMs = millis();
  uint32_t t     = missionMinutes();

  serviceSensors(nowMs, t);
  serviceStatus(nowMs, t);
  serviceTimeline(t);
}


// ============================================================
//  TIMELINE — the one-shot events
//  Each is latched so it fires exactly once, and returns
//  straight after so one pass never runs two pump moves.
// ============================================================
void serviceTimeline(uint32_t t) {

  if (phase == PH_COMPLETE) return;

  // ---- hour 0: prime with growth medium ----
  if (!didPrime) {
    logEvent("FLUID1_MEDIUM", t);
    moveSteps(STEPS_MEDIUM, DIR_DISPENSE);
    didPrime = true;
    return;
  }

  // ---- hour 48: flush medium, add treatment ----
  if (!didTreatment && t >= T_TREATMENT_MIN) {
    logEvent("FLUID2_TREATMENT", t);
    moveSteps(STEPS_TREATMENT, DIR_DISPENSE);
    didTreatment = true;
    phase = PH_TREATMENT;
    return;
  }

  // ---- hour 72: flush treatment, add dye ----
  if (!didDye && t >= T_DYE_MIN) {
    logEvent("FLUID3_DYE", t);
    moveSteps(STEPS_DYE, DIR_DISPENSE);
    didDye = true;
    phase = PH_DYE;
    return;
  }

  // ---- hour 76: final read, stop ----
  if (t >= T_END_MIN) {
    float f555 = NAN, f590 = NAN;
    if (optOK && readResazurin(&f555, &f590)) {
      MicroLab.serial.print(F("FINAL 555=")); MicroLab.serial.print(f555);
      MicroLab.serial.print(F(" 590="));      MicroLab.serial.print(f590);
      MicroLab.serial.print(F(" ratio="));
      MicroLab.serial.println(f590 > 0 ? (f555 / f590) : NAN, 4);
    } else {
      logEvent("FINAL_READ_FAILED", t);
    }
    logEvent("MISSION_END", t);
    endMission();
    return;
  }
}


// ============================================================
//  BACKGROUND JOBS
// ============================================================

// Temperature and humidity are recorded, not controlled.
// A humidity climb in a sealed cartridge means fluid escaped.
void serviceSensors(uint32_t nowMs, uint32_t t) {
  static uint32_t last = 0;
  if (nowMs - last < SENSOR_PERIOD_MS) return;
  last = nowMs;

  if (!tempOK || !sht30Read()) { tempC = NAN; humidity = NAN; }

  float ratio = NAN;
  if (optOK) {
    float f555, f590;
    if (readResazurin(&f555, &f590) && f590 > 0) ratio = f555 / f590;
  }

  // TODO: also write this row to the MicroLab's onboard storage.
  MicroLab.serial.print(t);         MicroLab.serial.print(',');
  MicroLab.serial.print(tempC, 2);  MicroLab.serial.print(',');
  MicroLab.serial.print(humidity, 1); MicroLab.serial.print(',');
  MicroLab.serial.print(ratio, 4);  MicroLab.serial.print(',');
  MicroLab.serial.println((int)phase);
}

// Heartbeat so a bench run is watchable
void serviceStatus(uint32_t nowMs, uint32_t t) {
  static uint32_t last = 0;
  if (nowMs - last < STATUS_PERIOD_MS) return;
  last = nowMs;

  MicroLab.serial.print(F("[t="));  MicroLab.serial.print(t);
  MicroLab.serial.print(F("min ")); MicroLab.serial.print(phaseName());
  MicroLab.serial.println(F("]"));
}

void logEvent(const char *label, uint32_t t) {
  MicroLab.serial.print(F("EVENT,"));
  MicroLab.serial.print(label);
  MicroLab.serial.print(F(",min="));
  MicroLab.serial.print(t);
  MicroLab.serial.print(F(",us="));
  MicroLab.serial.println(micros());   // microsecond actuation timestamp
}

void endMission() {
  phase = PH_COMPLETE;
  digitalWrite(PIN_EN, HIGH);          // motor off
  MicroLab.serial.println(F("=== MISSION COMPLETE ==="));
}

const char *phaseName() {
  switch (phase) {
    case PH_GROWTH:    return "GROWTH";
    case PH_TREATMENT: return "TREATMENT";
    case PH_DYE:       return "DYE";
    default:           return "COMPLETE";
  }
}


/* ============================================================
 * ============================================================
 *  PUMP   —  your code, unchanged
 *  Only setup()/loop() were lifted out; the logic is identical,
 *  including the commented-out EN line that made it work.
 * ============================================================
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
 * ============================================================
 *  SHT30   —  your code, unchanged
 *  sht30Read() still sets the globals tempC and humidity and
 *  returns true/false, exactly as you wrote it. The serial
 *  prints inside it were kept.
 * ============================================================
 * ============================================================ */

bool initTempSensor() {
  Wire1.beginTransmission(SHT30_ADDR);
  return (Wire1.endTransmission() == 0);
}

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
 * ============================================================
 *  AS7341   —  your bit-banged code, unchanged
 *  Only the two pin constants moved (see the PIN MAP note).
 *
 *  [CHANGED] initColorSensor() returns false where your setup()
 *  had `while (true) {}`. On the bench you just unplug it; at
 *  hour 3 of 76, unattended, that hangs the whole mission with
 *  no recovery. Everything else below is yours verbatim.
 *
 *  [ADDED] readResazurin() runs the SECOND SMUX pass, for F5
 *  (555 nm) and F6 (590 nm). Your version only configured
 *  F1-F4; the resazurin colour shift lives at 555/590, so
 *  without this pass the dye readout has nothing to measure.
 *  Your original 6-channel read is still here as readLowChannels().
 * ============================================================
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

// ---------- SMUX routing maps (AS7341 datasheet) ----------
// Pass 1 — yours: F1 415, F2 445, F3 480, F4 515, Clear, NIR
const uint8_t SMUX_LOW[20] = {
  0x30,0x01,0x00,0x00,0x00,0x42,0x00,0x00,0x50,0x00,
  0x00,0x00,0x20,0x04,0x00,0x30,0x01,0x50,0x00,0x06
};
// Pass 2 — added: F5 555, F6 590, F7 630, F8 680, Clear, NIR
const uint8_t SMUX_HIGH[20] = {
  0x00,0x00,0x00,0x40,0x02,0x00,0x10,0x03,0x50,0x10,
  0x03,0x00,0x00,0x00,0x24,0x00,0x00,0x50,0x00,0x06
};

// Load one routing map. Bounded wait so a stuck bus cannot
// freeze the mission.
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

// Take one measurement with whatever map is loaded.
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
  if (!readRegs(0x92, &id, 1)) return false;  // was: while (true) {}
  if ((id & 0xFC) != 0x24) return false;      // expect 0x24

  MicroLab.serial.print("Sensor found, ID = 0x");
  MicroLab.serial.println(id, HEX);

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

// The measurement the experiment ends on.
// Use the RATIO, not either value alone: if the LED dims or the
// window fogs over 76 hours, both drop together and the ratio holds.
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
