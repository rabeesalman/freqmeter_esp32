#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <EEPROM.h>

// WiFi credentials
const char* ssid = "Al-Atrakchy4";
const char* password = "41004100";

// Time measurement pin
#define TIME_PIN 4

// Time range variables (microseconds) - stored in EEPROM, initialized with defaults
uint32_t minTime = 32;   // 32 microseconds (full tank)
uint32_t maxTime = 210;  // 210 microseconds (empty tank)

// EEPROM addresses
#define EEPROM_MIN_TIME_ADDR 0
#define EEPROM_MAX_TIME_ADDR 4
#define EEPROM_SIZE 8

// Water level constants
#define MAX_LEVEL 100
#define MIN_LEVEL 0

// Measurement timing
#define MEASURE_TIME 100  // 1 second measurement window
#define READING_INTERVAL 50  // 50ms between readings
#define NUM_READINGS 10  // Collect 10 readings for averaging

volatile uint32_t lastPulseTime = 0;
volatile uint32_t currentPulseTime = 0;
volatile uint32_t measuredTime = 0;
volatile float lastWaterLevel = 0;
volatile uint32_t pulseIntervals[NUM_READINGS] = {0};
volatile uint8_t pulseCount = 0;

// Web server on port 80
WebServer server(80);

// ISR for measuring time between pulses
void IRAM_ATTR onPulse() {
  uint32_t now = micros();
  
  // Skip first pulse (no previous time to compare)
  if (lastPulseTime > 0 && pulseCount < NUM_READINGS) {
    uint32_t interval = now - lastPulseTime;
    // Only store reasonable values (between 10us and 10000us)
    if (interval > 10 && interval < 10000) {
      pulseIntervals[pulseCount] = interval;
      pulseCount++;
    }
  }
  
  lastPulseTime = now;
}

/**
 * Convert time (period) to water level percentage
 * Mapping: minTime μs -> 0% (empty), maxTime μs -> 100% (full)
 * Time-based is more linear: longer time = higher level
 */
float timeToLevel(uint32_t timeValue) {
  // Determine low/high bounds and note if configuration inverted
  uint32_t low = minTime;
  uint32_t high = maxTime;
  bool inverted = false;
  if (high < low) {
    // swap bounds
    uint32_t tmp = low;
    low = high;
    high = tmp;
    inverted = true;
  }

  // Clamp time to valid range
  if (timeValue < low) timeValue = low;
  if (timeValue > high) timeValue = high;

  // Linear mapping from low->0 to high->100
  float level = ((float)(timeValue - low) / (high - low)) * MAX_LEVEL;
  
  // If inverted configuration (user set full smaller than empty) reverse output
  if (inverted) {
    level = MAX_LEVEL - level;
  }

  return level;
}

// Save calibration values to EEPROM
void saveCalibration() {
  EEPROM.write(EEPROM_MIN_TIME_ADDR, (minTime >> 0) & 0xFF);
  EEPROM.write(EEPROM_MIN_TIME_ADDR + 1, (minTime >> 8) & 0xFF);
  EEPROM.write(EEPROM_MIN_TIME_ADDR + 2, (minTime >> 16) & 0xFF);
  EEPROM.write(EEPROM_MIN_TIME_ADDR + 3, (minTime >> 24) & 0xFF);
  
  EEPROM.write(EEPROM_MAX_TIME_ADDR, (maxTime >> 0) & 0xFF);
  EEPROM.write(EEPROM_MAX_TIME_ADDR + 1, (maxTime >> 8) & 0xFF);
  EEPROM.write(EEPROM_MAX_TIME_ADDR + 2, (maxTime >> 16) & 0xFF);
  EEPROM.write(EEPROM_MAX_TIME_ADDR + 3, (maxTime >> 24) & 0xFF);
  
  EEPROM.commit();
  EEPROM.end();
  Serial.println("Calibration saved to EEPROM");
}

// Load calibration values from EEPROM
void loadCalibration() {
  minTime = (EEPROM.read(EEPROM_MIN_TIME_ADDR) << 0) |
            (EEPROM.read(EEPROM_MIN_TIME_ADDR + 1) << 8) |
            (EEPROM.read(EEPROM_MIN_TIME_ADDR + 2) << 16) |
            (EEPROM.read(EEPROM_MIN_TIME_ADDR + 3) << 24);
  
  maxTime = (EEPROM.read(EEPROM_MAX_TIME_ADDR) << 0) |
            (EEPROM.read(EEPROM_MAX_TIME_ADDR + 1) << 8) |
            (EEPROM.read(EEPROM_MAX_TIME_ADDR + 2) << 16) |
            (EEPROM.read(EEPROM_MAX_TIME_ADDR + 3) << 24);
  
  // Validate loaded values
  if (minTime == 0 || minTime > 5000) minTime = 32;
  if (maxTime == 0 || maxTime > 5000) maxTime = 210;
  
  Serial.print("Calibration loaded: minTime=");
  Serial.print(minTime);
  Serial.print(", maxTime=");
  Serial.println(maxTime);
}

// Serve the gauge HTML page
void handleRoot() {
  String html = R"HTML(
<!DOCTYPE html>
<html>
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0">
  <title>Water Level Meter</title>
  <style>
    * { margin: 0; padding: 0; box-sizing: border-box; }
    body {
      font-family: 'Segoe UI', Tahoma, Geneva, Verdana, sans-serif;
      background: linear-gradient(135deg, #667eea 0%, #764ba2 100%);
      min-height: 100vh;
      display: flex;
      justify-content: center;
      align-items: center;
    }
    .container {
      background: white;
      padding: 40px;
      border-radius: 20px;
      box-shadow: 0 20px 60px rgba(0, 0, 0, 0.3);
      text-align: center;
      max-width: 500px;
      width: 90%;
    }
    h1 {
      color: #333;
      margin-bottom: 30px;
      font-size: 28px;
    }
    .gauge-container {
      position: relative;
      width: 250px;
      height: 250px;
      margin: 0 auto 30px;
    }
    svg {
      width: 100%;
      height: 100%;
      transform: rotate(-90deg);
    }
    .gauge-value {
      position: absolute;
      top: 50%;
      left: 50%;
      transform: translate(-50%, -50%);
      font-size: 48px;
      font-weight: bold;
      color: #667eea;
      z-index: 10;
    }
    .gauge-label {
      color: #999;
      font-size: 14px;
      margin-top: 5px;
    }
    .info {
      background: #f5f5f5;
      padding: 20px;
      border-radius: 10px;
      margin-top: 20px;
    }
    .info-row {
      display: flex;
      justify-content: space-between;
      padding: 8px 0;
      border-bottom: 1px solid #ddd;
    }
    .info-row:last-child {
      border-bottom: none;
    }
    .info-label {
      color: #666;
      font-weight: 600;
    }
    .info-value {
      color: #333;
      font-weight: bold;
    }
    .settings-btn {
      position: fixed;
      top: 20px;
      right: 20px;
      width: 50px;
      height: 50px;
      border-radius: 50%;
      background: #667eea;
      color: white;
      border: none;
      cursor: pointer;
      font-size: 24px;
      box-shadow: 0 4px 8px rgba(0, 0, 0, 0.2);
      transition: background 0.3s;
    }
    .settings-btn:hover {
      background: #764ba2;
    }
    .modal {
      display: none;
      position: fixed;
      z-index: 99;
      left: 0;
      top: 0;
      width: 100%;
      height: 100%;
      background-color: rgba(0, 0, 0, 0.4);
    }
    .modal.show {
      display: flex;
      justify-content: center;
      align-items: center;
    }
    .modal-content {
      background-color: white;
      padding: 30px;
      border-radius: 10px;
      text-align: center;
      box-shadow: 0 4px 20px rgba(0, 0, 0, 0.3);
      max-width: 400px;
    }
    .modal-content h2 {
      color: #333;
      margin-bottom: 20px;
    }
    .modal-buttons {
      display: flex;
      gap: 10px;
      margin-top: 20px;
    }
    .modal-buttons button {
      flex: 1;
      padding: 12px;
      border: none;
      border-radius: 5px;
      font-size: 14px;
      font-weight: bold;
      cursor: pointer;
      transition: 0.3s;
    }
    .btn-full {
      background: #4CAF50;
      color: white;
    }
    .btn-full:hover {
      background: #45a049;
    }
    .btn-empty {
      background: #f44336;
      color: white;
    }
    .btn-empty:hover {
      background: #da190b;
    }
    .btn-close {
      background: #999;
      color: white;
    }
    .btn-close:hover {
      background: #777;
    }
  </style>
</head>
<body>
  <div class="container">
    <h1>💧 Water Level Meter</h1>
    
    <div class="gauge-container">
      <svg viewBox="0 0 200 200">
        <!-- Background arc -->
        <circle cx="100" cy="100" r="90" fill="none" stroke="#e0e0e0" stroke-width="15"/>
        <!-- Progress arc -->
        <circle id="progressArc" cx="100" cy="100" r="90" fill="none" stroke="#667eea" stroke-width="15" stroke-dasharray="0 565.48" stroke-linecap="round"/>
      </svg>
      <div class="gauge-value">
        <span id="levelValue">--</span><span style="font-size: 32px;">%</span>
      </div>
      <div class="gauge-label">Water Level</div>
    </div>
    
    <div class="info">
      <div class="info-row">
        <span class="info-label">Time Period:</span>
        <span class="info-value" id="freqValue">-- μs</span>
      </div>
      <div class="info-row">
        <span class="info-label">Status:</span>
        <span class="info-value" id="statusValue">Connecting...</span>
      </div>
      <div class="info-row">
        <span class="info-label">Min Time:</span>
        <span class="info-value" id="minValue">-- us</span>
      </div>
      <div class="info-row">
        <span class="info-label">Max Time:</span>
        <span class="info-value" id="maxValue">-- us</span>
      </div>
    </div>
    
    <div style="margin-top: 20px; display: flex; gap: 10px;">
    </div>

  </div>

  <!-- Settings button -->
  <button class="settings-btn" onclick="openSettings()">⚙️</button>

  <!-- Settings Modal -->
  <div id="settingsModal" class="modal">
    <div class="modal-content">
      <h2>Sensor Calibration</h2>
      <p style="color: #666; font-size: 14px; margin-bottom: 15px;">Fill or empty the tank and press the corresponding button</p>
      <div class="modal-buttons">
        <button class="btn-full" onclick="setFull()">Set Full (100%)</button>
        <button class="btn-empty" onclick="setEmpty()">Set Empty (0%)</button>
      </div>
      <button class="btn-close" style="width: 100%; margin-top: 10px; padding: 10px;" onclick="closeSettings()">Close</button>
    </div>
  </div>

  <script>
    const circumference = 2 * Math.PI * 90; // 565.48
    //
    function updateGauge(level, time, minTime, maxTime) {
      // ensure numeric values
      level = parseFloat(level);
      time = parseFloat(time);
      if (isNaN(level)) level = 0;
      if (isNaN(time)) time = 0;

      // Update percentage value
      document.getElementById('levelValue').textContent = level.toFixed(1);
      
      // Update time period
      document.getElementById('freqValue').textContent = time + ' us';
      
      // Update calibration values
      if (minTime !== undefined) document.getElementById('minValue').textContent = minTime + ' us';
      if (maxTime !== undefined) document.getElementById('maxValue').textContent = maxTime + ' us';
      
      // Update arc progress
      
      const progress = Math.min(level / 100, 1);
      const dashArray = progress * circumference;
      document.getElementById('progressArc').setAttribute('stroke-dasharray', dashArray + ' ' + circumference);
      
      // Update status
      document.getElementById('statusValue').textContent = 'Online';
    }
    
    function openSettings() {
      document.getElementById('settingsModal').classList.add('show');
    }
    
    function closeSettings() {
      document.getElementById('settingsModal').classList.remove('show');
    }
    
    function setFull() {
      fetch('/calibrate?type=full')
        .then(response => response.json())
        .then(data => {
          closeSettings();
          alert('Full level set to: ' + data.minTime + ' us\n\nThe device will restart now...');
          fetch('/restart');
          setTimeout(() => {
            document.getElementById('statusValue').textContent = 'Restarting...';
          }, 500);
        })
        .catch(error => console.error('Error:', error));
    }
    
    function setEmpty() {
      fetch('/calibrate?type=empty')
        .then(response => response.json())
        .then(data => {
          closeSettings();
          alert('Empty level set to: ' + data.maxTime + ' us\n\nThe device will restart now...');
          fetch('/restart');
          setTimeout(() => {
            document.getElementById('statusValue').textContent = 'Restarting...';
          }, 500);
        })
        .catch(error => console.error('Error:', error));
    }
    
    function fetchData() {
      fetch('/data')
        .then(response => response.json())
        .then(data => {
          console.log('Data received:', data);
          updateGauge(parseFloat(data.level), parseFloat(data.time), parseFloat(data.minTime), parseFloat(data.maxTime));
        })
        .catch(error => {
          console.error('Error:', error);
          document.getElementById('statusValue').textContent = 'Error';
        });
    }
    
    // Fetch data every 500ms
    setInterval(fetchData, 500);
    fetchData(); // Initial fetch
  </script>
</body>
</html>
  )HTML";
  server.send(200, "text/html", html);
}

// Serve JSON data

void handleData() {
  String json = "{\"level\":" + String(lastWaterLevel, 2) + ",\"time\":" + String(measuredTime) + ",\"minTime\":" + String(minTime) + ",\"maxTime\":" + String(maxTime) + "}";
  server.send(200, "application/json", json);
}

// Handle calibration requests
void handleCalibrate() {
  if (server.hasArg("type")) {
    String type = server.arg("type");
    
    if (type == "full") {
      minTime = measuredTime;
      Serial.print("Calibrated Full level to: ");
      Serial.print(minTime);
      Serial.println(" us");
    } else if (type == "empty") {
      maxTime = measuredTime;
      Serial.print("Calibrated Empty level to: ");
      Serial.print(maxTime);
      Serial.println(" us");
    }
    
    saveCalibration();
    
    String json = "{\"minTime\":" + String(minTime) + ",\"maxTime\":" + String(maxTime) + "}";
    server.send(200, "application/json", json);
  } else {
    server.send(400, "application/json", "{\"error\":\"Missing type parameter\"}");
  }
}

// Handle restart request
void handleRestart() {
  server.send(200, "application/json", "{\"message\":\"Device restarting...\"}");
  delay(100);
  // ESP.restart();
}

void setup() {
  Serial.begin(115200);
  delay(500);
  
  Serial.println("\n\n=== Water Level Meter (Time-Based, WiFi-Enabled) ===");
  
  // Initialize EEPROM and load calibration
  EEPROM.begin(EEPROM_SIZE);
  loadCalibration();
  
  // Configure time measurement input pin
  pinMode(TIME_PIN, INPUT);
  
  // Connect to WiFi
  Serial.print("Connecting to WiFi: ");
  Serial.println(ssid);
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500);
    Serial.print(".");
    attempts++;
  }
  
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi connected!");
    Serial.print("IP Address: ");
    Serial.println(WiFi.localIP());
    
    // Setup web server routes
    server.on("/", handleRoot);
    server.on("/data", handleData);
    server.on("/calibrate", handleCalibrate);
    server.on("/restart", handleRestart);
    server.begin();
    
    Serial.println("Web server started on http://" + WiFi.localIP().toString());
  } else {
    Serial.println("\nFailed to connect to WiFi");
  }
}

void loop() {
  // Handle web server requests
  server.handleClient();
  
  // Reset pulse collection
  pulseCount = 0;
  lastPulseTime = 0;
  memset((void*)pulseIntervals, 0, sizeof(pulseIntervals));
  
  // Enable interrupt and collect pulses for MEASURE_TIME
  attachInterrupt(digitalPinToInterrupt(TIME_PIN), onPulse, RISING);
  delay(MEASURE_TIME);
  detachInterrupt(TIME_PIN);
  
  // Calculate average time from collected pulses
  if (pulseCount > 0) {
    uint32_t totalTime = 0;
    for (int i = 0; i < pulseCount; i++) {
      totalTime += pulseIntervals[i];
    }
    measuredTime = totalTime / pulseCount;
  } else {
    // No pulses detected, set to maximum time (empty tank)
    measuredTime = maxTime;
  }
  
  // Convert time to water level
  lastWaterLevel = timeToLevel(measuredTime);
  
  // Display results
  Serial.print("Pulses: ");
  Serial.print(pulseCount);
  Serial.print(" | Avg Time: ");
  Serial.print(measuredTime);
  Serial.print(" us | Water Level: ");
  Serial.print(lastWaterLevel, 1);
  Serial.println("%");
}