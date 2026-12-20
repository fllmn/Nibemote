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
  void set_port(uint16_t port) { this->port_ = port; }
  void serve(const DisplayWebHooks& hooks);

 private:
  uint16_t port_{0};
  std::unique_ptr<socket::ListenSocket> listen_socket_{};
  std::unique_ptr<socket::Socket> client_socket_{};
  std::string request_buf_{};
  std::string response_buf_{};
  size_t response_sent_{0};
  bool request_complete_{false};
  uint32_t client_last_active_ms_{0};
  uint32_t last_listen_attempt_ms_{0};
};

}  // namespace esphome::nibe
