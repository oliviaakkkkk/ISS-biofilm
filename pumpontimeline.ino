/*
 * Two pumps on the biofilm mission schedule.
 * Sensors removed — pump test only.
 *
 *   hour  0   both pumps dispense (medium)
 *   hour 48   both pumps dispense (treatment)
 *   hour 72   both pumps dispense (dye)
 *
 * Mission clock comes from the dashboard. Set it there to
 * jump to hour 48 or 72 instead of waiting.
 */

#include <MicroLab.h>

// ---------- pump 1 ----------
const uint8_t P1_EN  = 4;
const uint8_t P1_DIR = 5;
const uint8_t P1_STP = 6;
const uint8_t P1_RST = 7;
const uint8_t P1_M2  = 26;
const uint8_t P1_M1  = 28;

// ---------- pump 2 ----------
const uint8_t P2_EN  = 12;
const uint8_t P2_DIR = 13;
const uint8_t P2_STP = 29;
const uint8_t P2_RST = 14;
const uint8_t P2_M2  = 15;
const uint8_t P2_M1  = 27;

// ---------- timing (yours, unchanged) ----------
const unsigned int STEP_PULSE_US    = 10;
const unsigned int STEP_INTERVAL_US = 1200;

const uint8_t DIR_DISPENSE = HIGH;
const uint8_t DIR_RETRACT  = LOW;

// ---------- schedule, ms of mission time ----------
const uint64_t T_TREATMENT = 48ULL * 3600000ULL;
const uint64_t T_DYE       = 72ULL * 3600000ULL;

const long STEPS = 1600;

bool didPrime = false, didTreat = false, didDye = false;


void setup() {
  MicroLab.beginDebugSerial(115200);
  MicroLab.begin();

  initPump(P1_EN, P1_DIR, P1_STP, P1_RST, P1_M1, P1_M2);
  initPump(P2_EN, P2_DIR, P2_STP, P2_RST, P2_M1, P2_M2);
}


void loop() {
  MicroLab.doBackgroundTasks();

  uint64_t t = MicroLab.getMissionTime();

  if (!didPrime) {
    runBothPumps();
    MicroLab.write("pump_event", "medium");
    didPrime = true;
  }
  else if (!didTreat && t >= T_TREATMENT) {
    runBothPumps();
    MicroLab.write("pump_event", "treatment");
    didTreat = true;
  }
  else if (!didDye && t >= T_DYE) {
    runBothPumps();
    MicroLab.write("pump_event", "dye");
    didDye = true;
  }
}


void runBothPumps() {
  moveSteps(STEPS, DIR_DISPENSE, P1_EN, P1_DIR, P1_STP);
  moveSteps(STEPS, DIR_DISPENSE, P2_EN, P2_DIR, P2_STP);
}


// ---------- pump code, with the pins passed in ----------

void initPump(uint8_t pEN, uint8_t pDIR, uint8_t pSTP,
              uint8_t pRST, uint8_t pM1, uint8_t pM2) {
  pinMode(pEN,  OUTPUT);
  pinMode(pDIR, OUTPUT);
  pinMode(pSTP, OUTPUT);
  pinMode(pRST, OUTPUT);
  pinMode(pM1,  OUTPUT);
  pinMode(pM2,  OUTPUT);

  digitalWrite(pM1, LOW);    // full step
  digitalWrite(pM2, LOW);
  digitalWrite(pRST, HIGH);  // driver awake
  digitalWrite(pEN, HIGH);   // motor off for now
}

void moveSteps(long steps, uint8_t direction,
               uint8_t pEN, uint8_t pDIR, uint8_t pSTP) {
  if (steps <= 0) return;

  digitalWrite(pDIR, direction);
  delayMicroseconds(5);

  //digitalWrite(pEN, LOW);   // motor on
  delay(5);

  for (long i = 0; i < steps; i++) {
    digitalWrite(pSTP, HIGH);
    delayMicroseconds(STEP_PULSE_US);
    digitalWrite(pSTP, LOW);
    delayMicroseconds(STEP_INTERVAL_US);
  }

  digitalWrite(pEN, HIGH);  // motor off
}
