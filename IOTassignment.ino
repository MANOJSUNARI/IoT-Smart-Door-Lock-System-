#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Adafruit_Fingerprint.h>
#include <Servo.h>
#include <WiFiS3.h>
#include <NTPClient.h>
#include <WiFiUdp.h>

#define SERVO_PIN 9
#define MAX_USERS 4
#define MAX_LOGS 20

// WiFi credentials
const char* ssid = "DigitalHome6A41";
const char* password = "NJTEKB3QMR";

// ThingSpeak settings
const char* thingSpeakServer = "api.thingspeak.com";
unsigned long thingSpeakChannelID = 3222093; 
String thingSpeakWriteAPIKey = "Q7XDIFY8KYBY06SU";

LiquidCrystal_I2C lcd(0x27, 20, 4);
Servo doorServo;
WiFiServer server(80);
WiFiClient thingSpeakClient;

// NTP Client setup for London time
WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "pool.ntp.org", 0, 60000);

Adafruit_Fingerprint finger = Adafruit_Fingerprint(&Serial1);

int enrollID = 1;
String currentUser = "";
bool enrollMode = false;
int enrollTargetID = 0;
bool doorOpen = false;

// Store user names (ID -> Name mapping)
String userNames[MAX_USERS + 1] = {"", "", "", "", ""};

// Access log structure
struct AccessLog {
  String userName;
  String timestamp;
  String action;
};

AccessLog accessLogs[MAX_LOGS];
int logCount = 0;

// Statistics for ThingSpeak
int totalAccessCount = 0;
int fingerprintAccessCount = 0;
int webAccessCount = 0;
unsigned long lastThingSpeakUpdate = 0;
const unsigned long thingSpeakInterval = 20000; // Update every 20 seconds

void setup() {
  Serial.begin(9600);
  Serial1.begin(57600);

  lcd.init();
  lcd.backlight();

  doorServo.attach(SERVO_PIN);
  doorServo.write(0);

  lcd.setCursor(0, 0);
  lcd.print("Smart Door System");

  // Connect to WiFi
  lcd.setCursor(0, 1);
  lcd.print("Connecting WiFi...");
  WiFi.begin(ssid, password);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("WiFi Connected!");
  lcd.setCursor(0, 1);
  lcd.print(WiFi.localIP());

  // Initialize NTP Client
  lcd.setCursor(0, 2);
  lcd.print("Syncing time...");
  timeClient.begin();
  timeClient.update();
  
  delay(2000);

  finger.begin(57600);

  if (finger.verifyPassword()) {
    lcd.setCursor(0, 2);
    lcd.print("Fingerprint OK    ");
  } else {
    lcd.setCursor(0, 2);
    lcd.print("Sensor Error");
    while (1);
  }

  delay(2000);
  
  // Connect to ThingSpeak
  lcd.setCursor(0, 2);
  lcd.print("ThingSpeak Setup  ");
  delay(1000);

  lcd.clear();
  lcd.print("System Ready");

  server.begin();
  
  // Send initial data to ThingSpeak
  sendToThingSpeak();
}

void loop() {
  timeClient.update();
  handleWebServer();
  
  if (enrollMode) {
    handleEnrollment();
  } else {
    checkFingerprint();
  }
  
  // Update ThingSpeak periodically
  if (millis() - lastThingSpeakUpdate > thingSpeakInterval) {
    sendToThingSpeak();
    lastThingSpeakUpdate = millis();
  }
}

// ------------------ THINGSPEAK ------------------
void sendToThingSpeak() {
  if (thingSpeakClient.connect(thingSpeakServer, 80)) {
    
    // Prepare data string
    String postData = "field1=" + String(totalAccessCount);
    postData += "&field2=" + String(doorOpen ? 1 : 0);
    postData += "&field3=" + String(countEnrolledUsers());
    postData += "&field4=" + String(fingerprintAccessCount);
    postData += "&field5=" + String(webAccessCount);

    // HTTP POST request
    thingSpeakClient.println("POST /update HTTP/1.1");
    thingSpeakClient.println("Host: api.thingspeak.com");
    thingSpeakClient.println("Connection: close");
    thingSpeakClient.println("Content-Type: application/x-www-form-urlencoded");
    thingSpeakClient.println("X-THINGSPEAKAPIKEY: " + thingSpeakWriteAPIKey);
    thingSpeakClient.print("Content-Length: ");
    thingSpeakClient.println(postData.length());
    thingSpeakClient.println();
    thingSpeakClient.println(postData);

    Serial.println("Data sent to ThingSpeak Channel ID: " + String(thingSpeakChannelID));
    Serial.println("Total Access: " + String(totalAccessCount));
    Serial.println("Door Status: " + String(doorOpen ? "Open" : "Closed"));
    Serial.println("Enrolled Users: " + String(countEnrolledUsers()));
    Serial.println("---");
    
    delay(500);
    thingSpeakClient.stop();
  } else {
    Serial.println("Failed to connect to ThingSpeak");
  }
}

// Get current time in London timezone with BST handling
String getCurrentTime() {
  unsigned long epochTime = timeClient.getEpochTime();
  
  time_t rawtime = epochTime;
  struct tm* ti = gmtime(&rawtime);
  
  int year = ti->tm_year + 1900;
  int month = ti->tm_mon + 1;
  int day = ti->tm_mday;
  int hour = ti->tm_hour;
  int minute = ti->tm_min;
  int second = ti->tm_sec;
  
  // Apply BST
  bool isBST = false;
  
  if (month > 3 && month < 10) {
    isBST = true;
  } else if (month == 3) {
    int lastSunday = 31;
    while (lastSunday > 24) {
      time_t temp = rawtime - (ti->tm_mday - lastSunday) * 86400;
      struct tm* tempTm = gmtime(&temp);
      if (tempTm->tm_wday == 0) break;
      lastSunday--;
    }
    if (day > lastSunday || (day == lastSunday && hour >= 1)) {
      isBST = true;
    }
  } else if (month == 10) {
    int lastSunday = 31;
    while (lastSunday > 24) {
      time_t temp = rawtime - (ti->tm_mday - lastSunday) * 86400;
      struct tm* tempTm = gmtime(&temp);
      if (tempTm->tm_wday == 0) break;
      lastSunday--;
    }
    if (day < lastSunday || (day == lastSunday && hour < 1)) {
      isBST = true;
    }
  }
  
  if (isBST) {
    hour += 1;
    if (hour >= 24) {
      hour -= 24;
    }
  }
  
  String timeStr = "";
  if (hour < 10) timeStr += "0";
  timeStr += String(hour) + ":";
  if (minute < 10) timeStr += "0";
  timeStr += String(minute) + ":";
  if (second < 10) timeStr += "0";
  timeStr += String(second);
  
  return timeStr;
}

String getCurrentDate() {
  unsigned long epochTime = timeClient.getEpochTime();
  time_t rawtime = epochTime;
  struct tm* ti = gmtime(&rawtime);
  
  int year = ti->tm_year + 1900;
  int month = ti->tm_mon + 1;
  int day = ti->tm_mday;
  
  String dateStr = "";
  if (day < 10) dateStr += "0";
  dateStr += String(day) + "/";
  if (month < 10) dateStr += "0";
  dateStr += String(month) + "/";
  dateStr += String(year);
  
  return dateStr;
}

void addLog(String userName, String action) {
  if (logCount >= MAX_LOGS) {
    for (int i = 0; i < MAX_LOGS - 1; i++) {
      accessLogs[i] = accessLogs[i + 1];
    }
    logCount = MAX_LOGS - 1;
  }
  
  accessLogs[logCount].userName = userName;
  accessLogs[logCount].timestamp = getCurrentDate() + " " + getCurrentTime();
  accessLogs[logCount].action = action;
  logCount++;
  
  // Update statistics
  totalAccessCount++;
  if (action == "Fingerprint") {
    fingerprintAccessCount++;
  } else {
    webAccessCount++;
  }
}

// ------------------ WEB SERVER ------------------
void handleWebServer() {
  WiFiClient client = server.available();
  
  if (client) {
    String request = "";
    while (client.connected()) {
      if (client.available()) {
        char c = client.read();
        request += c;
        
        if (c == '\n' && request.endsWith("\r\n\r\n")) {
          if (request.indexOf("GET / ") >= 0) {
            sendHomePage(client);
          }
          else if (request.indexOf("GET /setuser?name=") >= 0) {
            int nameStart = request.indexOf("name=") + 5;
            int nameEnd = request.indexOf(" ", nameStart);
            currentUser = urlDecode(request.substring(nameStart, nameEnd));
            sendControlPage(client);
          }
          else if (request.indexOf("GET /open") >= 0) {
            openDoor();
            addLog(currentUser, "Web Open");
            sendToThingSpeak();
            sendControlPage(client);
          }
          else if (request.indexOf("GET /close") >= 0) {
            closeDoor();
            addLog(currentUser, "Web Close");
            sendToThingSpeak();
            sendControlPage(client);
          }
          else if (request.indexOf("GET /enroll") >= 0) {
            startEnrollment();
            sendEnrollPage(client);
          }
          else if (request.indexOf("GET /info") >= 0) {
            sendInfoPage(client);
          }
          else if (request.indexOf("GET /status") >= 0) {
            sendStatusJSON(client);
          }
          else if (request.indexOf("GET /cancel") >= 0) {
            cancelEnrollment();
            sendControlPage(client);
          }
          
          break;
        }
      }
    }
    delay(10);
    client.stop();
  }
}

void sendHomePage(WiFiClient &client) {
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/html");
  client.println("Connection: close");
  client.println();
  
  client.println("<!DOCTYPE html><html><head>");
  client.println("<meta name='viewport' content='width=device-width, initial-scale=1'>");
  client.println("<title>Smart Door System</title>");
  client.println("<style>");
  client.println("body{font-family:Arial;text-align:center;margin:50px;background:#f0f0f0}");
  client.println(".container{background:white;padding:30px;border-radius:10px;max-width:400px;margin:0 auto;box-shadow:0 4px 6px rgba(0,0,0,0.1)}");
  client.println("h1{color:#333;margin-bottom:30px}");
  client.println("input{width:100%;padding:12px;margin:10px 0;border:2px solid #ddd;border-radius:5px;font-size:16px;box-sizing:border-box}");
  client.println("button{width:100%;padding:15px;background:#4CAF50;color:white;border:none;border-radius:5px;font-size:18px;cursor:pointer;margin-top:10px}");
  client.println("button:hover{background:#45a049}");
  client.println("</style></head><body>");
  client.println("<div class='container'>");
  client.println("<h1>Smart Door System</h1>");
  client.println("<p>Welcome! Please enter your name to continue</p>");
  client.println("<form action='/setuser' method='GET'>");
  client.println("<input type='text' name='name' placeholder='Enter your name' required>");
  client.println("<button type='submit'>Continue</button>");
  client.println("</form></div></body></html>");
}

void sendControlPage(WiFiClient &client) {
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/html");
  client.println("Connection: close");
  client.println();
  
  client.println("<!DOCTYPE html><html><head>");
  client.println("<meta name='viewport' content='width=device-width, initial-scale=1'>");
  client.println("<title>Door Control</title>");
  client.println("<style>");
  client.println("body{font-family:Arial;text-align:center;margin:20px;background:#f0f0f0}");
  client.println(".container{background:white;padding:30px;border-radius:10px;max-width:400px;margin:0 auto;box-shadow:0 4px 6px rgba(0,0,0,0.1)}");
  client.println("h1{color:#333;margin-bottom:10px}");
  client.println("h2{color:#666;font-size:18px;margin-bottom:30px}");
  client.println(".time-display{background:#f0f0f0;padding:10px;border-radius:5px;margin-bottom:20px;font-size:16px;color:#555}");
  client.println(".btn{width:100%;padding:20px;margin:10px 0;border:none;border-radius:5px;font-size:18px;cursor:pointer;font-weight:bold}");
  client.println(".btn-open{background:#4CAF50;color:white}");
  client.println(".btn-open:hover{background:#45a049}");
  client.println(".btn-close{background:#f44336;color:white}");
  client.println(".btn-close:hover{background:#da190b}");
  client.println(".btn-enroll{background:#2196F3;color:white}");
  client.println(".btn-enroll:hover{background:#0b7dda}");
  client.println(".btn-info{background:#FF9800;color:white}");
  client.println(".btn-info:hover{background:#e68900}");
  client.println("</style></head><body>");
  client.println("<div class='container'>");
  client.println("<h1>Door Control</h1>");
  client.println("<h2>Hello, " + currentUser + "!</h2>");
  client.println("<div class='time-display'>" + getCurrentDate() + " " + getCurrentTime() + "</div>");
  client.println("<a href='/open'><button class='btn btn-open'>Open Door</button></a>");
  client.println("<a href='/close'><button class='btn btn-close'>Close Door</button></a>");
  client.println("<a href='/enroll'><button class='btn btn-enroll'>Enroll Fingerprint</button></a>");
  client.println("<a href='/info'><button class='btn btn-info'>View Information</button></a>");
  client.println("</div></body></html>");
}

void sendInfoPage(WiFiClient &client) {
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/html");
  client.println("Connection: close");
  client.println();
  
  client.println("<!DOCTYPE html><html><head>");
  client.println("<meta name='viewport' content='width=device-width, initial-scale=1'>");
  client.println("<title>System Information</title>");
  client.println("<style>");
  client.println("body{font-family:Arial;margin:20px;background:#f0f0f0}");
  client.println(".container{background:white;padding:30px;border-radius:10px;max-width:600px;margin:0 auto;box-shadow:0 4px 6px rgba(0,0,0,0.1)}");
  client.println("h1{color:#333;text-align:center}");
  client.println("h2{color:#555;border-bottom:2px solid #FF9800;padding-bottom:10px;margin-top:30px}");
  client.println(".user-list{background:#f9f9f9;padding:15px;border-radius:5px;margin:15px 0}");
  client.println(".user-item{padding:10px;margin:5px 0;background:white;border-left:4px solid #4CAF50;border-radius:3px}");
  client.println(".empty{color:#999;font-style:italic;padding:10px}");
  client.println(".log-table{width:100%;border-collapse:collapse;margin:15px 0;font-size:14px}");
  client.println(".log-table th{background:#FF9800;color:white;padding:12px;text-align:left}");
  client.println(".log-table td{padding:10px;border-bottom:1px solid #ddd}");
  client.println(".log-table tr:hover{background:#f5f5f5}");
  client.println(".badge{display:inline-block;padding:4px 8px;border-radius:3px;font-size:12px;font-weight:bold}");
  client.println(".badge-fingerprint{background:#4CAF50;color:white}");
  client.println(".badge-web{background:#2196F3;color:white}");
  client.println(".btn-back{display:block;width:100%;padding:15px;background:#666;color:white;text-align:center;text-decoration:none;border-radius:5px;margin-top:30px;font-size:16px}");
  client.println(".btn-back:hover{background:#555}");
  client.println(".thingspeak-link{text-align:center;margin:20px 0;padding:15px;background:#e3f2fd;border-radius:5px}");
  client.println(".thingspeak-link a{color:#1976d2;font-weight:bold;text-decoration:none;font-size:16px}");
  client.println(".channel-info{background:#fff3cd;padding:10px;border-radius:5px;margin:10px 0;font-size:14px}");
  client.println("</style></head><body>");
  client.println("<div class='container'>");
  client.println("<h1>System Information</h1>");
  
  // ThingSpeak Link with Channel ID
  client.println("<div class='thingspeak-link'>");
  client.println("<a href='https://thingspeak.com/channels/" + String(thingSpeakChannelID) + "' target='_blank'>View Live Data on ThingSpeak</a>");
  client.println("<div class='channel-info'>Channel ID: " + String(thingSpeakChannelID) + "</div>");
  client.println("</div>");
  
  // Enrolled Users Section
  client.println("<h2>Enrolled Users</h2>");
  client.println("<div class='user-list'>");
  
  bool hasUsers = false;
  for (int i = 1; i <= MAX_USERS; i++) {
    if (userNames[i] != "") {
      hasUsers = true;
      client.println("<div class='user-item'>");
      client.println("<strong>ID " + String(i) + ":</strong> " + userNames[i]);
      client.println("</div>");
    }
  }
  
  if (!hasUsers) {
    client.println("<div class='empty'>No users enrolled yet</div>");
  }
  
  client.println("</div>");
  
  // Access Log Section
  client.println("<h2>Access Log (Last " + String(min(logCount, MAX_LOGS)) + " entries)</h2>");
  
  if (logCount > 0) {
    client.println("<table class='log-table'>");
    client.println("<tr><th>Date & Time</th><th>User</th><th>Action</th></tr>");
    
    for (int i = logCount - 1; i >= 0; i--) {
      client.println("<tr>");
      client.println("<td>" + accessLogs[i].timestamp + "</td>");
      client.println("<td>" + accessLogs[i].userName + "</td>");
      client.println("<td>");
      
      if (accessLogs[i].action == "Fingerprint") {
        client.println("<span class='badge badge-fingerprint'>Fingerprint</span>");
      } else {
        client.println("<span class='badge badge-web'>" + accessLogs[i].action + "</span>");
      }
      
      client.println("</td></tr>");
    }
    
    client.println("</table>");
  } else {
    client.println("<div class='empty'>No access logs yet</div>");
  }
  
  // System Stats
  client.println("<h2>System Statistics</h2>");
  client.println("<div class='user-list'>");
  client.println("<div class='user-item'><strong>Total Users:</strong> " + String(hasUsers ? countEnrolledUsers() : 0) + "/" + String(MAX_USERS) + "</div>");
  client.println("<div class='user-item'><strong>Total Access Events:</strong> " + String(totalAccessCount) + "</div>");
  client.println("<div class='user-item'><strong>Fingerprint Access:</strong> " + String(fingerprintAccessCount) + "</div>");
  client.println("<div class='user-item'><strong>Web Access:</strong> " + String(webAccessCount) + "</div>");
  client.println("<div class='user-item'><strong>Current Time:</strong> " + getCurrentDate() + " " + getCurrentTime() + "</div>");
  client.println("</div>");
  
  client.println("<a href='/setuser?name=" + currentUser + "' class='btn-back'>Back to Control</a>");
  client.println("</div></body></html>");
}

int countEnrolledUsers() {
  int count = 0;
  for (int i = 1; i <= MAX_USERS; i++) {
    if (userNames[i] != "") count++;
  }
  return count;
}

void sendEnrollPage(WiFiClient &client) {
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/html");
  client.println("Connection: close");
  client.println();
  
  client.println("<!DOCTYPE html><html><head>");
  client.println("<meta name='viewport' content='width=device-width, initial-scale=1'>");
  client.println("<title>Enroll Fingerprint</title>");
  client.println("<style>");
  client.println("body{font-family:Arial;text-align:center;margin:20px;background:#f0f0f0}");
  client.println(".container{background:white;padding:30px;border-radius:10px;max-width:400px;margin:0 auto;box-shadow:0 4px 6px rgba(0,0,0,0.1)}");
  client.println("h1{color:#333}");
  client.println(".status{padding:20px;background:#e3f2fd;border-radius:5px;margin:20px 0;font-size:18px;color:#1976d2}");
  client.println(".spinner{border:4px solid #f3f3f3;border-top:4px solid #2196F3;border-radius:50%;width:50px;height:50px;animation:spin 1s linear infinite;margin:20px auto}");
  client.println("@keyframes spin{0%{transform:rotate(0deg)}100%{transform:rotate(360deg)}}");
  client.println(".btn{padding:15px 30px;background:#f44336;color:white;border:none;border-radius:5px;font-size:16px;cursor:pointer;margin-top:20px}");
  client.println(".btn:hover{background:#da190b}");
  client.println("</style>");
  client.println("<script>");
  client.println("function updateStatus(){");
  client.println("fetch('/status').then(r=>r.text()).then(data=>{");
  client.println("document.getElementById('status').innerHTML=data;");
  client.println("if(data.includes('Complete')){setTimeout(()=>{window.location.href='/setuser?name=" + currentUser + "'},2000)}");
  client.println("else{setTimeout(updateStatus,1000)}");
  client.println("});}");
  client.println("setTimeout(updateStatus,1000);");
  client.println("</script>");
  client.println("</head><body>");
  client.println("<div class='container'>");
  client.println("<h1>Fingerprint Enrollment</h1>");
  client.println("<div class='spinner'></div>");
  client.println("<div id='status' class='status'>Initializing...</div>");
  client.println("<a href='/cancel'><button class='btn'>Cancel</button></a>");
  client.println("</div></body></html>");
}

void sendStatusJSON(WiFiClient &client) {
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/plain");
  client.println("Connection: close");
  client.println();
  
  if (enrollMode) {
    client.print("Please place your finger on the scanner...");
  } else {
    client.print("Enrollment Complete!");
  }
}

String urlDecode(String str) {
  String decoded = "";
  for (int i = 0; i < str.length(); i++) {
    if (str[i] == '+') decoded += ' ';
    else if (str[i] == '%') {
      char hex[3] = {str[i+1], str[i+2], 0};
      decoded += (char)strtol(hex, NULL, 16);
      i += 2;
    }
    else decoded += str[i];
  }
  return decoded;
}

// ------------------ DOOR CONTROL ------------------
void openDoor() {
  lcd.clear();
  lcd.print("Opening Door...");
  doorServo.write(90);
  doorOpen = true;
  delay(1000);
}

void closeDoor() {
  lcd.clear();
  lcd.print("Closing Door...");
  doorServo.write(0);
  doorOpen = false;
  delay(1000);
  lcd.clear();
  lcd.print("System Ready");
}

// ------------------ ENROLLMENT ------------------
void startEnrollment() {
  enrollTargetID = 0;
  for (int i = 1; i <= MAX_USERS; i++) {
    if (userNames[i] == "") {
      enrollTargetID = i;
      break;
    }
  }
  
  if (enrollTargetID == 0) enrollTargetID = 1;
  
  enrollMode = true;
  lcd.clear();
  lcd.print("Enroll Mode");
  lcd.setCursor(0, 1);
  lcd.print("Place Finger...");
}

void handleEnrollment() {
  static int step = 0;
  int p = finger.getImage();
  
  if (step == 0 && p == FINGERPRINT_OK) {
    finger.image2Tz(1);
    lcd.setCursor(0, 1);
    lcd.print("Remove Finger   ");
    step = 1;
    delay(2000);
  }
  else if (step == 1 && p == FINGERPRINT_NOFINGER) {
    lcd.setCursor(0, 1);
    lcd.print("Place Again     ");
    step = 2;
  }
  else if (step == 2 && p == FINGERPRINT_OK) {
    finger.image2Tz(2);
    finger.createModel();
    finger.storeModel(enrollTargetID);
    
    userNames[enrollTargetID] = currentUser;
    
    lcd.clear();
    lcd.print("Enrolled!");
    lcd.setCursor(0, 1);
    lcd.print("ID: ");
    lcd.print(enrollTargetID);
    
    step = 0;
    enrollMode = false;
    
    // Update ThingSpeak with new user count
    sendToThingSpeak();
    
    delay(2000);
    lcd.clear();
    lcd.print("System Ready");
  }
}

void cancelEnrollment() {
  enrollMode = false;
  lcd.clear();
  lcd.print("Enrollment Cancelled");
  delay(1000);
  lcd.clear();
  lcd.print("System Ready");
}

// ------------------ CHECK FINGER ------------------
void checkFingerprint() {
  int p = finger.getImage();
  if (p != FINGERPRINT_OK) return;

  finger.image2Tz();
  p = finger.fingerFastSearch();

  if (p == FINGERPRINT_OK) {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("Access Granted");
    lcd.setCursor(0, 1);
    
    String userName = "Unknown";
    if (userNames[finger.fingerID] != "") {
      userName = userNames[finger.fingerID];
      lcd.print(userName);
    } else {
      lcd.print("User ID: ");
      lcd.print(finger.fingerID);
      userName = "User ID " + String(finger.fingerID);
    }
    
    // Log the access
    addLog(userName, "Fingerprint");
    
    // Send to ThingSpeak immediately
    sendToThingSpeak();

    openDoor();
    delay(5000);
    closeDoor();
  } else {
    lcd.clear();
    lcd.print("Access Denied");
    delay(2000);
    lcd.clear();
    lcd.print("System Ready");
  }
}