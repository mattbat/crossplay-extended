#pragma once

#include <HalStorage.h>

#include <cstdint>
#include <memory>
#include <string>

#if !defined(SIMULATOR)
#include <WebServer.h>
#endif

// Dedicated local HTTP upload server for the Photo Frame app.
// Strictly scoped to /photos (never exposes settings, Wi-Fi credentials, or
// OTA/dev routes). Compiles as a safe stub on the desktop simulator.

namespace photoframe {

class PhotoFrameServer {
 public:
  PhotoFrameServer() = default;
  ~PhotoFrameServer();

  PhotoFrameServer(const PhotoFrameServer&) = delete;
  PhotoFrameServer& operator=(const PhotoFrameServer&) = delete;

  // Pauses Developer Mode if active, binds port 80, starts mDNS, and populates
  // the QR/display URLs. Returns false if Wi-Fi isn't connected or bind failed.
  bool start(const std::string& initialFolder);
  void stop();
  void handleClient();

  bool isRunning() const { return running_; }
  const std::string& qrUrl() const { return qrUrl_; }
  const std::string& displayUrl() const { return displayUrl_; }
  const std::string& fallbackUrl() const { return fallbackUrl_; }

  // Monotonically increases on every completed upload, pin, folder creation, or delete.
  uint32_t changeCount() const { return changeCount_; }
  uint32_t uploadedCount() const { return uploadedCount_; }
  const std::string& lastUploadedFile() const { return lastUploadedFile_; }
  const std::string& lastUploadedFolder() const { return lastUploadedFolder_; }
  bool takeShowRequested(std::string& folderOut, std::string& fileOut);

 private:
#if !defined(SIMULATOR)
  struct RawUpload {
    HalFile file;
    std::string folder;
    std::string fileName;
    std::string partPath;
    std::string finalPath;
    uint32_t written = 0;
    uint8_t header[54] = {};
    size_t headerGot = 0;
    bool pinAfter = false;
    bool accepted = false;
    bool ok = false;
    const char* refusal = nullptr;
  };

  void handlePage();
  void handleState();
  void handleCreateFolder();
  void handleUploadData();
  void handleUploadDone();
  void handlePin();
  void handleDelete();

  std::unique_ptr<WebServer> server_;
  RawUpload upload_;
  bool devModePaused_ = false;
  bool mdnsStarted_ = false;
#endif

  bool running_ = false;
  std::string defaultFolder_;
  std::string qrUrl_;
  std::string displayUrl_;
  std::string fallbackUrl_;
  uint32_t changeCount_ = 0;
  uint32_t uploadedCount_ = 0;
  std::string lastUploadedFile_;
  std::string lastUploadedFolder_;
  bool showRequested_ = false;
  std::string showFolder_;
  std::string showFile_;
};

}  // namespace photoframe
