#include "PhotoFrameServer.h"

#include <Logging.h>
#include <Memory.h>

#include "PhotoFrameCore.h"
#include "PhotoFrameEngine.h"

#if !defined(SIMULATOR)
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <WiFi.h>

#include <algorithm>
#include <cstring>

#include "../../DevMode.h"
#include "../../util/DeviceHostname.h"
#include "../../util/TaskWatchdog.h"
#include "PhotoFrameWebPage.h"
#endif

namespace photoframe {

PhotoFrameServer::~PhotoFrameServer() { stop(); }

bool PhotoFrameServer::takeShowRequested(std::string& folderOut, std::string& fileOut) {
  if (!showRequested_) return false;
  showRequested_ = false;
  folderOut = showFolder_;
  fileOut = showFile_;
  return true;
}

#if defined(SIMULATOR)

bool PhotoFrameServer::start(const std::string& initialFolder) {
  defaultFolder_ = isValidFolderName(initialFolder) ? initialFolder : "";
  qrUrl_ = "http://192.168.1.42/photos";
  displayUrl_ = "http://crossplay-sim.local/photos";
  fallbackUrl_ = qrUrl_;
  running_ = true;
  return true;
}

void PhotoFrameServer::stop() { running_ = false; }

void PhotoFrameServer::handleClient() {}

#else

bool PhotoFrameServer::start(const std::string& initialFolder) {
  stop();
  if (WiFi.status() != WL_CONNECTED) {
    LOG_ERR("PFRAME", "Cannot start upload server: WiFi not connected");
    return false;
  }

  defaultFolder_ = isValidFolderName(initialFolder) ? initialFolder : "";
  engine::ensureFolderExists(defaultFolder_);

  devmode::pause();
  devModePaused_ = true;

  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);

  server_ = makeUniqueNoThrow<WebServer>(80);
  if (!server_) {
    LOG_ERR("PFRAME", "OOM allocating PhotoFrame WebServer");
    stop();
    return false;
  }

  server_->on("/", HTTP_GET, [this] { handlePage(); });
  server_->on("/photos", HTTP_GET, [this] { handlePage(); });
  server_->on("/api/state", HTTP_GET, [this] { handleState(); });
  server_->on("/api/folder", HTTP_POST, [this] { handleCreateFolder(); });
  server_->on("/api/upload", HTTP_PUT, [this] { handleUploadDone(); }, [this] { handleUploadData(); });
  server_->on("/api/pin", HTTP_POST, [this] { handlePin(); });
  server_->on("/api/delete", HTTP_POST, [this] { handleDelete(); });
  server_->onNotFound([this] {
    if (server_->method() == HTTP_GET) {
      server_->sendHeader("Location", "/photos");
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
  qrUrl_ = "http://" + ip + "/photos";
  const std::string mdnsUrl = std::string("http://") + devicehost::mdnsName() + ".local/photos";
  displayUrl_ = mdnsStarted_ ? mdnsUrl : qrUrl_;
  fallbackUrl_ = mdnsStarted_ ? qrUrl_ : std::string();

  LOG_INF("PFRAME", "Upload server started at %s (%s)", qrUrl_.c_str(), displayUrl_.c_str());
  return true;
}

void PhotoFrameServer::stop() {
  if (upload_.file) {
    upload_.file.close();
    if (!upload_.partPath.empty()) Storage.remove(upload_.partPath.c_str());
  }
  upload_ = RawUpload{};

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

void PhotoFrameServer::handleClient() {
  if (running_ && server_) {
    server_->handleClient();
  }
}

void PhotoFrameServer::handlePage() {
  server_->sendHeader("Cache-Control", "no-store");
  server_->send_P(200, "text/html; charset=utf-8", kUploadPageHtml);
}

void PhotoFrameServer::handleState() {
  std::string folder = defaultFolder_;
  if (server_->hasArg("folder")) {
    const String arg = server_->arg("folder");
    const std::string raw(arg.c_str());
    folder = isValidFolderName(raw) ? raw : "";
  }

  Config cfg;
  engine::loadConfig(cfg);

  std::vector<std::string> folders;
  engine::listFolders(folders);
  std::vector<std::string> photos;
  engine::listPhotos(folder, photos, /*bmpOnly=*/false);

  JsonDocument doc;
  doc["folder"] = folder;
  doc["active"] = (cfg.folder == folder) ? cfg.currentPhoto : "";

  uint64_t freeBytes = 0;
  if (Storage.freeBytes(freeBytes)) {
    doc["freeMB"] = static_cast<uint32_t>(freeBytes / (1024ULL * 1024ULL));
  }

  JsonArray fArr = doc["folders"].to<JsonArray>();
  for (const auto& f : folders) fArr.add(f);

  JsonArray pArr = doc["photos"].to<JsonArray>();
  for (const auto& p : photos) pArr.add(p);

  String json;
  serializeJson(doc, json);
  server_->sendHeader("Cache-Control", "no-store");
  server_->send(200, "application/json", json);
}

void PhotoFrameServer::handleCreateFolder() {
  if (!server_->hasArg("name")) {
    server_->send(400, "text/plain", "Missing folder name.");
    return;
  }
  const String arg = server_->arg("name");
  const std::string clean = sanitizeFolderName(arg.c_str());
  if (clean.empty()) {
    server_->send(400, "text/plain", "Use letters, numbers, spaces, - or _.");
    return;
  }
  if (!engine::ensureFolderExists(clean)) {
    server_->send(500, "text/plain", "Could not create folder on SD card.");
    return;
  }
  defaultFolder_ = clean;
  ++changeCount_;
  server_->send(200, "text/plain", clean.c_str());
}

void PhotoFrameServer::handleUploadData() {
  HTTPRaw& raw = server_->raw();

  if (raw.status == RAW_START) {
    if (upload_.file) {
      upload_.file.close();
      if (!upload_.partPath.empty()) Storage.remove(upload_.partPath.c_str());
    }
    upload_ = RawUpload{};

    uint64_t freeNow = 0;
    if (!Storage.freeBytes(freeNow) || freeNow < kCardFloorBytes + kMaxUploadBytes) {
      upload_.refusal = "SD card is low on space.";
      return;
    }

    std::string folder = defaultFolder_;
    if (server_->hasArg("folder")) {
      const String arg = server_->arg("folder");
      const std::string rawFolder(arg.c_str());
      if (!rawFolder.empty() && !isValidFolderName(rawFolder)) {
        upload_.refusal = "Invalid folder name.";
        return;
      }
      folder = rawFolder;
    }
    if (!engine::ensureFolderExists(folder)) {
      upload_.refusal = "Could not open photo folder on SD card.";
      return;
    }

    std::vector<std::string> existing;
    engine::listPhotos(folder, existing, /*bmpOnly=*/false);
    const std::string nextName = nextUploadName(existing);
    if (nextName.empty()) {
      upload_.refusal = "This folder has too many photos.";
      return;
    }

    upload_.folder = folder;
    upload_.fileName = nextName;
    upload_.finalPath = photoPath(folder, nextName);
    upload_.partPath = upload_.finalPath + ".part";
    upload_.pinAfter = server_->hasArg("pin") && server_->arg("pin") == "1";

    Storage.remove(upload_.partPath.c_str());
    if (!Storage.openFileForWrite("PFRAME", upload_.partPath, upload_.file)) {
      upload_.refusal = "Could not open file on SD card.";
      return;
    }
    upload_.accepted = true;
    return;
  }

  if (raw.status == RAW_ABORTED) {
    if (upload_.file) upload_.file.close();
    if (!upload_.partPath.empty()) Storage.remove(upload_.partPath.c_str());
    upload_.accepted = false;
    upload_.refusal = "Upload was interrupted.";
    return;
  }

  if (!upload_.accepted) return;

  if (raw.status == RAW_WRITE) {
    resetTaskWatchdogIfSubscribed();
    if (upload_.written + raw.currentSize > kMaxUploadBytes) {
      upload_.refusal = "Image is too large for the Sticky.";
      upload_.accepted = false;
      upload_.file.close();
      Storage.remove(upload_.partPath.c_str());
      return;
    }
    if (upload_.headerGot < sizeof(upload_.header)) {
      const size_t need = sizeof(upload_.header) - upload_.headerGot;
      const size_t take = std::min(need, static_cast<size_t>(raw.currentSize));
      std::memcpy(upload_.header + upload_.headerGot, raw.buf, take);
      upload_.headerGot += take;
    }
    if (upload_.file.write(raw.buf, raw.currentSize) != raw.currentSize) {
      upload_.refusal = "SD card write failed.";
      upload_.accepted = false;
      upload_.file.close();
      Storage.remove(upload_.partPath.c_str());
      return;
    }
    upload_.written += static_cast<uint32_t>(raw.currentSize);
    return;
  }

  if (raw.status == RAW_END) {
    upload_.file.close();
    const BmpHeaderInfo info = inspectBmpHeader(upload_.header, upload_.headerGot, upload_.written);
    if (!info.valid) {
      Storage.remove(upload_.partPath.c_str());
      upload_.refusal = "Uploaded file was incomplete or not a valid BMP.";
      return;
    }
    Storage.remove(upload_.finalPath.c_str());
    if (!Storage.rename(upload_.partPath.c_str(), upload_.finalPath.c_str())) {
      Storage.remove(upload_.partPath.c_str());
      upload_.refusal = "Could not finalize file on SD card.";
      return;
    }

    upload_.ok = true;
    ++uploadedCount_;
    ++changeCount_;
    lastUploadedFile_ = upload_.fileName;
    lastUploadedFolder_ = upload_.folder;

    if (upload_.pinAfter) {
      Config cfg;
      engine::loadConfig(cfg);
      cfg.folder = upload_.folder;
      cfg.currentPhoto = upload_.fileName;
      if (cfg.sleepRotation) {
        engine::pinBmpToSleepScreen(upload_.finalPath, /*configureSleepSettings=*/true);
      }
      engine::saveConfig(cfg);
      showRequested_ = true;
      showFolder_ = upload_.folder;
      showFile_ = upload_.fileName;
    }
    LOG_INF("PFRAME", "Uploaded %s (%ux%u %ubpp, %lu bytes)", upload_.finalPath.c_str(),
            static_cast<unsigned>(info.width), static_cast<unsigned>(info.height), static_cast<unsigned>(info.bpp),
            static_cast<unsigned long>(upload_.written));
  }
}

void PhotoFrameServer::handleUploadDone() {
  const bool ok = upload_.ok;
  const char* refusal = upload_.refusal;
  const std::string savedName = upload_.fileName;
  upload_.ok = false;
  upload_.refusal = nullptr;

  if (ok) {
    server_->send(200, "text/plain", savedName.c_str());
    return;
  }
  server_->send(refusal != nullptr ? 400 : 500, "text/plain", refusal != nullptr ? refusal : "Upload failed.");
}

void PhotoFrameServer::handlePin() {
  std::string folder;
  if (server_->hasArg("folder")) {
    const std::string raw(server_->arg("folder").c_str());
    if (!raw.empty() && !isValidFolderName(raw)) {
      server_->send(400, "text/plain", "Bad folder.");
      return;
    }
    folder = raw;
  }
  if (!server_->hasArg("file")) {
    server_->send(400, "text/plain", "Missing file.");
    return;
  }
  const std::string file(server_->arg("file").c_str());
  const std::string path = photoPath(folder, file);
  if (path.empty() || !Storage.exists(path.c_str())) {
    server_->send(404, "text/plain", "Photo not found.");
    return;
  }

  Config cfg;
  engine::loadConfig(cfg);
  cfg.folder = folder;
  cfg.currentPhoto = file;
  if (isBmpFile(file)) {
    engine::pinBmpToSleepScreen(path, cfg.sleepRotation);
  }
  engine::saveConfig(cfg);

  showRequested_ = true;
  showFolder_ = folder;
  showFile_ = file;
  ++changeCount_;
  server_->send(200, "text/plain", "OK");
}

void PhotoFrameServer::handleDelete() {
  std::string folder;
  if (server_->hasArg("folder")) {
    const std::string raw(server_->arg("folder").c_str());
    if (!raw.empty() && !isValidFolderName(raw)) {
      server_->send(400, "text/plain", "Bad folder.");
      return;
    }
    folder = raw;
  }
  if (!server_->hasArg("file")) {
    server_->send(400, "text/plain", "Missing file.");
    return;
  }
  const std::string file(server_->arg("file").c_str());
  if (!isSafeFileName(file)) {
    server_->send(400, "text/plain", "Bad filename.");
    return;
  }
  if (!engine::deletePhoto(folder, file)) {
    server_->send(404, "text/plain", "Could not delete.");
    return;
  }
  ++changeCount_;
  server_->send(200, "text/plain", "OK");
}

#endif  // SIMULATOR

}  // namespace photoframe
