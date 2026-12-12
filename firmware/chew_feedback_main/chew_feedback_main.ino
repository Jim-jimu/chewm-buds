#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <driver/i2s.h>
#include <Adafruit_BNO08x.h>
#include <Adafruit_DRV2605.h>
#include <math.h>

// Wiring confirmed for the current prototype.
#define PIN_I2C_SDA 21
#define PIN_I2C_SCL 22
#define PIN_I2S_LRCK 25
#define PIN_I2S_BCLK 26
#define PIN_I2S_DOUT 27

#define BNO085_ADDR_A 0x4A
#define BNO085_ADDR_B 0x4B
#define DRV2605L_ADDR 0x5A

// See config.example.h for the three local settings.
#include "config.h"
const uint16_t STREAM_PORT = 8000;

const char *BGM_FILES[] = {
  "/pcm/1",
  "/pcm/2",
  "/pcm/3",
  "/pcm/4",
  "/pcm/5",
  "/pcm/6",
  "/pcm/silence",
  "/pcm/tone?hz=1000&gain=0.20",
  "/pcm/6?profile=soft",
  "/pcm/6?profile=narrow",
  "/pcm/6?profile=thin"
};
const char *BGM_NAMES[] = {
  "M1 wideband pink noise",
  "M2 ceshi 2",
  "M3 ceshi 4",
  "M4 ceshi 5",
  "M5 ceshi 6",
  "Pop music test",
  "Network PCM silence test",
  "Network PCM tone test",
  "Pop soft filter",
  "Pop narrow bone-conduction filter",
  "Pop thin anti-rattle filter"
};
const uint8_t BGM_COUNT = sizeof(BGM_FILES) / sizeof(BGM_FILES[0]);

// PC server decodes MP3 to raw PCM: signed 16-bit little-endian, stereo, 22050 Hz.
// 22050 Hz keeps voice/music recognizable while halving WiFi/I2S streaming load.
const uint32_t PCM_SAMPLE_RATE = 22050;
const uint16_t PCM_BUFFER_BYTES = 4096;
const uint32_t AUDIO_RECONNECT_MS = 3000;
const uint32_t AUDIO_STATS_INTERVAL_MS = 10000;
const uint32_t WIFI_RECONNECT_MS = 5000;
const uint16_t LOCAL_TEST_TONE_HZ = 1000;
const uint16_t LOCAL_TEST_MS = 3000;
const uint16_t STIM_FREQ_MIN_HZ = 700;
const uint16_t STIM_FREQ_MAX_HZ = 1800;
const uint32_t STIM_SWEEP_PERIOD_MS = 9000;
const uint16_t STIM_CHUNK_FRAMES = 128;
const int16_t STIM_BASE_AMPLITUDE = 12000;

enum I2sAudioMode : uint8_t {
  AUDIO_MODE_I2S_16 = 0,
  AUDIO_MODE_MSB_16,
  AUDIO_MODE_I2S_32,
  AUDIO_MODE_MSB_32,
  AUDIO_MODE_COUNT
};

enum AudioPlaybackMode : uint8_t {
  PLAYBACK_LOCAL_STIMULUS = 0,
  PLAYBACK_NETWORK_STREAM,
  PLAYBACK_PAUSED
};

// Chew detection tuning. This looks for repeated jaw-like peaks, not one big move.
// It uses zero-centered linear acceleration plus sample-to-sample change (jerk).
const float CHEW_MAG_THRESHOLD = 0.24f;
const float CHEW_JERK_THRESHOLD = 0.08f;
const float CHEW_MAG_RISE_DELTA = 0.05f;
const float MOTION_REJECT_MAG = 1.35f;
const float MOTION_REJECT_JERK = 1.10f;
const uint8_t CHEW_REQUIRED_PEAKS = 2;
const uint32_t CHEW_WINDOW_MS = 1200;
const uint32_t CHEW_PEAK_MIN_GAP_MS = 320;
const uint32_t CHEW_PEAK_MAX_GAP_MS = 900;
const uint32_t CHEW_COOLDOWN_MS = 1800;
const uint32_t MOTION_REJECT_MS = 1200;
const uint32_t SENSOR_INTERVAL_US = 10000;  // 100 Hz
const uint32_t SENSOR_LOG_INTERVAL_MS = 250;
const uint32_t SENSOR_NO_EVENT_WARN_MS = 1000;
const uint32_t SENSOR_RECOVER_MS = 5000;
const uint32_t EXPERIMENT_IMU_LOG_INTERVAL_MS = 1000;

// Haptic tuning.
enum LraMode : uint8_t {
  LRA_MODE_OFF = 0,
  LRA_MODE_V1,
  LRA_MODE_V2,
  LRA_MODE_V3
};

const uint8_t LRA_V1_WAVEFORM = 84;  // gentle short alert
const uint8_t LRA_V2_WAVEFORM = 47;  // crisp short alert, used twice
const uint8_t LRA_V3_WAVEFORM = 48;  // stronger short alert
const uint32_t RHYTHMIC_HAPTIC_INTERVAL_MS = 500;
uint8_t currentLraMode = LRA_MODE_V1;

WiFiClient audioClient;
Adafruit_BNO08x bno;
Adafruit_DRV2605 drv;
sh2_SensorValue_t sensorValue;

uint8_t currentTrack = 4;
AudioPlaybackMode playbackMode = PLAYBACK_LOCAL_STIMULUS;
bool audioPaused = false;
bool audioOnlyMode = true;
bool audioConnected = false;
bool audioStatsEnabled = false;
AudioPlaybackMode lastPlaybackBeforePause = PLAYBACK_LOCAL_STIMULUS;
uint32_t lastAudioConnectAttemptMs = 0;
uint32_t lastWiFiAttemptMs = 0;
uint32_t audioBytesWritten = 0;
uint32_t lastAudioStatsMs = 0;
uint8_t audioBuffer[PCM_BUFFER_BYTES];
uint8_t pcmCarry[4] = {0};
uint8_t pcmCarryLen = 0;
uint8_t pcmGainPercent = 10;
uint8_t i2sAudioMode = AUDIO_MODE_I2S_16;
bool i2sDriverInstalled = false;
float stimPhase = 0.0f;
uint32_t lastStimulusLogMs = 0;

uint32_t lastChewMs = 0;
uint32_t lastDebugMs = 0;
uint32_t lastSensorEventMs = 0;
uint32_t lastNoEventWarnMs = 0;
uint32_t lastSensorRecoverMs = 0;
bool experimentActive = false;
uint32_t experimentStartMs = 0;
uint32_t experimentChewCount = 0;
uint32_t lastExperimentImuLogMs = 0;
bool rhythmicHapticEnabled = false;
uint32_t lastRhythmicHapticMs = 0;
uint32_t linearAccelEventCount = 0;
uint32_t ignoredSensorEventCount = 0;
uint32_t noEventPollCount = 0;
uint8_t bnoAddress = 0;
float lastMag = 0.0f;
float lastX = 0.0f;
float lastY = 0.0f;
float lastZ = 0.0f;
bool havePreviousSample = false;
uint32_t lastChewPeakMs = 0;
uint32_t motionRejectUntilMs = 0;
uint8_t chewPeakCount = 0;
uint32_t chewPeakTimes[CHEW_REQUIRED_PEAKS] = {0};

struct AccelSample {
  float x;
  float y;
  float z;
  float mag;
  float jerk;
};

void stopAudioStream();
void connectCurrentTrack();
void startLocalStimulus();
void serviceAudio();
const char *lraModeName();
void logExperimentImuIfNeeded(const AccelSample &sample);
void logExperimentChew(const AccelSample &sample);

void haltWithMessage(const char *message) {
  Serial.println(message);
  while (true) {
    delay(10);
  }
}

String currentTrackUrl() {
  String url = "http://";
  url += STREAM_HOST;
  url += ":";
  url += STREAM_PORT;
  url += BGM_FILES[currentTrack];
  return url;
}

const char *i2sAudioModeName() {
  switch (i2sAudioMode) {
    case AUDIO_MODE_I2S_16:
      return "I2S standard, 16-bit slots";
    case AUDIO_MODE_MSB_16:
      return "MSB/left-justified, 16-bit slots";
    case AUDIO_MODE_I2S_32:
      return "I2S standard, 32-bit slots";
    case AUDIO_MODE_MSB_32:
      return "MSB/left-justified, 32-bit slots";
    default:
      return "unknown";
  }
}

const char *playbackModeName() {
  switch (playbackMode) {
    case PLAYBACK_LOCAL_STIMULUS:
      return "local stimulus";
    case PLAYBACK_NETWORK_STREAM:
      return "network stream";
    case PLAYBACK_PAUSED:
      return "paused";
    default:
      return "unknown";
  }
}

void printNetworkStatus() {
  Serial.println();
  Serial.println("=== WiFi status ===");
  Serial.printf("status=%d connected=%s SSID=%s RSSI=%d dBm\n",
                WiFi.status(),
                WiFi.status() == WL_CONNECTED ? "YES" : "no",
                WiFi.SSID().c_str(),
                WiFi.RSSI());
  Serial.printf("ESP32 localIP=%s gateway=%s subnet=%s DNS=%s\n",
                WiFi.localIP().toString().c_str(),
                WiFi.gatewayIP().toString().c_str(),
                WiFi.subnetMask().toString().c_str(),
                WiFi.dnsIP().toString().c_str());
  Serial.printf("Current track=%u/%u %s\n",
                currentTrack + 1,
                BGM_COUNT,
                BGM_NAMES[currentTrack]);
  Serial.printf("Playback mode=%s gain=%u%%\n",
                playbackModeName(),
                pcmGainPercent);
  Serial.println(currentTrackUrl());
  Serial.println("===================");
  Serial.println();
}

String jsonEscape(const String &value) {
  String out;
  out.reserve(value.length() + 8);
  for (size_t i = 0; i < value.length(); i++) {
    char ch = value.charAt(i);
    if (ch == '"' || ch == '\\') {
      out += '\\';
      out += ch;
    } else if (ch == '\n') {
      out += "\\n";
    } else if (ch == '\r') {
      out += "\\r";
    } else {
      out += ch;
    }
  }
  return out;
}

String currentAudioLabel() {
  if (playbackMode == PLAYBACK_LOCAL_STIMULUS) {
    return "local stimulus";
  }
  if (playbackMode == PLAYBACK_PAUSED) {
    return "paused";
  }
  if (currentTrack < BGM_COUNT) {
    return BGM_NAMES[currentTrack];
  }
  return "unknown";
}

bool postExperimentJson(const char *endpoint, const String &payload) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.printf("[EXP-WARN] WiFi not connected; cannot POST %s\n", endpoint);
    return false;
  }

  WiFiClient client;
  HTTPClient http;
  String url = "http://";
  url += STREAM_HOST;
  url += ":";
  url += STREAM_PORT;
  url += endpoint;

  serviceAudio();
  http.setTimeout(1200);
  if (!http.begin(client, url)) {
    Serial.printf("[EXP-ERROR] HTTP begin failed: %s\n", endpoint);
    return false;
  }
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(payload);
  String response = http.getString();
  http.end();
  serviceAudio();

  if (code < 200 || code >= 300) {
    Serial.printf("[EXP-ERROR] POST %s failed: code=%d response=%s\n",
                  endpoint,
                  code,
                  response.c_str());
    return false;
  }
  return true;
}

String experimentBasePayload() {
  uint32_t now = millis();
  String payload = "{";
  payload += "\"clientMs\":";
  payload += now;
  payload += ",\"elapsedMs\":";
  payload += experimentActive ? (now - experimentStartMs) : 0;
  payload += ",\"hapticMode\":\"";
  payload += jsonEscape(lraModeName());
  payload += "\",\"audioMode\":\"";
  payload += jsonEscape(playbackModeName());
  payload += "\",\"audioTrack\":\"";
  payload += jsonEscape(currentAudioLabel());
  payload += "\"";
  return payload;
}

String experimentSamplePayload(const AccelSample &sample) {
  String payload = experimentBasePayload();
  payload += ",\"x\":";
  payload += String(sample.x, 4);
  payload += ",\"y\":";
  payload += String(sample.y, 4);
  payload += ",\"z\":";
  payload += String(sample.z, 4);
  payload += ",\"mag\":";
  payload += String(sample.mag, 4);
  payload += ",\"jerk\":";
  payload += String(sample.jerk, 4);
  payload += ",\"linearEventCount\":";
  payload += linearAccelEventCount;
  payload += ",\"noEventPolls\":";
  payload += noEventPollCount;
  payload += ",\"ignoredEvents\":";
  payload += ignoredSensorEventCount;
  payload += "}";
  return payload;
}

void startExperimentLog() {
  experimentStartMs = millis();
  experimentChewCount = 0;
  lastExperimentImuLogMs = 0;

  String payload = experimentBasePayload();
  payload += ",\"command\":\"start\"";
  payload += ",\"streamHost\":\"";
  payload += jsonEscape(STREAM_HOST);
  payload += "\",\"pcmGainPercent\":";
  payload += pcmGainPercent;
  payload += ",\"audioOnlyMode\":";
  payload += audioOnlyMode ? "true" : "false";
  payload += "}";

  bool ok = postExperimentJson("/experiment/start", payload);
  experimentActive = ok;
  if (ok) {
    Serial.println("[EXP] Experiment logging STARTED. Send x again to stop.");
  } else {
    Serial.println("[EXP-ERROR] Experiment logging did not start.");
  }
}

void stopExperimentLog() {
  if (!experimentActive) {
    Serial.println("[EXP] No active experiment logging session.");
    return;
  }

  String payload = experimentBasePayload();
  payload += ",\"command\":\"stop\",\"chewCount\":";
  payload += experimentChewCount;
  payload += "}";

  bool ok = postExperimentJson("/experiment/stop", payload);
  Serial.printf("[EXP] Experiment logging STOPPED. chewCount=%lu upload=%s\n",
                (unsigned long)experimentChewCount,
                ok ? "OK" : "FAILED");
  experimentActive = false;
}

void toggleExperimentLog() {
  if (experimentActive) {
    stopExperimentLog();
  } else {
    startExperimentLog();
  }
}

void logExperimentImuIfNeeded(const AccelSample &sample) {
  if (!experimentActive) {
    return;
  }
  uint32_t now = millis();
  if (now - lastExperimentImuLogMs < EXPERIMENT_IMU_LOG_INTERVAL_MS) {
    return;
  }
  lastExperimentImuLogMs = now;
  postExperimentJson("/experiment/imu", experimentSamplePayload(sample));
}

void logExperimentChew(const AccelSample &sample) {
  if (!experimentActive) {
    return;
  }
  experimentChewCount++;
  postExperimentJson("/experiment/chew", experimentSamplePayload(sample));
}

void testCurrentUrlFromESP32() {
  Serial.println();
  Serial.println("=== ESP32 PCM stream test ===");
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[HTTP-TEST] WiFi is not connected; cannot test URL.");
    printNetworkStatus();
    return;
  }

  String url = currentTrackUrl();
  Serial.println("[HTTP-TEST] GET current PCM stream from ESP32:");
  Serial.println(url);

  const char *headerKeys[] = {"Content-Type", "X-Audio-Format"};
  HTTPClient http;
  http.setTimeout(6000);
  http.setReuse(false);
  http.collectHeaders(headerKeys, 2);

  if (!http.begin(url)) {
    Serial.println("[HTTP-TEST] http.begin() failed. URL format or memory may be wrong.");
    Serial.println("============================");
    Serial.println();
    return;
  }

  int code = http.GET();
  Serial.printf("[HTTP-TEST] status=%d\n", code);
  Serial.printf("[HTTP-TEST] contentType=%s audioFormat=%s\n",
                http.header("Content-Type").c_str(),
                http.header("X-Audio-Format").c_str());

  if (code <= 0) {
    Serial.printf("[HTTP-TEST] GET failed: %s\n", http.errorToString(code).c_str());
    Serial.println("[HTTP-TEST] If a browser on the PC can open this URL but ESP32 cannot, check phone-hotspot client isolation or Windows firewall.");
    http.end();
    Serial.println("============================");
    Serial.println();
    return;
  }

  if (code != HTTP_CODE_OK) {
    Serial.println("[HTTP-TEST] HTTP server answered, but not with a playable 200 response.");
    http.end();
    Serial.println("============================");
    Serial.println();
    return;
  }

  WiFiClient *stream = http.getStreamPtr();
  uint8_t firstBytes[16] = {0};
  int n = stream->readBytes(firstBytes, sizeof(firstBytes));
  Serial.print("[HTTP-TEST] firstBytes=");
  for (int i = 0; i < n; i++) {
    Serial.printf("%02X ", firstBytes[i]);
  }
  Serial.println();
  Serial.println("[HTTP-TEST] Raw PCM bytes received. Playback uses I2S directly, no MP3 decoding on ESP32.");

  http.end();
  Serial.println("============================");
  Serial.println();
}

void connectCurrentTrack() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[AUDIO-WARN] WiFi is not connected; cannot start stream.");
    return;
  }
  if (audioPaused) {
    Serial.println("[AUDIO] Playback is paused; not reconnecting.");
    return;
  }

  String url = currentTrackUrl();
  Serial.printf("[AUDIO] WiFi localIP=%s gateway=%s RSSI=%d dBm\n",
                WiFi.localIP().toString().c_str(),
                WiFi.gatewayIP().toString().c_str(),
                WiFi.RSSI());
  Serial.printf("[AUDIO] Connecting PCM track %u/%u: %s\n",
                currentTrack + 1,
                BGM_COUNT,
                BGM_NAMES[currentTrack]);
  Serial.println(url);
  lastAudioConnectAttemptMs = millis();

  audioClient.stop();
  audioConnected = false;
  audioBytesWritten = 0;
  pcmCarryLen = 0;

  if (!audioClient.connect(STREAM_HOST, STREAM_PORT)) {
    Serial.println("[AUDIO-ERROR] TCP connect failed.");
    return;
  }

  audioClient.printf("GET %s HTTP/1.1\r\n", BGM_FILES[currentTrack]);
  audioClient.printf("Host: %s:%u\r\n", STREAM_HOST, STREAM_PORT);
  audioClient.print("Accept: application/octet-stream\r\n");
  audioClient.print("Connection: keep-alive\r\n\r\n");

  String statusLine = audioClient.readStringUntil('\n');
  statusLine.trim();
  Serial.printf("[AUDIO] HTTP status: %s\n", statusLine.c_str());

  bool formatSeen = false;
  uint32_t headerStart = millis();
  while (audioClient.connected() && millis() - headerStart < 5000) {
    String line = audioClient.readStringUntil('\n');
    line.trim();
    if (line.length() == 0) {
      break;
    }
    if (line.startsWith("Content-Type:") || line.startsWith("X-Audio-Format:")) {
      Serial.printf("[AUDIO] %s\n", line.c_str());
    }
    if (line.indexOf("s16le") >= 0) {
      formatSeen = true;
    }
  }

  audioConnected = statusLine.indexOf("200") >= 0;
  Serial.printf("[AUDIO] PCM stream %s%s, ESP32 I2S=%luHz\n",
                audioConnected ? "connected" : "failed",
                formatSeen ? ", format=s16le stereo" : "",
                (unsigned long)PCM_SAMPLE_RATE);
}

int16_t scaledPcmSample(const uint8_t *bytes) {
  int16_t sample = (int16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8));
  int32_t scaled = ((int32_t)sample * pcmGainPercent) / 100;
  if (scaled > 32767) scaled = 32767;
  if (scaled < -32768) scaled = -32768;
  return (int16_t)scaled;
}

void applyPcmGain(uint8_t *buffer, size_t length);

void writeI2sBytes(const void *data, size_t length) {
  size_t bytesWritten = 0;
  esp_err_t err = i2s_write(I2S_NUM_0, data, length, &bytesWritten, portMAX_DELAY);
  if (err == ESP_OK) {
    audioBytesWritten += bytesWritten;
  } else {
    Serial.printf("[AUDIO-ERROR] i2s_write failed: %d\n", (int)err);
  }
}

void writePcmFramesAsI2s16(uint8_t *buffer, size_t length) {
  applyPcmGain(buffer, length);
  writeI2sBytes(buffer, length);
}

void writePcmFramesAsI2s32(const uint8_t *buffer, size_t length) {
  const size_t maxSamples = 128;
  int32_t out[maxSamples];
  size_t pos = 0;

  while (pos + 1 < length) {
    size_t sampleCount = min(maxSamples, (length - pos) / 2);
    for (size_t i = 0; i < sampleCount; i++) {
      int16_t sample = scaledPcmSample(buffer + pos + i * 2);
      out[i] = ((int32_t)sample) << 16;
    }
    writeI2sBytes(out, sampleCount * sizeof(int32_t));
    pos += sampleCount * 2;
  }
}

void applyPcmGain(uint8_t *buffer, size_t length) {
  for (size_t i = 0; i + 1 < length; i += 2) {
    int16_t sample = (int16_t)((uint16_t)buffer[i] | ((uint16_t)buffer[i + 1] << 8));
    int32_t scaled = ((int32_t)sample * pcmGainPercent) / 100;
    if (scaled > 32767) scaled = 32767;
    if (scaled < -32768) scaled = -32768;
    uint16_t out = (uint16_t)((int16_t)scaled);
    buffer[i] = out & 0xFF;
    buffer[i + 1] = (out >> 8) & 0xFF;
  }
}

void writePcmAligned(const uint8_t *data, size_t length) {
  size_t pos = 0;

  if (pcmCarryLen > 0) {
    while (pcmCarryLen < 4 && pos < length) {
      pcmCarry[pcmCarryLen++] = data[pos++];
    }
    if (pcmCarryLen == 4) {
      if (i2sAudioMode == AUDIO_MODE_I2S_32 || i2sAudioMode == AUDIO_MODE_MSB_32) {
        writePcmFramesAsI2s32(pcmCarry, 4);
      } else {
        writePcmFramesAsI2s16(pcmCarry, 4);
      }
      pcmCarryLen = 0;
    }
  }

  size_t remaining = length - pos;
  size_t aligned = remaining - (remaining % 4);
  if (aligned > 0) {
    if (i2sAudioMode == AUDIO_MODE_I2S_32 || i2sAudioMode == AUDIO_MODE_MSB_32) {
      writePcmFramesAsI2s32(data + pos, aligned);
    } else {
      writePcmFramesAsI2s16((uint8_t *)(data + pos), aligned);
    }
    pos += aligned;
  }

  while (pos < length && pcmCarryLen < sizeof(pcmCarry)) {
    pcmCarry[pcmCarryLen++] = data[pos++];
  }
}

float currentStimulusFrequency() {
  uint32_t pos = millis() % STIM_SWEEP_PERIOD_MS;
  float sweep = (float)pos / (float)STIM_SWEEP_PERIOD_MS;
  float triangle = sweep < 0.5f ? sweep * 2.0f : (1.0f - sweep) * 2.0f;
  return STIM_FREQ_MIN_HZ + (STIM_FREQ_MAX_HZ - STIM_FREQ_MIN_HZ) * triangle;
}

void writeLocalStimulusChunk() {
  int16_t chunk16[STIM_CHUNK_FRAMES * 2];
  int32_t chunk32[STIM_CHUNK_FRAMES * 2];
  bool use32BitSlots = (i2sAudioMode == AUDIO_MODE_I2S_32 || i2sAudioMode == AUDIO_MODE_MSB_32);
  float freq = currentStimulusFrequency();
  float phaseStep = 2.0f * PI * freq / PCM_SAMPLE_RATE;

  for (size_t i = 0; i < STIM_CHUNK_FRAMES; i++) {
    int16_t sample = (int16_t)(sinf(stimPhase) * STIM_BASE_AMPLITUDE);
    sample = (int16_t)(((int32_t)sample * pcmGainPercent) / 100);

    if (use32BitSlots) {
      int32_t sample32 = ((int32_t)sample) << 16;
      chunk32[i * 2] = sample32;
      chunk32[i * 2 + 1] = sample32;
    } else {
      chunk16[i * 2] = sample;
      chunk16[i * 2 + 1] = sample;
    }

    stimPhase += phaseStep;
    if (stimPhase >= 2.0f * PI) {
      stimPhase -= 2.0f * PI;
    }
  }

  size_t bytesWritten = 0;
  if (use32BitSlots) {
    i2s_write(I2S_NUM_0, chunk32, sizeof(chunk32), &bytesWritten, portMAX_DELAY);
  } else {
    i2s_write(I2S_NUM_0, chunk16, sizeof(chunk16), &bytesWritten, portMAX_DELAY);
  }
}

void serviceLocalStimulus() {
  writeLocalStimulusChunk();

  uint32_t now = millis();
  if (audioStatsEnabled && now - lastStimulusLogMs >= AUDIO_STATS_INTERVAL_MS) {
    Serial.printf("[AUDIO] Local stimulus active: freq=%.0fHz gain=%u%% mode=%s\n",
                  currentStimulusFrequency(),
                  pcmGainPercent,
                  i2sAudioModeName());
    lastStimulusLogMs = now;
  }
}

void startLocalStimulus() {
  stopAudioStream();
  audioPaused = false;
  playbackMode = PLAYBACK_LOCAL_STIMULUS;
  stimPhase = 0.0f;
  i2s_zero_dma_buffer(I2S_NUM_0);
  Serial.printf("[AUDIO] Local stimulus ON: sweep %u-%uHz, gain=%u%%\n",
                STIM_FREQ_MIN_HZ,
                STIM_FREQ_MAX_HZ,
                pcmGainPercent);
}

void serviceAudio() {
  if (playbackMode == PLAYBACK_LOCAL_STIMULUS) {
    serviceLocalStimulus();
    return;
  }

  if (audioPaused) {
    return;
  }

  uint32_t now = millis();
  if (WiFi.status() != WL_CONNECTED) {
    if (now - lastWiFiAttemptMs >= WIFI_RECONNECT_MS) {
      Serial.println("[WIFI-WARN] WiFi disconnected; reconnecting...");
      lastWiFiAttemptMs = now;
      WiFi.reconnect();
    }
    return;
  }

  if (!audioConnected || !audioClient.connected()) {
    audioConnected = false;
    if (now - lastAudioConnectAttemptMs >= AUDIO_RECONNECT_MS) {
      Serial.println("[AUDIO] PCM stream is idle; reconnecting current track.");
      connectCurrentTrack();
    }
    return;
  }

  int availableBytes = audioClient.available();
  if (availableBytes <= 0) {
    return;
  }

  int toRead = min(availableBytes, (int)sizeof(audioBuffer));
  int bytesRead = audioClient.read(audioBuffer, toRead);
  if (bytesRead <= 0) {
    return;
  }

  writePcmAligned(audioBuffer, bytesRead);

  if (audioStatsEnabled && now - lastAudioStatsMs >= AUDIO_STATS_INTERVAL_MS) {
    Serial.printf("[AUDIO] PCM written=%lu bytes, tcpAvailable=%d\n",
                  (unsigned long)audioBytesWritten,
                  audioClient.available());
    lastAudioStatsMs = now;
  }
}

void stopAudioStream() {
  audioClient.stop();
  audioConnected = false;
  pcmCarryLen = 0;
}

void reconnectAudioStream() {
  stopAudioStream();
  if (!audioPaused) {
    connectCurrentTrack();
  }
}

void playLocalTone(uint16_t toneHz, uint16_t durationMs) {
  Serial.printf("[TEST] Local I2S tone: %uHz for %ums, gain=%u%%, mode=%s. Network stream paused.\n",
                toneHz,
                durationMs,
                pcmGainPercent,
                i2sAudioModeName());
  playbackMode = PLAYBACK_PAUSED;
  audioPaused = true;
  stopAudioStream();

  const size_t framesPerChunk = 128;
  int16_t chunk16[framesPerChunk * 2];
  int32_t chunk32[framesPerChunk * 2];
  uint32_t totalFrames = ((uint32_t)PCM_SAMPLE_RATE * durationMs) / 1000;
  float phase = 0.0f;
  float phaseStep = 2.0f * PI * toneHz / PCM_SAMPLE_RATE;
  uint32_t framesDone = 0;
  bool use32BitSlots = (i2sAudioMode == AUDIO_MODE_I2S_32 || i2sAudioMode == AUDIO_MODE_MSB_32);

  while (framesDone < totalFrames) {
    size_t frames = min((uint32_t)framesPerChunk, totalFrames - framesDone);
    for (size_t i = 0; i < frames; i++) {
      int16_t sample = (int16_t)(sinf(phase) * 9000.0f);
      sample = (int16_t)(((int32_t)sample * pcmGainPercent) / 100);
      if (use32BitSlots) {
        int32_t sample32 = ((int32_t)sample) << 16;
        chunk32[i * 2] = sample32;
        chunk32[i * 2 + 1] = sample32;
      } else {
        chunk16[i * 2] = sample;
        chunk16[i * 2 + 1] = sample;
      }
      phase += phaseStep;
      if (phase >= 2.0f * PI) {
        phase -= 2.0f * PI;
      }
    }
    size_t bytesWritten = 0;
    if (use32BitSlots) {
      i2s_write(I2S_NUM_0, chunk32, frames * 2 * sizeof(int32_t), &bytesWritten, portMAX_DELAY);
    } else {
      i2s_write(I2S_NUM_0, chunk16, frames * 2 * sizeof(int16_t), &bytesWritten, portMAX_DELAY);
    }
    framesDone += frames;
  }

  i2s_zero_dma_buffer(I2S_NUM_0);
  Serial.println("[TEST] Local tone finished. Send r or 1-5 to resume BGM.");
}

void playLocalSilence(uint16_t durationMs) {
  Serial.printf("[TEST] Local I2S silence for %ums. Network stream paused.\n", durationMs);
  playbackMode = PLAYBACK_PAUSED;
  audioPaused = true;
  stopAudioStream();

  uint8_t zeros[512];
  memset(zeros, 0, sizeof(zeros));
  uint32_t endAt = millis() + durationMs;
  while (millis() < endAt) {
    size_t bytesWritten = 0;
    i2s_write(I2S_NUM_0, zeros, sizeof(zeros), &bytesWritten, portMAX_DELAY);
  }
  i2s_zero_dma_buffer(I2S_NUM_0);
  Serial.println("[TEST] Silence finished. Send r or 1-5 to resume BGM.");
}

void scanI2C() {
  Serial.println();
  Serial.println("=== I2C scan ===");
  int found = 0;
  bool foundBNO = false;
  bool foundDRV = false;

  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      Serial.printf("Found 0x%02X", addr);
      if (addr == BNO085_ADDR_A || addr == BNO085_ADDR_B) {
        Serial.print(" <- BNO085");
        foundBNO = true;
        bnoAddress = addr;
      }
      if (addr == DRV2605L_ADDR) {
        Serial.print(" <- DRV2605L");
        foundDRV = true;
      }
      Serial.println();
      found++;
    }
  }

  Serial.printf("I2C total: %d device(s)\n", found);
  Serial.printf("I2C expected: BNO085=%s, DRV2605L=%s\n",
                foundBNO ? "FOUND" : "MISSING",
                foundDRV ? "FOUND" : "MISSING");
  if (!foundBNO) {
    Serial.println("[WARN] BNO085 was not found in scan; init may fail or sensor data may not arrive.");
  }
  if (!foundDRV) {
    Serial.println("[WARN] DRV2605L was not found in scan; LRA feedback may fail.");
  }
  Serial.println("================");
  Serial.println();
}

void initI2C() {
  pinMode(PIN_I2C_SDA, INPUT_PULLUP);
  pinMode(PIN_I2C_SCL, INPUT_PULLUP);
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(100000);
  Serial.println("[OK] I2C ready: SDA=21, SCL=22, 100kHz");
}

void initWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  Serial.printf("[WIFI] Connecting to SSID: %s\n", WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
    serviceAudio();
    Serial.print(".");
    delay(250);
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("[OK] WiFi connected. ESP32 IP: ");
    Serial.println(WiFi.localIP());
    printNetworkStatus();
  } else {
    Serial.println("[WIFI-WARN] WiFi not connected yet; audio will retry in loop.");
  }
}

void initAudio() {
  if (i2sDriverInstalled) {
    i2s_driver_uninstall(I2S_NUM_0);
    i2sDriverInstalled = false;
  }

  i2s_config_t config;
  memset(&config, 0, sizeof(config));
  config.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  config.sample_rate = PCM_SAMPLE_RATE;
  config.bits_per_sample = (i2sAudioMode == AUDIO_MODE_I2S_32 || i2sAudioMode == AUDIO_MODE_MSB_32)
                             ? I2S_BITS_PER_SAMPLE_32BIT
                             : I2S_BITS_PER_SAMPLE_16BIT;
  config.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  if (i2sAudioMode == AUDIO_MODE_MSB_16 || i2sAudioMode == AUDIO_MODE_MSB_32) {
#if defined(I2S_COMM_FORMAT_STAND_MSB)
    config.communication_format = I2S_COMM_FORMAT_STAND_MSB;
#else
    config.communication_format = I2S_COMM_FORMAT_I2S_LSB;
#endif
  } else {
#if defined(I2S_COMM_FORMAT_STAND_I2S)
    config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
#else
    config.communication_format = I2S_COMM_FORMAT_I2S;
#endif
  }
  config.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  config.dma_buf_count = 8;
  config.dma_buf_len = 128;
  config.use_apll = false;
  config.tx_desc_auto_clear = true;
  config.fixed_mclk = 0;

  i2s_pin_config_t pins;
  memset(&pins, 0, sizeof(pins));
  pins.bck_io_num = PIN_I2S_BCLK;
  pins.ws_io_num = PIN_I2S_LRCK;
  pins.data_out_num = PIN_I2S_DOUT;
  pins.data_in_num = I2S_PIN_NO_CHANGE;

  esp_err_t err = i2s_driver_install(I2S_NUM_0, &config, 0, nullptr);
  if (err != ESP_OK) {
    haltWithMessage("[ERROR] I2S driver install failed.");
  }
  i2sDriverInstalled = true;
  err = i2s_set_pin(I2S_NUM_0, &pins);
  if (err != ESP_OK) {
    haltWithMessage("[ERROR] I2S set pin failed.");
  }
  i2s_zero_dma_buffer(I2S_NUM_0);

  Serial.printf("[OK] Raw PCM I2S ready: BCK=26, LCK=25, DIN=27, %luHz, %s\n",
                (unsigned long)PCM_SAMPLE_RATE,
                i2sAudioModeName());
}

void cycleI2sAudioMode() {
  Serial.println("[CMD] Cycling I2S output mode. Network stream paused.");
  playbackMode = PLAYBACK_PAUSED;
  audioPaused = true;
  stopAudioStream();
  i2sAudioMode = (i2sAudioMode + 1) % AUDIO_MODE_COUNT;
  initAudio();
  audioBytesWritten = 0;
  Serial.printf("[CMD] I2S mode is now: %s\n", i2sAudioModeName());
  Serial.println("[CMD] Press t to test local tone in this mode; press f again to try next mode.");
}

void initBNO085() {
  Serial.println("[INIT] BNO085: begin_I2C, then enable SH2_LINEAR_ACCELERATION...");
  if (bnoAddress != 0) {
    Serial.printf("[INIT] BNO085: using scanned address 0x%02X\n", bnoAddress);
  }

  bool ok = false;
  if (bnoAddress != 0) {
    ok = bno.begin_I2C(bnoAddress, &Wire);
  }

  if (!ok && bnoAddress != BNO085_ADDR_A) {
    Serial.println("[INIT] BNO085: trying address 0x4A...");
    ok = bno.begin_I2C(BNO085_ADDR_A, &Wire);
    if (ok) bnoAddress = BNO085_ADDR_A;
  }

  if (!ok && bnoAddress != BNO085_ADDR_B) {
    Serial.println("[INIT] BNO085: trying address 0x4B...");
    ok = bno.begin_I2C(BNO085_ADDR_B, &Wire);
    if (ok) bnoAddress = BNO085_ADDR_B;
  }

  if (!ok) {
    haltWithMessage("[ERROR] BNO085 init failed even though scan may see it. Check PS0/PS1 mode pins, power stability, and try reset.");
  }

  if (!bno.enableReport(SH2_LINEAR_ACCELERATION, SENSOR_INTERVAL_US)) {
    haltWithMessage("[ERROR] Could not enable BNO085 linear acceleration report.");
  }

  Serial.printf("[OK] BNO085 ready: SH2_LINEAR_ACCELERATION interval=%luus (~100Hz)\n",
                (unsigned long)SENSOR_INTERVAL_US);
  Serial.printf("[OK] BNO085 active address: 0x%02X\n", bnoAddress);
}

void initDRV2605L() {
  Serial.println("[INIT] DRV2605L: begin, set LRA mode, library 6...");
  if (!drv.begin()) {
    haltWithMessage("[ERROR] DRV2605L init failed. Check SDA=21, SCL=22, address 0x5A, power and GND.");
  }

  drv.useLRA();
  drv.selectLibrary(6);
  drv.setMode(DRV2605_MODE_INTTRIG);

  Serial.println("[OK] DRV2605L ready: LRA mode, library 6");
}

const char *lraModeName() {
  switch (currentLraMode) {
    case LRA_MODE_OFF:
      return "V0 off";
    case LRA_MODE_V1:
      return "V1 gentle single";
    case LRA_MODE_V2:
      return "V2 short-short";
    case LRA_MODE_V3:
      return "V3 stronger single";
    default:
      return "unknown";
  }
}

void runLraWaveform(uint8_t waveform) {
  drv.setWaveform(0, waveform);
  drv.setWaveform(1, 0);
  drv.go();
}

void hapticGap(uint16_t ms) {
  uint32_t endAt = millis() + ms;
  while ((int32_t)(millis() - endAt) < 0) {
    serviceAudio();
    delay(2);
  }
}

void triggerLRA() {
  switch (currentLraMode) {
    case LRA_MODE_OFF:
      Serial.println("[HAPTIC] V0 selected: no vibration.");
      return;
    case LRA_MODE_V1:
      runLraWaveform(LRA_V1_WAVEFORM);
      return;
    case LRA_MODE_V2:
      runLraWaveform(LRA_V2_WAVEFORM);
      hapticGap(140);
      runLraWaveform(LRA_V2_WAVEFORM);
      return;
    case LRA_MODE_V3:
      runLraWaveform(LRA_V3_WAVEFORM);
      return;
    default:
      runLraWaveform(LRA_V1_WAVEFORM);
      return;
  }
}

void serviceRhythmicHaptic() {
  if (!rhythmicHapticEnabled || currentLraMode == LRA_MODE_OFF) {
    return;
  }

  uint32_t now = millis();
  if (now - lastRhythmicHapticMs < RHYTHMIC_HAPTIC_INTERVAL_MS) {
    return;
  }

  lastRhythmicHapticMs = now;
  Serial.printf("[HAPTIC] rhythmic pulse: %s interval=%lums\n",
                lraModeName(),
                (unsigned long)RHYTHMIC_HAPTIC_INTERVAL_MS);
  triggerLRA();
}

void toggleRhythmicHaptic() {
  rhythmicHapticEnabled = !rhythmicHapticEnabled;
  if (rhythmicHapticEnabled) {
    lastRhythmicHapticMs = millis() - RHYTHMIC_HAPTIC_INTERVAL_MS;
    Serial.printf("[CMD] Rhythmic LRA: ON, mode=%s, interval=%lums\n",
                  lraModeName(),
                  (unsigned long)RHYTHMIC_HAPTIC_INTERVAL_MS);
    if (currentLraMode == LRA_MODE_OFF) {
      Serial.println("[CMD] Current mode is V0, so it will stay silent until you set V1/V2/V3.");
    }
  } else {
    Serial.println("[CMD] Rhythmic LRA: off");
  }
}

void runFeedback() {
  Serial.printf("[ACTION] feedback: haptic=%s; BGM continues.\n", lraModeName());
  triggerLRA();
}

void printHelp() {
  Serial.println();
  Serial.println("=== Serial commands ===");
  Serial.println("n: formal local stimulus mode");
  Serial.println("1-5: switch experimental masking tracks M1-M5");
  Serial.println("m: pop music test mode");
  Serial.println("a/b/c: pop filtered tests, from soft to narrow");
  Serial.println("s: network PCM silence stream test");
  Serial.println("g: network PCM 1kHz tone stream test");
  Serial.println("p: pause/resume current audio mode");
  Serial.println("r: reconnect current network stream");
  Serial.println("u: HTTP test current network URL from ESP32");
  Serial.println("w: print WiFi/IP status");
  Serial.println("d: toggle periodic audio stats logging");
  Serial.println("x: start/stop experiment logging to PC folder");
  Serial.println("o: toggle audio-only diagnostic mode");
  Serial.println("t: local 1kHz I2S tone test");
  Serial.println("z: local I2S silence test");
  Serial.println("f: cycle I2S output mode, then press t to test");
  Serial.println("+/-: adjust PCM software gain");
  Serial.println("V0/V1/V2/V3: set chew-triggered LRA vibration mode");
  Serial.println("l: test current LRA mode");
  Serial.println("k: toggle rhythmic LRA pulses at chewing-like peak interval");
  Serial.println("h: show this help");
  Serial.printf("Current playback mode: %s\n", playbackModeName());
  Serial.printf("Current I2S mode: %s\n", i2sAudioModeName());
  Serial.printf("Current LRA mode: %s\n", lraModeName());
  Serial.printf("Rhythmic LRA: %s, interval=%lums\n",
                rhythmicHapticEnabled ? "ON" : "off",
                (unsigned long)RHYTHMIC_HAPTIC_INTERVAL_MS);
  Serial.printf("Experiment logging: %s\n", experimentActive ? "ON" : "off");
  Serial.println("=======================");
  Serial.println();
}

void switchTrack(uint8_t track) {
  if (track >= BGM_COUNT) {
    return;
  }
  currentTrack = track;
  playbackMode = PLAYBACK_NETWORK_STREAM;
  audioPaused = false;
  connectCurrentTrack();
}

void handleSerialCommands() {
  if (!Serial.available()) {
    return;
  }

  String command;
  command.reserve(8);
  command += (char)Serial.read();
  delay(5);
  while (Serial.available()) {
    char next = Serial.read();
    if (next == '\r' || next == '\n') {
      break;
    }
    command += next;
  }
  command.trim();

  if (command.length() == 0) {
    return;
  }

  char c = command.charAt(0);
  if ((c == 'v' || c == 'V') && command.length() >= 2) {
    char modeChar = command.charAt(1);
    if (modeChar >= '0' && modeChar <= '3') {
      currentLraMode = modeChar - '0';
      Serial.printf("[CMD] LRA mode set to %s\n", lraModeName());
      return;
    }
  }

  if (c >= '1' && c <= '5') {
    uint8_t track = c - '1';
    if (track < BGM_COUNT) {
      Serial.printf("[CMD] Switch to track %u\n", track + 1);
      switchTrack(track);
    }
  } else if (c == 'n' || c == 'N') {
    Serial.println("[CMD] Formal local stimulus mode");
    startLocalStimulus();
  } else if (c == 'm' || c == 'M') {
    Serial.println("[CMD] Pop music test mode");
    switchTrack(5);
  } else if (c == 's' || c == 'S') {
    Serial.println("[CMD] Network PCM silence stream test");
    switchTrack(6);
  } else if (c == 'g' || c == 'G') {
    Serial.println("[CMD] Network PCM 1kHz tone stream test");
    switchTrack(7);
  } else if (c == 'a' || c == 'A') {
    Serial.println("[CMD] Pop soft filter test");
    switchTrack(8);
  } else if (c == 'b' || c == 'B') {
    Serial.println("[CMD] Pop narrow bone-conduction filter test");
    switchTrack(9);
  } else if (c == 'c' || c == 'C') {
    Serial.println("[CMD] Pop thin anti-rattle filter test");
    switchTrack(10);
  } else if (c == 'p' || c == 'P') {
    if (playbackMode != PLAYBACK_PAUSED) {
      lastPlaybackBeforePause = playbackMode;
      playbackMode = PLAYBACK_PAUSED;
      audioPaused = true;
      stopAudioStream();
      i2s_zero_dma_buffer(I2S_NUM_0);
      Serial.println("[CMD] Audio paused");
    } else {
      Serial.println("[CMD] Audio resume");
      if (lastPlaybackBeforePause == PLAYBACK_NETWORK_STREAM) {
        playbackMode = PLAYBACK_NETWORK_STREAM;
        audioPaused = false;
        connectCurrentTrack();
      } else {
        startLocalStimulus();
      }
    }
  } else if (c == 'r' || c == 'R') {
    Serial.println("[CMD] Reconnect current network stream");
    playbackMode = PLAYBACK_NETWORK_STREAM;
    audioPaused = false;
    reconnectAudioStream();
  } else if (c == 'u' || c == 'U') {
    Serial.println("[CMD] HTTP test current BGM URL from ESP32");
    testCurrentUrlFromESP32();
  } else if (c == 'w' || c == 'W') {
    Serial.println("[CMD] WiFi status");
    printNetworkStatus();
  } else if (c == 'd' || c == 'D') {
    audioStatsEnabled = !audioStatsEnabled;
    Serial.printf("[CMD] Periodic audio stats logging: %s\n", audioStatsEnabled ? "ON" : "off");
  } else if (c == 'x' || c == 'X') {
    Serial.println("[CMD] Toggle experiment logging");
    toggleExperimentLog();
  } else if (c == 'o' || c == 'O') {
    audioOnlyMode = !audioOnlyMode;
    Serial.printf("[CMD] Audio-only diagnostic mode: %s\n", audioOnlyMode ? "ON" : "off");
    if (audioOnlyMode) {
      Serial.println("[CMD] IMU polling and chew detection are paused; BGM and serial commands continue.");
    }
  } else if (c == 't' || c == 'T') {
    playLocalTone(LOCAL_TEST_TONE_HZ, LOCAL_TEST_MS);
  } else if (c == 'z' || c == 'Z') {
    playLocalSilence(2000);
  } else if (c == 'f' || c == 'F') {
    cycleI2sAudioMode();
  } else if (c == '+') {
    if (pcmGainPercent < 100) {
      pcmGainPercent = min(100, pcmGainPercent + 5);
    }
    Serial.printf("[CMD] PCM gain=%u%%\n", pcmGainPercent);
  } else if (c == '-') {
    if (pcmGainPercent > 5) {
      pcmGainPercent -= 5;
    }
    Serial.printf("[CMD] PCM gain=%u%%\n", pcmGainPercent);
  } else if (c == 'l' || c == 'L') {
    Serial.printf("[CMD] LRA test: %s\n", lraModeName());
    triggerLRA();
  } else if (c == 'k' || c == 'K') {
    toggleRhythmicHaptic();
  } else if (c == 'h' || c == 'H') {
    printHelp();
  } else {
    Serial.println("[CMD] Unknown command. Send h for help.");
  }
}

bool readLinearAccel(AccelSample *sample) {
  if (!bno.getSensorEvent(&sensorValue)) {
    noEventPollCount++;
    return false;
  }

  if (sensorValue.sensorId != SH2_LINEAR_ACCELERATION) {
    ignoredSensorEventCount++;
    return false;
  }

  sample->x = sensorValue.un.linearAcceleration.x;
  sample->y = sensorValue.un.linearAcceleration.y;
  sample->z = sensorValue.un.linearAcceleration.z;
  sample->mag = sqrtf(sample->x * sample->x + sample->y * sample->y + sample->z * sample->z);
  if (havePreviousSample) {
    float dx = sample->x - lastX;
    float dy = sample->y - lastY;
    float dz = sample->z - lastZ;
    sample->jerk = sqrtf(dx * dx + dy * dy + dz * dz);
  } else {
    sample->jerk = 0.0f;
    havePreviousSample = true;
  }
  lastX = sample->x;
  lastY = sample->y;
  lastZ = sample->z;

  linearAccelEventCount++;
  lastSensorEventMs = millis();
  return true;
}

uint32_t cooldownRemainingMs(uint32_t now) {
  uint32_t elapsed = now - lastChewMs;
  if (elapsed >= CHEW_COOLDOWN_MS) {
    return 0;
  }
  return CHEW_COOLDOWN_MS - elapsed;
}

void clearChewPeaks() {
  chewPeakCount = 0;
  for (uint8_t i = 0; i < CHEW_REQUIRED_PEAKS; i++) {
    chewPeakTimes[i] = 0;
  }
}

void recordChewPeak(uint32_t now) {
  if (chewPeakCount < CHEW_REQUIRED_PEAKS) {
    chewPeakTimes[chewPeakCount++] = now;
    return;
  }

  for (uint8_t i = 1; i < CHEW_REQUIRED_PEAKS; i++) {
    chewPeakTimes[i - 1] = chewPeakTimes[i];
  }
  chewPeakTimes[CHEW_REQUIRED_PEAKS - 1] = now;
}

bool chewDetected(const AccelSample &sample) {
  uint32_t now = millis();
  if (cooldownRemainingMs(now) > 0) {
    clearChewPeaks();
    lastMag = sample.mag;
    return false;
  }

  if (sample.mag >= MOTION_REJECT_MAG || sample.jerk >= MOTION_REJECT_JERK) {
    motionRejectUntilMs = now + MOTION_REJECT_MS;
    clearChewPeaks();
    lastMag = sample.mag;
    Serial.printf("[REJECT] Broad motion: mag=%.3f jerk=%.3f rejectFor=%lums\n",
                  sample.mag,
                  sample.jerk,
                  (unsigned long)MOTION_REJECT_MS);
    return false;
  }

  if (now < motionRejectUntilMs) {
    clearChewPeaks();
    lastMag = sample.mag;
    return false;
  }

  bool crossedUp = (sample.mag > CHEW_MAG_THRESHOLD &&
                    sample.jerk > CHEW_JERK_THRESHOLD &&
                    (lastMag <= CHEW_MAG_THRESHOLD ||
                     sample.mag >= lastMag + CHEW_MAG_RISE_DELTA));
  uint32_t peakGap = now - lastChewPeakMs;
  bool enoughGap = peakGap >= CHEW_PEAK_MIN_GAP_MS;
  if (crossedUp && enoughGap) {
    if (chewPeakCount > 0 && peakGap > CHEW_PEAK_MAX_GAP_MS) {
      Serial.printf("[PEAK-RESET] gap=%lums is too long; starting a new chew rhythm window.\n",
                    (unsigned long)peakGap);
      clearChewPeaks();
    }
    recordChewPeak(now);
    lastChewPeakMs = now;
    Serial.printf("[PEAK] count=%u/%u gap=%lums mag=%.3f jerk=%.3f\n",
                  chewPeakCount,
                  CHEW_REQUIRED_PEAKS,
                  (unsigned long)peakGap,
                  sample.mag,
                  sample.jerk);
  } else if (crossedUp && !enoughGap) {
    Serial.printf("[PEAK-IGNORE] gap=%lums too short; likely shake/noise. mag=%.3f jerk=%.3f\n",
                  (unsigned long)peakGap,
                  sample.mag,
                  sample.jerk);
  }

  while (chewPeakCount > 0 && (now - chewPeakTimes[0]) > CHEW_WINDOW_MS) {
    for (uint8_t i = 1; i < chewPeakCount; i++) {
      chewPeakTimes[i - 1] = chewPeakTimes[i];
    }
    chewPeakCount--;
  }

  lastMag = sample.mag;

  if (chewPeakCount >= CHEW_REQUIRED_PEAKS &&
      (chewPeakTimes[chewPeakCount - 1] - chewPeakTimes[0]) <= CHEW_WINDOW_MS) {
    clearChewPeaks();
    lastChewMs = now;
    return true;
  }

  return false;
}

void logSensorSample(const AccelSample &sample) {
  uint32_t now = millis();
  if (now - lastDebugMs < SENSOR_LOG_INTERVAL_MS) {
    return;
  }

  const bool magOver = sample.mag > CHEW_MAG_THRESHOLD;
  const bool jerkOver = sample.jerk > CHEW_JERK_THRESHOLD;
  const uint32_t cooldownLeft = cooldownRemainingMs(now);
  const uint32_t rejectLeft = (now < motionRejectUntilMs) ? (motionRejectUntilMs - now) : 0;

  Serial.printf(
    "[IMU] event=%lu x=% .3f y=% .3f z=% .3f mag=%.3f magThr=%.2f jerk=%.3f jerkThr=%.2f candidate=%s peaks=%u/%u window=%lums cooldown=%lums reject=%lums noEventPolls=%lu ignored=%lu\n",
    (unsigned long)linearAccelEventCount,
    sample.x,
    sample.y,
    sample.z,
    sample.mag,
    CHEW_MAG_THRESHOLD,
    sample.jerk,
    CHEW_JERK_THRESHOLD,
    (magOver && jerkOver) ? "YES" : "no",
    chewPeakCount,
    CHEW_REQUIRED_PEAKS,
    (unsigned long)(chewPeakCount > 0 ? now - chewPeakTimes[0] : 0),
    (unsigned long)cooldownLeft,
    (unsigned long)rejectLeft,
    (unsigned long)noEventPollCount,
    (unsigned long)ignoredSensorEventCount);

  lastDebugMs = now;
}

void logNoSensorEventIfNeeded() {
  uint32_t now = millis();
  if (lastSensorEventMs == 0) {
    if (now - lastNoEventWarnMs >= SENSOR_NO_EVENT_WARN_MS) {
      Serial.printf("[IMU-WAIT] No SH2_LINEAR_ACCELERATION event yet. noEventPolls=%lu ignored=%lu\n",
                    (unsigned long)noEventPollCount,
                    (unsigned long)ignoredSensorEventCount);
      lastNoEventWarnMs = now;
    }
    return;
  }

  if (now - lastSensorEventMs >= SENSOR_RECOVER_MS &&
      now - lastSensorRecoverMs >= SENSOR_RECOVER_MS) {
    Serial.printf("[IMU-RECOVER] No linear acceleration event for %lums; re-enabling BNO085 report.\n",
                  (unsigned long)(now - lastSensorEventMs));
    bno.enableReport(SH2_LINEAR_ACCELERATION, SENSOR_INTERVAL_US);
    lastSensorRecoverMs = now;
  }

  if (now - lastSensorEventMs >= SENSOR_NO_EVENT_WARN_MS &&
      now - lastNoEventWarnMs >= SENSOR_NO_EVENT_WARN_MS) {
    Serial.printf("[IMU-WARN] No linear acceleration event for %lums. noEventPolls=%lu ignored=%lu\n",
                  (unsigned long)(now - lastSensorEventMs),
                  (unsigned long)noEventPollCount,
                  (unsigned long)ignoredSensorEventCount);
    lastNoEventWarnMs = now;
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  Serial.println();
  Serial.println("=== ESP32 Chew Feedback Main ===");
  Serial.println("BNO085 chew detect + local bone-conduction stimulus + optional network music test + DRV2605L LRA feedback");
  Serial.printf("[CONFIG] STREAM_HOST=%s\n", STREAM_HOST);
  Serial.printf("[CONFIG] CHEW_MAG_THRESHOLD=%.2f, CHEW_JERK_THRESHOLD=%.2f, RISE_DELTA=%.2f, REQUIRED_PEAKS=%u, WINDOW=%lums, GAP=%lu-%lums\n",
                CHEW_MAG_THRESHOLD,
                CHEW_JERK_THRESHOLD,
                CHEW_MAG_RISE_DELTA,
                CHEW_REQUIRED_PEAKS,
                (unsigned long)CHEW_WINDOW_MS,
                (unsigned long)CHEW_PEAK_MIN_GAP_MS,
                (unsigned long)CHEW_PEAK_MAX_GAP_MS);
  Serial.printf("[CONFIG] COOLDOWN=%lums, MOTION_REJECT_MAG=%.2f, MOTION_REJECT_JERK=%.2f, MOTION_REJECT=%lums\n",
                (unsigned long)CHEW_COOLDOWN_MS,
                MOTION_REJECT_MAG,
                MOTION_REJECT_JERK,
                (unsigned long)MOTION_REJECT_MS);

  initAudio();
  startLocalStimulus();
  initWiFi();
  initI2C();
  scanI2C();
  initBNO085();
  initDRV2605L();

  Serial.println("[READY] Formal local stimulus is playing by default; send 5 or m for optional music test.");
  if (audioOnlyMode) {
    Serial.println("[READY] Audio-only diagnostic mode is ON by default; send o to enable IMU detection.");
  }
  printHelp();
}

void loop() {
  serviceAudio();
  handleSerialCommands();
  serviceRhythmicHaptic();
  serviceAudio();

  if (audioOnlyMode) {
    delay(1);
    return;
  }

  if (bno.wasReset()) {
    bool reportOk = bno.enableReport(SH2_LINEAR_ACCELERATION, SENSOR_INTERVAL_US);
    Serial.printf("[WARN] BNO085 reset detected; re-enabling report: %s\n",
                  reportOk ? "OK" : "FAILED");
    lastSensorEventMs = millis();
    lastNoEventWarnMs = millis();
    noEventPollCount = 0;
    ignoredSensorEventCount = 0;
    havePreviousSample = false;
  }

  AccelSample sample;
  if (!readLinearAccel(&sample)) {
    logNoSensorEventIfNeeded();
    return;
  }

  logSensorSample(sample);
  logExperimentImuIfNeeded(sample);

  if (chewDetected(sample)) {
    Serial.printf("[CHEW detected] x=% .3f y=% .3f z=% .3f mag=%.3f jerk=%.3f peaksRequired=%u haptic=%s\n",
                  sample.x,
                  sample.y,
                  sample.z,
                  sample.mag,
                  sample.jerk,
                  CHEW_REQUIRED_PEAKS,
                  lraModeName());
    logExperimentChew(sample);
    runFeedback();
  }
}
