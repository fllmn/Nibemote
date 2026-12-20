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
  if (this->web_port_ == 0) return;

  // ---- keep a client moving ----
  if (this->web_client_ != nullptr) {
    uint32_t now = millis();
    if (now - this->web_client_ms_ > 8000) {  // stuck connection: drop it
      this->web_client_.reset();
      this->web_req_complete_ = false;
      this->web_sent_ = 0;
      return;
    }
    if (!this->web_req_complete_) {
      // drain the request until end-of-headers (a GET has no body)
      while (this->web_request_.size() < 1024) {
        uint8_t buf[128];
        ssize_t n = this->web_client_->read(buf, sizeof(buf));
        if (n < 0 &&
            (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
          return;           // more may come; keep draining next loop
        if (n <= 0) break;  // EOF/error: respond anyway or drop; respond below
        this->web_client_ms_ = millis();  // active connection: not "stuck"
        this->web_request_.append((const char*)buf, n);
        if (this->web_request_.find("\r\n\r\n") != std::string::npos) break;
      }
      if (this->web_request_.find("\r\n\r\n") == std::string::npos &&
          this->web_request_.size() < 1024 &&
          millis() - this->web_client_ms_ < 2000)
        return;  // keep waiting for the request
      // routing: GET /j = JSON snapshot; GET /?k=.. = page action (204 via
      // fetch(), no navigation); GET / = the page.
      size_t q = this->web_request_.find("?k=");
      if (q != std::string::npos) {
        std::string act = this->web_request_.substr(q + 3, 8);
        size_t end = act.find_first_of(" &");
        if (end != std::string::npos) act.resize(end);
        if (act == "raw" || act == "frame") {
          std::string hex;
          size_t h = this->web_request_.find("hex=");
          if (h != std::string::npos) {
            h += 4;
            size_t e = this->web_request_.find_first_of(" &", h);
            hex = this->web_request_.substr(
                h, e == std::string::npos ? std::string::npos : e - h);
          }
          hooks.raw_frame(hooks.context, hex, act == "frame");
        } else {
          hooks.action(hooks.context, act);
        }
        this->web_response_ =
            "HTTP/1.1 204 No Content\r\nCache-Control: no-store\r\n"
            "Connection: close\r\n\r\n";
        this->web_sent_ = 0;
        this->web_req_complete_ = true;
        return;  // stream it on the next loop pass
      }
      std::string body;
      const char* ctype = "text/html; charset=utf-8";
      if (this->web_request_.compare(0, 6, "GET /j") == 0) {
        body = build_display_json(hooks.snapshot(hooks.context));
        ctype = "application/json";
      } else {
        body = build_display_page(hooks.snapshot(hooks.context));
      }
      this->web_response_ = "HTTP/1.1 200 OK\r\nContent-Type: ";
      this->web_response_ += ctype;
      this->web_response_ += "\r\n";
      char len[32];
      snprintf(len, sizeof(len), "Content-Length: %u\r\n",
               (unsigned)body.size());
      this->web_response_ += len;
      this->web_response_ +=
          "Connection: close\r\nCache-Control: no-store\r\n\r\n";
      this->web_response_ += body;
      this->web_sent_ = 0;
      this->web_req_complete_ = true;
    }
    // stream the response out
    while (this->web_sent_ < this->web_response_.size()) {
      ssize_t n = this->web_client_->write(
          (const uint8_t*)this->web_response_.data() + this->web_sent_,
          this->web_response_.size() - this->web_sent_);
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return;  // socket full: continue next loop
      if (n <= 0) {
        this->web_client_.reset();  // send error: drop
        this->web_req_complete_ = false;
        this->web_sent_ = 0;
        return;
      }
      this->web_client_ms_ = millis();  // active connection: not "stuck"
      this->web_sent_ += n;
    }
    // done: close connection cleanly (request fully drained beforehand)
    this->web_client_.reset();
    this->web_req_complete_ = false;
    this->web_request_.clear();
    this->web_response_.clear();
    this->web_sent_ = 0;
    return;
  }
  this->web_request_.clear();

  // ---- listener ----
  if (this->web_listen_ == nullptr) {
    if (millis() - this->web_listen_try_ms_ < 5000) return;
    this->web_listen_try_ms_ = millis();
    auto s = socket::socket_ip_loop_monitored(SOCK_STREAM, IPPROTO_TCP);
    if (s == nullptr) return;
    int yes = 1;
    s->setsockopt(SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_storage local;
    socklen_t local_len =
        socket::set_sockaddr_any(reinterpret_cast<struct sockaddr*>(&local),
                                 sizeof(local), this->web_port_);
    if (s->setblocking(false) != 0 || local_len == 0 ||
        s->bind(reinterpret_cast<struct sockaddr*>(&local), local_len) != 0 ||
        s->listen(1) != 0) {
      int err = errno;
      ESP_LOGW(TAG, "display-web: listen on %u failed: %d",
               (unsigned)this->web_port_, err);
      return;
    }
    this->web_listen_ = std::move(s);
    ESP_LOGI(TAG, "display-web: virtual display on port %u",
             (unsigned)this->web_port_);
    return;
  }

  // ---- accept a new client ----
  if (!this->web_listen_->ready()) return;
  struct sockaddr_storage peer;
  socklen_t peer_len = sizeof(peer);
  auto client = this->web_listen_->accept_loop_monitored(
      reinterpret_cast<struct sockaddr*>(&peer), &peer_len);
  if (client == nullptr) return;
  client->setblocking(false);
  this->web_client_ = std::move(client);
  this->web_client_ms_ = millis();
  this->web_req_complete_ = false;
  this->web_request_.clear();
}

}  // namespace esphome::nibe

#endif  // USE_NIBE_DISPLAY_WEB
