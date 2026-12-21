#pragma once

// Dedicated local HTTP setup server for the Tempest Weather Display app.
// Strictly scoped to Tempest configuration (never exposes Wi-Fi credentials or
// OTA/dev routes). Compiles as a safe stub on the desktop simulator.

#include <cstdint>
#include <memory>
#include <string>

#if !defined(SIMULATOR)
#include <WebServer.h>
#endif

namespace tempest {

class TempestServer {
 public:
  TempestServer() = default;
  ~TempestServer();

  TempestServer(const TempestServer&) = delete;
  TempestServer& operator=(const TempestServer&) = delete;

  bool start();
  void stop();
  void handleClient();

  bool isRunning() const { return running_; }
  const std::string& qrUrl() const { return qrUrl_; }
  const std::string& displayUrl() const { return displayUrl_; }
  const std::string& fallbackUrl() const { return fallbackUrl_; }

  // Returns true once after the user submits new settings from their phone.
  bool takeSaved();

 private:
#if !defined(SIMULATOR)
  void handlePage();
  void handleGetConfig();
  void handlePostConfig();

  std::unique_ptr<WebServer> server_;
  bool devModePaused_ = false;
  bool mdnsStarted_ = false;
#endif

  bool running_ = false;
  bool saved_ = false;
  std::string qrUrl_;
  std::string displayUrl_;
  std::string fallbackUrl_;
};

}  // namespace tempest
