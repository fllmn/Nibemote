#ifdef USE_NIBE_DISPLAY_WEB

#include "nibe_display_web.h"

#include <cerrno>
#include <cstdio>
#include <utility>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::nibe {

static const char* const TAG = "nibe";

void DisplayWeb::serve(const DisplayWebHooks& hooks) {
  if (hooks.context == nullptr || hooks.snapshot == nullptr ||
      hooks.action == nullptr || hooks.raw_frame == nullptr)
    return;
  if (this->port_ == 0) return;

  // ---- keep a client moving ----
  if (this->client_socket_ != nullptr) {
    uint32_t current_time_ms = millis();
    if (current_time_ms - this->client_last_active_ms_ >
        8000) {  // stuck connection: drop it
      this->client_socket_.reset();
      this->request_complete_ = false;
      this->response_sent_ = 0;
      return;
    }
    if (!this->request_complete_) {
      // drain the request until end-of-headers (a GET has no body)
      while (this->request_buf_.size() < 1024) {
        uint8_t read_buffer[128];
        ssize_t bytes_read =
            this->client_socket_->read(read_buffer, sizeof(read_buffer));
        if (bytes_read < 0 &&
            (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
          return;  // more may come; keep draining next loop
        if (bytes_read <= 0)
          break;  // EOF/error: respond anyway or drop;
                  // respond below
        this->client_last_active_ms_ =
            millis();  // active connection: not "stuck"
        this->request_buf_.append((const char*)read_buffer, bytes_read);
        if (this->request_buf_.find("\r\n\r\n") != std::string::npos) break;
      }
      if (this->request_buf_.find("\r\n\r\n") == std::string::npos &&
          this->request_buf_.size() < 1024 &&
          millis() - this->client_last_active_ms_ < 2000)
        return;  // keep waiting for the request
      // routing: GET /j = JSON snapshot; GET /?k=.. = page action (204 via
      // fetch(), no navigation); GET / = the page.
      size_t action_query_pos = this->request_buf_.find("?k=");
      if (action_query_pos != std::string::npos) {
        std::string action = this->request_buf_.substr(action_query_pos + 3, 8);
        size_t action_end = action.find_first_of(" &");
        if (action_end != std::string::npos) action.resize(action_end);
        if (action == "raw" || action == "frame") {
          std::string hex;
          size_t hex_pos = this->request_buf_.find("hex=");
          if (hex_pos != std::string::npos) {
            hex_pos += 4;
            size_t hex_end = this->request_buf_.find_first_of(" &", hex_pos);
            hex = this->request_buf_.substr(
                hex_pos, hex_end == std::string::npos ? std::string::npos
                                                      : hex_end - hex_pos);
          }
          hooks.raw_frame(hooks.context, hex, action == "frame");
        } else {
          hooks.action(hooks.context, action);
        }
        this->response_buf_ =
            "HTTP/1.1 204 No Content\r\nCache-Control: no-store\r\n"
            "Connection: close\r\n\r\n";
        this->response_sent_ = 0;
        this->request_complete_ = true;
        return;  // stream it on the next loop pass
      }
      std::string body;
      const char* content_type = "text/html; charset=utf-8";
      if (this->request_buf_.compare(0, 6, "GET /j") == 0) {
        body = build_display_json(hooks.snapshot(hooks.context));
        content_type = "application/json";
      } else {
        body = build_display_page(hooks.snapshot(hooks.context));
      }
      this->response_buf_ = "HTTP/1.1 200 OK\r\nContent-Type: ";
      this->response_buf_ += content_type;
      this->response_buf_ += "\r\n";
      char content_length_header[32];
      snprintf(content_length_header, sizeof(content_length_header),
               "Content-Length: %u\r\n", (unsigned)body.size());
      this->response_buf_ += content_length_header;
      this->response_buf_ +=
          "Connection: close\r\nCache-Control: no-store\r\n\r\n";
      this->response_buf_ += body;
      this->response_sent_ = 0;
      this->request_complete_ = true;
    }
    // stream the response out
    while (this->response_sent_ < this->response_buf_.size()) {
      ssize_t bytes_written = this->client_socket_->write(
          (const uint8_t*)this->response_buf_.data() + this->response_sent_,
          this->response_buf_.size() - this->response_sent_);
      if (bytes_written < 0 &&
          (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return;  // socket full: continue next loop
      if (bytes_written <= 0) {
        this->client_socket_.reset();  // send error: drop
        this->request_complete_ = false;
        this->response_sent_ = 0;
        return;
      }
      this->client_last_active_ms_ =
          millis();  // active connection: not "stuck"
      this->response_sent_ += bytes_written;
    }
    // done: close connection cleanly (request fully drained beforehand)
    this->client_socket_.reset();
    this->request_complete_ = false;
    this->request_buf_.clear();
    this->response_buf_.clear();
    this->response_sent_ = 0;
    return;
  }
  this->request_buf_.clear();

  // ---- listener ----
  if (this->listen_socket_ == nullptr) {
    if (millis() - this->last_listen_attempt_ms_ < 5000) return;
    this->last_listen_attempt_ms_ = millis();
    auto new_socket =
        socket::socket_ip_loop_monitored(SOCK_STREAM, IPPROTO_TCP);
    if (new_socket == nullptr) return;
    int reuse_address = 1;
    new_socket->setsockopt(SOL_SOCKET, SO_REUSEADDR, &reuse_address,
                           sizeof(reuse_address));
    struct sockaddr_storage local_addr;
    socklen_t local_addr_len = socket::set_sockaddr_any(
        reinterpret_cast<struct sockaddr*>(&local_addr), sizeof(local_addr),
        this->port_);
    if (new_socket->setblocking(false) != 0 || local_addr_len == 0 ||
        new_socket->bind(reinterpret_cast<struct sockaddr*>(&local_addr),
                         local_addr_len) != 0 ||
        new_socket->listen(1) != 0) {
      int error_number = errno;
      ESP_LOGW(TAG, "display-web: listen on %u failed: %d",
               (unsigned)this->port_, error_number);
      return;
    }
    this->listen_socket_ = std::move(new_socket);
    ESP_LOGI(TAG, "display-web: virtual display on port %u",
             (unsigned)this->port_);
    return;
  }

  // ---- accept a new client ----
  if (!this->listen_socket_->ready()) return;
  struct sockaddr_storage peer_addr;
  socklen_t peer_addr_len = sizeof(peer_addr);
  auto client = this->listen_socket_->accept_loop_monitored(
      reinterpret_cast<struct sockaddr*>(&peer_addr), &peer_addr_len);
  if (client == nullptr) return;
  client->setblocking(false);
  this->client_socket_ = std::move(client);
  this->client_last_active_ms_ = millis();
  this->request_complete_ = false;
  this->request_buf_.clear();
}

}  // namespace esphome::nibe

#endif  // USE_NIBE_DISPLAY_WEB
