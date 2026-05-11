#include <WiFi.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

LiquidCrystal_I2C lcd(0x27, 16, 2);

// Wi-Fi credentials (replace with your actual network)
const char* ssid = "";
const char* password = "";

// ThingSpeak settings
const char* server = "http://api.thingspeak.com/update";
String apiKey = "";  // Replace with your Write API Key
int channelID =;       // Replace with your Channel ID

// TCS3200 pins
#define S0 25
#define S1 26
#define S2 27
#define S3 14
#define sensorOut 34

// Button pins
#define PERSON_BUTTON_PIN 33
#define READ_BUTTON_PIN 4

// Calibration constants
const float slope = -0.0004;
const float intercept = 1.1081;

// Tube detection thresholds
const int BLUE_MIN = 300;
const int BLUE_MAX = 5000;

// State flags
bool readingActive = false;
float currentConc = 0;
unsigned long readingStartTime = 0;

// Person tracking
int person = 1;
int trialCount[5] = {0, 0, 0, 0, 0};
int readPressCount = 0;
bool isAfter = false;

// Water mode tracking
unsigned long lastPersonPressTime = 0;
int personPressCount = 0;
bool waterMode = false;

int readColor(char color) {
  switch (color) {
    case 'R': digitalWrite(S2, LOW);  digitalWrite(S3, LOW);  break;
    case 'G': digitalWrite(S2, HIGH); digitalWrite(S3, HIGH); break;
    case 'B': digitalWrite(S2, LOW);  digitalWrite(S3, HIGH); break;
  }
  delay(60);
  int value = pulseIn(sensorOut, LOW, 250000UL);
  if (value == 0) value = 1;
  return value;
}

bool tubePresent(int blueFreq) {
  return (blueFreq >= BLUE_MIN && blueFreq <= BLUE_MAX);
}

float captureConcentration() {
  int numTrials = 3;
  float totalConc = 0;

  for (int t = 0; t < numTrials; t++) {
    long rSum = 0, gSum = 0, bSum = 0;
    int n = 100;
    for (int i = 0; i < n; i++) {
      rSum += readColor('R');
      gSum += readColor('G');
      bSum += readColor('B');
      delay(30);
    }

    float rAvg = (float)rSum / n;
    float gAvg = (float)gSum / n;
    float bAvg = (float)bSum / n;

    float proteinIndex = 1000.0 / bAvg;
    float rawConc = (proteinIndex - intercept) / slope;
    float correctedConc = rawConc;
    if (correctedConc < 0) correctedConc = 0;

    totalConc += correctedConc;

    Serial.print("Trial "); Serial.print(t + 1);
    Serial.print(" | R: "); Serial.print(rAvg);
    Serial.print(" G: "); Serial.print(gAvg);
    Serial.print(" B: "); Serial.print(bAvg);
    Serial.print(" | Index: "); Serial.print(proteinIndex, 2);
    Serial.print(" | Raw Conc: "); Serial.print(rawConc, 1);
    Serial.print(" | Corrected: "); Serial.println(correctedConc);
  }

  float avgConc = totalConc / numTrials;

// Scale to match clinical range (e.g., 130 → 1.3 mg/mL)
float scaledConc = avgConc / 100.0;

// Round to nearest 0.05 mg/mL for display
float roundedConc = round(scaledConc * 20.0) / 20.0;

Serial.print("Average Corrected Conc: ");
Serial.print(avgConc);
Serial.print(" | Scaled: ");
Serial.print(scaledConc, 2);
Serial.print(" | Rounded: ");
Serial.println(roundedConc, 2);

return roundedConc;
}

void showIdleScreen() {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Tap 1=Before 2=After");
  lcd.setCursor(0, 1);
  lcd.print("Person ");
  lcd.print(person);
  lcd.print(" Ready");
}

void sendToThingSpeak(float value, int fieldNumber) {
  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;
    String url = String(server) + "?api_key=" + apiKey;
    url += "&field" + String(fieldNumber) + "=" + String(value);

    http.begin(url);
    int httpCode = http.GET();
    if (httpCode > 0) {
      Serial.print("ThingSpeak Response: ");
      Serial.println(httpCode);
    } else {
      Serial.println("Error sending data to ThingSpeak");
    }
    http.end();
  } else {
    Serial.println("WiFi not connected");
  }
}

void setup() {
  pinMode(S0, OUTPUT);
  pinMode(S1, OUTPUT);
  pinMode(S2, OUTPUT);
  pinMode(S3, OUTPUT);
  pinMode(sensorOut, INPUT);
  pinMode(PERSON_BUTTON_PIN, INPUT_PULLUP);
  pinMode(READ_BUTTON_PIN, INPUT_PULLUP);

  digitalWrite(S0, HIGH);
  digitalWrite(S1, LOW);

  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print("Protein Sensor");
  delay(2000);
  showIdleScreen();

  Serial.begin(9600);

  WiFi.begin(ssid, password);
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi connected");
}

void loop() {
  int blueFreq = readColor('B');

  // Handle person switch and water mode
  if (digitalRead(PERSON_BUTTON_PIN) == LOW) {
    unsigned long now = millis();
    if (now - lastPersonPressTime < 1000) {
      personPressCount++;
    } else {
      personPressCount = 1;
    }
    lastPersonPressTime = now;
    delay(300);

    if (personPressCount == 2) {
      waterMode = true;
      readPressCount = 0;
      readingActive = false;

      lcd.clear();
      lcd.setCursor(0, 0);
      lcd.print("Water Mode Active");
      lcd.setCursor(0, 1);
      lcd.print("Insert tube...");
      delay(1500);
    } else {
      person = (person % 4) + 1;
      readPressCount = 0;
      isAfter = false;
      readingActive = false;
      waterMode = false;
      showIdleScreen();
    }
  }

  // Handle reading button with 2-second tap detection
  static bool waitingForSecondTap = false;
  static unsigned long firstTapTime = 0;

  if (digitalRead(READ_BUTTON_PIN) == LOW && tubePresent(blueFreq) && !readingActive) {
    delay(50); // debounce
    while (digitalRead(READ_BUTTON_PIN) == LOW); // wait for release
    delay(50); // debounce

    if (!waitingForSecondTap) {
      firstTapTime = millis();
      waitingForSecondTap = true;
    } else {
      if (millis() - firstTapTime <= 2000) {
        isAfter = true;
        waitingForSecondTap = false;
        goto performReading;
      }
    }
  }

  if (waitingForSecondTap && millis() - firstTapTime > 2000 && !readingActive) {
    isAfter = false;
    waitingForSecondTap = false;
    goto performReading;
  }

  // Reset screen after 30 seconds
  if (readingActive && millis() - readingStartTime > 30000) {
    readingActive = false;
    showIdleScreen();
  }

  delay(100);
  return;

performReading:

  if (waterMode) {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("Reading Water...");
    lcd.setCursor(0, 1);
    lcd.print("Please wait");
    delay(500);

    int numTrials = 3;
    float totalIndex = 0;

    for (int t = 0; t < numTrials; t++) {
      long bSum = 0;
      int n = 100;
      for (int i = 0; i < n; i++) {
        bSum += readColor('B');
        delay(30);
      }

      float bAvg = (float)bSum / n;
      float proteinIndex = 1000.0 / bAvg;
      totalIndex += proteinIndex;

      Serial.print("Trial "); Serial.print(t + 1);
      Serial.print(" | B: "); Serial.print(bAvg);
      Serial.print(" | Index: "); Serial.println(proteinIndex, 2);
    }

    float avgIndex = totalIndex / numTrials;
    Serial.print("Average Protein Index: ");
    Serial.println(avgIndex, 2);

    int roundedConc = 0;

    readingStartTime = millis();
    readingActive = true;

    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("Protein: 0 mg/mL");
    lcd.setCursor(0, 1);
    lcd.print("Sample: Water");

    Serial.print("Captured: ");
    Serial.print(roundedConc);
    Serial.println(" | Mode: Water");

    waterMode = false;
    delay(1000);
  } else {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(isAfter ? "Reading After..." : "Reading Before...");
    lcd.setCursor(0, 1);
    lcd.print("Please wait");
    delay(500);

    float roundedConc = captureConcentration();
    readingStartTime = millis();
    readingActive = true;

    trialCount[person]++;
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("Protein:");
    lcd.print(roundedConc, 2);
    lcd.print(" mg/mL");

    lcd.setCursor(0, 1);
    lcd.print("Person ");
    lcd.print(person);
    lcd.print(isAfter ? " After" : " Before");

    Serial.print("Captured: ");
    Serial.print(roundedConc);
    Serial.print(" | Person: ");
    Serial.print(person);
    Serial.print(" | Trial: ");
    Serial.print(trialCount[person]);
    Serial.print(" | Mode: ");
    Serial.println(isAfter ? "After" : "Before");

    int fieldNumber = (person - 1) * 2 + (isAfter ? 2 : 1);
    sendToThingSpeak(roundedConc, fieldNumber);

    delay(1000);
  }
}
