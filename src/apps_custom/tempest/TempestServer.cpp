#include "TempestServer.h"

#include <Logging.h>
#include <Memory.h>

#include "TempestCore.h"
#include "TempestEngine.h"

#if !defined(SIMULATOR)
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <WiFi.h>

#include <cstdlib>

#include "../../DevMode.h"
#include "../../util/DeviceHostname.h"
#include "TempestWebPage.h"
#endif

namespace tempest {

TempestServer::~TempestServer() { stop(); }

bool TempestServer::takeSaved() {
  if (!saved_) return false;
  saved_ = false;
  return true;
}

#if defined(SIMULATOR)

bool TempestServer::start() {
  qrUrl_ = "http://192.168.1.42/tempest";
  displayUrl_ = "http://crossplay-sim.local/tempest";
  fallbackUrl_ = qrUrl_;
  running_ = true;
  return true;
}

void TempestServer::stop() { running_ = false; }

void TempestServer::handleClient() {}

#else

bool TempestServer::start() {
  stop();
  if (WiFi.status() != WL_CONNECTED) {
    LOG_ERR("TEMPEST", "Cannot start setup server: Wi-Fi not connected");
    return false;
  }

  devmode::pause();
  devModePaused_ = true;

  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);

  server_ = makeUniqueNoThrow<WebServer>(80);
  if (!server_) {
    LOG_ERR("TEMPEST", "OOM allocating Tempest WebServer");
    stop();
    return false;
  }

  server_->on("/", HTTP_GET, [this] { handlePage(); });
  server_->on("/tempest", HTTP_GET, [this] { handlePage(); });
  server_->on("/api/config", HTTP_GET, [this] { handleGetConfig(); });
  server_->on("/api/config", HTTP_POST, [this] { handlePostConfig(); });
  server_->onNotFound([this] {
    if (server_->method() == HTTP_GET) {
      server_->sendHeader("Location", "/tempest");
      server_->send(302, "text/plain", "");
      return;
    }
    server_->send(404, "text/plain", "Not found");
  });

  server_->begin();
  running_ = true;

  MDNS.end();
  mdnsStarted_ = MDNS.begin(devicehost::mdnsName());
  if (mdnsStarted_) {
    MDNS.addService("http", "tcp", 80);
  }

  const std::string ip = std::string(WiFi.localIP().toString().c_str());
  qrUrl_ = "http://" + ip + "/tempest";
  const std::string mdnsUrl = std::string("http://") + devicehost::mdnsName() + ".local/tempest";
  displayUrl_ = mdnsStarted_ ? mdnsUrl : qrUrl_;
  fallbackUrl_ = mdnsStarted_ ? qrUrl_ : std::string();

  LOG_INF("TEMPEST", "Setup server started at %s (%s)", qrUrl_.c_str(), displayUrl_.c_str());
  return true;
}

void TempestServer::stop() {
  if (server_) {
    server_->stop();
    server_.reset();
  }
  if (mdnsStarted_) {
    MDNS.end();
    mdnsStarted_ = false;
  }
  if (devModePaused_) {
    devModePaused_ = false;
    devmode::resume();
  }
  running_ = false;
}

void TempestServer::handleClient() {
  if (running_ && server_) {
    server_->handleClient();
  }
}

void TempestServer::handlePage() {
  server_->sendHeader("Cache-Control", "no-store");
  server_->send_P(200, "text/html; charset=utf-8", kSetupPageHtml);
}

void TempestServer::handleGetConfig() {
  Config cfg;
  engine::loadConfig(cfg);

  JsonDocument doc;
  doc["hasToken"] = !cfg.token.empty();
  doc["stationId"] = cfg.stationId;
  doc["deviceId"] = cfg.deviceId;
  doc["label"] = cfg.label;
  doc["tz"] = cfg.tz;
  doc["intervalMin"] = cfg.intervalMin;
  doc["quietEnabled"] = cfg.quietEnabled;
  doc["quietStart"] = cfg.quietStartHour;
  doc["quietEnd"] = cfg.quietEndHour;
  doc["sleepDisplay"] = cfg.sleepDisplay;
  doc["awakeRefresh"] = cfg.awakeRefresh;
  doc["orientation"] = cfg.orientation == LandscapeDir::CW ? 1 : 0;

  String json;
  serializeJson(doc, json);
  server_->sendHeader("Cache-Control", "no-store");
  server_->send(200, "application/json", json);
}

void TempestServer::handlePostConfig() {
  Config cfg;
  engine::loadConfig(cfg);

  if (server_->hasArg("token")) {
    const std::string tok = sanitizeSingleLine(server_->arg("token").c_str(), 96);
    if (!tok.empty()) cfg.token = tok;
  }
  if (server_->hasArg("stationId")) {
    const unsigned long sid = std::strtoul(server_->arg("stationId").c_str(), nullptr, 10);
    if (sid > 0 && sid <= 0xFFFFFFFFUL) {
      if (cfg.stationId != static_cast<uint32_t>(sid)) {
        cfg.stationId = static_cast<uint32_t>(sid);
        // Reset auto-discovered deviceId when station changes unless explicitly supplied.
        cfg.deviceId = 0;
      }
    }
  }
  if (server_->hasArg("deviceId")) {
    const unsigned long did = std::strtoul(server_->arg("deviceId").c_str(), nullptr, 10);
    if (did <= 0xFFFFFFFFUL) cfg.deviceId = static_cast<uint32_t>(did);
  }
  if (server_->hasArg("label")) {
    const std::string lbl = sanitizeSingleLine(server_->arg("label").c_str(), kLabelLen - 1);
    if (!lbl.empty()) cfg.label = lbl;
  }
  if (server_->hasArg("tz")) {
    const std::string tz = sanitizeSingleLine(server_->arg("tz").c_str(), 64);
    if (!tz.empty()) cfg.tz = tz;
  }
  if (server_->hasArg("intervalMin")) {
    cfg.intervalMin = clampIntervalMin(std::atoi(server_->arg("intervalMin").c_str()));
  }
  if (server_->hasArg("quietEnabled")) {
    cfg.quietEnabled = (server_->arg("quietEnabled") == "1");
  }
  if (server_->hasArg("quietStart")) {
    cfg.quietStartHour = clampHour(std::atoi(server_->arg("quietStart").c_str()), kDefaultQuietStartHour);
  }
  if (server_->hasArg("quietEnd")) {
    cfg.quietEndHour = clampHour(std::atoi(server_->arg("quietEnd").c_str()), kDefaultQuietEndHour);
  }
  if (server_->hasArg("sleepDisplay")) {
    cfg.sleepDisplay = (server_->arg("sleepDisplay") == "1");
  }
  if (server_->hasArg("awakeRefresh")) {
    cfg.awakeRefresh = (server_->arg("awakeRefresh") == "1");
  }
  if (server_->hasArg("orientation")) {
    cfg.orientation = (server_->arg("orientation") == "1") ? LandscapeDir::CW : LandscapeDir::CCW;
  }

  if (cfg.token.empty() || cfg.stationId == 0) {
    server_->send(400, "text/plain", "Both Tempest token and Station ID are required.");
    return;
  }

  if (!engine::saveConfig(cfg)) {
    server_->send(500, "text/plain", "Failed to write config to SD card.");
    return;
  }

  saved_ = true;
  server_->send(200, "text/plain", "OK");
}

#endif

}  // namespace tempest
