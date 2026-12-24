#pragma once
// Experiment C1. Offline codec for a stateless compact record. Not negotiated,
// not sent by any worker, and not a wire format until it has been reviewed.
//
// Scope: one unfragmented IPv4 UDP packet per record, in one authorised
// direction, whose tunnel-side address is the lease address both peers
// already agree on. Everything else uses the ordinary record.
//
// Ordinary single-member record              Compact record, version 1
//   0  version 1                               0  marker 3
//   1  member count 1                          1  flags: bit 0 = Don't Fragment, others 0
//   2  padding length (2) = 0                  2  DSCP and ECN
//   4  member length (2)                       3  identification (2)
//   6  IPv4 header (20)                        5  TTL
//  26  UDP header (8)                          6  peer address (4)
//  34  payload                                10  source port (2)
//                                             12  destination port (2)
//                                             14  UDP checksum (2), zero kept as zero
//                                             16  payload
//
// Derived by the receiver and never sent: version and header length (0x45),
// total length, fragment offset (zero), protocol (17), IPv4 header checksum,
// the tunnel-side address, UDP length and the four framing fields. That is
// 18 bytes less per packet. Multi-byte fields are in network byte order.
//
// The encoder refuses any packet whose reconstruction would not be byte
// identical, so an invalid packet is never repaired into a valid one. The
// decoder checks the size before writing, rebuilds the packet and leaves the
// full policy check of the result to the caller.
#include "record.hpp"

namespace vpn::compact {
inline constexpr Byte marker = 3;
inline constexpr size_t header = 16, saved = single_header + 28 - header;
static_assert(saved == 18);

// packet: a full IPv4 packet that has already passed Route::permits for
// `route`. local_is_source says which end is the tunnel address: true for
// client to internet. out receives the compact record. Empty means "send the
// ordinary record instead".
inline Bytes encode(Bytes packet, const Route& route, bool local_is_source, std::span<Byte> out) {
  if (packet.size() < 28 || packet.size() > inner_mtu || out.size() < packet.size() - 28 + header) return {};
  if (packet[0] != 0x45 || packet[9] != 17 || !packet[8]) return {};
  const unsigned fragment = read16(packet, 6);
  if (fragment & 0xbfff) return {};                             // only DF may be set
  if (read16(packet, 2) != packet.size() || read16(packet, 24) != packet.size() - 20) return {};
  // The address that will be derived must be exactly the one in the packet.
  const auto& local = local_is_source ? route.source : route.destination;
  if (!std::equal(local.begin(), local.end(), packet.begin() + (local_is_source ? 12 : 16))) return {};
  // The checksum the receiver will compute must be the bytes that are there.
  std::array<Byte, 20> ip;
  std::copy_n(packet.begin(), 20, ip.begin());
  write16(ip, 10, 0);
  if (checksum(ip) != read16(packet, 10)) return {};
  out[0] = marker;
  out[1] = Byte(fragment >> 14);
  out[2] = packet[1];
  out[3] = packet[4];
  out[4] = packet[5];
  out[5] = packet[8];
  std::copy_n(packet.begin() + (local_is_source ? 16 : 12), 4, out.begin() + 6);
  std::copy_n(packet.begin() + 20, 4, out.begin() + 10);
  std::copy_n(packet.begin() + 26, 2, out.begin() + 14);
  std::copy(packet.begin() + 28, packet.end(), out.begin() + header);
  return out.first(packet.size() - 28 + header);
}

// record: authenticated plaintext. local: the lease address of this
// association. Returns the rebuilt packet in out, or nothing. The caller must
// still run the ordinary policy check on the result before delivering it.
inline Bytes decode(Bytes record, const std::array<Byte, 4>& local, bool local_is_source, std::span<Byte> out) {
  if (record.size() < header || record[0] != marker || (record[1] & 0xfe)) return {};
  const size_t size = record.size() - header + 28;
  if (size > inner_mtu || out.size() < size) return {};           // before any write
  if (!record[5]) return {};
  out[0] = 0x45;
  out[1] = record[2];
  write16(out, 2, uint16_t(size));
  out[4] = record[3];
  out[5] = record[4];
  write16(out, 6, record[1] ? 0x4000 : 0);
  out[8] = record[5];
  out[9] = 17;
  write16(out, 10, 0);
  std::copy(local.begin(), local.end(), out.begin() + (local_is_source ? 12 : 16));
  std::copy_n(record.begin() + 6, 4, out.begin() + (local_is_source ? 16 : 12));
  write16(out, 10, checksum(Bytes(out).first(20)));
  std::copy_n(record.begin() + 10, 4, out.begin() + 20);
  write16(out, 24, uint16_t(size - 20));
  std::copy_n(record.begin() + 14, 2, out.begin() + 26);
  std::copy(record.begin() + header, record.end(), out.begin() + 28);
  return out.first(size);
}
}  // namespace vpn::compact
