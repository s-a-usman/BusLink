#include <SoftwareSerial.h>
#include <TinyGPS++.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClient.h>
#include <EEPROM.h>
#include "time.h"
#include <esp_task_wdt.h>

#define WDT_TIMEOUT 15

#define Internet_Led 4
const char* ssid = "Redmi";
const char* password = "0000001111";

const char* serverName = "http://buslink.ng/bus01_data.php";

/*********************** GENERAL BUS VARIABLES ********************/
String Bus_Type = "White Bus";
String Bus_Number = "BUS 01";
String Bus_Current_Location = "";  // print currently at kabuga, FAAIS etc

/*********************** BUK NEWSITE VARIABLES ********************/
int time_to_newsite = 0;
int going_to_newsite = 0;
int available_at_newsite_bustop = 0;
int distance_to_newsite = 0;
boolean atNewSite = false;
double timeToNewsite = 0.0;

/*********************** BUK OLDSITE VARIABLES ********************/
int time_to_oldsite = 0;
int going_to_oldsite = 0;
int distance_to_oldsite = 0;
int available_at_oldsite_bustop = 0;
boolean atOldSite = false;
double timeToOldsite = 0.0;

/******************* MONITORED PARAMETER VARIABLES *****************/

String Speed;
int deviceStatus;
int busDelayTime = 0;
String deviceID = "3QzjDoG34B";
String apiKey = "tPmAT5Ab3j7F9";
String gsmSignalStrength;
String simNumber;
String simIMEI;
int    simCardStatus;
float  chipTemperature;
String busLattitude;
String busLongitude;
String departure_time;
String delay_time = "0";

unsigned long trafficTimer = 0; // Timer to track traffic delay
bool inTraffic = false;         // Flag to indicate if the bus is in traffic
bool recordingDelay = false;    // Flag to indicate if delay time is being recorded
unsigned long stopStartTime = 0; // Time when the bus stopped

const char* ntpServer = "pool.ntp.org";
const long  gmtOffset_sec = 0;
const int   daylightOffset_sec = 3600;

SoftwareSerial gpsSerial(18, 19);  // Assuming GPS module connected to digital pins 18 (RX) and 19 (TX)
TinyGPSPlus gps;

// Hardcoded coordinates (latitude and longitude)  OLDSITE
const double COORDINATE_OLDSITE_LAT = 11.98080;
const double COORDINATE_OLDSITE_LONG = 8.48299;

// Hardcoded coordinates (latitude and longitude)  NEWSITE
const double COORDINATE_NEWSITE_LAT = 11.97254;
const double COORDINATE_NEWSITE_LONG = 8.42647;

// Current bus locations
const double COORDINATE_KABUGA_LAT = 11.98621;
const double COORDINATE_KABUGA_LONG = 8.47953;

const double COORDINATE_JANBULO_LAT = 11.98055;
const double COORDINATE_JANBULO_LONG = 8.46682;

const double COORDINATE_RIJIYAR_ZAKI_LAT = 11.97499;
const double COORDINATE_RIJIYAR_ZAKI_LONG = 8.45259;

const double COORDINATE_RIMIN_GATA_LAT = 11.96955;
const double COORDINATE_RIMIN_GATA_LONG = 8.44084;

const double COORDINATE_NEWSITE_GATE_LAT = 11.96475;
const double COORDINATE_NEWSITE_GATE_LONG = 8.43089;

const double COORDINATE_FACULTY_OF_EDUCATION_LAT = 11.97194;
const double COORDINATE_FACULTY_OF_EDUCATION_LONG = 8.43020;

const double COORDINATE_FACULTY_OF_AGRIC_LAT = 11.97564;
const double COORDINATE_FACULTY_OF_AGRIC_LONG = 8.42459;


double calculateDistance(double lat1, double lon1, double lat2, double lon2, double& distanceKm, double& distanceM) {
  double rlat1 = radians(lat1);
  double rlon1 = radians(lon1);
  double rlat2 = radians(lat2);
  double rlon2 = radians(lon2);

  double dlon = rlon2 - rlon1;
  double dlat = rlat2 - rlat1;

  double a = pow(sin(dlat / 2), 2) + cos(rlat1) * cos(rlat2) * pow(sin(dlon / 2), 2);
  double c = 2 * atan2(sqrt(a), sqrt(1 - a));

  // Earth's radius in kilometers and meters
  const double EARTH_RADIUS_KM = 6371.0;
  const double EARTH_RADIUS_M = 6371000.0;

  distanceKm = EARTH_RADIUS_KM * c;
  distanceM = EARTH_RADIUS_M * c;
  return distanceKm, distanceM;
}

const int NUM_MEASUREMENTS = 10;  // Number of measurements to average
double speedMeasurements[NUM_MEASUREMENTS];
int measurementIndex = 0;
double averageSpeed = 0.0;

void calculateAverageSpeed(double newSpeed) {
  speedMeasurements[measurementIndex] = newSpeed;
  measurementIndex = (measurementIndex + 1) % NUM_MEASUREMENTS;

  double totalSpeed = 0.0;
  for (int i = 0; i < NUM_MEASUREMENTS; i++) {
    totalSpeed += speedMeasurements[i];
  }

  averageSpeed = totalSpeed / NUM_MEASUREMENTS;
}

void printLocalTime() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) {
    Serial.println("Failed to obtain time");
    return;
  }

  char formattedTime[20]; // A character array to store the formatted time

  int hour = timeinfo.tm_hour;
  const char *am_pm = (hour >= 12) ? "PM" : "AM";

  if (hour > 12) {
    hour -= 12; // Convert to 12-hour format
  } else if (hour == 0) {
    hour = 12; // Midnight
  }

  snprintf(formattedTime, sizeof(formattedTime), "%02d:%02d %s", hour, timeinfo.tm_min, am_pm);

  departure_time = formattedTime;

  Serial.print("Departure Time: ");
  Serial.println(departure_time); // Print the departure time
}

void setup() {
  Serial.begin(115200);
  gpsSerial.begin(9600);
  pinMode(Internet_Led, OUTPUT);
  esp_task_wdt_init(WDT_TIMEOUT, true); //enable panic so ESP32 restarts
  esp_task_wdt_add(NULL); //add current thread to WDT watch
  Serial.println("Watchdog timer initialized.");
  // Init and get the time
  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);

  WiFi.begin(ssid, password);
  Serial.println("Connecting");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("");
  digitalWrite(Internet_Led, HIGH);
  Serial.print("Connected to WiFi network with IP Address: ");
  Serial.println(WiFi.localIP());
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    digitalWrite(Internet_Led, LOW);
  }
  else
  {
    // Reset the watchdog timer to prevent a reset
    esp_task_wdt_reset();
    digitalWrite(Internet_Led, HIGH);
  }

  WiFiClient client;
  HTTPClient http;

  while (gpsSerial.available() > 0) {
    if (gps.encode(gpsSerial.read())) {
      if (gps.location.isValid()) {
        double currentLat = gps.location.lat();
        double currentLon = gps.location.lng();

        double distanceToOldsite_km, distanceToOldsite_M;
        double distanceToNewsite_km, distanceToNewsite_M;
        double busSpeed = 0.0;


        calculateDistance(currentLat, currentLon, COORDINATE_OLDSITE_LAT, COORDINATE_OLDSITE_LONG, distanceToOldsite_km, distanceToOldsite_M);
        calculateDistance(currentLat, currentLon, COORDINATE_NEWSITE_LAT, COORDINATE_NEWSITE_LONG, distanceToNewsite_km, distanceToNewsite_M);

        // Calculate distances to predefined locations
        double distanceToFacultyOfEducation_M, distanceToRiminGata_M, distanceToRijiyarZaki_M, distanceToJanbulo_M, distanceToKabuga_M, distanceToNewsiteGate_M, distanceToFacultyOfAgric_M;
        double distanceToFacultyOfEducation_km, distanceToRiminGata_km, distanceToRijiyarZaki_km, distanceToJanbulo_km, distanceToKabuga_km, distanceToNewsiteGate_km, distanceToFacultyOfAgric_km;

        /*********************** CURRENT BUS LOCATIONS ********************/
        calculateDistance(currentLat, currentLon, COORDINATE_KABUGA_LAT, COORDINATE_KABUGA_LONG, distanceToKabuga_km, distanceToKabuga_M);
        calculateDistance(currentLat, currentLon, COORDINATE_JANBULO_LAT, COORDINATE_JANBULO_LONG, distanceToJanbulo_km, distanceToJanbulo_M);
        calculateDistance(currentLat, currentLon, COORDINATE_RIJIYAR_ZAKI_LAT, COORDINATE_RIJIYAR_ZAKI_LONG, distanceToRijiyarZaki_km, distanceToRijiyarZaki_M);
        calculateDistance(currentLat, currentLon, COORDINATE_RIMIN_GATA_LAT, COORDINATE_RIMIN_GATA_LONG, distanceToRiminGata_km, distanceToRiminGata_M);
        calculateDistance(currentLat, currentLon, COORDINATE_NEWSITE_GATE_LAT, COORDINATE_NEWSITE_GATE_LONG, distanceToNewsiteGate_km, distanceToNewsiteGate_M);
        calculateDistance(currentLat, currentLon, COORDINATE_FACULTY_OF_EDUCATION_LAT, COORDINATE_FACULTY_OF_EDUCATION_LONG, distanceToFacultyOfEducation_km, distanceToFacultyOfEducation_M);
        calculateDistance(currentLat, currentLon, COORDINATE_FACULTY_OF_AGRIC_LAT, COORDINATE_FACULTY_OF_AGRIC_LONG, distanceToFacultyOfAgric_km, distanceToFacultyOfAgric_M);


        if (gps.speed.isValid()) {
          busSpeed = gps.speed.kmph();
          calculateAverageSpeed(busSpeed);
        }

        /********* BUK OLDSITE ***********/

        if (distanceToOldsite_M < 120) {
          available_at_oldsite_bustop = 1;
          going_to_oldsite = 0;
          atOldSite = true;
          /***** bus is available at bustop (OLDSITE BUSTOP) *****/
        }

        if (atOldSite == true && distanceToKabuga_M < 270) {
          // if the bus was at OLDSITE bustop and it starts moving towards newsite (distance less than 270 meters) (at Kabuga)
          available_at_oldsite_bustop = 0;
          going_to_newsite = 1;
          printLocalTime();
          atOldSite = false;

          /***** bus is not available at bustop (OLDSITE BUSTOP) *****/
        }



        /********* BUK NEWSITE ***********/

        if (distanceToNewsite_M < 120) {

          available_at_newsite_bustop = 1;
          going_to_newsite = 0;
          atNewSite = true;
          /***** bus is available at bustop (NEWSITE BUSTOP) *****/
        }

        if (atNewSite == true && distanceToNewsiteGate_M < 270) {
          // if the bus was at NEWSITE bustop and it starts moving towards oldsite (distance less than 270 meters) (at BUK Newsite Gate)
          available_at_newsite_bustop = 0;
          going_to_oldsite = 1;
          printLocalTime();
          atNewSite = false;

          /***** bus is not available at bustop (NEWSITE BUSTOP) *****/
        }


        if (averageSpeed > 4.0) {
          timeToOldsite = distanceToOldsite_M / 6.5;  // Convert average speed to m/s and calculate time in minutes
          timeToOldsite = timeToOldsite / 60.0;
          time_to_oldsite = round(timeToOldsite);  // Time to reach oldsite in minutes

          timeToNewsite = distanceToNewsite_M / 6.5;  // Convert average speed to m/s and calculate time in minutes
          timeToNewsite = timeToNewsite / 60;
          time_to_newsite = round(timeToNewsite);  // Time to reach newsite in minutes
        }

        // Check if the bus is near each predefined location and update the location name
        if (distanceToFacultyOfEducation_M < 200) {
          Bus_Current_Location = "Faculty of Education";
        } else if (distanceToRiminGata_M < 200) {
          Bus_Current_Location = "Rimin Gata";
        } else if (distanceToRijiyarZaki_M < 200) {
          Bus_Current_Location = "Rijiyar Zaki";
        } else if (distanceToJanbulo_M < 200) {
          Bus_Current_Location = "Janbulo";
        } else if (distanceToKabuga_M < 250) {
          Bus_Current_Location = "Kabuga";
        } else if (distanceToFacultyOfAgric_M < 200) {
          Bus_Current_Location = "Faculty Of Agric";
        } else if (distanceToNewsiteGate_M < 200) {
          Bus_Current_Location = "Newsite Gate";
        }

        distance_to_newsite = round(distanceToNewsite_km);
        distance_to_oldsite = round(distanceToOldsite_km);

        /********* RESET THE TRAFFIC DELAY TIME TO 0 ***********/
        if (available_at_newsite_bustop == 1 || available_at_oldsite_bustop == 1) {
          // Reset the traffic time when available at a bustop
          trafficTimer = 0;
        }

        /********* CALCULATE TRAFFIC DELAY TIME ***********/
        if ((going_to_newsite == 1 || going_to_oldsite == 1)) {
          // Bus is on its way to a destination

          if (averageSpeed < 2.0) {
            // Bus has come to a stop
            if (!inTraffic) {
              // If not already in traffic, start the timer
              stopStartTime = millis();
              inTraffic = true;
            }
            recordingDelay = (millis() - stopStartTime >= 60000); // Start recording delay time after 1 minute
            if (recordingDelay) {
              // If the delay reaches one minute, mark as "In Traffic"
              delay_time = "In Traffic";
            }
          } else {
            if (recordingDelay) {
              // Bus is moving, and we were recording delay time
              if (inTraffic) {
                // If the bus was in traffic, calculate the time spent and store it
                unsigned long trafficTime = millis() - stopStartTime;
                delay_time = String(trafficTime / 60000) + "mins"; // Convert milliseconds to minutes
                inTraffic = false; // Reset the traffic flag
              }
              recordingDelay = false; // Stop recording delay time
            }
          }
        } else {
          // Bus is not going to a destination, reset the flags
          inTraffic = false;
          recordingDelay = false;
        }


        /********* SEND BUK NEWSITE DATA ONLY ***********/
        if (going_to_newsite == 1 || available_at_newsite_bustop == 1) {



          // Your Domain name with URL path or IP address with path
          http.begin(client, serverName);

          // Specify content-type header
          http.addHeader("Content-Type", "application/x-www-form-urlencoded");

          // Prepare your HTTP POST request data
          String httpRequestData = "api_key=" + apiKey + "&time=" + String(time_to_newsite) + "&location=" + Bus_Current_Location + "&distance=" + String(distance_to_newsite) + "&bus_type=" + Bus_Type
                                   + "&bus_number=" + Bus_Number + "&going_to_newsite=" + String(going_to_newsite) + "&going_to_oldsite=" + String(going_to_oldsite) + "&available_at_newsite_bustop=" + String(available_at_newsite_bustop) + "&available_at_oldsite_bustop=" + String(available_at_oldsite_bustop) + "&departure_time=" + departure_time + "&delay_time=" + delay_time + "";

          Serial.print("httpRequestData: ");
          Serial.println(httpRequestData);

          // Send HTTP POST request
          int httpResponseCode = http.POST(httpRequestData);

          if (httpResponseCode > 0) {
            Serial.print("HTTP Response code: ");
            Serial.println(httpResponseCode);
          } else {
            Serial.print("Error code: ");
            Serial.println(httpResponseCode);
          }
          // Free resources
          http.end();
        }

        /********* SEND BUK OLDSITE DATA ONLY ***********/
        if (going_to_oldsite == 1 || available_at_oldsite_bustop == 1) {

          // Your Domain name with URL path or IP address with path
          http.begin(client, serverName);

          // Specify content-type header
          http.addHeader("Content-Type", "application/x-www-form-urlencoded");

          // Prepare your HTTP POST request data
          String httpRequestData = "api_key=" + apiKey + "&time=" + String(time_to_oldsite) + "&location=" + Bus_Current_Location + "&distance=" + String(distance_to_oldsite) + "&bus_type=" + Bus_Type
                                   + "&bus_number=" + Bus_Number + "&going_to_newsite=" + String(going_to_newsite) + "&going_to_oldsite=" + String(going_to_oldsite) + "&available_at_newsite_bustop=" + String(available_at_newsite_bustop) + "&available_at_oldsite_bustop=" + String(available_at_oldsite_bustop) + "&departure_time=" + departure_time + "&delay_time=" + delay_time + "";

          Serial.print("httpRequestData: ");
          Serial.println(httpRequestData);

          // Send HTTP POST request
          int httpResponseCode = http.POST(httpRequestData);

          if (httpResponseCode > 0) {
            Serial.print("HTTP Response code: ");
            Serial.println(httpResponseCode);
          } else {
            Serial.print("Error code: ");
            Serial.println(httpResponseCode);
          }
          // Free resources
          http.end();
        }


        /********* DISPLAY EVERYTHING ***********/
        Serial.print("Average Bus Speed: ");
        Serial.print(averageSpeed * 1000.0 / 3600.0, 2);  // Convert averageSpeed to m/s
        Serial.print(" m/s");

        Serial.print(" : ");
        Serial.print(averageSpeed, 2);  // Display averageSpeed in km/h
        Serial.print(" km/h)");

        Serial.print("  Distance to Oldsite: ");
        Serial.print(distanceToOldsite_km, 6);
        Serial.print(" km (");
        Serial.print(distanceToOldsite_M, 2);
        Serial.print(" m)");

        Serial.print("  Distance to Newsite: ");
        Serial.print(distanceToNewsite_km, 6);
        Serial.print(" km (");
        Serial.print(distanceToNewsite_M, 2);
        Serial.print(" m)");
        Serial.print("  Time to Oldsite: ");

        Serial.print(timeToOldsite, 2);
        Serial.print(" minutes");


        Serial.print("  Time to Newsite: ");

        Serial.print(timeToNewsite, 2);
        Serial.print(" minutes");
        Serial.print("  Bus Current Location: ");
        Serial.println(Bus_Current_Location);
        Serial.println();
      }
    }
  }
}
