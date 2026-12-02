#include <WiFi.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include "esp_camera.h"
#include "esp_http_server.h"
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include "secrets.h"
#include "arrow_wifi_setup.h"
#include "driver/ledc.h"

// AI-Thinker ESP32-CAM pins
#define PWDN_GPIO_NUM     32
#define RESET_GPIO_NUM    -1
#define XCLK_GPIO_NUM      0
#define SIOD_GPIO_NUM     26
#define SIOC_GPIO_NUM     27
#define Y9_GPIO_NUM       35
#define Y8_GPIO_NUM       34
#define Y7_GPIO_NUM       39
#define Y6_GPIO_NUM       36
#define Y5_GPIO_NUM       21
#define Y4_GPIO_NUM       19
#define Y3_GPIO_NUM       18
#define Y2_GPIO_NUM        5
#define VSYNC_GPIO_NUM    25
#define HREF_GPIO_NUM     23
#define PCLK_GPIO_NUM     22
#define FLASH_LED_GPIO     4
#define RED_LED_GPIO      33

const char* HOSTNAME = "arrow-cam";
const char* FIREBASE_URL = "https://" FIREBASE_HOST "/rover/camera.json?print=silent";
const unsigned long PUBLISH_EVERY_MS = 15000;
const framesize_t DEFAULT_FRAME = FRAMESIZE_VGA;
const int JPEG_QUALITY = 12;

struct ImageSettings {
  int framesize = FRAMESIZE_VGA, quality = JPEG_QUALITY;
  int brightness = 1, contrast = 1, saturation = 0, aeLevel = 1;
  int gainceiling = GAINCEILING_32X;
  int xclkMHz = 10;
} img;
const unsigned long CAMERA_IDLE_OFF_MS = 10000;
const unsigned long MIN_FRAME_MS = 100;

httpd_handle_t webServer = nullptr, streamServer = nullptr;
const char* sensorName = "unknown";
volatile uint32_t framesSent = 0, streamClients = 0;
volatile float currentFps = 0;

SemaphoreHandle_t camMutex;
volatile int  camUsers = 0;
volatile bool camOn = false;
volatile unsigned long camLastUse = 0;
uint32_t camWakeCount = 0;

const int FLASH_MAX_PCT = 60;
volatile int flashPct = 0;
void flashSetup() {
  ledc_timer_config_t t = {};
  t.speed_mode = LEDC_HIGH_SPEED_MODE; t.timer_num = LEDC_TIMER_2;
  t.duty_resolution = LEDC_TIMER_8_BIT; t.freq_hz = 5000; t.clk_cfg = LEDC_AUTO_CLK;
  ledc_timer_config(&t);
  ledc_channel_config_t c = {};
  c.gpio_num = FLASH_LED_GPIO; c.speed_mode = LEDC_HIGH_SPEED_MODE; c.channel = LEDC_CHANNEL_2;
  c.timer_sel = LEDC_TIMER_2; c.duty = 0; c.hpoint = 0;
  ledc_channel_config(&c);
}
void flashSet(int pct) {
  pct = constrain(pct, 0, FLASH_MAX_PCT);
  flashPct = pct;
  ledc_set_duty(LEDC_HIGH_SPEED_MODE, LEDC_CHANNEL_2, pct * 255 / 100);
  ledc_update_duty(LEDC_HIGH_SPEED_MODE, LEDC_CHANNEL_2);
}

void applyImageSettings(sensor_t* s) {
  if (!s) return;
  s->set_framesize(s, psramFound() ? (framesize_t)img.framesize : FRAMESIZE_QVGA);
  s->set_quality(s, img.quality);
  s->set_brightness(s, img.brightness);
  s->set_contrast(s, img.contrast);
  s->set_saturation(s, img.saturation);
  s->set_whitebal(s, 1);   s->set_awb_gain(s, 1);   s->set_wb_mode(s, 0);
  s->set_exposure_ctrl(s, 1); s->set_aec2(s, 1);     s->set_ae_level(s, img.aeLevel);
  s->set_gain_ctrl(s, 1);  s->set_gainceiling(s, (gainceiling_t)img.gainceiling);
  s->set_lenc(s, 1);       s->set_bpc(s, 1);        s->set_wpc(s, 1);
  s->set_raw_gma(s, 1);    s->set_dcw(s, 1);
}
bool initCamera() {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0;
  c.ledc_timer   = LEDC_TIMER_0;
  c.pin_d0 = Y2_GPIO_NUM; c.pin_d1 = Y3_GPIO_NUM; c.pin_d2 = Y4_GPIO_NUM; c.pin_d3 = Y5_GPIO_NUM;
  c.pin_d4 = Y6_GPIO_NUM; c.pin_d5 = Y7_GPIO_NUM; c.pin_d6 = Y8_GPIO_NUM; c.pin_d7 = Y9_GPIO_NUM;
  c.pin_xclk = XCLK_GPIO_NUM; c.pin_pclk = PCLK_GPIO_NUM;
  c.pin_vsync = VSYNC_GPIO_NUM; c.pin_href = HREF_GPIO_NUM;
  c.pin_sccb_sda = SIOD_GPIO_NUM; c.pin_sccb_scl = SIOC_GPIO_NUM;
  c.pin_pwdn = PWDN_GPIO_NUM; c.pin_reset = RESET_GPIO_NUM;
  c.xclk_freq_hz = img.xclkMHz * 1000000;
  c.pixel_format = PIXFORMAT_JPEG;
  c.grab_mode = CAMERA_GRAB_LATEST;
  if (psramFound()) {
    c.frame_size = FRAMESIZE_XGA;
    c.jpeg_quality = img.quality;
    c.fb_count = 2; c.fb_location = CAMERA_FB_IN_PSRAM;
  } else {
    Serial.println("WARNING: no PSRAM found — falling back to QVGA, 1 buffer");
    c.frame_size = FRAMESIZE_QVGA; c.jpeg_quality = 15;
    c.fb_count = 1; c.fb_location = CAMERA_FB_IN_DRAM;
  }

  esp_err_t err = esp_camera_init(&c);
  if (err != ESP_OK) {
    Serial.printf("Camera init FAILED: 0x%x\n", err);
    Serial.println("  Check: ribbon cable fully latched, 5 V supply is solid, board = AI Thinker ESP32-CAM.");
    return false;
  }

  sensor_t* s = esp_camera_sensor_get();
  switch (s->id.PID) {
    case OV3660_PID: sensorName = "OV3660";
      s->set_vflip(s, 1);
      break;
    case OV2640_PID: sensorName = "OV2640"; break;
    case OV5640_PID: sensorName = "OV5640"; break;
    default: sensorName = "other"; break;
  }
  applyImageSettings(s);
  Serial.printf("Camera OK: sensor %s (PID 0x%04x), PSRAM %s\n", sensorName, s->id.PID,
                psramFound() ? "yes" : "NO");
  return true;
}

bool cameraAcquire() {
  xSemaphoreTake(camMutex, portMAX_DELAY);
  bool ok = true;
  if (!camOn) {
    ok = initCamera();
    if (ok) {
      camOn = true; camWakeCount++;
      for (int i = 0; i < 3; i++) {
        camera_fb_t* fb = esp_camera_fb_get();
        if (fb) esp_camera_fb_return(fb);
      }
      Serial.println("[power] camera AWAKE");
    }
  }
  if (ok) camUsers++;
  xSemaphoreGive(camMutex);
  return ok;
}

void cameraRelease() {
  xSemaphoreTake(camMutex, portMAX_DELAY);
  if (camUsers > 0) camUsers--;
  camLastUse = millis();
  xSemaphoreGive(camMutex);
}

void cameraSleepIfIdle() {
  if (!camOn || camUsers > 0 || millis() - camLastUse < CAMERA_IDLE_OFF_MS) return;
  xSemaphoreTake(camMutex, portMAX_DELAY);
  if (camOn && camUsers == 0) {
    esp_camera_deinit();
    pinMode(PWDN_GPIO_NUM, OUTPUT);
    digitalWrite(PWDN_GPIO_NUM, HIGH);
    camOn = false;
    if (flashPct) { flashSet(0); Serial.println("[flash] OFF (no viewers)"); }
    Serial.println("[power] camera SLEEPING (no viewers)");
  }
  xSemaphoreGive(camMutex);
}

static const char INDEX_HTML[] PROGMEM = R"HTML(<!doctype html><html><head>
<meta name="viewport" content="width=device-width,initial-scale=1"><title>ARROW CAM</title>
<style>body{margin:0;background:#07111f;color:#eef6ff;font-family:system-ui,sans-serif;padding:16px}
h1{font-size:16px;letter-spacing:.2em;margin:0 0 12px}img{width:100%;max-width:800px;border-radius:12px;border:1px solid #203951;background:#000;display:block}
pre{background:#0d1b2b;border:1px solid #203951;border-radius:10px;padding:10px;font-size:12px;max-width:780px;white-space:pre-wrap}
a{color:#42d9ff}</style></head><body>
<h1>ARROW CAM — LIVE</h1>
<img id="v" alt="stream">
<p><a href="/capture" target="_blank">Snapshot</a> · <a id="sl" target="_blank">Stream URL</a></p>
<pre id="st">loading…</pre>
<script>
const s=`${location.protocol}//${location.hostname}:81/stream`;
document.getElementById('v').src=s; const a=document.getElementById('sl'); a.href=s; a.textContent=s;
async function u(){try{const j=await (await fetch('/status')).json();document.getElementById('st').textContent=JSON.stringify(j,null,1)}catch(e){}}
u();setInterval(u,2000);
</script></body></html>)HTML";

esp_err_t indexHandler(httpd_req_t* req) {
  httpd_resp_set_type(req, "text/html");
  return httpd_resp_send(req, INDEX_HTML, HTTPD_RESP_USE_STRLEN);
}

esp_err_t captureHandler(httpd_req_t* req) {
  if (!cameraAcquire()) { httpd_resp_send_500(req); return ESP_FAIL; }
  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb) { cameraRelease(); httpd_resp_send_500(req); return ESP_FAIL; }
  httpd_resp_set_type(req, "image/jpeg");
  httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=arrow.jpg");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  esp_err_t res = httpd_resp_send(req, (const char*)fb->buf, fb->len);
  esp_camera_fb_return(fb);
  cameraRelease();
  return res;
}

esp_err_t statusHandler(httpd_req_t* req) {
  sensor_t* s = camOn ? esp_camera_sensor_get() : nullptr;
  char json[760];
  snprintf(json, sizeof(json),
    "{\"device\":\"arrow-cam\",\"fw\":\"cam-v1.7\",\"sensor\":\"%s\",\"framesize\":%d,\"quality\":%d,"
    "\"fps\":%.1f,\"framesSent\":%lu,\"streamClients\":%lu,\"rssi\":%d,\"freeHeap\":%u,"
    "\"freePsram\":%u,\"uptimeMs\":%lu,\"ip\":\"%s\",\"cameraOn\":%s,\"cameraWakes\":%lu,\"cpuMHz\":%lu,"
    "\"settings\":{\"framesize\":%d,\"quality\":%d,\"brightness\":%d,\"contrast\":%d,\"saturation\":%d,\"ae_level\":%d,\"gainceiling\":%d,\"xclk\":%d,\"flash\":%d,\"flashMax\":%d}}",
    sensorName, s ? s->status.framesize : -1, s ? s->status.quality : -1,
    currentFps, (unsigned long)framesSent, (unsigned long)streamClients, WiFi.RSSI(),
    ESP.getFreeHeap(), ESP.getFreePsram(), millis(), WiFi.localIP().toString().c_str(),
    camOn ? "true" : "false", (unsigned long)camWakeCount, (unsigned long)getCpuFrequencyMhz(),
    img.framesize, img.quality, img.brightness, img.contrast, img.saturation, img.aeLevel, img.gainceiling, img.xclkMHz, (int)flashPct, FLASH_MAX_PCT);
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

esp_err_t controlHandler(httpd_req_t* req) {
  char query[96], var[24], val[12];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "var", var, sizeof(var)) != ESP_OK ||
      httpd_query_key_value(query, "val", val, sizeof(val)) != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "use /control?var=NAME&val=NUMBER");
    return ESP_FAIL;
  }
  int v = atoi(val);
  bool reinit = false, ok = true;
  if      (!strcmp(var, "framesize"))   ok = (v >= FRAMESIZE_QQVGA && v <= FRAMESIZE_XGA), img.framesize = ok ? v : img.framesize;
  else if (!strcmp(var, "quality"))     ok = (v >= 4 && v <= 63), img.quality = ok ? v : img.quality;
  else if (!strcmp(var, "brightness"))  ok = (v >= -2 && v <= 2), img.brightness = ok ? v : img.brightness;
  else if (!strcmp(var, "contrast"))    ok = (v >= -2 && v <= 2), img.contrast = ok ? v : img.contrast;
  else if (!strcmp(var, "saturation"))  ok = (v >= -2 && v <= 2), img.saturation = ok ? v : img.saturation;
  else if (!strcmp(var, "ae_level"))    ok = (v >= -2 && v <= 2), img.aeLevel = ok ? v : img.aeLevel;
  else if (!strcmp(var, "gainceiling")) ok = (v >= 0 && v <= 6), img.gainceiling = ok ? v : img.gainceiling;
  else if (!strcmp(var, "flash"))       { ok = (v >= 0 && v <= 100); if (ok) { flashSet(v); httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
                                          Serial.printf("[flash] %d%%\n", (int)flashPct); return httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN); } }
  else if (!strcmp(var, "xclk"))        { ok = (v == 10 || v == 20); if (ok) { img.xclkMHz = v; reinit = true; } }
  else ok = false;
  if (!ok) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "unknown var or value out of range"); return ESP_FAIL; }

  xSemaphoreTake(camMutex, portMAX_DELAY);
  if (camOn) {
    if (reinit && camUsers == 0) {
      esp_camera_deinit(); pinMode(PWDN_GPIO_NUM, OUTPUT); digitalWrite(PWDN_GPIO_NUM, HIGH); camOn = false;
    } else {
      applyImageSettings(esp_camera_sensor_get());
    }
  }
  xSemaphoreGive(camMutex);
  Serial.printf("[control] %s = %d%s\n", var, v, reinit ? " (applies on next wake)" : "");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
}

#define PART_BOUNDARY "123456789000000000000987654321"
static const char* STREAM_TYPE = "multipart/x-mixed-replace;boundary=" PART_BOUNDARY;
static const char* STREAM_BOUNDARY = "\r\n--" PART_BOUNDARY "\r\n";
static const char* STREAM_PART = "Content-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n";

esp_err_t streamHandler(httpd_req_t* req) {
  httpd_resp_set_type(req, STREAM_TYPE);
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "X-Framerate", "8");
  if (!cameraAcquire()) { httpd_resp_send_500(req); return ESP_FAIL; }
  WiFi.setSleep(false);
  streamClients++;
  Serial.printf("[stream] client connected (%lu active)\n", (unsigned long)streamClients);
  char part[64];
  esp_err_t res = ESP_OK;
  uint32_t windowStart = millis(), windowFrames = 0;
  uint32_t lastFrameAt = 0;
  while (res == ESP_OK) {
    uint32_t since = millis() - lastFrameAt;
    if (since < MIN_FRAME_MS) vTaskDelay(pdMS_TO_TICKS(MIN_FRAME_MS - since));
    lastFrameAt = millis();
    camera_fb_t* fb = esp_camera_fb_get();
    if (!fb) { Serial.println("[stream] frame capture failed"); res = ESP_FAIL; break; }
    size_t hlen = snprintf(part, sizeof(part), STREAM_PART, (unsigned)fb->len);
    res = httpd_resp_send_chunk(req, STREAM_BOUNDARY, strlen(STREAM_BOUNDARY));
    if (res == ESP_OK) res = httpd_resp_send_chunk(req, part, hlen);
    if (res == ESP_OK) res = httpd_resp_send_chunk(req, (const char*)fb->buf, fb->len);
    esp_camera_fb_return(fb);
    if (res == ESP_OK) {
      framesSent++; windowFrames++;
      if (windowFrames % 4 == 0) digitalWrite(RED_LED_GPIO, !digitalRead(RED_LED_GPIO));
      uint32_t el = millis() - windowStart;
      if (el >= 5000) {
        currentFps = windowFrames * 1000.0f / el;
        Serial.printf("[stream] %.1f fps, last frame %u bytes, RSSI %d\n", currentFps, (unsigned)fb->len, WiFi.RSSI());
        windowStart = millis(); windowFrames = 0;
      }
    }
  }
  streamClients--;
  digitalWrite(RED_LED_GPIO, HIGH);
  if (streamClients == 0) { currentFps = 0; WiFi.setSleep(true); if (flashPct) flashSet(0); }
  cameraRelease();
  Serial.printf("[stream] client disconnected (%lu active)\n", (unsigned long)streamClients);
  return res;
}

httpd_uri_t uri(const char* path, esp_err_t (*handler)(httpd_req_t*)) {
  httpd_uri_t u;
  memset(&u, 0, sizeof(u));
  u.uri = path; u.method = HTTP_GET; u.handler = handler; u.user_ctx = nullptr;
  return u;
}

void startServers() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = 80;
  config.ctrl_port = 32768;
  httpd_uri_t index   = uri("/",        indexHandler);
  httpd_uri_t capture = uri("/capture", captureHandler);
  httpd_uri_t status  = uri("/status",  statusHandler);
  httpd_uri_t control = uri("/control", controlHandler);
  if (httpd_start(&webServer, &config) == ESP_OK) {
    httpd_register_uri_handler(webServer, &index);
    httpd_register_uri_handler(webServer, &capture);
    httpd_register_uri_handler(webServer, &status);
    httpd_register_uri_handler(webServer, &control);
  }
  config.server_port = 81;
  config.ctrl_port = 32769;
  httpd_uri_t stream = uri("/stream", streamHandler);
  if (httpd_start(&streamServer, &config) == ESP_OK) {
    httpd_register_uri_handler(streamServer, &stream);
  }
}

void camSetupBlink(bool on) { digitalWrite(RED_LED_GPIO, on ? LOW : HIGH); }

void connectWiFi() {
  arrownet::setBuiltin(WIFI_SSID, WIFI_PASSWORD);
  arrownet::begin("ARROW camera", "ARROW-Cam-Setup", HOSTNAME, camSetupBlink);
  digitalWrite(RED_LED_GPIO, HIGH);
  WiFi.setSleep(true);
  WiFi.setAutoReconnect(true);
  WiFi.setTxPower(WIFI_POWER_15dBm);
}

void startOTA() {
  ArduinoOTA.setHostname(HOSTNAME);
  ArduinoOTA.setPassword(OTA_PASSWORD);
  ArduinoOTA.onStart([]() {
    Serial.println("[OTA] update starting — stream will stop");
    WiFi.setSleep(false);
  });
  ArduinoOTA.onEnd([]() { Serial.println("\n[OTA] done, rebooting"); });
  ArduinoOTA.onError([](ota_error_t e) { Serial.printf("[OTA] error %u\n", e); });
  ArduinoOTA.begin();
}

WiFiClientSecure fbClient;
uint32_t publishOk = 0, publishFail = 0;
// Tells the dashboard where the video stream is
void publishToFirebase() {
  if (WiFi.status() != WL_CONNECTED) return;
  String ip = WiFi.localIP().toString();
  char body[520];
  snprintf(body, sizeof(body),
    "{\"fw\":\"cam-v1.7\",\"ssid\":\"%s\",\"ip\":\"%s\",\"stream\":\"http://%s:81/stream\",\"capture\":\"http://%s/capture\","
    "\"status\":\"http://%s/status\",\"sensor\":\"%s\",\"rssi\":%d,\"uptimeMs\":%lu,"
    "\"cameraOn\":%s,\"streamClients\":%lu,\"fps\":%.1f}",
    arrownet::ssid().c_str(), ip.c_str(), ip.c_str(), ip.c_str(), ip.c_str(), sensorName, WiFi.RSSI(), millis(),
    camOn ? "true" : "false", (unsigned long)streamClients, currentFps);
  fbClient.setInsecure();
  HTTPClient http;
  http.setTimeout(4000);
  if (!http.begin(fbClient, FIREBASE_URL)) { publishFail++; return; }
  http.addHeader("Content-Type", "application/json");
  int code = http.PUT((uint8_t*)body, strlen(body));
  http.end();
  if (code >= 200 && code < 300) {
    if (publishOk++ == 0) Serial.println("[firebase] camera address published to rover/camera");
  } else {
    publishFail++;
    Serial.printf("[firebase] publish failed: HTTP %d %s\n", code,
                  code == 401 ? "(add rover/camera to the Firebase rules)" : "");
  }
}

void printBanner() {
  Serial.println("\n========================================");
  Serial.println(" ARROW CAM v1.7 — READY (sensor sleeps when idle)");
  Serial.printf(" Wi-Fi     : \"%s\"  (reset twice in 4 s or Serial key W = change Wi-Fi)\n", arrownet::ssid().c_str());
  Serial.printf(" Test page : http://%s/\n", WiFi.localIP().toString().c_str());
  Serial.printf(" Stream    : http://%s:81/stream\n", WiFi.localIP().toString().c_str());
  Serial.printf(" Snapshot  : http://%s/capture\n", WiFi.localIP().toString().c_str());
  Serial.printf(" Also      : http://%s.local/  (if your device supports mDNS)\n", HOSTNAME);
  Serial.printf(" RSSI %d dBm, free heap %u, free PSRAM %u\n", WiFi.RSSI(), ESP.getFreeHeap(), ESP.getFreePsram());
  Serial.println("========================================");
}

// ---------- setup ----------
void setup() {
  Serial.begin(115200);
  setCpuFrequencyMhz(160);
  delay(300);
  pinMode(FLASH_LED_GPIO, OUTPUT); digitalWrite(FLASH_LED_GPIO, LOW);
  flashSetup(); flashSet(0);
  pinMode(RED_LED_GPIO, OUTPUT);   digitalWrite(RED_LED_GPIO, HIGH);
  Serial.println("\nARROW CAM v1.7 booting…");
  setCpuFrequencyMhz(160);
  camMutex = xSemaphoreCreateMutex();

  bool ok = cameraAcquire();
  for (int i = 0; i < 3 && !ok; i++) { delay(1000); ok = cameraAcquire(); }
  if (!ok) { Serial.println("Camera failed — rebooting in 5 s…"); delay(5000); ESP.restart(); }
  cameraRelease();
  connectWiFi();
  MDNS.begin(HOSTNAME);
  MDNS.addService("http", "tcp", 80);
  startServers();
  startOTA();
  printBanner();
}

// ---------- main loop ----------
void loop() {
  arrownet::tick();
  if (Serial.available() && Serial.read() == 'W') arrownet::openSetupAndRestart();
  ArduinoOTA.handle();
  cameraSleepIfIdle();
  static unsigned long lastPublish = 0;
  static bool firstPublish = true;
  if (firstPublish || millis() - lastPublish > PUBLISH_EVERY_MS) {
    firstPublish = false;
    lastPublish = millis();
    publishToFirebase();
  }
  static unsigned long lastCheck = 0;
  if (millis() - lastCheck > 5000) {
    lastCheck = millis();
    static unsigned long downSince = 0;
    if (WiFi.status() != WL_CONNECTED) {
      if (!downSince) { downSince = millis(); Serial.println("Wi-Fi lost — reconnecting"); }
      if (millis() - downSince > 30000) {
        downSince = millis();
        arrownet::rejoin();
      }
    } else downSince = 0;
  }
  delay(10);
}
