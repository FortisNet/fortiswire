#pragma once
// Managed and isolated test record transports, separate from the DTLS handshake cipher.
#if defined(FW_AEGIS_MANAGED)
#if defined(FW_REQUIRE_AEGIS) || defined(FW_AEGIS_LOOPBACK) || defined(FW_AEGIS_LONDON)
#error "Managed negotiation cannot share a test profile"
#endif
#elif defined(FW_AEGIS_LONDON) && (!defined(FW_REQUIRE_AEGIS) || defined(FW_AEGIS_LOOPBACK))
#error "Direct staging requires strict mode and a separate binary"
#elif !defined(FW_AEGIS_LONDON) && !defined(FW_AEGIS_LOOPBACK)
#error "AEGIS records require an isolated test target"
#endif
#if defined(FW_GATEWAY_FIXTURE) && !(defined(FW_KERNEL_GATEWAY) && defined(FW_PATH_COUNTERS))
#error "The descriptor fixture is limited to instrumented gateway tests"
#endif
#include "cipher_policy.hpp"
#include "fortiswire.hpp"
#include "loopback.hpp"
#include "record.hpp"
#include "replay_window.hpp"
#include "transport_metrics.hpp"
#include "path_counters.hpp"
#include <aegis.h>
#ifdef FW_KERNEL_GATEWAY
#include <sys/ioctl.h>
#include <unistd.h>
#include <cstdio>
#endif
#include <openssl/ssl.h>
#include <memory>
#ifdef __linux__
// The option number is fixed by the Linux ABI. Defined here instead of
// including a UDP header, because the kernel's and the C library's clash.
#ifndef UDP_SEGMENT
#define UDP_SEGMENT 103
#endif
#endif

namespace vpn::lab::experimental {
inline constexpr std::string_view data_cipher = "AEGIS-128L";
inline constexpr bool eligible(GcmHardware hw) { return hw.known && hw.aes; }

inline constexpr bool should_offer(Suite suite, GcmHardware hw, bool backend_available) {
  return backend_available && eligible(hw) && suite == device_suites(hw);
}

inline bool hardware_available() {
  if (!eligible(detect_gcm_hardware())) return false;
#if defined(__x86_64__) || defined(__i386__)
  // The pinned libaegis AES-NI implementation also requires OS-enabled AVX.
  return __builtin_cpu_supports("avx");
#else
  return true;
#endif
}

// Private-use extension. The server echoes only a supported ClientHello offer.
// Both messages are covered by Finished. No post-handshake capability messages.
#ifdef FW_AEGIS_MANAGED
inline constexpr unsigned extension = 0xff72;
inline constexpr Byte offer_bytes[] = {'F','W','G',1};
#else
inline constexpr unsigned extension = 0xff71;
inline constexpr Byte offer_bytes[] = {'F','W','L',1};
#endif
inline int index() {
  static const int slot = SSL_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
  return slot;
}
inline bool selected(const SSL* ssl) {
  return index() >= 0 && SSL_get_ex_data(ssl, index()) != nullptr;
}
inline int add(SSL* ssl, unsigned, unsigned, const Byte** out, size_t* size, X509*, size_t, int*, void*) {
  if (SSL_is_server(ssl) && !selected(ssl)) return 0;
  *out = offer_bytes;
  *size = sizeof offer_bytes;
  return 1;
}
inline int parse(SSL* ssl, unsigned, unsigned, const Byte* in, size_t size, X509*, size_t, int* alert, void*) {
  if (size != sizeof offer_bytes || std::memcmp(in, offer_bytes, size) != 0) {
    *alert = SSL_AD_ILLEGAL_PARAMETER;
    return 0;
  }
  return SSL_set_ex_data(ssl, index(), ssl);
}
// draft-irtf-cfrg-aegis-aead-15, Appendix A.2.2. Check the selected
// implementation once, including on cross-compiled Android test builds.
inline bool self_test() {
  constexpr Byte key[16]{0x10, 1}, iv[16]{0x10, 0, 2}, plain[16]{};
  constexpr Byte expected[32]{
    0xc1,0xc0,0xe5,0x8b,0xd9,0x13,0x00,0x6f,0xeb,0xa0,0x0f,0x4b,0x3c,0xc3,0x59,0x4e,
    0xab,0xe0,0xec,0xe8,0x0c,0x24,0x86,0x8a,0x22,0x6a,0x35,0xd1,0x6b,0xda,0xe3,0x7a};
  Byte output[32], recovered[16];
  return aegis128l_encrypt_detached(output, output+16, 16, plain, 16, nullptr, 0, iv, key) == 0 &&
         std::memcmp(output, expected, 32) == 0 &&
         aegis128l_decrypt_detached(recovered, output, 16, output+16, 16, nullptr, 0, iv, key) == 0 &&
         std::memcmp(recovered, plain, 16) == 0;
}
inline void configure(SSL_CTX* ctx) {
  static const bool init = aegis_init() == 0 && self_test();
  require(init && index() >= 0 &&
          SSL_CTX_add_custom_ext(ctx, extension, SSL_EXT_CLIENT_HELLO | SSL_EXT_TLS1_2_SERVER_HELLO | SSL_EXT_TLS1_3_ENCRYPTED_EXTENSIONS,
                                 add, nullptr, nullptr, parse, nullptr) == 1, "AEGIS lab extension");
}

#ifdef FW_KERNEL_GATEWAY
// Mirrors the batch layout in kernel/gateway.h, version 1. Fixed width, no
// pointers. One buffer serves every association of a dispatcher, so it adds
// nothing per peer.
struct GatewayBatch {
  static constexpr unsigned maximum = 8, slot = 1436;
  enum Outcome : uint16_t { delivered, dropped, rejected, empty, failed };
  struct Record { uint16_t length, outcome; uint32_t reserved; };
  uint32_t version = 1, count = 0, done = 0, reserved = 0;
  Record record[maximum]{};
  Byte data[maximum][slot];
  // Lengths of slots to send are set by the caller before this.
  void prepare(unsigned slots) {
    version = 1;
    count = slots;
    done = reserved = 0;
    for (auto& r : record) r.outcome = 0, r.reserved = 0;
  }
};
static_assert(sizeof(GatewayBatch) == 80 + GatewayBatch::maximum * GatewayBatch::slot);
#endif

class Records {
  static constexpr size_t header = 5, tag = 16;
  static constexpr uint32_t limit = 1u << 20;
  struct Direction { Byte key[16], nonce[16]; };
  struct Material { Direction client, server; } keys_{};
  static_assert(sizeof(Material) == 64);
  Direction *tx_ = nullptr, *rx_ = nullptr;
  uint32_t next_ = 0;
  ReplayWindow<replay_width> window_;
  bool seen_ = false;
  bool idle_ = false;
  bool tolerant_ = false;  // userspace owner only: a refused send is a lost record, not the end
#ifdef __linux__
  struct Wire {
    static constexpr unsigned maximum = 8;
    std::array<std::array<Byte, header + max_plain + tag + 1>, maximum> slot;
    unsigned length[maximum]{}, count = 0, next = 0;
    bool partial = false;  // the last receive returned fewer than asked for
  };
  std::unique_ptr<Wire> in_, out_;
  unsigned batch_in_ = 0, batch_out_ = 0;
  bool segment_ = false;
  bool gateway_like() const {
#ifdef FW_KERNEL_GATEWAY
    return gateway_ >= 0;
#else
    return false;
#endif
  }
#endif
  static void nonce(Direction& d, const Byte* prefix) {
    std::memcpy(d.nonce + 12, prefix + 1, 4);
  }

 public:
  static constexpr Byte marker = 0xe1;
  Records(const Records&) = delete;
  Records& operator=(const Records&) = delete;
  ~Records() {
#ifdef FW_KERNEL_GATEWAY
    if (gateway_ >= 0) ::close(gateway_);
#endif
    OPENSSL_cleanse(&keys_, sizeof keys_);
  }
  Records() = default;
#ifdef FW_KERNEL_GATEWAY
 private:
  int gateway_ = -1; // owned per epoch, never shared with a renewal
  unsigned batch_ = 0;
  bool sent_packet_ = false, received_packet_ = false;
 public:
  // Request numbers with the read bit set do not fit a signed int as a
  // constant. Some C libraries declare ioctl with an int request.
  static int request(unsigned long number) {
    volatile unsigned long value = number;
    return int(unsigned(value));
  }
  // Records per batch call the driver accepts, or zero for the scalar calls.
  unsigned batch() const { return batch_; }
  // One driver entry for up to `slots` sealed records. Slots below done have
  // each spent one sequence. False means the call itself was refused.
  bool send_batch(GatewayBatch& b, unsigned slots) {
    if (gateway_ < 0 || !batch_ || !slots || slots > batch_) return false;
    b.prepare(slots);
    FW_COUNT(send_calls, 1);
    if (ioctl(gateway_, request(_IOWR('F', 0x74, GatewayBatch)), &b) != 0) return false;
    FW_COUNT(sequences, b.done);
    if (!sent_packet_ && b.done && b.record[0].outcome == GatewayBatch::delivered && b.data[0][0] == 1) {
      sent_packet_ = true;
      std::fprintf(stderr, "FortisWire kernel sent IP record\n");
    }
    return true;
  }
  // One driver entry for up to `slots` received records, each authenticated
  // and replay-checked on its own. False means the call itself was refused.
  bool receive_batch(GatewayBatch& b, unsigned slots) {
    if (gateway_ < 0 || !batch_ || !slots) return false;
    for (auto& r : b.record) r.length = 0;
    b.prepare(std::min(slots, batch_));
    if (ioctl(gateway_, request(_IOWR('F', 0x75, GatewayBatch)), &b) != 0) {
      // A path-size report from a router, raised on the socket. No record came with it.
      if (errno != EMSGSIZE) return false;
      b.done = 0;
      idle_ = false;
      return true;
    }
    idle_ = b.done && b.record[b.done - 1].outcome == GatewayBatch::empty;
    for (unsigned i = 0; i < b.done; ++i)
      if (b.record[i].outcome == GatewayBatch::delivered) {
        seen_ = true;
        if (!received_packet_ && b.data[i][0] == 1) {
          received_packet_ = true;
          std::fprintf(stderr, "FortisWire kernel received IP record\n");
        }
      }
    return true;
  }
  bool bind_gateway(int control, int udp, bool extended, bool allow_batch = false) {
    if (control < 0 || tx_ != &keys_.server || next_ || seen_) return false;
    struct Request { Direction tx, rx; int32_t fd; uint32_t ms; };
    static_assert(sizeof(Request) == 72 && max_plain == 1435);
    Request req{*tx_, *rx_, udp, extended ? 1200000u : 240000u};
    // The kernel is now the only sequence owner, even if installation fails.
    tx_ = rx_ = nullptr;
    OPENSSL_cleanse(&keys_, sizeof keys_);
#ifdef FW_GATEWAY_FIXTURE
    // Test builds only. A local datagram socket stands in for the session
    // descriptor, so descriptor errors can be forced without a driver. The
    // exported keys are already erased and no record protection is applied.
    int domain = 0, type = 0;
    socklen_t size = sizeof(int);
    const bool local = !getsockopt(control, SOL_SOCKET, SO_TYPE, &type, &size) && type == SOCK_DGRAM &&
                       !getsockopt(control, SOL_SOCKET, SO_DOMAIN, &domain, &size) && domain == AF_UNIX;
    gateway_ = local ? fcntl(control, F_DUPFD_CLOEXEC, 3) : -1;
    const int result = gateway_ < 0 ? -1 : 0;
    (void)udp;
#else
    gateway_ = ioctl(control, _IO('F', 0x72));
    const int result = gateway_ < 0 ? -1 : ioctl(gateway_, _IOW('F', 0x71, Request), &req);
#endif
    OPENSSL_cleanse(&req, sizeof req);
    if (result != 0) {
      if (gateway_ >= 0) ::close(gateway_);
      gateway_ = -1;
      return false;
    }
#ifndef FW_GATEWAY_FIXTURE
    // Optional. An older driver answers ENOTTY and the scalar calls stay in use.
    struct Caps { uint32_t version, max_records, max_plain, reserved; } caps{};
    if (allow_batch && ioctl(gateway_, request(_IOR('F', 0x73, Caps)), &caps) == 0 && caps.version >= 1 &&
        caps.max_plain == max_plain && caps.max_records >= 2)
    {
      batch_ = std::min<unsigned>(caps.max_records, GatewayBatch::maximum);
      std::fprintf(stderr, "FortisWire kernel batch calls in use\n");  // once per session
    }
#else
    (void)allow_batch;
#endif
    return true;
  }
#endif
  bool received() const { return seen_ != 0; }
  void tolerate_pressure(bool yes) { tolerant_ = yes; }
  // Sequences the peer has provably spent. Exact up to trailing loss. With
  // the kernel as record owner this stays at one and callers count instead.
  uint32_t peer_sequences() const { return seen_ ? std::max(1u, window_.spent()) : 0; }
  // True when the last read found nothing queued, as opposed to a rejected record.
  bool idle() const { return idle_; }
  bool start(SSL* ssl, fortiswire::Profile profile) {
#ifdef FW_AEGIS_MANAGED
    constexpr char label[] = "EXPORTER-FortisWire-Gateway-AEGIS-128L-v1";
#elif defined(FW_AEGIS_LONDON)
    constexpr char label[] = "EXPORTER-FortisWire-London-test-AEGIS-128L-v1";
#else
    constexpr char label[] = "EXPORTER-FortisWire-loopback-AEGIS-128L-v1";
#endif
    const auto context = fortiswire::offer(profile);
    if (tx_ || !ssl || !SSL_is_init_finished(ssl) || SSL_get_verify_result(ssl) != X509_V_OK ||
        !SSL_get0_peer_certificate(ssl) || !fortiswire::negotiated(ssl, profile) ||
        !selected(ssl) || SSL_session_reused(ssl) ||
#ifdef FW_NATIVE_DTLS13
        SSL_version(ssl) != DTLS1_3_VERSION ||
#else
        SSL_get_extms_support(ssl) != 1 ||
#endif
        SSL_export_keying_material(ssl, reinterpret_cast<Byte*>(&keys_), sizeof keys_,
          label, sizeof(label)-1, reinterpret_cast<const Byte*>(context.data()), context.size(), 1) != 1)
      return false;
    tx_ = &keys_.client;
    rx_ = &keys_.server;
    if (SSL_is_server(ssl)) std::swap(tx_, rx_);
    return true;
  }
#ifdef FW_KERNEL_GUEST_TEST
  // One-way transfer of a fresh loopback endpoint only. Never fork an epoch.
  bool handoff(int control, int udp, uint64_t deadline_ns, bool server) {
    if (tx_ != (server ? &keys_.server : &keys_.client) || next_ || seen_ || getpid() != 1) return false;
    struct { Material material; uint64_t deadline; int socket; uint32_t role; }
        request{{*tx_, *rx_}, deadline_ns, udp, server ? 1u : 0u};
    static_assert(sizeof(request) == 80);
    tx_ = rx_ = nullptr;
    OPENSSL_cleanse(&keys_, sizeof keys_);
    const auto n = ::write(control, &request, sizeof request);
    OPENSSL_cleanse(&request, sizeof request);
    return n == sizeof request;
  }
#endif
  // Send errors that lose one datagram and say nothing about the session: a
  // full socket, or a datagram larger than the path carries while the outer
  // packet may not be fragmented. The network would have dropped it anyway.
  static bool lost_in_transit(int error) {
    return error == EAGAIN || error == EWOULDBLOCK || error == ENOBUFS || error == EMSGSIZE;
  }
  // Every outcome except an early refusal has consumed one sequence.
  Sent write(int fd, Bytes plain) {
#ifdef FW_KERNEL_GATEWAY
    if (gateway_ >= 0) {
      if (plain.empty() || plain.size() > max_plain) return Sent::failed;
      const auto written = ::write(gateway_, plain.data(), plain.size());
      FW_COUNT(send_calls, 1);
      // UDP backpressure consumes the nonce. Drop only this IP packet, never
      // retry its sequence or mask a lost control message or expired lease.
      if (written < 0 && (errno == EAGAIN || errno == ENOBUFS || errno == EMSGSIZE)) {
        FW_COUNT(sequences, 1);
        return plain.front() == 1 ? Sent::dropped : Sent::failed;
      }
      if (written != ssize_t(plain.size())) return Sent::failed;
      FW_COUNT(sequences, 1);
      if (!sent_packet_ && plain.front() == 1) {
        sent_packet_ = true;
        std::fprintf(stderr, "FortisWire kernel sent IP record\n");
      }
      return Sent::delivered;
    }
#endif
    std::array<Byte, header + max_plain + tag> wire;
    const size_t n = seal(plain, wire.data());
    if (!n) return Sent::failed;
    const auto sent = send(fd, wire.data(), n, 0);
    FW_COUNT(send_calls, 1);
    // A full socket refused the whole datagram. Nothing was queued and the
    // sequence is spent, so this record is simply lost, as it would be on
    // the wire. It is never sent again. Any other error still fails.
    if (sent < 0 && tolerant_ && lost_in_transit(errno)) return Sent::dropped;
    return sent == ssize_t(n) ? Sent::delivered : Sent::failed;
  }
  // Seal one record into `wire` and spend its sequence. Returns the datagram
  // length, or zero when nothing may be sealed.
  size_t seal(Bytes plain, Byte* wire) {
    if (!tx_ || next_ >= limit || plain.empty() || plain.size() > max_plain) return 0;
    wire[0] = marker;
    const uint32_t seq = htonl(next_++);
    std::memcpy(wire + 1, &seq, 4);
    nonce(*tx_, wire);
    auto* body = wire + header;
    if (aegis128l_encrypt_detached(body, body + plain.size(), tag, plain.data(), plain.size(),
                                  wire, header, tx_->nonce, tx_->key) != 0) return 0;
    FW_COUNT(sequences, 1);
    return header + plain.size() + tag;
  }

#ifdef __linux__
  // Socket batching for the userspace owner, off unless asked for. Several
  // already sealed datagrams leave in one sendmmsg call, and several arrive in
  // one recvmmsg call. Every datagram keeps its own sequence and tag and is
  // authenticated and replay-checked on its own. Storage is allocated on
  // first use, so an association that never batches pays nothing.
  void socket_batch(unsigned records) { batch_out_ = batch_in_ = std::min(records, Wire::maximum); }
  // Phase 4, off unless asked for. When every queued datagram but the last
  // has the same length, hand them to the kernel as one send with
  // UDP_SEGMENT. Each is still its own record with its own sequence and tag,
  // and they are never reordered. Anything else uses sendmmsg.
  void socket_segment(bool yes) { segment_ = yes; }
  unsigned socket_batching() const { return gateway_like() ? 0 : batch_in_; }
  unsigned pending() const { return in_ ? in_->count - in_->next : 0; }
  // True when the last receive call showed the socket was empty afterwards.
  bool drained() const { return in_ && in_->partial && in_->next == in_->count; }
  unsigned queued() const { return out_ ? out_->count : 0; }
  // Seal now, send at flush. False when the record cannot be sealed.
  bool queue(Bytes plain) {
    if (!out_) out_ = std::make_unique<Wire>();
    if (out_->count == Wire::maximum) return false;
    const auto n = seal(plain, out_->slot[out_->count].data());
    if (!n) return false;
    out_->length[out_->count++] = unsigned(n);
    return true;
  }
  // Returns how many queued datagrams the socket accepted, in order, or -1
  // on a hard error. The rest were refused: their sequences are spent and
  // they are never sent again.
  int flush(int fd) {
    if (!out_ || !out_->count) return 0;
    mmsghdr messages[Wire::maximum]{};
    iovec parts[Wire::maximum];
    for (unsigned i = 0; i < out_->count; ++i) {
      parts[i] = {out_->slot[i].data(), out_->length[i]};
      messages[i].msg_hdr.msg_iov = &parts[i];
      messages[i].msg_hdr.msg_iovlen = 1;
    }
    const unsigned count = std::exchange(out_->count, 0);
    if (segment_ && count >= 2) {
      bool uniform = out_->length[count - 1] <= out_->length[0];
      size_t total = 0;
      for (unsigned i = 0; i < count; ++i) {
        uniform = uniform && (i + 1 == count || out_->length[i] == out_->length[0]);
        total += out_->length[i];
      }
      if (uniform) {
        msghdr message{};
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(uint16_t))]{};
        message.msg_iov = parts;
        message.msg_iovlen = count;
        message.msg_control = control;
        message.msg_controllen = sizeof control;
        auto* header_ = CMSG_FIRSTHDR(&message);
        header_->cmsg_level = IPPROTO_UDP;
        header_->cmsg_type = UDP_SEGMENT;
        header_->cmsg_len = CMSG_LEN(sizeof(uint16_t));
        const uint16_t size = uint16_t(out_->length[0]);
        std::memcpy(CMSG_DATA(header_), &size, sizeof size);
        const auto result = sendmsg(fd, &message, 0);
        FW_COUNT(send_calls, 1);
        if (result == ssize_t(total)) return int(count);
        // All or nothing. A full socket took none of them.
        if (result < 0 && tolerant_ && (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS)) return 0;
        // Not supported on this socket or path: stop trying and use sendmmsg.
        // Nothing was queued by the refused call, so the same datagrams go out below.
        if (result < 0 && (errno == EINVAL || errno == EIO || errno == EOPNOTSUPP || errno == ENOPROTOOPT ||
                           errno == EMSGSIZE)) segment_ = false;
        else return -1;
      }
    }
    int sent = sendmmsg(fd, messages, count, 0);
    FW_COUNT(send_calls, 1);
    if (sent < 0) {
      if (!tolerant_ || !lost_in_transit(errno)) return -1;
      sent = 0;
    }
    for (int i = 0; i < sent; ++i)
      if (messages[i].msg_len != out_->length[i]) return -1;
    if (unsigned(sent) < count && !tolerant_) return -1;
    return sent;
  }
#else
  unsigned socket_batching() const { return 0; }
  unsigned pending() const { return 0; }
  bool drained() const { return false; }
#endif

  Bytes read(int fd, std::span<Byte, 16384> out) {
#ifdef FW_KERNEL_GATEWAY
    if (gateway_ >= 0) {
      auto n = ::read(gateway_, out.data(), out.size());
      idle_ = n < 0 && errno == EAGAIN;
      // EMSGSIZE is a router's report that an earlier datagram was too large
      // for the path. It carries no record and does not end the session.
      if (n < 0 && (errno == EBADMSG || errno == EAGAIN || errno == EINTR || errno == EMSGSIZE)) return {};
      require(n > 0 && size_t(n) <= max_plain, "kernel receive");
      seen_ = true;
      if (!received_packet_ && out.front() == 1) {
        received_packet_ = true;
        std::fprintf(stderr, "FortisWire kernel received IP record\n");
      }
      return out.first(size_t(n));
    }
#endif
    if (!rx_) return {};
#ifdef __linux__
    // Batched receive, only once the peer's records are flowing: before
    // that a handshake retransmission may still need OpenSSL.
    if (batch_in_ > 1 && received()) {
      if (!in_) in_ = std::make_unique<Wire>();
      if (in_->next == in_->count) {
        mmsghdr messages[Wire::maximum]{};
        iovec parts[Wire::maximum];
        for (unsigned i = 0; i < batch_in_; ++i) {
          parts[i] = {in_->slot[i].data(), in_->slot[i].size()};
          messages[i].msg_hdr.msg_iov = &parts[i];
          messages[i].msg_hdr.msg_iovlen = 1;
        }
        const int got = recvmmsg(fd, messages, batch_in_, MSG_DONTWAIT, nullptr);
        in_->next = in_->count = 0;
        in_->partial = got < int(batch_in_);
        if (got <= 0) {
          idle_ = true;
          return {};
        }
        in_->count = unsigned(got);
        for (int i = 0; i < got; ++i) in_->length[i] = messages[i].msg_len;
      }
      idle_ = false;
      const auto i = in_->next++;
      return open(in_->slot[i].data(), ssize_t(in_->length[i]), out);
    }
#endif
    // Extra byte makes truncated oversized datagrams distinguishable.
    std::array<Byte, header + max_plain + tag + 1> wire;
    const auto n = recv(fd, wire.data(), wire.size(), 0);
    idle_ = n < 0;
    return open(wire.data(), n, out);
  }

 private:
  // Authenticate one datagram and update the replay window. A datagram that
  // fails any check yields nothing and changes no state.
  Bytes open(const Byte* wire_data, ssize_t n, std::span<Byte, 16384> out) {
    const std::span<const Byte> wire(wire_data, header + max_plain + tag + 1);
    if (n <= ssize_t(header + tag) || n >= ssize_t(wire.size()) || wire[0] != marker) return {};
    uint32_t seq;
    std::memcpy(&seq, wire.data()+1, 4);
    seq = ntohl(seq);
    if (seq >= limit) return {};
    const auto decision = window_.check(seq);
    if (decision != ReplayDecision::accept) {
#ifdef FW_KERNEL_GATEWAY
      // These are pre-authentication filter hits, never proof of an attack.
      if (decision == ReplayDecision::duplicate) ++transport_metrics.duplicate;
      else ++transport_metrics.stale;
#endif
      return {};
    }
    nonce(*rx_, wire.data());
    const auto length = size_t(n) - header - tag;
    const auto* body = wire.data() + header;
    if (aegis128l_decrypt_detached(out.data(), body, length, body + length, tag,
                                  wire.data(), header, rx_->nonce, rx_->key) != 0) {
      OPENSSL_cleanse(out.data(), length);
      return {};
    }
    // Advance only on authenticated records, including after a large gap.
#ifdef FW_KERNEL_GATEWAY
    if (window_.spent() > seq) transport_metrics.depth(window_.spent()-1-seq);
#endif
    window_.commit(seq);
    seen_ = true;
    return out.first(length);
  }
};
} // namespace vpn::lab::experimental
