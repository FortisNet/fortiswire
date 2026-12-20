#pragma once
#include "fortisauth_product.hpp"
#include <fortisauth/agent.hpp>
#include "adaptive_session.hpp"
#include "loopback.hpp"
#include <algorithm>
#include "device_binding.hpp"
#include <ctime>
#include <sys/socket.h>

namespace vpn::agent {
// A product credential authorizes the device. The independent workload
// lease authorizes forwarding. Neither clock may extend the other.
struct Product {
  std::string token;
  std::shared_ptr<X509> certificate;
  long long expires = 0;
  std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max();
  unsigned generation = 0;
  bool valid() const {
    return !expires || (std::time(nullptr) < expires && std::chrono::steady_clock::now() < deadline);
  }
};

class Products {
  using Clock = std::chrono::steady_clock;
  std::array<unsigned char, 32> issuer_;
  std::string device_, parent_, input_;
  long long lead_ = 0;
  Clock::time_point retry_{}, timeout_{};
  bool waiting_ = false, closed_ = false;
  static constexpr int fd = 6;
  bool install(std::string token, std::shared_ptr<X509> cert) {
    const auto now = std::time(nullptr);
    if (token.size() > 768 || token.empty()) return false;
    const auto grant = fortis::auth::VerifyProduct(token, issuer_, "vpn", device_, now);
    if (!grant || grant->device_limit > 3 || grant->id == parent_ || grant->expires <= latest.expires ||
        (latest.generation && (!latest.valid() || !cert ||
                               (lab::adaptive::expiry(latest.token) && !lab::adaptive::expiry(token)))))
      return false;
    if (cert) {
      auto* pub = X509_get0_pubkey(cert.get());
      unsigned char der[91], *at = der;
      if (!pub || i2d_PUBKEY(pub, nullptr) != 91 || i2d_PUBKEY(pub, &at) != 91 ||
          X509_cmp_current_time(X509_get0_notBefore(cert.get())) != -1 ||
          X509_cmp_current_time(X509_get0_notAfter(cert.get())) != 1)
        return false;
      const auto digest = lab::device_digest(cert.get(), der);
      if (fortis::auth::agent::hex(digest) != device_) return false;
    }
    parent_ = grant->id;
    const auto ttl = grant->expires - now;
    lead_ = std::clamp(ttl / 3, 1LL, 270LL);
    latest = {std::move(token), std::move(cert), grant->expires, Clock::now() + std::chrono::seconds(ttl),
              latest.generation + 1};
    return true;
  }
  bool accept() {
    const auto split = input_.find(' ');
    if (split == std::string::npos) return false;
    const auto bytes = fortis::auth::jwt_detail::decode(std::string_view(input_).substr(split + 1));
    if (bytes.empty()) return false;
    const auto* p = reinterpret_cast<const unsigned char*>(bytes.data());
    const auto* end = p + bytes.size();
    std::shared_ptr<X509> cert(d2i_X509(nullptr, &p, bytes.size()), X509_free);
    return cert && p == end && install(input_.substr(0, split), std::move(cert));
  }

 public:
  Product latest;
  Products(std::array<unsigned char, 32> issuer, std::string device, std::string initial)
      : issuer_(issuer), device_(std::move(device)) {
    sockaddr_storage endpoint{};
    socklen_t size = sizeof(endpoint);
    int type = 0;
    socklen_t len = sizeof(type);
    lab::require(!getpeername(fd, reinterpret_cast<sockaddr*>(&endpoint), &size) &&
                     endpoint.ss_family == AF_UNIX && !getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len) &&
                     type == SOCK_STREAM,
                 "private product broker required");
    lab::require(install(std::move(initial), {}), "invalid product credential");
  }
  void update() {
    const auto now = Clock::now();
    if (closed_ || !latest.valid()) return;
    if (!waiting_) {
      if (now < retry_ || latest.expires - std::time(nullptr) > lead_) return;
      auto request = parent_ + "\n";
      const auto n = send(fd, request.data(), request.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
      if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
      if (n != ssize_t(request.size())) {
        closed_ = true;
        return;
      }
      waiting_ = true;
      timeout_ = now + std::chrono::seconds(12);
    }
    char buf[2048];
    const auto n = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
    if (now >= timeout_) {
      closed_ = true;
      return;
    }
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (n <= 0 || input_.size() + n > 5000) {
      closed_ = true;
      return;
    }
    input_.append(buf, n);
    if (input_.find('\n') == input_.npos) return;
    if (input_.find('\n') + 1 != input_.size()) {
      closed_ = true;
      return;
    }
    input_.pop_back();
    if (input_ == "retry")
      retry_ = now + std::chrono::seconds(3);
    else {
      // A malformed certificate (including a bad hybrid binding) must not
      // terminate a still-authorized active transport.
      try {
        if (!accept()) closed_ = true;
      } catch (const std::runtime_error&) {
        closed_ = true;
      }
    }
    waiting_ = false;
    input_.clear();
  }
};
}  // namespace vpn::agent
