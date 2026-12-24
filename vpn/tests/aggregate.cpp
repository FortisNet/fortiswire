// Plan phase 8 experiment: several exit packets in one record. Builder and
// parser only. No sockets and no cipher.
#include "exit_route.hpp"
#include "fixture.hpp"
#include <cstdio>
#include <vector>

using namespace vpn;
using namespace vpn::lab;
using namespace vpn::point;

namespace {
constexpr Route lease{{192, 0, 2, 1}, {192, 0, 2, 2}};
constexpr std::array<Byte, 4> remote{1, 1, 1, 1};

// A valid packet from the leased client to a public address, or the reverse.
std::vector<Byte> packet(size_t size, bool to_internet, Byte fill, std::array<Byte, 4> far = remote) {
  Pool pool;
  const Route route = to_internet ? Route{lease.source, far} : Route{far, lease.source};
  synthetic(pool, 0, size, route);
  auto& bytes = pool.writable(0);
  bytes[28] = fill;
  return {bytes.begin(), bytes.begin() + size};
}

// Feed packets through the builder as a worker does: read to next(), then add or carry.
std::vector<std::vector<Byte>> build(const std::vector<std::vector<Byte>>& packets) {
  std::vector<Byte> frame(Aggregate::room_needed);
  Aggregate shared(frame);
  std::vector<std::vector<Byte>> records;
  auto take = [&] {
    const auto record = shared.finish();
    if (!record.empty()) records.emplace_back(record.begin(), record.end());
  };
  for (const auto& p : packets) {
    auto place = shared.next();
    require(place.size() >= max_packet, "room for a full packet");
    std::copy(p.begin(), p.end(), place.begin());
    if (shared.fits(p.size())) shared.add(p.size());
    else {
      take();
      shared.carry(p.size());
    }
  }
  take();
  return records;
}

std::vector<std::vector<Byte>> parse(Bytes record, bool to_internet) {
  std::vector<std::vector<Byte>> result;
  if (record.size() >= 4 && record[1] == 1) {
    // One packet: the form exit mode has always used.
    auto route = to_internet ? lease : Route{lease.destination, lease.source};
    require(record.size() >= single_header && read16(record, 2) == 0 && read16(record, 4) == record.size() - single_header &&
            exit_route(route, record.subspan(single_header), to_internet), "single record");
    result.emplace_back(record.begin() + single_header, record.end());
    return result;
  }
  std::array<Bytes, aggregate_limit> members;
  const auto base = to_internet ? lease : Route{lease.destination, lease.source};
  const auto count = exit_members(record, base, to_internet, members);
  for (size_t i = 0; i < count; ++i) result.emplace_back(members[i].begin(), members[i].end());
  return result;
}

void round_trips() {
  for (bool to_internet : {true, false}) {
    // Sizes chosen to cross every boundary: the member limit, the byte limit, a full-size packet.
    const std::vector<size_t> sizes{64, 64, 64, 64, 64, 700, 700, 700, 1420, 28, 28, 1420, 1420, 64, 353, 353, 353, 353, 354,
                                    354, 354, 354, 100};
    std::vector<std::vector<Byte>> sent;
    for (size_t i = 0; i < sizes.size(); ++i) sent.push_back(packet(sizes[i], to_internet, Byte(i)));
    const auto records = build(sent);
    std::vector<std::vector<Byte>> got;
    size_t carried = 0;
    for (const auto& record : records) {
      require(record.size() <= max_plain && record[0] == 1 && record[1] >= 1 && record[1] <= aggregate_limit,
              "record bounds");
      const auto members = parse(record, to_internet);
      require(members.size() == record[1], "every member returned");
      carried += members.size() > 1;
      got.insert(got.end(), members.begin(), members.end());
    }
    require(got == sent, "packets, order and bytes survive");
    require(carried >= 3 && records.size() < sent.size(), "packets shared records");
    // 4 + 4 * (2 + 353) = 1424 fits. 4 + 4 * (2 + 354) = 1428 fits. A fifth never joins.
    for (const auto& record : records) require(record[1] <= 4, "member limit");
  }
}

// One packet alone is exactly the record exit mode sends today.
void single_is_unchanged() {
  const auto p = packet(200, true, 7);
  const auto records = build({p});
  require(records.size() == 1, "one record");
  std::array<Byte, single_header + inner_mtu> frame{};
  std::copy(p.begin(), p.end(), frame.begin() + single_header);
  const auto expected = encode_single_in_place(std::span(frame).first(single_header + p.size()), Route{lease.source, remote});
  require(!expected.empty() && std::equal(expected.begin(), expected.end(), records[0].begin(), records[0].end()),
          "single record differs from the existing encoder");
}

void refusals() {
  const auto good = build({packet(64, true, 1), packet(80, true, 2), packet(96, true, 3)});
  require(good.size() == 1 && good[0][1] == 3, "three members");
  std::array<Bytes, aggregate_limit> members;
  auto refused = [&](std::vector<Byte> record, bool to_internet = true) {
    const auto base = to_internet ? lease : Route{lease.destination, lease.source};
    return exit_members(record, base, to_internet, members) == 0;
  };
  require(!refused(good[0]), "valid record");
  // The same bytes read as traffic from the internet: wrong direction for every member.
  require(refused(good[0], false), "direction");
  auto bad = good[0];
  bad[1] = 5; require(refused(bad), "more members than allowed");
  bad = good[0]; bad[1] = 4; require(refused(bad), "count beyond the data");
  bad = good[0]; bad[1] = 2; require(refused(bad), "bytes after the last member");
  bad = good[0]; bad[1] = 1; require(refused(bad), "a single member is not this parser's");
  bad = good[0]; bad[3] = 1; require(refused(bad), "padding");
  bad = good[0]; bad[0] = 2; require(refused(bad), "record type");
  bad = good[0]; bad.pop_back(); require(refused(bad), "truncated");
  bad = good[0]; bad.push_back(0); require(refused(bad), "trailing byte");
  bad = good[0]; bad[5] ^= 1; require(refused(bad), "member length");
  // One bad member refuses the whole record: nothing from it may be delivered.
  for (size_t member = 0; member < 3; ++member) {
    size_t at = 4;
    for (size_t i = 0; i < member; ++i) at += 2 + read16(good[0], at);
    bad = good[0]; bad[at + 2 + 12] ^= 1; require(refused(bad), "another client's source address");
    bad = good[0]; bad[at + 2 + 16] = 10; require(refused(bad), "private destination");
    bad = good[0]; bad[at + 2 + 9] = 1; require(refused(bad), "protocol");
    bad = good[0]; bad[at + 2 + 10] ^= 1; require(refused(bad), "header checksum");
  }
  // A record may not exceed the plain limit however it is declared.
  std::vector<Byte> big(max_plain + 1, 0);
  big[0] = 1; big[1] = 2;
  require(refused(big), "oversized record");
  require(refused({}) && refused({1}) && refused({1, 2, 0}) && refused({1, 2, 0, 0}), "short input");
}
}  // namespace

int main() {
  round_trips();
  single_is_unchanged();
  refusals();
  std::puts("shared records keep every packet, its order and its checks, and one packet alone is unchanged");
}
