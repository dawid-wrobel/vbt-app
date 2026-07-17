#include <WiFi.h>
#include <WebSocketsClient.h>
#include <ArduinoJson.h>
#include <DFRobot_BMI160.h>
#include <Wire.h>

const char* WIFI_SSID = "<WIFI_SSID>";
const char* WIFI_PASS = "<WIFI_PASSWORD>";
const char* WS_HOST = "<my production link>.up.railway.app"; 
const int   WS_PORT = 443;
const bool  USE_SSL = true;

#define SAMPLE_MS              20
#define G                      9.81f
#define VEL_BUF_SIZE           500

#define GYRO_MOTION_THRESHOLD  55.0f   // resting=0-15, moving=60-400
#define GYRO_STATIC_THRESHOLD  18.0f   // resting=0-15, 
#define ACCEL_MOTION_THRESHOLD 16.0f   // eccentric hits 13-15
#define MIN_CONCENTRIC_MS      250     // ~250ms
#define REP_DEBOUNCE_MS        800     
#define STATIC_CONFIRM_MS      250     

const int8_t BMI160_ADDR = 0x69;
DFRobot_BMI160 bmi160;
WebSocketsClient ws;
bool wsConnected = false;

float gyroMotionThresh  = GYRO_MOTION_THRESHOLD;
float gyroStaticThresh  = GYRO_STATIC_THRESHOLD;
float accelMotionThresh = ACCEL_MOTION_THRESHOLD;
int   minConcentric     = MIN_CONCENTRIC_MS;
int   repDebounce       = REP_DEBOUNCE_MS;
int   staticConfirmMs   = STATIC_CONFIRM_MS;

float restingAccelMag = 9.81f;

float velocity       = 0.0f;
float prevDynAccel   = 0.0f;
float peakVelocity   = 0.0f;
float velBuffer[VEL_BUF_SIZE];
int   velBufIdx      = 0;

bool  inConcentric       = false;
unsigned long concentricStart = 0;
unsigned long staticSince     = 0;
unsigned long lastRepTime     = 0;
bool  isStatic           = true;
int   repCount           = 0;
float firstRepAvgVel     = 0.0f;

unsigned long lastSampleTime = 0;

void wsEvent(WStype_t type, uint8_t* payload, size_t length) {
  switch(type) {
    case WStype_CONNECTED:
      wsConnected = true;
      Serial.println("WS connected");
      break;
    case WStype_DISCONNECTED:
      wsConnected = false;
      Serial.println("WS disconnected");
      break;
    case WStype_TEXT: {
      StaticJsonDocument<256> doc;
      if (deserializeJson(doc, payload, length)) break;
      const char* cmd = doc["cmd"];
      if (cmd && strcmp(cmd,"config")==0) {
        gyroMotionThresh  = doc["gyroMotion"]    | gyroMotionThresh;
        gyroStaticThresh  = doc["gyroStatic"]    | gyroStaticThresh;
        accelMotionThresh = doc["accelMotion"]   | accelMotionThresh;
        minConcentric     = doc["minconc"]       | minConcentric;
        repDebounce       = doc["debounce"]      | repDebounce;
        staticConfirmMs   = doc["staticConfirm"] | staticConfirmMs;
        Serial.printf("Config updated: gyroMot=%.1f gyroStat=%.1f accelMot=%.1f minConc=%d deb=%d statConf=%d\n",
          gyroMotionThresh, gyroStaticThresh, accelMotionThresh,
          minConcentric, repDebounce, staticConfirmMs);
      }
      if (cmd && strcmp(cmd,"reset")==0) {
        repCount=0; velocity=0; firstRepAvgVel=0;
        inConcentric=false; velBufIdx=0; peakVelocity=0;
        Serial.println("Reset");
      }
      break;
    }
    default: break;
  }
}

void calibrate() {
  Serial.println("Calibrating — hold still...");
  float sx=0, sy=0, sz=0;
  for(int i=0; i<200; i++){
    int16_t ag[6]={0};
    bmi160.getAccelGyroData(ag);
    sx += ag[3]/16384.0f*G;
    sy += ag[4]/16384.0f*G;
    sz += ag[5]/16384.0f*G;
    delay(10);
  }
  float cx=sx/200, cy=sy/200, cz=sz/200;
  restingAccelMag = sqrt(cx*cx + cy*cy + cz*cz);
  Serial.printf("Cal done. Resting mag=%.3f\n", restingAccelMag);
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("=== VBT Sensor ===");

  Wire.begin();
  delay(200);
  if (bmi160.softReset() != BMI160_OK) { Serial.println("Reset FAIL"); while(1); }
  delay(200);
  if (bmi160.I2cInit(BMI160_ADDR) != BMI160_OK) { Serial.println("Init FAIL"); while(1); }
  Serial.println("BMI160 OK");

  calibrate();
  setCpuFrequencyMhz(80);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("WiFi");
  int t=0;
  while(WiFi.status()!=WL_CONNECTED && t<40){ delay(500); Serial.print("."); t++; }
  if(WiFi.status()!=WL_CONNECTED){ Serial.println("\nWiFi FAIL"); while(1); }
  Serial.printf("\nWiFi OK: %s\n", WiFi.localIP().toString().c_str());

  ws.onEvent(wsEvent);
  ws.setReconnectInterval(3000);
  ws.enableHeartbeat(15000, 3000, 3);
  if (USE_SSL) {
    ws.beginSSL(WS_HOST, WS_PORT, "/");
    Serial.println("WS: Inicjalizacja połączenia SSL (WSS)...");
  } 
  else {
    ws.begin(WS_HOST, WS_PORT, "/");
    Serial.println("WS: Inicjalizacja połączenia nieszyfrowanego (WS)...");
}
}

void loop() {
  ws.loop();
  unsigned long now = millis();
  if(now - lastSampleTime >= SAMPLE_MS){
    lastSampleTime = now;
    readAndProcess(now);
  }
}

void readAndProcess(unsigned long now) {
  int16_t ag[6]={0};
  if(bmi160.getAccelGyroData(ag) != BMI160_OK) return;

  float ax = ag[3]/16384.0f*G;
  float ay = ag[4]/16384.0f*G;
  float az = ag[5]/16384.0f*G;
  float gx = ag[0]*(500.0f/32768.0f);
  float gy = ag[1]*(500.0f/32768.0f);
  float gz = ag[2]*(500.0f/32768.0f);

  float accelMag = sqrt(ax*ax + ay*ay + az*az);
  float gyroMag  = sqrt(gx*gx + gy*gy + gz*gz);
  float dynAccel = fabsf(accelMag - restingAccelMag);

  float dt = SAMPLE_MS / 1000.0f;
  velocity += (dynAccel + prevDynAccel) * 0.5f * dt;
  prevDynAccel = dynAccel;
  velocity *= 0.94f;

  float absVel = fabsf(velocity);
  if(absVel > peakVelocity) peakVelocity = absVel;
  if(velBufIdx < VEL_BUF_SIZE) velBuffer[velBufIdx++] = absVel;

  bool gyroStatic  = gyroMag  < gyroStaticThresh;
  bool accelStatic = accelMag < accelMotionThresh;
  bool nowStatic   = gyroStatic && accelStatic;

  if(nowStatic && !isStatic){
    staticSince = now;
  }
  isStatic = nowStatic;

  bool gyroMoving  = gyroMag  > gyroMotionThresh;
  bool accelMoving = accelMag > accelMotionThresh;

  //Serial.printf("t=%lu gyro=%.1f accel=%.3f vel=%.4f inConc=%d static=%d reps=%d\n",
    //now, gyroMag, accelMag, velocity, inConcentric, isStatic, repCount);

  // Send to dashboard
  if(wsConnected){
    StaticJsonDocument<256> doc;
    doc["type"]          = "imu";
    doc["ax"]            = serialized(String(ax,3));
    doc["ay"]            = serialized(String(ay,3));
    doc["az"]            = serialized(String(az,3));
    doc["accelMag"]      = serialized(String(accelMag,3));
    doc["gyroMag"]       = serialized(String(gyroMag,1));
    doc["velocity"]      = serialized(String(velocity,4));
    doc["peakVelocity"]  = serialized(String(peakVelocity,4));
    doc["inConcentric"]  = inConcentric;
    doc["isStationary"]  = isStatic;
    char out[256];
    serializeJson(doc, out);
    ws.sendTXT(out);
  }


  if(!inConcentric && gyroMoving){
    if((now - lastRepTime) > (unsigned long)repDebounce){
      inConcentric    = true;
      concentricStart = now;
      peakVelocity    = absVel;
      velBufIdx       = 0;
      velBuffer[velBufIdx++] = absVel;
      velocity        = 0.0f; 
      Serial.println(">>> REP START <<<");
    }
  }

  if(inConcentric && isStatic && (now - staticSince) > (unsigned long)staticConfirmMs){
    unsigned long concentricDur = now - concentricStart;
    if(concentricDur >= (unsigned long)minConcentric){
      inConcentric = false;
      lastRepTime  = now;
      repCount++;

      float sum=0;
      for(int i=0;i<velBufIdx;i++) sum+=velBuffer[i];
      float avgVel = velBufIdx>0 ? sum/velBufIdx : 0;
      if(repCount==1) firstRepAvgVel = avgVel;
      float velLoss = firstRepAvgVel>0
        ? ((firstRepAvgVel-avgVel)/firstRepAvgVel)*100.0f : 0;
      unsigned long eccDur = (unsigned long)(concentricDur*1.3f);

      Serial.printf("=== REP %d | conc=%lums ecc=%lums avg=%.4f peak=%.4f loss=%.1f%%\n",
        repCount, concentricDur, eccDur, avgVel, peakVelocity, velLoss);

      if(wsConnected){
        StaticJsonDocument<256> doc;
        doc["type"] = "rep";
        JsonObject rep = doc.createNestedObject("rep");
        rep["repNumber"]          = repCount;
        rep["concentricDuration"] = concentricDur;
        rep["eccentricDuration"]  = eccDur;
        rep["peakVelocity"]       = serialized(String(peakVelocity,4));
        rep["avgVelocity"]        = serialized(String(avgVel,4));
        rep["velocityLoss"]       = serialized(String(velLoss,1));
        char out[256];
        serializeJson(doc, out);
        ws.sendTXT(out);
      }

      velocity=0; peakVelocity=0; velBufIdx=0;
    } else {
      Serial.printf("Too short (%lums) ignored\n", concentricDur);
      inConcentric=false; velocity=0; velBufIdx=0;
    }
  }
}