#include <Wire.h>
#include <SPI.h>
#include <SD.h>
#include <SDI12_PCINT3.h>

#include <Sodaq_DS3231.h>
#include <Sodaq_PcInt.h>
#include <LowPower.h>

#include <math.h>

// ==================================================
// Station identity
// ==================================================

const char STATION_ID[] = "KFO_MEADOW";
const char FIRMWARE_VERSION[] = "1.2.0";
const char BOARD_VERSION[] = "Mayfly v0.5b";

// ==================================================
// Mayfly hardware configuration
// ==================================================

const uint8_t SD_CHIP_SELECT = 12;
const uint8_t FLASH_CHIP_SELECT = 20;
const uint8_t SDI12_DATA_PIN = 6;
const uint8_t RTC_INTERRUPT_PIN = A7;

// ==================================================
// Sensor addresses
//
// Addresses are case-sensitive.
// '0' is the numeral zero.
// ==================================================

const char ATMOS_ADDRESS = 'B';
const char PAR_ADDRESS = 'P';

const char T12_15_ADDRESS = 'g';
const char T21_15_ADDRESS = '0';

const char T12_30_ADDRESS = 'j';
const char T21_30_ADDRESS = 'M';

// ==================================================
// Logging configuration
// ==================================================

const char DATA_FILE[] = "data.csv";
const char STARTUP_FILE[] = "startup.txt";

const uint8_t LOG_INTERVAL_MINUTES = 10;
const uint8_t MAX_READ_ATTEMPTS = 2;

// ==================================================
// SDI-12 bus and state
// ==================================================

SDI12 sdi12(SDI12_DATA_PIN);

volatile bool rtcWakeFlag = false;

unsigned long recordNumber = 0;
int lastLoggedMinute = -1;

// ==================================================
// Generic sensor result
//
// Four values are enough for the ATMOS-14, which
// returns the largest result set in this station.
// ==================================================

struct SensorResult
{
  bool ok;
  uint8_t valueCount;
  float values[4];
};

// ==================================================
// RTC interrupt service routine
//
// Keep this extremely short.
// ==================================================

void rtcWakeISR()
{
  rtcWakeFlag = true;
}

// ==================================================
// Output helpers
// ==================================================

void printTwoDigits(Print &output, uint8_t value)
{
  if (value < 10)
  {
    output.print('0');
  }

  output.print(value);
}

void printTimestamp(Print &output, const DateTime &dateTime)
{
  output.print(dateTime.year());
  output.print('-');

  printTwoDigits(output, dateTime.month());
  output.print('-');

  printTwoDigits(output, dateTime.date());
  output.print(' ');

  printTwoDigits(output, dateTime.hour());
  output.print(':');

  printTwoDigits(output, dateTime.minute());
  output.print(':');

  printTwoDigits(output, dateTime.second());
}

// ==================================================
// Sensor-result helpers
// ==================================================

void clearResult(SensorResult &result)
{
  result.ok = false;
  result.valueCount = 0;

  for (uint8_t i = 0; i < 4; i++)
  {
    result.values[i] = NAN;
  }
}

// ==================================================
// Read a complete SDI-12 response
// ==================================================

String readSDI12Response(unsigned long timeoutMs)
{
  String response = "";

  unsigned long startTime = millis();

  // Wait for the first character.
  while (
    sdi12.available() == 0 &&
    millis() - startTime < timeoutMs
  )
  {
    delay(1);
  }

  if (sdi12.available() == 0)
  {
    return response;
  }

  // Continue reading until no character has arrived
  // for 100 milliseconds.
  unsigned long lastCharacterTime = millis();

  while (millis() - lastCharacterTime < 100UL)
  {
    while (sdi12.available())
    {
      char c = sdi12.read();

      if (c != '\r' && c != '\n')
      {
        response += c;
      }

      lastCharacterTime = millis();
    }
  }

  response.trim();

  return response;
}

// ==================================================
// Send one SDI-12 command
//
// The older Mayfly SDI-12 library requires a
// modifiable String reference, so command is passed
// by value rather than as a const reference.
// ==================================================

String sendSDI12Command(
  String command,
  unsigned long timeoutMs
)
{
  sdi12.clearBuffer();

  sdi12.sendCommand(command);

  String response = readSDI12Response(timeoutMs);

  sdi12.clearBuffer();

  return response;
}

// ==================================================
// Check whether one address responds
// ==================================================

bool pingSensor(char address)
{
  String command = "";
  command += address;
  command += "!";

  String response = sendSDI12Command(command, 1000UL);

  return (
    response.length() >= 1 &&
    response.charAt(0) == address
  );
}

// ==================================================
// Parse signed SDI-12 values
//
// Example:
// +1.602+19.5+0.707+95.73
// ==================================================

uint8_t parseSignedValues(
  const String &data,
  float outputValues[],
  uint8_t maximumValues
)
{
  uint8_t valueCount = 0;
  int startIndex = 0;

  for (int i = 1; i <= data.length(); i++)
  {
    bool endOfValue = false;

    if (i == data.length())
    {
      endOfValue = true;
    }
    else if (
      (data.charAt(i) == '+' ||
       data.charAt(i) == '-') &&
      i > startIndex
    )
    {
      endOfValue = true;
    }

    if (endOfValue)
    {
      if (valueCount >= maximumValues)
      {
        break;
      }

      String valueText = data.substring(startIndex, i);

      outputValues[valueCount] = valueText.toFloat();
      valueCount++;

      startIndex = i;
    }
  }

  return valueCount;
}

// ==================================================
// Read one sensor
//
// expectedValues:
// ATMOS-14 = 4
// PAR      = 1
// TEROS-12 = 3
// TEROS-21 = 2
// ==================================================

bool readSensor(
  char address,
  uint8_t expectedValues,
  SensorResult &result
)
{
  clearResult(result);

  for (
    uint8_t attempt = 1;
    attempt <= MAX_READ_ATTEMPTS;
    attempt++
  )
  {
    Serial.print(F("Reading address "));
    Serial.print(address);
    Serial.print(F(", attempt "));
    Serial.println(attempt);

    // Confirm that the sensor is present.
    if (!pingSensor(address))
    {
      Serial.println(F("  No address response."));
      delay(100);
      continue;
    }

    // Begin measurement.
    String command = "";
    command += address;
    command += "M!";

    String measurementResponse =
      sendSDI12Command(command, 1500UL);

    Serial.print(F("  M response: "));
    Serial.println(measurementResponse);

    /*
      Expected beginning:

      atttn

      a   = address
      ttt = measurement time in seconds
      n   = number of values

      Some sensors append a service-request address.
    */

    if (
      measurementResponse.length() < 5 ||
      measurementResponse.charAt(0) != address
    )
    {
      Serial.println(F("  Invalid measurement response."));
      delay(100);
      continue;
    }

    uint16_t measurementSeconds =
      measurementResponse.substring(1, 4).toInt();

    uint8_t reportedValues =
      measurementResponse.substring(4, 5).toInt();

    Serial.print(F("  Sensor reports "));
    Serial.print(reportedValues);
    Serial.println(F(" value(s)."));

    // Wait for the measurement, plus a small margin.
    delay((measurementSeconds + 1UL) * 1000UL);

    // Request the data.
    command = "";
    command += address;
    command += "D0!";

    String dataResponse =
      sendSDI12Command(command, 2000UL);

    Serial.print(F("  D0 response: "));
    Serial.println(dataResponse);

    if (
      dataResponse.length() < 2 ||
      dataResponse.charAt(0) != address
    )
    {
      Serial.println(F("  Invalid data response."));
      delay(100);
      continue;
    }

    String valueText = dataResponse.substring(1);

    uint8_t parsedValues = parseSignedValues(
      valueText,
      result.values,
      4
    );

    result.valueCount = parsedValues;

    if (parsedValues < expectedValues)
    {
      Serial.print(F("  Parsed only "));
      Serial.print(parsedValues);
      Serial.print(F(" of "));
      Serial.print(expectedValues);
      Serial.println(F(" expected values."));

      clearResult(result);
      delay(100);
      continue;
    }

    result.ok = true;

    Serial.println(F("  Read successful."));
    return true;
  }

  Serial.print(F("Address "));
  Serial.print(address);
  Serial.println(F(" failed after all attempts."));

  return false;
}

// ==================================================
// Fixed-column CSV output
// ==================================================

void writeBlankField(File &file)
{
  file.print(',');
}

void writeSensorFields(
  File &file,
  const SensorResult &result,
  uint8_t expectedValues,
  uint8_t decimalPlaces
)
{
  if (result.ok)
  {
    for (uint8_t i = 0; i < expectedValues; i++)
    {
      file.print(result.values[i], decimalPlaces);
      file.print(',');
    }

    file.print(1);
  }
  else
  {
    // Preserve all expected measurement columns.
    for (uint8_t i = 0; i < expectedValues; i++)
    {
      writeBlankField(file);
    }

    file.print(0);
  }
}

// ==================================================
// Startup diagnostics
// ==================================================

void writeStartupStatusLine(
  File &file,
  const char *sensorName,
  char address,
  bool responding
)
{
  file.print(sensorName);
  file.print(F(" ["));
  file.print(address);
  file.print(F("]: "));

  if (responding)
  {
    file.println(F("OK"));
  }
  else
  {
    file.println(F("NO RESPONSE"));
  }
}

void writeStartupDiagnostics()
{
  DateTime now = rtc.now();

  bool atmosPresent = pingSensor(ATMOS_ADDRESS);
  bool parPresent = pingSensor(PAR_ADDRESS);

  bool t12_15Present = pingSensor(T12_15_ADDRESS);
  bool t21_15Present = pingSensor(T21_15_ADDRESS);

  bool t12_30Present = pingSensor(T12_30_ADDRESS);
  bool t21_30Present = pingSensor(T21_30_ADDRESS);

  File startupFile = SD.open(STARTUP_FILE, FILE_WRITE);

  if (!startupFile)
  {
    Serial.println(F("ERROR: Could not open startup.txt."));
    return;
  }

  startupFile.println();
  startupFile.println(F("--------------------------------"));

  startupFile.print(F("Station: "));
  startupFile.println(STATION_ID);

  startupFile.print(F("Firmware: "));
  startupFile.println(FIRMWARE_VERSION);

  startupFile.print(F("Board: "));
  startupFile.println(BOARD_VERSION);

  startupFile.print(F("Logging interval: "));
  startupFile.print(LOG_INTERVAL_MINUTES);
  startupFile.println(F(" minutes"));

  startupFile.print(F("Boot time: "));
  printTimestamp(startupFile, now);
  startupFile.println();

  startupFile.println(F("Installed sensor map:"));

  writeStartupStatusLine(
    startupFile,
    "ATMOS-14",
    ATMOS_ADDRESS,
    atmosPresent
  );

  writeStartupStatusLine(
    startupFile,
    "PAR",
    PAR_ADDRESS,
    parPresent
  );

  writeStartupStatusLine(
    startupFile,
    "TEROS-12 15 cm",
    T12_15_ADDRESS,
    t12_15Present
  );

  writeStartupStatusLine(
    startupFile,
    "TEROS-21 15 cm",
    T21_15_ADDRESS,
    t21_15Present
  );

  writeStartupStatusLine(
    startupFile,
    "TEROS-12 30 cm",
    T12_30_ADDRESS,
    t12_30Present
  );

  writeStartupStatusLine(
    startupFile,
    "TEROS-21 30 cm",
    T21_30_ADDRESS,
    t21_30Present
  );

  startupFile.close();

  Serial.println(F("Startup diagnostics written."));
}

// ==================================================
// Create data.csv header
// ==================================================

void createDataHeader()
{
  File dataFile = SD.open(DATA_FILE, FILE_WRITE);

  if (!dataFile)
  {
    Serial.println(F("ERROR: Could not open data.csv."));
    return;
  }

  if (dataFile.size() == 0)
  {
    dataFile.println(
      F(
        "station_id,"
        "firmware_version,"
        "record,"
        "timestamp,"

        "atmos_vapor_pressure_kpa,"
        "atmos_air_temperature_c,"
        "atmos_relative_humidity_fraction,"
        "atmos_barometric_pressure_kpa,"
        "atmos_ok,"

        "par_umol_m2_s,"
        "par_ok,"

        "t12_15_raw_vwc,"
        "t12_15_temperature_c,"
        "t12_15_bulk_ec,"
        "t12_15_ok,"

        "t21_15_matric_potential_kpa,"
        "t21_15_temperature_c,"
        "t21_15_ok,"

        "t12_30_raw_vwc,"
        "t12_30_temperature_c,"
        "t12_30_bulk_ec,"
        "t12_30_ok,"

        "t21_30_matric_potential_kpa,"
        "t21_30_temperature_c,"
        "t21_30_ok"
      )
    );
  }

  dataFile.close();
}

// ==================================================
// Take one complete six-sensor measurement
// ==================================================

void logMeasurement()
{
  DateTime timestamp = rtc.now();

  recordNumber++;

  SensorResult atmos;
  SensorResult par;

  SensorResult t12_15;
  SensorResult t21_15;

  SensorResult t12_30;
  SensorResult t21_30;

  readSensor(ATMOS_ADDRESS, 4, atmos);
  readSensor(PAR_ADDRESS, 1, par);

  readSensor(T12_15_ADDRESS, 3, t12_15);
  readSensor(T21_15_ADDRESS, 2, t21_15);

  readSensor(T12_30_ADDRESS, 3, t12_30);
  readSensor(T21_30_ADDRESS, 2, t21_30);

  File dataFile = SD.open(DATA_FILE, FILE_WRITE);

  if (!dataFile)
  {
    Serial.println(F("ERROR: Could not open data.csv."));
    return;
  }

  dataFile.print(STATION_ID);
  dataFile.print(',');

  dataFile.print(FIRMWARE_VERSION);
  dataFile.print(',');

  dataFile.print(recordNumber);
  dataFile.print(',');

  printTimestamp(dataFile, timestamp);
  dataFile.print(',');

  // ATMOS-14: 4 values plus success flag.
  writeSensorFields(dataFile, atmos, 4, 4);
  dataFile.print(',');

  // PAR: 1 value plus success flag.
  writeSensorFields(dataFile, par, 1, 4);
  dataFile.print(',');

  // TEROS-12 at 15 cm: 3 values plus flag.
  writeSensorFields(dataFile, t12_15, 3, 3);
  dataFile.print(',');

  // TEROS-21 at 15 cm: 2 values plus flag.
  writeSensorFields(dataFile, t21_15, 2, 2);
  dataFile.print(',');

  // TEROS-12 at 30 cm: 3 values plus flag.
  writeSensorFields(dataFile, t12_30, 3, 3);
  dataFile.print(',');

  // TEROS-21 at 30 cm: 2 values plus flag.
  writeSensorFields(dataFile, t21_30, 2, 2);

  dataFile.println();
  dataFile.close();

  Serial.print(F("Record "));
  Serial.print(recordNumber);
  Serial.print(F(" written at "));
  printTimestamp(Serial, timestamp);
  Serial.println();
}

// ==================================================
// Verified RTC sleep sequence
// ==================================================

void sleepUntilRtcInterrupt()
{
  /*
    Clear the RTC alarm flag before sleeping.

    The DS3231 interrupt line remains LOW until this
    flag is cleared. Clearing it allows the next alarm
    to produce a new falling edge.
  */

  rtc.clearINTStatus();

  rtcWakeFlag = false;

  Serial.println(F("Sleeping until the next RTC alarm..."));
  Serial.flush();

  LowPower.powerDown(
    SLEEP_FOREVER,
    ADC_OFF,
    BOD_OFF
  );

  // Program execution resumes here after the RTC
  // pin-change interrupt wakes the Mayfly.
}

// ==================================================
// Setup
// ==================================================

void setup()
{
  Serial.begin(115200);

  unsigned long serialStart = millis();

  while (
    !Serial &&
    millis() - serialStart < 5000UL
  )
  {
    // Wait briefly for the Serial Monitor.
  }

  Serial.println();
  Serial.println(F("KFO six-sensor RTC sleep logger"));
  Serial.println(F("--------------------------------"));

  // Prevent onboard flash from interfering with SD.
  pinMode(FLASH_CHIP_SELECT, OUTPUT);
  digitalWrite(FLASH_CHIP_SELECT, HIGH);

  // Start RTC.
  Wire.begin();

  Serial.println(F("Starting RTC..."));
  rtc.begin();

  // This line must remain active and uncommented.
  pinMode(RTC_INTERRUPT_PIN, INPUT_PULLUP);

  PcInt::attachInterrupt(
    RTC_INTERRUPT_PIN,
    rtcWakeISR
  );

  // Wake at second 00 of every minute.
  rtc.enableInterrupts(EveryMinute);
  rtc.clearINTStatus();

  // Start SDI-12 bus.
  Serial.println(F("Opening SDI-12 bus..."));
  sdi12.begin();
  delay(500);

  // Start microSD card.
  Serial.print(F("Initializing microSD card..."));

  pinMode(8, OUTPUT);

  if (!SD.begin(SD_CHIP_SELECT))
  {
    Serial.println(F("FAILED"));

    while (true)
    {
      delay(1000);
    }
  }

  Serial.println(F("success"));

  createDataHeader();
  writeStartupDiagnostics();

  DateTime now = rtc.now();

  Serial.print(F("Station: "));
  Serial.println(STATION_ID);

  Serial.print(F("Firmware: "));
  Serial.println(FIRMWARE_VERSION);

  Serial.print(F("RTC time: "));
  printTimestamp(Serial, now);
  Serial.println();

  Serial.println(F("Logger ready."));
}

// ==================================================
// Main loop
// ==================================================

void loop()
{
  DateTime now = rtc.now();

  /*
    The RTC wakes the Mayfly every minute.

    The logger records only when the minute is evenly
    divisible by LOG_INTERVAL_MINUTES.

    With an interval of 10:
    10, 20, 30, 40, etc.
  */

  if (
    now.minute() % LOG_INTERVAL_MINUTES == 0 &&
    now.minute() != lastLoggedMinute
  )
  {
    lastLoggedMinute = now.minute();

    logMeasurement();
  }
  else
  {
    Serial.print(F("Awake at "));
    printTimestamp(Serial, now);
    Serial.println(F("; no measurement this minute."));
  }

  sleepUntilRtcInterrupt();

  Serial.println(F("RTC wake detected."));

  digitalWrite(8, HIGH);
  delay(100);
  digitalWrite(8, LOW);
}
