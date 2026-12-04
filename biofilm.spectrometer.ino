// AS7341 bare-minimum test
// Wiring: sensor VCC -> 3.3V, GND -> GND, SDA -> pin 10, SCL -> pin 11
// Reads 6 channels (415, 445, 480, 515 nm, Clear, NIR) once a second.

#include <MicroLab.h>

const uint8_t SDA_PIN = 4;
const uint8_t SCL_PIN = 5;
const uint8_t ADDR    = 0x39;   // AS7341 I2C address (fixed)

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

// ---------- setup ----------
void setup() {
  MicroLab.serial.begin(9600);
  delay(2000);
  sdaHigh(); sclHigh();
  delay(10);

  // 1. Is the sensor there?
  uint8_t id;
  if (!readRegs(0x92, &id, 1)) {
    MicroLab.serial.println("Sensor did not answer. Check wiring.");
    while (true) {}
  }
  MicroLab.serial.print("Sensor found, ID = 0x");
  MicroLab.serial.println(id, HEX);           // expect 0x24 (or 0x25-0x27)

  // 2. Power on
  writeReg(0x80, 0x01);                       // ENABLE: PON
  delay(10);

  // 3. Integration time 50 ms, gain 64x
  writeReg(0x81, 29);                         // ATIME
  writeReg(0xCA, 599 & 0xFF);                 // ASTEP low byte
  writeReg(0xCB, 599 >> 8);                   // ASTEP high byte
  writeReg(0xAA, 7);                          // CFG1: gain 64x

  // 4. Route F1-F4, Clear, NIR to the 6 ADCs (SMUX)
  const uint8_t smux[20] = {
    0x30,0x01,0x00,0x00,0x00,0x42,0x00,0x00,0x50,0x00,
    0x00,0x00,0x20,0x04,0x00,0x30,0x01,0x50,0x00,0x06
  };
  for (uint8_t i = 0; i < 20; i++) writeReg(i, smux[i]);
  writeReg(0xAF, 0x10);                       // CFG6: "write SMUX config"
  writeReg(0x80, 0x11);                       // ENABLE: PON + SMUXEN
  while (readReg(0x80) & 0x10) {}             // wait until SMUX is done

  MicroLab.serial.println("Ready");
}

// ---------- loop ----------
void loop() {
  writeReg(0x80, 0x03);                       // ENABLE: PON + SP_EN (measure)
  while (!(readReg(0xA3) & 0x40)) {}          // wait for AVALID (data ready)

  uint8_t d[13];
  readRegs(0x94, d, 13);                      // ASTATUS + 6 channels x 2 bytes
  writeReg(0x80, 0x01);                       // stop measuring

  const char *names[6] = {"415", "445", "480", "515", "Clear", "NIR"};
  for (int ch = 0; ch < 6; ch++) {
    uint16_t value = d[1 + ch * 2] | (d[2 + ch * 2] << 8);
    MicroLab.serial.print(names[ch]);
    MicroLab.serial.print(": ");
    MicroLab.serial.print(value);
    MicroLab.serial.print("   ");
  }
  MicroLab.serial.println();
  delay(1000);
}
