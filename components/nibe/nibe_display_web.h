#pragma once

#include <memory>
#include <string>

#include "esphome/components/socket/socket.h"
#include "nibe_display.h"

namespace esphome::nibe {

/// HTTP transport for the pure display renderer. Snapshot production and
/// control actions arrive through task-side function pointers; this class owns
/// no protocol or profile state.
class DisplayWeb {
 public:
  void set_port(uint16_t port) { this->web_port_ = port; }
  void serve(const DisplayWebHooks& hooks);

 private:
  uint16_t web_port_{0};
  std::unique_ptr<socket::ListenSocket> web_listen_{};
  std::unique_ptr<socket::Socket> web_client_{};
  std::string web_request_{};
  std::string web_response_{};
  size_t web_sent_{0};
  bool web_req_complete_{false};
  uint32_t web_client_ms_{0};
  uint32_t web_listen_try_ms_{0};
};

}  // namespace esphome::nibe
