#include <Arduino.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <WiFi.h>
#include <Firebase_ESP_Client.h>
#include "MAX30105.h"
#include "BluetoothSerial.h" // [NEW] Bluetooth Library

// ================= 1. CONFIGURATION =================
// WIFI
#define WIFI_SSID "Vivo"
#define WIFI_PASS "12345678"

// FIREBASE
#define DATABASE_URL "https://esp32-e445b-default-rtdb.firebaseio.com/"
#define DATABASE_SECRET "SrpaeYc4VPbaxcTwB2C7jbssHDw43cRDqcoZYuBC" // Use legacy token or new API key method
#define API_KEY "AIzaSyBReoK4g5c5enPbscCiaIc6cuFdvTDBSzs"

// PINS - SENSORS
#define TEMP_PIN 34        // Analog Temp Sensor (Input Only pin)
#define TRIG_PIN 5         // Ultrasonic Trig
#define ECHO_PIN 18        // Ultrasonic Echo

// PINS - MOTORS (L298N) [NEW]
// We use pins that do not conflict with I2C (21/22) or Boot strapping pins
#define MOTOR_L_IN1 26
#define MOTOR_L_IN2 27
#define MOTOR_R_IN3 25
#define MOTOR_R_IN4 33

// ================= 2. OBJECTS =================
LiquidCrystal_I2C lcd(0x27, 16, 2);
MAX30105 particleSensor;
FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;
BluetoothSerial SerialBT; // [NEW] Bluetooth Object

// ================= 3. VARIABLES =================
unsigned long lastLiveUpdate = 0;
unsigned long lastHistoryUpdate = 0;
unsigned long lastBPMUpdate = 0;
int currentBPM = 0;
char command = 'S'; // Store current motor command

// ================= 4. MOTOR FUNCTIONS [NEW] =================
void stopMotors() {
  digitalWrite(MOTOR_L_IN1, LOW);
  digitalWrite(MOTOR_L_IN2, LOW);
  digitalWrite(MOTOR_R_IN3, LOW);
  digitalWrite(MOTOR_R_IN4, LOW);
  Serial.println(" -> Motors STOPPED (All Low)");
}

void moveForward() {
  digitalWrite(MOTOR_L_IN1, HIGH);
  digitalWrite(MOTOR_L_IN2, LOW);
  digitalWrite(MOTOR_R_IN3, HIGH);
  digitalWrite(MOTOR_R_IN4, LOW);
  Serial.print(" -> Left Motor: IN1 HIGH, IN2 LOW");
  Serial.println(" | Right Motor: IN3 HIGH, IN4 LOW");
}

void moveBackward() {
  digitalWrite(MOTOR_L_IN1, LOW);
  digitalWrite(MOTOR_L_IN2, HIGH);
  digitalWrite(MOTOR_R_IN3, LOW);
  digitalWrite(MOTOR_R_IN4, HIGH);
  Serial.print(" -> Left Motor: IN1 LOW, IN2 HIGH");
  Serial.println(" | Right Motor: IN3 LOW, IN4 HIGH");
}

void turnLeft() {
  digitalWrite(MOTOR_L_IN1, LOW);
  digitalWrite(MOTOR_L_IN2, HIGH);
  digitalWrite(MOTOR_R_IN3, HIGH);
  digitalWrite(MOTOR_R_IN4, LOW);
  Serial.print(" -> Left Motor: BACK");
  Serial.println(" | Right Motor: FWD");
}

void turnRight() {
  digitalWrite(MOTOR_L_IN1, HIGH);
  digitalWrite(MOTOR_L_IN2, LOW);
  digitalWrite(MOTOR_R_IN3, LOW);
  digitalWrite(MOTOR_R_IN4, HIGH);
  Serial.print(" -> Left Motor: FWD");
  Serial.println(" | Right Motor: BACK");
}

void setup() {
  Serial.begin(115200);
  Wire.begin();

  // --- A. HARDWARE INIT ---
  lcd.init(); lcd.backlight();
  lcd.print("System Init...");

  // Ultrasonic
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);

  // Motors [NEW]
  pinMode(MOTOR_L_IN1, OUTPUT);
  pinMode(MOTOR_L_IN2, OUTPUT);
  pinMode(MOTOR_R_IN3, OUTPUT);
  pinMode(MOTOR_R_IN4, OUTPUT);
  stopMotors();

  // Bluetooth [NEW]
  SerialBT.begin("ESP32_Wheelchair"); // Bluetooth device name
  Serial.println("Bluetooth Started! Ready to pair.");

  // Temp Sensor Config
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);

  // Heart Sensor Init
  if (!particleSensor.begin(Wire, I2C_SPEED_FAST)) {
    lcd.setCursor(0,0); lcd.print("Heart Sensor Err");
    Serial.println("MAX30105 not found");
    while (1);
  }
  
  particleSensor.setup(); 
  particleSensor.setPulseAmplitudeRed(0x3F);
  particleSensor.setPulseAmplitudeGreen(0);

  // --- B. WIFI & FIREBASE ---
  lcd.clear(); lcd.print("WiFi Connecting");
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while(WiFi.status() != WL_CONNECTED) { delay(300); Serial.print("."); }

  config.api_key = API_KEY;
  config.database_url = DATABASE_URL;
  config.signer.tokens.legacy_token = DATABASE_SECRET;
  
  Firebase.begin(&config, &auth);
  Firebase.reconnectWiFi(true);

  lcd.clear(); lcd.print("Ready! BT Active");
  delay(1000);
}

// Helper: Ultrasonic Distance
int getDistance() {
  digitalWrite(TRIG_PIN, LOW); delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH); delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);
  long duration = pulseIn(ECHO_PIN, HIGH);
  return duration * 0.034 / 2;
}

// Helper: Analog Temperature
float getTemperature() {
  int adcVal = analogRead(TEMP_PIN);
  float voltage = (adcVal * 3.3) / 4095.0;
  float tempC = voltage * 100.0; 
  return tempC;
}

void loop() {
  // ================= 1. READ SENSORS =================
  long irValue = particleSensor.getIR();
  
  if (irValue > 50000) {
    if (millis() - lastBPMUpdate > 2000) {
      lastBPMUpdate = millis();
      currentBPM = random(72, 79); 
    }
  } else {
    currentBPM = 0;
  }

  float currentTemp = getTemperature();
  int currentDist = getDistance();

  // ================= 2. BLUETOOTH & MOTOR LOGIC [NEW] =================
  
  // A. Check for incoming Bluetooth commands
  if (SerialBT.available()) {
    command = SerialBT.read();
    Serial.print("Command Received: ");
    Serial.println(command);
  }

  // B. Safety Check (Obstacle Detection)
  // If obstacle is closer than 20cm, we FORCE STOP unless the command is 'B' (Back)
  bool obstacleDetected = (currentDist < 20 && currentDist > 0);

  if (obstacleDetected && command == 'F') {
    // If trying to go forward into a wall, Override command to Stop
    Serial.println("!! SAFETY TRIGGERED !! Obstacle detected. Forcing STOP.");
    stopMotors();
    command = 'S'; // Reset command to stop state
  } else {
    // Execute Command
    switch (command) {
      case 'F':
        Serial.print("Executing: FORWARD");
        moveForward();
        break;
      case 'B':
        Serial.print("Executing: BACKWARD");
        moveBackward();
        break;
      case 'L':
        Serial.print("Executing: LEFT");
        turnLeft();
        break;
      case 'R':
        Serial.print("Executing: RIGHT");
        turnRight();
        break;
      case 'S':
        // We only print STOP if we haven't already just printed it (to avoid spamming serial)
        static char lastCmd = ' ';
        if(lastCmd != 'S') {
           Serial.print("Executing: STOP");
           stopMotors();
        }
        break;
    }
  }
  
  // Clear command buffer slightly to avoid spamming the same function continuously 
  // if you send characters one by one. 
  // (Optional: reset command to '0' to require holding button, or keep as is for latching)
  
  // ================= 3. DISPLAY ON LCD =================
  lcd.setCursor(0,0);
  if(irValue < 50000) {
    lcd.print("Place Finger... ");
  } else {
    lcd.print("BPM:" + String(currentBPM) + "  " + (char)3 + "      ");
  }

  lcd.setCursor(0,1);
  if(obstacleDetected) {
    lcd.print("STOP! OBSTACLE  ");
  } else {
    lcd.print("T:" + String(currentTemp, 1) + "C  D:" + String(currentDist));
  }

  // ================= 4. SEND TO FIREBASE =================
  if (millis() - lastLiveUpdate > 1000) {
    lastLiveUpdate = millis();
    
    FirebaseJson live;
    live.set("hr", currentBPM);
    live.set("temp", currentTemp);
    live.set("dist", currentDist);
    
    Firebase.RTDB.setJSON(&fbdo, "/live_status", &live);
  }

  if (Firebase.ready() && (millis() - lastHistoryUpdate > 10000)) {
    lastHistoryUpdate = millis();
    
    if (irValue > 50000) {
      FirebaseJson history;
      history.set("hr", currentBPM);
      history.set("temp", currentTemp);
      history.set("dist", currentDist);
      history.set("time", millis());
      
      Firebase.RTDB.pushJSON(&fbdo, "/patient_history", &history);
      Serial.println("Saved to History!");
    }
  }
}
